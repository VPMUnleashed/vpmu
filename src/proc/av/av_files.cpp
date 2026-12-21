// license:BSD-3-Clause

#include "av_files.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace vpmu_proc {

namespace {

uint16_t u16(const uint8_t *p) { return uint16_t(p[0] | (p[1] << 8)); }
uint32_t u32(const uint8_t *p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }
uint64_t u64(const uint8_t *p) { return uint64_t(u32(p)) | (uint64_t(u32(p + 4)) << 32); }

std::string lower(std::string s)
{
	for (char &c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
	return s;
}

// a mapped file, read-only
struct mapping {
	const uint8_t *base = nullptr;
	uint64_t size = 0;
#ifdef _WIN32
	HANDLE file = INVALID_HANDLE_VALUE, map = nullptr;
#else
	int fd = -1;
#endif
	bool open(const std::string &path)
	{
#ifdef _WIN32
		const int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
		std::wstring w(size_t(n > 0 ? n : 1), L'\0');
		MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, &w[0], n);
		file = CreateFileW(w.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE) return false;
		LARGE_INTEGER li;
		if (!GetFileSizeEx(file, &li) || li.QuadPart <= 0) return false;
		size = uint64_t(li.QuadPart);
		map = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
		if (!map) return false;
		base = static_cast<const uint8_t *>(MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0));
#else
		fd = ::open(path.c_str(), O_RDONLY);
		if (fd < 0) return false;
		struct stat st;
		if (fstat(fd, &st) != 0 || st.st_size <= 0) return false;
		size = uint64_t(st.st_size);
		void *p = mmap(nullptr, size_t(size), PROT_READ, MAP_SHARED, fd, 0);
		base = p == MAP_FAILED ? nullptr : static_cast<const uint8_t *>(p);
#endif
		return base != nullptr;
	}
	~mapping()
	{
#ifdef _WIN32
		if (base) UnmapViewOfFile(base);
		if (map) CloseHandle(map);
		if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
#else
		if (base) munmap(const_cast<uint8_t *>(base), size_t(size));
		if (fd >= 0) ::close(fd);
#endif
	}
};

struct entry {
	uint64_t header = 0;     // its local header
	uint64_t size = 0;
	bool stored = true;
};

} // namespace

struct av_files::impl {
	std::shared_ptr<mapping> map;
	std::string zip, prefix, folder;
	std::map<std::string, entry> entries;           // below the prefix
	std::map<std::string, std::string> folded;      // lower case -> as named (a set made on a PC may differ in case)
	std::mutex mu;                                  // the folder's cache
	std::map<std::string, std::shared_ptr<std::vector<uint8_t>>> cache;

	const entry *find(const std::string &rel)
	{
		auto it = entries.find(rel);
		if (it != entries.end()) return &it->second;
		auto f = folded.find(lower(rel));
		if (f == folded.end()) return nullptr;
		it = entries.find(f->second);
		return it == entries.end() ? nullptr : &it->second;
	}
};

av_files::av_files() : m(new impl) {}
av_files::~av_files() {}

bool av_files::open_zip(const std::string &zip, const std::string &prefix, std::string &error)
{
	auto map = std::make_shared<mapping>();
	if (!map->open(zip)) { error = "the set cannot be read: " + zip; return false; }
	const uint8_t *b = map->base;
	const uint64_t n = map->size;
	// the end of the central directory: its record, then a zip64 one before it when the zip is that large
	if (n < 22) { error = zip + " is not a zip"; return false; }
	uint64_t eocd = 0;
	bool found = false;
	for (uint64_t at = n - 22, stop = n > 22 + 65535 ? n - 22 - 65535 : 0;; at--) {
		if (u32(b + at) == 0x06054b50) { eocd = at; found = true; break; }
		if (at == stop) break;
	}
	if (!found) { error = zip + " is not a zip (no central directory)"; return false; }
	uint64_t count = u16(b + eocd + 10), dir = u32(b + eocd + 16);
	if (eocd >= 20 && u32(b + eocd - 20) == 0x07064b50) {
		const uint64_t z64 = u64(b + eocd - 20 + 8);
		if (z64 + 56 <= n && u32(b + z64) == 0x06064b50) {
			count = u64(b + z64 + 32);
			dir = u64(b + z64 + 48);
		}
	}
	uint64_t at = dir;
	for (uint64_t i = 0; i < count; i++) {
		if (at + 46 > n || u32(b + at) != 0x02014b50) { error = zip + ": its central directory is damaged"; return false; }
		const uint16_t method = u16(b + at + 10);
		uint64_t csize = u32(b + at + 20), usize = u32(b + at + 24);
		const uint16_t nlen = u16(b + at + 28), xlen = u16(b + at + 30), clen = u16(b + at + 32);
		uint64_t header = u32(b + at + 42);
		std::string name(reinterpret_cast<const char *>(b + at + 46), nlen);
		// zip64: the sizes and offset that read 0xffffffff are in the extra field, in that order
		for (uint64_t x = at + 46 + nlen, xend = x + xlen; x + 4 <= xend;) {
			const uint16_t tag = u16(b + x), len = u16(b + x + 2);
			if (tag == 0x0001) {
				uint64_t p = x + 4;
				if (usize == 0xffffffffu && p + 8 <= x + 4 + len) { usize = u64(b + p); p += 8; }
				if (csize == 0xffffffffu && p + 8 <= x + 4 + len) { csize = u64(b + p); p += 8; }
				if (header == 0xffffffffu && p + 8 <= x + 4 + len) { header = u64(b + p); }
			}
			x += 4 + len;
		}
		at += 46 + nlen + xlen + clen;
		if (name.compare(0, prefix.size(), prefix) != 0 || name.size() == prefix.size() || name.back() == '/') continue;
		const std::string rel = name.substr(prefix.size());
		entry e;
		e.header = header;
		e.size = usize;
		e.stored = method == 0 && csize == usize;
		m->entries[rel] = e;
		m->folded[lower(rel)] = rel;
	}
	if (m->entries.empty()) { error = zip + " has no " + prefix; return false; }
	m->map = map;
	m->zip = zip;
	m->prefix = prefix;
	return true;
}

bool av_files::open_folder(const std::string &folder, std::string &error)
{
	std::string f = folder;
	while (!f.empty() && (f.back() == '/' || f.back() == '\\')) f.pop_back();
	FILE *probe = fopen((f + "/ROOT").c_str(), "rb");
	if (!probe) { error = "the display's assets are not in " + folder + " (no ROOT)"; return false; }
	fclose(probe);
	m->folder = f;
	return true;
}

av_blob av_files::get(const std::string &rel)
{
	av_blob out;
	if (m->map) {
		const entry *e = m->find(rel);
		if (!e || !e->stored) return out;
		const uint8_t *b = m->map->base;
		const uint64_t n = m->map->size;
		if (e->header + 30 > n || u32(b + e->header) != 0x04034b50) return out;
		const uint64_t data = e->header + 30 + u16(b + e->header + 26) + u16(b + e->header + 28);
		if (data + e->size > n) return out;
		out.data = b + data;
		out.size = size_t(e->size);
		out.hold = m->map;
		return out;
	}
	if (m->folder.empty()) return out;
	std::lock_guard<std::mutex> lk(m->mu);
	auto it = m->cache.find(rel);
	if (it == m->cache.end()) {
		std::shared_ptr<std::vector<uint8_t>> bytes;
		if (FILE *f = fopen((m->folder + "/" + rel).c_str(), "rb")) {
			bytes = std::make_shared<std::vector<uint8_t>>();
			uint8_t buf[65536];
			for (size_t got; (got = fread(buf, 1, sizeof buf, f)) > 0;) bytes->insert(bytes->end(), buf, buf + got);
			fclose(f);
		}
		it = m->cache.emplace(rel, bytes).first;
	}
	if (!it->second) return out;
	out.data = it->second->empty() ? reinterpret_cast<const uint8_t *>("") : it->second->data();
	out.size = it->second->size();
	out.hold = it->second;
	return out;
}

bool av_files::exists(const std::string &rel)
{
	if (m->map) return m->find(rel) != nullptr;
	return bool(get(rel));
}

std::string av_files::describe() const
{
	if (m->map) return m->zip + " (" + std::to_string(m->entries.size()) + " files below " + m->prefix + ", mapped)";
	return m->folder;
}

} // namespace vpmu_proc
