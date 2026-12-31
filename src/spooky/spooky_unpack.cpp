// license:BSD-3-Clause

// A set as a folder or as <set>.zip unpacked once into the folder beside it (spooky_unpack.h)

#include "spooky_unpack.h"
#include "zlib.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#endif

namespace spooky_unpack {

namespace {

// --- the system's files. Paths in the system's own form: Windows UTF-16, else the UTF-8 bytes
#ifdef _WIN32
typedef std::wstring path_t;
const wchar_t k_sep = L'\\';
const size_t k_root = 2;   // "C:": no folder to make above it

path_t to_path(const std::string &s)
{
	if (s.empty()) return std::wstring();
	const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
	std::wstring w(n > 1 ? n - 1 : 0, L'\0');
	if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
	return w;
}

std::string to_u8(const path_t &w)
{
	if (w.empty()) return std::string();
	const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
	std::string s(n > 1 ? n - 1 : 0, '\0');
	if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], n, nullptr, nullptr);
	return s;
}

bool is_dir(const path_t &p)
{
	const DWORD a = GetFileAttributesW(p.c_str());
	return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool is_file(const path_t &p)
{
	const DWORD a = GetFileAttributesW(p.c_str());
	return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

// what tells one zip from another without reading it: its size and when it was written
std::string zip_stamp(const path_t &zip)
{
	WIN32_FILE_ATTRIBUTE_DATA a;
	if (!GetFileAttributesExW(zip.c_str(), GetFileExInfoStandard, &a)) return std::string();
	char s[96];
	snprintf(s, sizeof s, "zip %llu bytes, written %llu",
		(unsigned long long)(uint64_t(a.nFileSizeHigh) << 32 | a.nFileSizeLow),
		(unsigned long long)(uint64_t(a.ftLastWriteTime.dwHighDateTime) << 32 | a.ftLastWriteTime.dwLowDateTime));
	return s;
}

FILE *open_c(const path_t &p, const wchar_t *mode) { return _wfopen(p.c_str(), mode); }
#define SPOOKY_MODE(m) L##m

// a folder and all below it; only a folder of ours (the unpack's own, or one with our mark)
void remove_tree(const path_t &folder)
{
	WIN32_FIND_DATAW fd;
	HANDLE h = FindFirstFileW((folder + L"\\*").c_str(), &fd);
	if (h != INVALID_HANDLE_VALUE) {
		do {
			const std::wstring name = fd.cFileName;
			if (name == L"." || name == L"..") continue;
			const std::wstring p = folder + L"\\" + name;
			if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) remove_tree(p);
			else {
				if (fd.dwFileAttributes & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
				if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) RemoveDirectoryW(p.c_str());
				else DeleteFileW(p.c_str());
			}
		} while (FindNextFileW(h, &fd));
		FindClose(h);
	}
	RemoveDirectoryW(folder.c_str());
}

bool make_dir(const path_t &p) { return CreateDirectoryW(p.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS; }

bool free_space(const path_t &dir, uint64_t &bytes)
{
	ULARGE_INTEGER f {};
	if (!GetDiskFreeSpaceExW(dir.c_str(), &f, nullptr, nullptr)) return false;
	bytes = f.QuadPart;
	return true;
}

bool move_dir(const path_t &from, const path_t &to) { return MoveFileExW(from.c_str(), to.c_str(), 0) != 0; }
bool replace_file(const path_t &from, const path_t &to) { return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING) != 0; }
void remove_file(const path_t &p) { DeleteFileW(p.c_str()); }

bool size_of(const path_t &p, uint64_t &n)
{
	WIN32_FILE_ATTRIBUTE_DATA a;
	if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &a) || (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
	n = uint64_t(a.nFileSizeHigh) << 32 | a.nFileSizeLow;
	return true;
}

class in_file {
public:
	~in_file() { if (m_h != INVALID_HANDLE_VALUE) CloseHandle(m_h); }
	bool open(const path_t &p)
	{
		m_h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
		return m_h != INVALID_HANDLE_VALUE;
	}
	bool size(uint64_t &n) const
	{
		LARGE_INTEGER s;
		if (!GetFileSizeEx(m_h, &s)) return false;
		n = uint64_t(s.QuadPart);
		return true;
	}
	bool read_at(uint64_t at, void *buf, size_t n) const
	{
		LARGE_INTEGER pos;
		pos.QuadPart = LONGLONG(at);
		DWORD got = 0;
		return SetFilePointerEx(m_h, pos, nullptr, FILE_BEGIN) && ReadFile(m_h, buf, DWORD(n), &got, nullptr) && got == n;
	}
private:
	HANDLE m_h = INVALID_HANDLE_VALUE;
};

class out_file {
public:
	~out_file() { close(); }
	bool create(const path_t &p)
	{
		m_h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
		return m_h != INVALID_HANDLE_VALUE;
	}
	bool write(const uint8_t *p, size_t n)
	{
		DWORD put_n = 0;
		return WriteFile(m_h, p, DWORD(n), &put_n, nullptr) && put_n == n;
	}
	void close() { if (m_h != INVALID_HANDLE_VALUE) CloseHandle(m_h); m_h = INVALID_HANDLE_VALUE; }
private:
	HANDLE m_h = INVALID_HANDLE_VALUE;
};

#else

typedef std::string path_t;
const char k_sep = '/';
const size_t k_root = 0;   // "/": no folder to make above it

path_t to_path(const std::string &s) { return s; }
std::string to_u8(const path_t &p) { return p; }

bool is_dir(const path_t &p)
{
	struct stat st;
	return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool is_file(const path_t &p)
{
	struct stat st;
	return stat(p.c_str(), &st) == 0 && !S_ISDIR(st.st_mode);
}

// what tells one zip from another without reading it: its size and when it was written
std::string zip_stamp(const path_t &zip)
{
	struct stat st;
	if (stat(zip.c_str(), &st) != 0) return std::string();
#ifdef __APPLE__
	const struct timespec t = st.st_mtimespec;
#else
	const struct timespec t = st.st_mtim;
#endif
	char s[96];
	snprintf(s, sizeof s, "zip %llu bytes, written %lld.%09ld", (unsigned long long)st.st_size, (long long)t.tv_sec, (long)t.tv_nsec);
	return s;
}

FILE *open_c(const path_t &p, const char *mode) { return fopen(p.c_str(), mode); }
#define SPOOKY_MODE(m) m

// a folder and all below it; only a folder of ours (the unpack's own, or one with our mark). A link is removed, never
// followed
void remove_tree(const path_t &folder)
{
	if (DIR *d = opendir(folder.c_str())) {
		while (const struct dirent *e = readdir(d)) {
			const std::string name = e->d_name;
			if (name == "." || name == "..") continue;
			const std::string p = folder + "/" + name;
			struct stat st;
			if (lstat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) remove_tree(p);
			else unlink(p.c_str());
		}
		closedir(d);
	}
	rmdir(folder.c_str());
}

bool make_dir(const path_t &p) { return mkdir(p.c_str(), 0755) == 0 || errno == EEXIST; }

bool free_space(const path_t &dir, uint64_t &bytes)
{
	struct statvfs v;
	if (statvfs(dir.c_str(), &v) != 0) return false;
	bytes = uint64_t(v.f_bavail) * uint64_t(v.f_frsize);
	return true;
}

bool move_dir(const path_t &from, const path_t &to) { return rename(from.c_str(), to.c_str()) == 0; }
bool replace_file(const path_t &from, const path_t &to) { return rename(from.c_str(), to.c_str()) == 0; }
void remove_file(const path_t &p) { unlink(p.c_str()); }

bool size_of(const path_t &p, uint64_t &n)
{
	struct stat st;
	if (stat(p.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
	n = uint64_t(st.st_size);
	return true;
}

class in_file {
public:
	~in_file() { if (m_fd >= 0) ::close(m_fd); }
	bool open(const path_t &p)
	{
		m_fd = ::open(p.c_str(), O_RDONLY | O_CLOEXEC);
		return m_fd >= 0;
	}
	bool size(uint64_t &n) const
	{
		struct stat st;
		if (fstat(m_fd, &st) != 0) return false;
		n = uint64_t(st.st_size);
		return true;
	}
	bool read_at(uint64_t at, void *buf, size_t n) const
	{
		uint8_t *p = static_cast<uint8_t *>(buf);
		while (n > 0) {
			const ssize_t got = pread(m_fd, p, n, off_t(at));
			if (got < 0 && errno == EINTR) continue;
			if (got <= 0) return false;
			p += got;
			at += uint64_t(got);
			n -= size_t(got);
		}
		return true;
	}
private:
	int m_fd = -1;
};

// The builder's zips record no Unix modes: a file that is a program by its first bytes (ELF, Mach-O, a "#!" script)
// is made executable when it is closed, every other file is 0644
class out_file {
public:
	~out_file() { close(); }
	bool create(const path_t &p)
	{
		m_fd = ::open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
		m_head_n = 0;
		return m_fd >= 0;
	}
	bool write(const uint8_t *p, size_t n)
	{
		for (size_t i = 0; i < n && m_head_n < sizeof m_head; i++) m_head[m_head_n++] = p[i];
		while (n > 0) {
			const ssize_t put = ::write(m_fd, p, n);
			if (put < 0 && errno == EINTR) continue;
			if (put <= 0) return false;
			p += put;
			n -= size_t(put);
		}
		return true;
	}
	void close()
	{
		if (m_fd < 0) return;
		if (is_program()) fchmod(m_fd, 0755);
		::close(m_fd);
		m_fd = -1;
	}
private:
	bool is_program() const
	{
		if (m_head_n >= 2 && m_head[0] == '#' && m_head[1] == '!') return true;
		if (m_head_n < 4) return false;
		const uint32_t be = uint32_t(m_head[0]) << 24 | uint32_t(m_head[1]) << 16 | uint32_t(m_head[2]) << 8 | m_head[3];
		return be == 0x7F454C46u                            // ELF
			|| be == 0xFEEDFACEu || be == 0xFEEDFACFu || be == 0xCEFAEDFEu || be == 0xCFFAEDFEu   // Mach-O
			|| be == 0xCAFEBABEu;                           // Mach-O, universal
	}
	int m_fd = -1;
	uint8_t m_head[4] = {};
	size_t m_head_n = 0;
};

#endif

// --- the set: a folder, or <set>.zip unpacked once into the folder beside it (spooky_public.h)
const char *const k_mark = "vpmu-unpacked.txt";   // in a folder this library unpacked: the zip it came from

path_t below(const path_t &folder, const char *name) { return folder + k_sep + to_path(name); }

// the mark's first line, "" when the folder has none
std::string read_mark(const path_t &folder)
{
	std::string line;
	if (FILE *f = open_c(below(folder, k_mark), SPOOKY_MODE("rb"))) {
		char buf[256];
		if (fgets(buf, sizeof buf, f)) line = buf;
		fclose(f);
	}
	while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
	return line;
}

// a folder and the ones above it that are not there yet
bool make_dirs(const path_t &folder)
{
	if (folder.empty() || is_dir(folder)) return true;
#ifdef _WIN32
	const size_t k = folder.find_last_of(L"\\/");
#else
	const size_t k = folder.find_last_of('/');
#endif
	if (k != path_t::npos && k > k_root && !make_dirs(folder.substr(0, k))) return false;
	return make_dir(folder);
}

struct zip_entry {
	std::string name;
	uint64_t size = 0, packed = 0, local = 0;
	uint32_t crc = 0;
	unsigned method = 0, flags = 0;
};

uint16_t le16(const uint8_t *p) { return uint16_t(p[0] | p[1] << 8); }
uint32_t le32(const uint8_t *p) { return uint32_t(p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24); }
uint64_t le64(const uint8_t *p) { return le32(p) | uint64_t(le32(p + 4)) << 32; }

// the zip's central directory, ZIP64 included
bool zip_list(const in_file &f, std::vector<zip_entry> &out, std::string &error)
{
	uint64_t total = 0;
	if (!f.size(total) || total < 22) { error = "it is no zip"; return false; }
	const size_t tail = size_t(std::min<uint64_t>(total, 22 + 65535));
	std::vector<uint8_t> t(tail);
	if (!f.read_at(total - tail, t.data(), tail)) { error = "it cannot be read"; return false; }
	size_t e = std::string::npos;
	for (size_t i = tail - 22 + 1; i-- > 0;)
		if (le32(&t[i]) == 0x06054b50) { e = i; break; }
	if (e == std::string::npos) { error = "it is no zip (no end of its directory)"; return false; }
	uint64_t count = le16(&t[e + 10]), cd_size = le32(&t[e + 12]), cd_at = le32(&t[e + 16]);
	if (count == 0xFFFF || cd_size == 0xFFFFFFFF || cd_at == 0xFFFFFFFF) {
		uint8_t loc[20], z[56];
		const uint64_t eocd = total - tail + e;
		if (eocd < 20 || !f.read_at(eocd - 20, loc, 20) || le32(loc) != 0x07064b50 ||
			!f.read_at(le64(loc + 8), z, 56) || le32(z) != 0x06064b50) { error = "its ZIP64 directory is not where it says"; return false; }
		count = le64(z + 32);
		cd_size = le64(z + 40);
		cd_at = le64(z + 48);
	}
	if (cd_at + cd_size > total || cd_size > (256u << 20)) { error = "its directory is not where it says"; return false; }
	std::vector<uint8_t> cd(static_cast<size_t>(cd_size));
	if (cd_size && !f.read_at(cd_at, cd.data(), cd.size())) { error = "its directory cannot be read"; return false; }
	size_t i = 0;
	for (uint64_t n = 0; n < count; n++) {
		if (i + 46 > cd.size() || le32(&cd[i]) != 0x02014b50) { error = "its directory is damaged"; return false; }
		zip_entry z;
		z.flags = le16(&cd[i + 8]);
		z.method = le16(&cd[i + 10]);
		z.crc = le32(&cd[i + 16]);
		z.packed = le32(&cd[i + 20]);
		z.size = le32(&cd[i + 24]);
		const size_t nl = le16(&cd[i + 28]), xl = le16(&cd[i + 30]), cl = le16(&cd[i + 32]);
		z.local = le32(&cd[i + 42]);
		if (i + 46 + nl + xl + cl > cd.size()) { error = "its directory is damaged"; return false; }
		z.name.assign(reinterpret_cast<const char *>(&cd[i + 46]), nl);
		for (size_t x = i + 46 + nl; x + 4 <= i + 46 + nl + xl;) {
			const unsigned id = le16(&cd[x]), len = le16(&cd[x + 2]);
			if (id == 1) {   // ZIP64: only the fields that are all ones above, in this order
				size_t at = x + 4;
				const size_t end = at + len;
				if (z.size == 0xFFFFFFFF && at + 8 <= end) { z.size = le64(&cd[at]); at += 8; }
				if (z.packed == 0xFFFFFFFF && at + 8 <= end) { z.packed = le64(&cd[at]); at += 8; }
				if (z.local == 0xFFFFFFFF && at + 8 <= end) z.local = le64(&cd[at]);
			}
			x += 4 + len;
		}
		out.push_back(std::move(z));
		i += 46 + nl + xl + cl;
	}
	return true;
}

// the entry's path below the folder; empty when it would leave it. "/" and "\" both part a name
path_t safe_path(const std::string &name)
{
	if (name.empty() || name[0] == '/' || name[0] == '\\' || name.find(':') != std::string::npos) return path_t();
	path_t w = to_path(name);
	for (auto &c : w) if (c == '/' || c == '\\') c = k_sep;
	size_t at = 0;
	while (at <= w.size()) {
		size_t k = w.find(k_sep, at);
		if (k == path_t::npos) k = w.size();
		const path_t part = w.substr(at, k - at);
		if (part == to_path("..") || part == to_path(".")) return path_t();
		at = k + 1;
	}
	while (!w.empty() && w.back() == k_sep) w.pop_back();
	return w;
}

// one file of the zip into target, its CRC checked. done counts the bytes written; cancel cuts it short
bool copy_entry(const in_file &f, const zip_entry &z, const path_t &target, std::vector<uint8_t> &in, std::vector<uint8_t> &out,
	std::atomic<uint64_t> *done, const std::atomic<bool> *cancel, std::string &error)
{
	if (z.flags & 1) { error = "the set's zip is encrypted: " + z.name; return false; }
	if (z.method != 0 && z.method != 8) { error = "the set's zip packs " + z.name + " in a way VPMU does not read (method " + std::to_string(z.method) + ")"; return false; }
	uint8_t lh[30];
	if (!f.read_at(z.local, lh, 30) || le32(lh) != 0x04034b50) { error = "the set's zip is damaged at " + z.name; return false; }
	uint64_t at = z.local + 30 + le16(lh + 26) + le16(lh + 28);
	auto stopped = [cancel] { return cancel && cancel->load(); };
	out_file w;
	if (!w.create(target)) { error = "a file of the set cannot be written: " + z.name; return false; }
	uLong crc = crc32(0L, Z_NULL, 0);
	uint64_t left = z.packed, written = 0;
	z_stream zs {};
	const bool deflated = z.method == 8;
	if (deflated && inflateInit2(&zs, -MAX_WBITS) != Z_OK) { error = "zlib cannot start"; return false; }
	bool file_ok = true;
	auto put = [&](const uint8_t *p, size_t n) {
		if (!w.write(p, n)) return false;
		crc = crc32(crc, p, uInt(n));
		written += n;
		if (done) *done += n;
		return true;
	};
	while (file_ok && left > 0 && !stopped()) {
		const size_t n = size_t(std::min<uint64_t>(left, in.size()));
		if (!f.read_at(at, in.data(), n)) { file_ok = false; break; }
		at += n;
		left -= n;
		if (!deflated) { file_ok = put(in.data(), n); continue; }
		zs.next_in = in.data();
		zs.avail_in = uInt(n);
		while (file_ok && zs.avail_in > 0) {
			zs.next_out = out.data();
			zs.avail_out = uInt(out.size());
			const int r = inflate(&zs, Z_NO_FLUSH);
			if (r != Z_OK && r != Z_STREAM_END) { file_ok = false; break; }
			file_ok = put(out.data(), out.size() - zs.avail_out);
			if (r == Z_STREAM_END) break;
		}
	}
	if (deflated) {
		while (file_ok && left == 0) {   // what zlib still holds
			zs.next_out = out.data();
			zs.avail_out = uInt(out.size());
			const int r = inflate(&zs, Z_FINISH);
			if (r != Z_OK && r != Z_STREAM_END && r != Z_BUF_ERROR) { file_ok = false; break; }
			const size_t n = out.size() - zs.avail_out;
			if (n) file_ok = put(out.data(), n);
			if (r != Z_OK || n == 0) break;
		}
		inflateEnd(&zs);
	}
	w.close();
	if (stopped()) { error = "stopped"; return false; }
	if (!file_ok) { error = "the set's zip cannot be read at " + z.name; return false; }
	if (written != z.size || uint32_t(crc) != z.crc) { error = "a file of the set's zip is damaged (its CRC): " + z.name; return false; }
	return true;
}

} // namespace

// <zip> into <folder>.unpacking, every file's CRC checked, then the mark; then it replaces the folder
bool set_unpack::unpack(std::string &error)
{
	const path_t &zip = m_zip, &folder = m_folder;
	const path_t part = folder + to_path(".unpacking");
	if (is_dir(part)) remove_tree(part);   // an earlier unpack's, cut short
	in_file f;
	if (!f.open(zip)) { error = "the set's zip cannot be opened"; return false; }
	std::vector<zip_entry> entries;
	if (!zip_list(f, entries, error)) { error = "the set's zip: " + error; return false; }
	std::sort(entries.begin(), entries.end(), [](const zip_entry &a, const zip_entry &b) { return a.local < b.local; });
	uint64_t total = 0;
	for (const zip_entry &z : entries) total += z.size;
	m_total = total;
	uint64_t free_bytes = 0;
	const size_t k = folder.find_last_of(k_sep);
	if (k != path_t::npos && free_space(folder.substr(0, k + 1), free_bytes) && free_bytes < total + (64ull << 20)) {
		char e[160];
		snprintf(e, sizeof e, "unpacking the set needs %.1f GB free beside its zip, and %.1f GB are", total / 1e9, free_bytes / 1e9);
		error = e;
		return false;
	}
	if (!make_dirs(part)) { error = "the folder beside the set's zip cannot be made"; return false; }

	std::vector<uint8_t> in(1 << 20), out(1 << 20);
	bool ok = true;
	for (const zip_entry &z : entries) {
		if (m_cancel) { error = "stopped"; ok = false; break; }
		const path_t rel = safe_path(z.name);
		if (rel.empty()) { error = "the set's zip names a file outside its folder: " + z.name; ok = false; break; }
		const path_t target = part + k_sep + rel;
		if (!z.name.empty() && z.name.back() == '/') {
			if (!make_dirs(target)) { error = "a folder of the set cannot be made: " + z.name; ok = false; break; }
			continue;
		}
		const size_t slash = target.find_last_of(k_sep);
		if (!make_dirs(target.substr(0, slash))) { error = "a folder of the set cannot be made: " + z.name; ok = false; break; }
		if (!copy_entry(f, z, target, in, out, &m_done, &m_cancel, error)) { ok = false; break; }
	}
	if (ok) {
		FILE *m = open_c(below(part, k_mark), SPOOKY_MODE("wb"));
		ok = m && fprintf(m, "%s\n%s\nVPMU unpacked this folder from the zip above, and unpacks it again when the zip changes.\n",
			zip_stamp(zip).c_str(), to_u8(zip).c_str()) > 0;
		if (m) fclose(m);
		if (!ok) error = "the folder beside the set's zip cannot be written";
	}
	if (ok && is_dir(folder)) {   // an earlier unpack (the caller checked its mark): set aside, then gone
		const path_t old = folder + to_path(".old");
		if (is_dir(old)) remove_tree(old);
		if (!move_dir(folder, old)) { error = "the set's earlier folder is in use"; ok = false; }
		else remove_tree(old);
	}
	if (ok && !move_dir(part, folder)) { error = "the unpacked set cannot be put in place"; ok = false; }
	if (!ok) remove_tree(part);
	return ok;
}

int set_unpack::begin(const std::string &folder_u8, const std::string &zip_u8, std::string &note)
{
	stop();
	const path_t folder = to_path(folder_u8), zip = to_path(zip_u8);
	const bool have_zip = !zip.empty() && is_file(zip), have_folder = is_dir(folder);
	const std::string mark = have_folder ? read_mark(folder) : std::string();
	note.clear();
	if (!have_zip && !have_folder) { note = "the set is not on the ROM path"; return missing; }
	if (have_zip && (!have_folder || !mark.empty()) && mark != zip_stamp(zip)) {
		m_zip = zip;
		m_folder = folder;
		m_done = 0;
		m_total = 0;
		m_said = -1;
		m_error.clear();
		m_cancel = false;
		m_state = 1;
		note = "unpacking " + to_u8(zip) + " into " + folder_u8 + " (this zip's first run)";
		m_thread = std::thread([this] {
			std::string e;
			const bool ok = unpack(e);
			if (!ok) m_error = e;
			m_state = ok ? 2 : 3;
		});
		return unpacking;
	}
	if (have_zip && mark.empty()) note = "the set's folder is used as it is: VPMU did not unpack it, so its zip beside it is not read";
	return use_folder;
}

bool one_file(const std::string &folder_u8, const std::string &zip_u8, std::string &note)
{
	note.clear();
	const path_t folder = to_path(folder_u8), zip = to_path(zip_u8);
	if (zip.empty() || !is_file(zip)) return false;
	const bool have_folder = is_dir(folder);
	if (have_folder && read_mark(folder).empty()) return false;   // the user's own: begin() says so
	in_file f;
	std::vector<zip_entry> entries;
	std::string error;
	if (!f.open(zip) || !zip_list(f, entries, error)) return false;   // begin() says what is wrong with it
	size_t packed = 0;
	for (const zip_entry &z : entries)
		if (z.method != 0 && !(z.name.size() && z.name.back() == '/')) packed++;
	if (packed) {
		note = std::to_string(packed) + " files in the set's zip are compressed, so it is unpacked as before: the ROM builder's sets store every file";
		return false;
	}
	if (have_folder)
		note = "the set runs from its zip as it is; the folder beside it, which an earlier VPMU unpacked, is no longer used and can be deleted: " + folder_u8;
	return true;
}

bool zip_has(const std::string &zip_u8, const std::string &name)
{
	in_file f;
	std::vector<zip_entry> entries;
	std::string error;
	if (!f.open(to_path(zip_u8)) || !zip_list(f, entries, error)) return false;
	for (const zip_entry &z : entries)
		if (z.name == name || (name.size() && name.back() == '/' && z.name.compare(0, name.size(), name) == 0)) return true;
	return false;
}

bool zip_places(const std::string &zip_u8, std::vector<place> &out)
{
	in_file f;
	std::vector<zip_entry> entries;
	std::string error;
	out.clear();
	if (!f.open(to_path(zip_u8)) || !zip_list(f, entries, error)) return false;
	for (const zip_entry &z : entries) {
		place p;
		p.name = z.name;
		p.at = z.local;
		p.size = z.packed + 30 + z.name.size();   // and its local header, but for that one's extra field
		out.push_back(p);
	}
	return true;
}

bool zip_copy_out(const std::string &zip_u8, const std::string &prefix, const std::string &to_u8_, int &copied, std::string &error,
	const std::string &skip)
{
	copied = 0;
	const path_t to = to_path(to_u8_);
	in_file f;
	std::vector<zip_entry> entries;
	if (!f.open(to_path(zip_u8))) { error = "the set's zip cannot be opened"; return false; }
	if (!zip_list(f, entries, error)) { error = "the set's zip: " + error; return false; }
	std::vector<uint8_t> in(1 << 20), out(1 << 20);
	size_t found = 0;
	for (const zip_entry &z : entries) {
		if (z.name.size() <= prefix.size() || z.name.compare(0, prefix.size(), prefix) != 0 || z.name.back() == '/') continue;
		if (!skip.empty() && z.name.compare(0, skip.size(), skip) == 0) continue;
		found++;
		const path_t rel = safe_path(z.name.substr(prefix.size()));
		if (rel.empty()) { error = "the set's zip names a file outside its folder: " + z.name; return false; }
		const path_t target = to + k_sep + rel;
		uint64_t have = 0;
		if (size_of(target, have) && have == z.size) continue;
		if (!make_dirs(target.substr(0, target.find_last_of(k_sep)))) { error = "the folder " + to_u8(target) + " cannot be made"; return false; }
		const path_t part = target + to_path(".vpmu-part");
		if (!copy_entry(f, z, part, in, out, nullptr, nullptr, error)) { remove_file(part); return false; }
		if (!replace_file(part, target)) { remove_file(part); error = "a file cannot be put in place: " + to_u8(target); return false; }
		copied++;
	}
	if (!found) { error = "the set's zip has nothing below " + prefix; return false; }
	return true;
}

bool seed_file(const std::string &set_or_zip, bool zip, const std::string &name, const std::string &target_u8, bool &made,
	std::string &error)
{
	made = false;
	const path_t target = to_path(target_u8);
	uint64_t have = 0;
	if (size_of(target, have)) return true;
	const path_t rel = safe_path(name);
	if (rel.empty()) { error = "not a file of the set: " + name; return false; }
	const size_t slash = target.find_last_of(k_sep);
	if (slash != path_t::npos && !make_dirs(target.substr(0, slash))) { error = "the folder for " + target_u8 + " cannot be made"; return false; }
	const path_t part = target + to_path(".vpmu-part");
	in_file f;
	if (zip) {
		std::vector<zip_entry> entries;
		if (!f.open(to_path(set_or_zip))) { error = "the set's zip cannot be opened"; return false; }
		if (!zip_list(f, entries, error)) { error = "the set's zip: " + error; return false; }
		const std::string want = "game/" + name;
		const zip_entry *z = nullptr;
		for (const zip_entry &e : entries)
			if (e.name == want) z = &e;
		if (!z) { error = "the set's zip has no " + want; return false; }
		std::vector<uint8_t> in(1 << 16), out(1 << 16);
		if (!copy_entry(f, *z, part, in, out, nullptr, nullptr, error)) { remove_file(part); return false; }
	} else {
		const path_t from = to_path(set_or_zip) + k_sep + to_path("game") + k_sep + rel;
		uint64_t n = 0;
		if (!f.open(from) || !f.size(n)) { error = "the set has no game/" + name; return false; }
		out_file w;
		if (!w.create(part)) { error = "the file cannot be written: " + target_u8; return false; }
		std::vector<uint8_t> buf(1 << 16);
		for (uint64_t at = 0; at < n;) {
			const size_t k = size_t(std::min<uint64_t>(n - at, buf.size()));
			if (!f.read_at(at, buf.data(), k) || !w.write(buf.data(), k)) {
				w.close();
				remove_file(part);
				error = "the set's game/" + name + " cannot be copied";
				return false;
			}
			at += k;
		}
		w.close();
	}
	if (!replace_file(part, target)) { remove_file(part); error = "the file cannot be put in place: " + target_u8; return false; }
	made = true;
	return true;
}

bool read_file(const std::string &set_or_zip, bool zip, const std::string &name, std::string &out, std::string &error)
{
	const uint64_t most = 16u << 20;
	const path_t rel = safe_path(name);
	if (rel.empty()) { error = "not a file of the set: " + name; return false; }
	in_file f;
	out.clear();
	if (!zip) {
		uint64_t n = 0;
		if (!f.open(to_path(set_or_zip) + k_sep + to_path("game") + k_sep + rel) || !f.size(n)) { error = "the set has no game/" + name; return false; }
		if (n > most) { error = "the set's game/" + name + " is larger than it should be"; return false; }
		out.resize(size_t(n));
		if (n && !f.read_at(0, reinterpret_cast<uint8_t *>(&out[0]), size_t(n))) { error = "the set's game/" + name + " cannot be read"; return false; }
		return true;
	}
	std::vector<zip_entry> entries;
	if (!f.open(to_path(set_or_zip))) { error = "the set's zip cannot be opened"; return false; }
	if (!zip_list(f, entries, error)) { error = "the set's zip: " + error; return false; }
	const zip_entry *z = nullptr;
	for (const zip_entry &e : entries)
		if (e.name == "game/" + name) z = &e;
	if (!z) { error = "the set's zip has no game/" + name; return false; }
	uint8_t lh[30];
	// a set that is read where it lies is stored (one_file)
	if (z->method != 0 || (z->flags & 1) || z->size != z->packed || z->size > most) { error = "the set's zip does not store game/" + name + " as it is"; return false; }
	out.resize(size_t(z->size));
	if (!f.read_at(z->local, lh, 30) || le32(lh) != 0x04034b50 ||
		(z->size && !f.read_at(z->local + 30 + le16(lh + 26) + le16(lh + 28), reinterpret_cast<uint8_t *>(&out[0]), out.size())) ||
		uint32_t(crc32(0L, reinterpret_cast<const Bytef *>(out.data()), uInt(out.size()))) != z->crc) {
		error = "the set's zip is damaged at game/" + name;
		return false;
	}
	return true;
}

bool seed_text(const std::string &text, const std::string &target_u8, bool &made, std::string &error)
{
	made = false;
	const path_t target = to_path(target_u8);
	uint64_t have = 0;
	if (size_of(target, have)) return true;
	const size_t slash = target.find_last_of(k_sep);
	if (slash != path_t::npos && !make_dirs(target.substr(0, slash))) { error = "the folder for " + target_u8 + " cannot be made"; return false; }
	const path_t part = target + to_path(".vpmu-part");
	out_file w;
	const bool put = w.create(part) && w.write(reinterpret_cast<const uint8_t *>(text.data()), text.size());
	w.close();
	if (!put || !replace_file(part, target)) { remove_file(part); error = "the file cannot be written: " + target_u8; return false; }
	made = true;
	return true;
}

bool unity_player(const std::string &libdir, const std::string &version, const std::string &zip, std::string &player,
	std::string &note, std::string &error)
{
	note.clear();
	if (version.empty()) { error = "the game's Unity version is not known"; return false; }
	const path_t folder = to_path(libdir) + k_sep + to_path("unity") + k_sep + to_path(version);
	const path_t dll = folder + k_sep + to_path("UnityPlayer.dll");
	player = to_u8(folder);
	if (zip_has(zip, "player/windows/UnityPlayer.dll")) {
		int copied = 0;
		std::string why;
		if (!make_dirs(folder)) why = "the folder cannot be made";
		else zip_copy_out(zip, "player/windows/", player, copied, why, "player/windows/python/");
		if (!why.empty()) {
			if (!is_file(dll)) { error = "Unity " + version + "'s player cannot be put beside VPMU, in " + player + ": " + why; return false; }
			note = "Unity " + version + "'s player beside VPMU is used as it is: the set's could not be added to it (" + why + ")";
		}
		else if (copied) {
			note = "Unity " + version + "'s player for Windows: " + std::to_string(copied) + " files from the set's zip put in " + player;
			if (FILE *f = open_c(folder + k_sep + to_path("vpmu-unity.txt"), SPOOKY_MODE("wb"))) {
				fprintf(f, "Unity %s's player for Windows, as Unity's installer has it: UnityPlayer.dll, MonoBleedingEdge\\ and, when the\r\n"
					"game needs it, the Windows class library in Managed\\. VPMU runs the games made with Unity %s with it. From %s.\r\n",
					version.c_str(), version.c_str(), zip.c_str());
				fclose(f);
			}
		}
	}
	if (!is_file(dll)) {
		error = "Unity " + version + "'s player for Windows is not beside VPMU (" + player + "): in the VPMU app, Games, its Install puts it there";
		return false;
	}
	return true;
}

int set_unpack::new_tenth()
{
	const uint64_t total = m_total;
	if (m_state != 1 || !total) return -1;
	const int tenth = int(m_done * 10 / total);
	if (tenth == m_said) return -1;
	m_said = tenth;
	return tenth;
}

void set_unpack::finish()
{
	if (m_thread.joinable()) m_thread.join();
	m_state = 0;
}

void set_unpack::stop()
{
	if (m_thread.joinable()) {
		m_cancel = true;
		m_thread.join();
	}
	m_state = 0;
	m_cancel = false;
}

} // namespace spooky_unpack
