// license:BSD-3-Clause
//
// spooky_zip_fs.h -- a set's zip read as a folder tree, for spooky_host (Windows).
//
// VPMU's ROM builder stores every file of a Spooky set as it is (no compression), so each file of the zip is a run
// of the zip's own bytes: the host reads it there, at the offset its local header gives, and the set needs no
// unpacked copy. Names match as Windows matches them, case aside. A compressed entry is not served (the builder
// writes none): the index counts them, and the host says so. ZIP64 is read.

#ifndef INC_SPOOKY_ZIP_FS
#define INC_SPOOKY_ZIP_FS

#include <windows.h>
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace spooky_zip {

struct entry {
	std::wstring name;              // its last part, as the zip has it
	std::wstring rel;               // its path below the zip's top, '\' between parts ("" for the top)
	uint64_t size = 0;
	uint64_t local = 0;             // its local header
	FILETIME time {};
	bool dir = false;
	uint32_t index = 0;             // its number (the top is 0): the file id the host gives it
	std::vector<uint32_t> kids;     // a folder's entries, by number
};

inline std::wstring lower(std::wstring s)
{
	for (auto &c : s) c = (wchar_t)towlower(c);
	return s;
}

// Windows' wildcards, case aside: '*' any run, '?' one character; "*.*" is "*"
inline bool match(const wchar_t *pat, const wchar_t *name)
{
	if (wcscmp(pat, L"*.*") == 0 || wcscmp(pat, L"*") == 0) return true;
	const wchar_t *star = nullptr, *after = nullptr;
	while (*name) {
		if (*pat == L'*') { star = pat++; after = name; continue; }
		if (*pat == L'?' || towlower(*pat) == towlower(*name)) { ++pat; ++name; continue; }
		if (!star) return false;
		pat = star + 1;
		name = ++after;
	}
	while (*pat == L'*') ++pat;
	return *pat == 0;
}

class index {
public:
	index() = default;
	~index() { if (m_file != INVALID_HANDLE_VALUE) CloseHandle(m_file); }
	index(const index &) = delete;
	index &operator=(const index &) = delete;

	// reads the zip's directory; false with why
	bool open(const std::wstring &zip, std::string &error)
	{
		m_path = zip;
		m_file = reopen();
		if (m_file == INVALID_HANDLE_VALUE) { error = "the set's zip does not open (error " + std::to_string(GetLastError()) + ")"; return false; }
		BY_HANDLE_FILE_INFORMATION fi {};
		if (GetFileInformationByHandle(m_file, &fi)) { m_serial = fi.dwVolumeSerialNumber; m_zip_time = fi.ftLastWriteTime; }
		LARGE_INTEGER total {};
		if (!GetFileSizeEx(m_file, &total) || total.QuadPart < 22) { error = "the set's zip is no zip"; return false; }
		const uint64_t all = uint64_t(total.QuadPart);
		const size_t tail = size_t(all < 22 + 65535 ? all : 22 + 65535);
		std::vector<uint8_t> t(tail);
		if (!read_raw(all - tail, t.data(), tail)) { error = "the set's zip cannot be read"; return false; }
		size_t e = SIZE_MAX;
		for (size_t i = tail - 22 + 1; i-- > 0;)
			if (le32(&t[i]) == 0x06054b50) { e = i; break; }
		if (e == SIZE_MAX) { error = "the set's zip has no end of its directory"; return false; }
		uint64_t count = le16(&t[e + 10]), cd_size = le32(&t[e + 12]), cd_at = le32(&t[e + 16]);
		if (count == 0xFFFF || cd_size == 0xFFFFFFFF || cd_at == 0xFFFFFFFF) {
			uint8_t loc[20], z[56];
			const uint64_t eocd = all - tail + e;
			if (eocd < 20 || !read_raw(eocd - 20, loc, 20) || le32(loc) != 0x07064b50 || !read_raw(le64(loc + 8), z, 56) ||
				le32(z) != 0x06064b50) { error = "the set's zip's ZIP64 directory is not where it says"; return false; }
			count = le64(z + 32);
			cd_size = le64(z + 40);
			cd_at = le64(z + 48);
		}
		if (cd_at + cd_size > all || cd_size > (256u << 20)) { error = "the set's zip's directory is not where it says"; return false; }
		std::vector<uint8_t> cd(static_cast<size_t>(cd_size));
		if (cd_size && !read_raw(cd_at, cd.data(), cd.size())) { error = "the set's zip's directory cannot be read"; return false; }

		m_entries.clear();
		m_by.clear();
		m_entries.emplace_back();   // the top
		m_entries[0].dir = true;
		m_entries[0].time = m_zip_time;
		m_by[L""] = 0;
		size_t i = 0;
		for (uint64_t n = 0; n < count; n++) {
			if (i + 46 > cd.size() || le32(&cd[i]) != 0x02014b50) { error = "the set's zip's directory is damaged"; return false; }
			const unsigned method = le16(&cd[i + 10]);
			const uint16_t dos_time = le16(&cd[i + 12]), dos_date = le16(&cd[i + 14]);
			uint64_t size = le32(&cd[i + 24]), packed = le32(&cd[i + 20]), local = le32(&cd[i + 42]);
			const size_t nl = le16(&cd[i + 28]), xl = le16(&cd[i + 30]), cl = le16(&cd[i + 32]);
			if (i + 46 + nl + xl + cl > cd.size()) { error = "the set's zip's directory is damaged"; return false; }
			const std::string name8(reinterpret_cast<const char *>(&cd[i + 46]), nl);
			for (size_t x = i + 46 + nl; x + 4 <= i + 46 + nl + xl;) {
				const unsigned id = le16(&cd[x]), len = le16(&cd[x + 2]);
				if (id == 1) {
					size_t at = x + 4;
					const size_t end = at + len;
					if (size == 0xFFFFFFFF && at + 8 <= end) { size = le64(&cd[at]); at += 8; }
					if (packed == 0xFFFFFFFF && at + 8 <= end) { packed = le64(&cd[at]); at += 8; }
					if (local == 0xFFFFFFFF && at + 8 <= end) local = le64(&cd[at]);
				}
				x += 4 + len;
			}
			i += 46 + nl + xl + cl;
			std::wstring rel = widen(name8);
			for (auto &c : rel) if (c == L'/') c = L'\\';
			const bool is_dir = !rel.empty() && rel.back() == L'\\';
			while (!rel.empty() && rel.back() == L'\\') rel.pop_back();
			if (rel.empty() || !safe(rel)) continue;
			if (!is_dir && method != 0) { m_packed++; continue; }
			FILETIME ft {};
			FILETIME local_ft {};
			if (DosDateTimeToFileTime(dos_date, dos_time, &local_ft)) ft = local_ft;   // kept as written: no zone
			const uint32_t k = add(rel, is_dir, ft);
			if (!is_dir) {
				m_entries[k].size = size;
				m_entries[k].local = local;
				m_bytes += size;
				m_files++;
			}
		}
		m_data.reset(new std::atomic<uint64_t>[m_entries.size()]);
		for (size_t k = 0; k < m_entries.size(); k++) m_data[k].store(UINT64_MAX);
		return true;
	}

	// rel: '\' or '/' between parts, any case; "" is the top. nullptr when the zip has no such file or folder
	const entry *find(const std::wstring &rel) const
	{
		std::wstring k = lower(rel);
		for (auto &c : k) if (c == L'/') c = L'\\';
		auto it = m_by.find(k);
		return it == m_by.end() ? nullptr : &m_entries[it->second];
	}
	const entry &at(uint32_t i) const { return m_entries[i]; }

	// a handle of its own on the zip (each open file of the host's has one, so reads of two files never wait on
	// each other); INVALID_HANDLE_VALUE when it does not open
	HANDLE reopen() const
	{
		return CreateFileW(m_path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
			FILE_FLAG_RANDOM_ACCESS, nullptr);
	}

	// up to n bytes of a file from offset off, through `via` (a reopen()'s handle; none: the index's own); false
	// when the zip cannot be read there
	bool read(const entry &e, uint64_t off, void *buf, DWORD n, DWORD &got, HANDLE via = INVALID_HANDLE_VALUE)
	{
		got = 0;
		if (e.dir || off >= e.size) return true;
		uint64_t data = m_data[e.index].load();
		if (data == UINT64_MAX) {
			uint8_t h[30];
			if (!read_raw(e.local, h, 30) || le32(h) != 0x04034b50) return false;
			data = e.local + 30 + le16(h + 26) + le16(h + 28);
			m_data[e.index].store(data);
		}
		const DWORD want = DWORD(e.size - off < n ? e.size - off : n);
		OVERLAPPED ov {};
		ov.Offset = DWORD(data + off);
		ov.OffsetHigh = DWORD((data + off) >> 32);
		DWORD r = 0;
		if (!ReadFile(via != INVALID_HANDLE_VALUE ? via : m_file, buf, want, &r, &ov)) return false;
		got = r;
		return true;
	}

	DWORD volume_serial() const { return m_serial; }
	size_t files() const { return m_files; }
	size_t packed() const { return m_packed; }
	uint64_t bytes() const { return m_bytes; }

private:
	static uint16_t le16(const uint8_t *p) { return uint16_t(p[0] | p[1] << 8); }
	static uint32_t le32(const uint8_t *p) { return uint32_t(p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24); }
	static uint64_t le64(const uint8_t *p) { return le32(p) | uint64_t(le32(p + 4)) << 32; }

	static std::wstring widen(const std::string &s)
	{
		if (s.empty()) return std::wstring();
		const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
		std::wstring w(size_t(n > 0 ? n : 0), L'\0');
		if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &w[0], n);
		return w;
	}

	// no part that leaves the top, no drive
	static bool safe(const std::wstring &rel)
	{
		if (rel[0] == L'\\' || rel.find(L':') != std::wstring::npos) return false;
		size_t at = 0;
		while (at <= rel.size()) {
			size_t k = rel.find(L'\\', at);
			if (k == std::wstring::npos) k = rel.size();
			const std::wstring part = rel.substr(at, k - at);
			if (part.empty() || part == L"." || part == L"..") return false;
			at = k + 1;
		}
		return true;
	}

	// the entry for rel (its folders made as they are named), its number
	uint32_t add(const std::wstring &rel, bool dir, const FILETIME &ft)
	{
		const std::wstring key = lower(rel);
		auto it = m_by.find(key);
		if (it != m_by.end()) {
			if (!dir) { m_entries[it->second].dir = false; m_entries[it->second].time = ft; }
			return it->second;
		}
		const size_t cut = rel.find_last_of(L'\\');
		const uint32_t parent = cut == std::wstring::npos ? 0 : add(rel.substr(0, cut), true, ft);
		entry e;
		e.rel = rel;
		e.name = cut == std::wstring::npos ? rel : rel.substr(cut + 1);
		e.dir = dir;
		e.time = ft;
		e.index = uint32_t(m_entries.size());
		m_entries.push_back(std::move(e));
		m_entries[parent].kids.push_back(m_entries.back().index);
		m_by[key] = m_entries.back().index;
		return m_entries.back().index;
	}

	bool read_raw(uint64_t at, void *buf, size_t n)
	{
		uint8_t *p = static_cast<uint8_t *>(buf);
		while (n) {
			OVERLAPPED ov {};
			ov.Offset = DWORD(at);
			ov.OffsetHigh = DWORD(at >> 32);
			DWORD r = 0;
			const DWORD want = DWORD(n > (1u << 30) ? (1u << 30) : n);
			if (!ReadFile(m_file, p, want, &r, &ov) || r == 0) return false;
			p += r;
			at += r;
			n -= r;
		}
		return true;
	}

	std::wstring m_path;
	HANDLE m_file = INVALID_HANDLE_VALUE;
	std::vector<entry> m_entries;
	std::map<std::wstring, uint32_t> m_by;              // lower-case rel -> number
	std::unique_ptr<std::atomic<uint64_t>[]> m_data;    // each file's bytes, once read from its local header
	DWORD m_serial = 0;
	FILETIME m_zip_time {};
	size_t m_files = 0, m_packed = 0;
	uint64_t m_bytes = 0;
};

} // namespace spooky_zip

#endif
