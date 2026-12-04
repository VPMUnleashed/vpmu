// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - a title's ROM set, read on demand (see spike2_set.h)

#include "spike2_set.h"

#include <algorithm>
#include <filesystem>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

#ifdef _WIN32
// A path Windows takes past its 260 characters: absolute, with the \\?\ prefix (a set's deepest
// clips are some 250 characters below the set)
std::wstring long_path(const std::string &utf8)
{
	const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
	std::wstring w(size_t(n > 0 ? n : 1), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, w.data(), n);
	w.resize(wcslen(w.c_str()));
	for (auto &c : w) if (c == L'/') c = L'\\';
	if (w.rfind(L"\\\\?\\", 0) == 0) return w;
	wchar_t full[32768];
	const DWORD len = GetFullPathNameW(w.c_str(), 32768, full, nullptr);
	if (!len || len >= 32768) return w;
	std::wstring abs(full, len);
	return abs.rfind(L"\\\\", 0) == 0 ? L"\\\\?\\UNC\\" + abs.substr(2) : L"\\\\?\\" + abs;
}
#endif

// A path as UTF-8 (C++20's u8string is std::u8string, C++17's std::string)
std::string utf8(const fs::path &p, bool generic)
{
	const auto s = generic ? p.generic_u8string() : p.u8string();
	return std::string(s.begin(), s.end());
}

uint32_t u16(const uint8_t *z, size_t at) { return uint32_t(z[at] | (z[at + 1] << 8)); }
uint32_t u32(const uint8_t *z, size_t at) { return u16(z, at) | (u16(z, at + 2) << 16); }
uint64_t u64(const uint8_t *z, size_t at) { return uint64_t(u32(z, at)) | (uint64_t(u32(z, at + 4)) << 32); }

// The open sets, for read_ahead(); never destroyed, so a set the library's own end destroys finds them
std::mutex &sets_lock() { static std::mutex *m = new std::mutex; return *m; }
std::vector<spike2_set *> &open_sets() { static auto *v = new std::vector<spike2_set *>; return *v; }

} // anonymous namespace

spike2_set::~spike2_set()
{
	{
		const std::lock_guard<std::mutex> lock(sets_lock());
		auto &sets = open_sets();
		sets.erase(std::remove(sets.begin(), sets.end(), this), sets.end());
	}
	// the reader done before the mappings go
	{
		const std::lock_guard<std::mutex> lock(m_ahead_lock);
		m_closing = true;
		m_ahead.clear();
	}
	if (m_reader.joinable()) m_reader.join();
	for (const mapping &m : m_maps) {
#ifdef _WIN32
		UnmapViewOfFile(m.view);
#else
		munmap(m.view, m.size);
#endif
	}
}

uint64_t spike2_set::total() const
{
	uint64_t n = 0;
	for (const entry &e : m_entries) n += e.size;
	return n;
}

std::string spike2_set::guest_path(const std::string &name, const std::string &game_folder)
{
	if (name.rfind("root/", 0) == 0) return name.substr(4);
	if (name.rfind("boot/", 0) == 0) return "/mnt/" + name;
	return "/games/" + game_folder + "/" + name;
}

const uint8_t *spike2_set::map(const std::string &path, size_t &size, std::string &error)
{
	static const uint8_t empty = 0;
#ifdef _WIN32
	HANDLE f = CreateFileW(long_path(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (f == INVALID_HANDLE_VALUE) { error = "cannot open " + path; return nullptr; }
	LARGE_INTEGER len;
	GetFileSizeEx(f, &len);
	size = size_t(len.QuadPart);
	if (!size) { CloseHandle(f); return &empty; }
	HANDLE m = CreateFileMappingW(f, nullptr, PAGE_READONLY, 0, 0, nullptr);
	CloseHandle(f);
	if (!m) { error = "cannot map " + path; return nullptr; }
	void *v = MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0);
	CloseHandle(m);
	if (!v) { error = "cannot map " + path; return nullptr; }
#else
	const int fd = ::open(path.c_str(), O_RDONLY);
	if (fd < 0) { error = "cannot open " + path; return nullptr; }
	struct stat st;
	if (fstat(fd, &st) != 0) { ::close(fd); error = "cannot open " + path; return nullptr; }
	size = size_t(st.st_size);
	if (!size) { ::close(fd); return &empty; }
	void *v = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
	::close(fd);
	if (v == MAP_FAILED) { error = "cannot map " + path; return nullptr; }
#endif
	m_maps.push_back({ v, size });
	return static_cast<const uint8_t *>(v);
}

bool spike2_set::open(const std::string &path, std::string &error)
{
	std::error_code ec;
#ifdef _WIN32
	const bool folder = fs::is_directory(fs::path(long_path(path)), ec);
#else
	const bool folder = fs::is_directory(fs::path(path), ec);
#endif
	if (!(folder ? open_folder(path, error) : open_zip(path, error))) return false;
	const std::lock_guard<std::mutex> lock(sets_lock());
	open_sets().push_back(this);
	return true;
}

void spike2_set::read_ahead(const uint8_t *data, size_t size)
{
	if (!data || !size) return;
	const std::lock_guard<std::mutex> lock(sets_lock());
	for (spike2_set *s : open_sets())
		if (s->holds(data, size)) { s->queue_ahead(data, size); return; }
}

bool spike2_set::holds(const uint8_t *data, size_t size) const
{
	for (const mapping &m : m_maps) {
		const uint8_t *v = static_cast<const uint8_t *>(m.view);
		if (data >= v && size <= m.size && size_t(data - v) <= m.size - size) return true;
	}
	return false;
}

void spike2_set::queue_ahead(const uint8_t *data, size_t size)
{
	const std::lock_guard<std::mutex> lock(m_ahead_lock);
	if (m_closing) return;
	m_ahead.emplace_back(data, size);
	if (m_reading) return;                    // the reader takes it next
	if (m_reader.joinable()) m_reader.join(); // the last one, which has ended
	m_reading = true;
	m_reader = std::thread(&spike2_set::read_queued, this);
}

// The reader: the system reads each range into memory (Windows 8's PrefetchVirtualMemory, which
// waits part of the reading - 0.2 s for 8 MB from a USB disk, hence a thread of its own - or
// madvise); without the call, touching each page does. A MB at a time, so a set closing waits
// for one MB's reading at most
void spike2_set::read_queued()
{
#ifdef _WIN32
	struct range { void *address; size_t bytes; };
	using prefetch_fn = BOOL (WINAPI *)(HANDLE, ULONG_PTR, range *, ULONG);
	static const prefetch_fn prefetch = reinterpret_cast<prefetch_fn>(reinterpret_cast<void *>(
		GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "PrefetchVirtualMemory")));
#endif
	constexpr size_t PIECE = 1u << 20;
	for (;;) {
		std::pair<const uint8_t *, size_t> r;
		{
			const std::lock_guard<std::mutex> lock(m_ahead_lock);
			if (m_ahead.empty() || m_closing) { m_reading = false; return; }
			r = m_ahead.front();
			m_ahead.pop_front();
			if (r.second > PIECE) { // the rest goes back, first
				m_ahead.emplace_front(r.first + PIECE, r.second - PIECE);
				r.second = PIECE;
			}
		}
#ifdef _WIN32
		range w{ const_cast<uint8_t *>(r.first), r.second };
		if (prefetch && prefetch(GetCurrentProcess(), 1, &w, 0)) continue;
#else
		const uintptr_t page = uintptr_t(sysconf(_SC_PAGESIZE)), from = uintptr_t(r.first) & ~(page - 1);
		if (madvise(reinterpret_cast<void *>(from), uintptr_t(r.first) + r.second - from, MADV_WILLNEED) == 0) continue;
#endif
		uint8_t sum = 0;
		for (size_t i = 0; i < r.second; i += 4096) sum = uint8_t(sum + static_cast<const volatile uint8_t *>(r.first)[i]);
		(void)sum;
	}
}

// A stored zip, mapped whole: each file's data is where its local header ends
bool spike2_set::open_zip(const std::string &path, std::string &error)
{
	size_t size = 0;
	const uint8_t *z = map(path, size, error);
	if (!z) return false;
	size_t ecd = size >= 22 ? size - 22 : 0;
	while (ecd > 0 && u32(z, ecd) != 0x06054b50 && size - ecd < 22 + 0xffff) ecd--;
	if (size < 22 || u32(z, ecd) != 0x06054b50) { error = path + " is not a zip"; return false; }
	uint64_t count = u16(z, ecd + 10), cd = u32(z, ecd + 16);
	if ((count == 0xffff || cd == 0xffffffff) && ecd >= 20 && u32(z, ecd - 20) == 0x07064b50) { // ZIP64
		const uint64_t e64 = u64(z, ecd - 12);
		if (e64 + 56 > size || u32(z, size_t(e64)) != 0x06064b50) { error = path + ": bad ZIP64 end record"; return false; }
		count = u64(z, size_t(e64) + 32);
		cd = u64(z, size_t(e64) + 48);
	}
	for (uint64_t i = 0, at = cd; i < count; i++) {
		if (at + 46 > size || u32(z, size_t(at)) != 0x02014b50) { error = path + ": bad central directory"; return false; }
		const size_t p = size_t(at);
		const uint32_t method = u16(z, p + 10), name_len = u16(z, p + 28), extra_len = u16(z, p + 30), comment_len = u16(z, p + 32);
		uint64_t length = u32(z, p + 24), local = u32(z, p + 42);
		const bool big_compressed = u32(z, p + 20) == 0xffffffff;
		for (size_t x = p + 46 + name_len; x + 4 <= p + 46 + name_len + extra_len; x += 4 + u16(z, x + 2)) {
			if (u16(z, x) != 0x0001) continue; // the ZIP64 fields, in this order
			size_t v = x + 4;
			if (length == 0xffffffff) { length = u64(z, v); v += 8; }
			if (big_compressed) v += 8;
			if (local == 0xffffffff) local = u64(z, v);
		}
		std::string name(reinterpret_cast<const char *>(z + p + 46), name_len);
		at += 46 + name_len + extra_len + comment_len;
		if (name.empty() || name.back() == '/') continue;
		if (method != 0) { error = path + ": " + name + " is compressed (a Spike 2 set is stored)"; return false; }
		// the local header repeats the name; its extra field may differ from this one's
		if (local + 30 + name_len + length > cd) { error = path + ": " + name + " runs past the end"; return false; }
		m_entries.push_back({ name, z + local, size_t(length), &zip_data });
	}
	return true;
}

const uint8_t *spike2_set::zip_data(const uint8_t *header)
{
	if (u32(header, 0) != 0x04034b50) return nullptr;
	return header + 30 + u16(header, 26) + u16(header, 28);
}

// A folder: every file under it, by its path below the folder
bool spike2_set::open_folder(const std::string &path, std::string &error)
{
	std::error_code ec;
#ifdef _WIN32
	const fs::path top(long_path(path));
#else
	const fs::path top(path);
#endif
	// a file's name is its path with the folder's taken off (not lexically_relative(), which
	// MinGW's library gets wrong for \\?\ paths: every name came out empty)
	std::string prefix = utf8(top, true);
	if (prefix.empty() || prefix.back() != '/') prefix += '/';
	for (fs::recursive_directory_iterator it(top, ec), end; !ec && it != end; it.increment(ec)) {
		if (!it->is_regular_file(ec)) continue;
		const std::string full = utf8(it->path(), true);
		if (full.compare(0, prefix.size(), prefix) != 0) continue;
		const std::string rel = full.substr(prefix.size());
		size_t size = 0;
		const uint8_t *data = map(utf8(it->path(), false), size, error);
		if (!data) return false;
		m_entries.push_back({ rel, data, size, nullptr });
	}
	if (ec) { error = "cannot read the folder " + path + ": " + ec.message(); return false; }
	return true;
}
