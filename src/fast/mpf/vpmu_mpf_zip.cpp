// license:BSD-3-Clause
//
// vpmu_mpf_zip.cpp -- vpmu_mpf_zip.dll: an MPF game's set as one file, for the files MPF-MC's media libraries open
// themselves (Windows).
//
// The set is <set>.zip, every file stored as it is: MPF and MPF-MC run from it, nothing unpacked. Their Python sees
// the zip as a read-only folder (vpmu_set_zip.py), but some of the game's files are opened below Python, by name:
//   - SDL's loaders (SDL2_image's IMG_Load, SDL2_mixer's Mix_LoadWAV, SDL2_ttf's TTF_OpenFont: Kivy's images and
//     fonts, MPF-MC's sounds) each call SDL_RWFromFile. A file of the zip goes to them where it lies, through
//     SDL_RWFromConstMem on a read-only mapping of the zip.
//   - GStreamer's file source (gstcoreelements.dll's filesrc: MPF-MC's streamed sounds, Kivy's videos) opens a path
//     with the C library's _wopen and reads it with _read, _lseeki64, _fstat64 and _close. A file of the zip gets a
//     descriptor of ours, read from the mapping, which the others take; any other descriptor is the C library's.
// Each of those calls reaches us through the import entries of the module that makes it: vpmu_mpf_zip_patch() puts
// ours in place in every module loaded so far (SDL_RWFromFile in any module that imports it from SDL2.dll; the C
// library's in gstcoreelements.dll), and Python calls it again after each extension module it loads. GStreamer
// loads its file source only when it first needs it: vpmu_mpf_zip_preload() loads it first, for good, so it is
// patched before. A path outside the zip goes to the function it was meant for, as it is. What the game writes to a
// path of the zip goes to VPMU's folder for it (VPMU_MPF_ZIP_WRITES), and is read from there after, as in Python. A
// relative path starts in the game's working folder as Python has it (vpmu_mpf_zip_cwd: the zip's top, at first).

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../spooky/host/spooky_zip_fs.h"

#include <windows.h>
#include <psapi.h>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#define EXPORT extern "C" __declspec(dllexport)

namespace {

struct SDL_RWops;
typedef SDL_RWops *(__cdecl *rw_from_file_fn)(const char *file, const char *mode);
typedef SDL_RWops *(__cdecl *rw_from_const_mem_fn)(const void *mem, int size);
typedef int(__cdecl *wopen_fn)(const wchar_t *path, int flags, int mode);
typedef int(__cdecl *read_fn)(int fd, void *buf, unsigned n);
typedef __int64(__cdecl *lseeki64_fn)(int fd, __int64 at, int whence);
typedef int(__cdecl *fstat64_fn)(int fd, struct _stat64 *s);
typedef int(__cdecl *fstat64i32_fn)(int fd, struct _stat64i32 *s);
typedef int(__cdecl *close_fn)(int fd);
typedef int *(__cdecl *errno_fn)();

// the counts Python logs
enum { n_sdl, n_sdl_other, n_gst, n_gst_other, n_missing, n_written, n_patched, n_counts };
std::atomic<uint64_t> g_n[n_counts];

// the set's zip: its directory, and all of it mapped read-only, for the process's life
struct set_zip {
	spooky_zip::index index;
	std::wstring path, path_lower, writes;
	std::wstring cwd;                  // the game's working folder, for a relative path ("": the process's own)
	SRWLOCK cwd_lock = SRWLOCK_INIT;
	const uint8_t *base = nullptr;
	uint64_t size = 0;
	__time64_t time = 0;
	bool open = false;
};
set_zip &zip()
{
	static set_zip *z = new set_zip;   // never freed: a hook may run until the process ends
	return *z;
}

std::mutex g_missed_mu;
std::vector<std::string> g_missed;

// the functions ours stand in for, as the modules had them
std::atomic<rw_from_file_fn> g_rw_from_file { nullptr };
std::atomic<rw_from_const_mem_fn> g_rw_from_const_mem { nullptr };
std::atomic<wopen_fn> g_wopen { nullptr };
std::atomic<read_fn> g_read { nullptr };
std::atomic<lseeki64_fn> g_lseeki64 { nullptr };
std::atomic<fstat64_fn> g_fstat64 { nullptr };
std::atomic<fstat64i32_fn> g_fstat64i32 { nullptr };
std::atomic<close_fn> g_close { nullptr };

std::wstring widen(const char *s)
{
	for (UINT cp : { UINT(CP_UTF8), UINT(CP_ACP) }) {
		const DWORD flags = cp == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0;
		const int n = MultiByteToWideChar(cp, flags, s, -1, nullptr, 0);
		if (n <= 0) continue;
		std::wstring w(size_t(n), L'\0');
		MultiByteToWideChar(cp, flags, s, -1, &w[0], n);
		w.resize(size_t(n - 1));
		return w;
	}
	return std::wstring();
}

std::string narrow(const std::wstring &w)
{
	const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), nullptr, 0, nullptr, nullptr);
	std::string s(size_t(n > 0 ? n : 0), '\0');
	if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), &s[0], n, nullptr, nullptr);
	return s;
}

std::wstring full_path(const wchar_t *p)
{
	std::wstring out(MAX_PATH, L'\0');
	for (;;) {
		const DWORD n = GetFullPathNameW(p, DWORD(out.size()), &out[0], nullptr);
		if (n == 0) return std::wstring();
		if (n < out.size()) { out.resize(n); break; }
		out.resize(n + 1);
	}
	if (out.compare(0, 4, L"\\\\?\\") == 0 && out.size() > 6 && out[5] == L':') out.erase(0, 4);
	return out;
}

bool relative(const wchar_t *p)
{
	return p[0] && p[0] != L'\\' && p[0] != L'/' && !(p[1] == L':');
}

// the part of a path below the zip ('\' between parts, its case kept): false when it is not in the zip
bool below(const wchar_t *path, std::wstring &rel)
{
	set_zip &z = zip();
	if (!z.open || !path) return false;
	std::wstring full;
	if (relative(path)) {
		AcquireSRWLockShared(&z.cwd_lock);
		const std::wstring cwd = z.cwd;
		ReleaseSRWLockShared(&z.cwd_lock);
		full = full_path(cwd.empty() ? path : (cwd + L"\\" + path).c_str());
	} else {
		full = full_path(path);
	}
	const size_t n = z.path.size();
	if (full.size() <= n + 1 || full[n] != L'\\' || spooky_zip::lower(full.substr(0, n)) != z.path_lower) return false;
	rel = full.substr(n + 1);
	return true;
}

// what the game wrote in place of a file of the zip, if it did: its path; else ""
std::wstring written(const std::wstring &rel)
{
	if (zip().writes.empty()) return std::wstring();
	const std::wstring w = zip().writes + L"\\" + rel;
	return GetFileAttributesW(w.c_str()) != INVALID_FILE_ATTRIBUTES ? w : std::wstring();
}

// where a write to a file of the zip goes, its folders made; "" when the game has nowhere to write
std::wstring for_write(const std::wstring &rel)
{
	if (zip().writes.empty()) return std::wstring();
	const std::wstring w = zip().writes + L"\\" + rel;
	for (size_t at = zip().writes.size() + 1; (at = w.find(L'\\', at)) != std::wstring::npos; at++)
		CreateDirectoryW(w.substr(0, at).c_str(), nullptr);
	g_n[n_written]++;
	return w;
}

// a stored file of the zip: where its bytes are in the mapping; nullptr when the zip has no such file
const uint8_t *data_of(const std::wstring &rel, uint64_t &size)
{
	const set_zip &z = zip();
	const spooky_zip::entry *e = z.index.find(rel);
	if (!e || e->dir) return nullptr;
	if (e->local + 30 > z.size) return nullptr;
	const uint8_t *h = z.base + e->local;
	if (!(h[0] == 'P' && h[1] == 'K' && h[2] == 3 && h[3] == 4)) return nullptr;
	const uint64_t at = e->local + 30 + uint64_t(h[26] | h[27] << 8) + uint64_t(h[28] | h[29] << 8);
	if (at + e->size > z.size) return nullptr;
	size = e->size;
	return z.base + at;
}

void missed(const std::wstring &rel)
{
	g_n[n_missing]++;
	std::lock_guard<std::mutex> lk(g_missed_mu);
	if (g_missed.size() < 40) g_missed.push_back(narrow(rel));
}

void set_errno(int e)
{
	static errno_fn crt = reinterpret_cast<errno_fn>(GetProcAddress(GetModuleHandleW(L"ucrtbase.dll"), "_errno"));
	if (crt) *crt() = e;
}

// ---------------------------------------------------------------------------------------------- SDL's loaders
SDL_RWops *__cdecl rw_from_file(const char *file, const char *mode)
{
	const rw_from_file_fn real = g_rw_from_file.load();
	std::wstring rel;
	if (!file || !mode || !below(widen(file).c_str(), rel)) {
		g_n[n_sdl_other]++;
		return real(file, mode);
	}
	if (std::strpbrk(mode, "wa+")) {
		const std::wstring w = for_write(rel);
		return real(w.empty() ? file : narrow(w).c_str(), mode);
	}
	const std::wstring w = written(rel);
	if (!w.empty()) return real(narrow(w).c_str(), mode);
	uint64_t size = 0;
	const uint8_t *data = data_of(rel, size);
	const rw_from_const_mem_fn mem = g_rw_from_const_mem.load();
	if (!data || !mem || size > uint64_t(INT_MAX)) {
		missed(rel);
		return real(file, mode);   // its error
	}
	g_n[n_sdl]++;
	return mem(data, int(size));
}

// ---------------------------------------------------------------------------------------------- GStreamer's file source
// a descriptor of ours: a file of the zip, read from the mapping
constexpr int k_first_fd = 0x40000000, k_fds = 1024;
struct our_fd {
	const uint8_t *data = nullptr;
	uint64_t size = 0, at = 0;
	bool used = false;
};
our_fd g_fd[k_fds];
SRWLOCK g_fd_lock = SRWLOCK_INIT;

our_fd *ours(int fd)
{
	return fd >= k_first_fd && fd < k_first_fd + k_fds ? &g_fd[fd - k_first_fd] : nullptr;
}

int __cdecl c_wopen(const wchar_t *path, int flags, int mode)
{
	const wopen_fn real = g_wopen.load();
	std::wstring rel;
	if (!below(path, rel)) {
		g_n[n_gst_other]++;
		return real(path, flags, mode);
	}
	if (flags & (_O_WRONLY | _O_RDWR | _O_APPEND | _O_CREAT | _O_TRUNC)) {
		const std::wstring w = for_write(rel);
		return real(w.empty() ? path : w.c_str(), flags, mode);
	}
	const std::wstring w = written(rel);
	if (!w.empty()) return real(w.c_str(), flags, mode);
	uint64_t size = 0;
	const uint8_t *data = data_of(rel, size);
	if (!data) {
		missed(rel);
		return real(path, flags, mode);   // its error
	}
	AcquireSRWLockExclusive(&g_fd_lock);
	int fd = -1;
	for (int i = 0; i < k_fds && fd < 0; i++)
		if (!g_fd[i].used) {
			g_fd[i].data = data;
			g_fd[i].size = size;
			g_fd[i].at = 0;
			g_fd[i].used = true;
			fd = k_first_fd + i;
		}
	ReleaseSRWLockExclusive(&g_fd_lock);
	if (fd < 0) set_errno(EMFILE);
	else g_n[n_gst]++;
	return fd;
}

int __cdecl c_read(int fd, void *buf, unsigned n)
{
	our_fd *f = ours(fd);
	if (!f) return g_read.load()(fd, buf, n);
	AcquireSRWLockShared(&g_fd_lock);
	int got = -1;
	if (f->used) {
		const uint64_t left = f->at < f->size ? f->size - f->at : 0;
		const size_t k = size_t(std::min<uint64_t>(std::min<uint64_t>(n, left), uint64_t(INT_MAX)));
		if (k) std::memcpy(buf, f->data + f->at, k);
		f->at += k;
		got = int(k);
	}
	ReleaseSRWLockShared(&g_fd_lock);
	if (got < 0) set_errno(EBADF);
	return got;
}

__int64 __cdecl c_lseeki64(int fd, __int64 at, int whence)
{
	our_fd *f = ours(fd);
	if (!f) return g_lseeki64.load()(fd, at, whence);
	AcquireSRWLockShared(&g_fd_lock);
	__int64 to = -1;
	int e = EBADF;
	if (f->used) {
		const __int64 from = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? __int64(f->at) : whence == SEEK_END ? __int64(f->size) : -1;
		e = EINVAL;
		if ((whence == SEEK_SET || whence == SEEK_CUR || whence == SEEK_END) && from + at >= 0) {
			to = from + at;
			f->at = uint64_t(to);
		}
	}
	ReleaseSRWLockShared(&g_fd_lock);
	if (to < 0) set_errno(e);
	return to;
}

template <class S>
int stat_ours(our_fd *f, S *s)
{
	AcquireSRWLockShared(&g_fd_lock);
	const bool used = f->used;
	const uint64_t size = f->size;
	ReleaseSRWLockShared(&g_fd_lock);
	if (!used || !s) {
		set_errno(used ? EINVAL : EBADF);
		return -1;
	}
	std::memset(s, 0, sizeof(*s));
	s->st_mode = _S_IFREG | _S_IREAD;
	s->st_nlink = 1;
	s->st_size = decltype(s->st_size)(size);
	s->st_atime = s->st_mtime = s->st_ctime = zip().time;
	return 0;
}

int __cdecl c_fstat64(int fd, struct _stat64 *s)
{
	our_fd *f = ours(fd);
	return f ? stat_ours(f, s) : g_fstat64.load()(fd, s);
}

int __cdecl c_fstat64i32(int fd, struct _stat64i32 *s)
{
	our_fd *f = ours(fd);
	return f ? stat_ours(f, s) : g_fstat64i32.load()(fd, s);
}

int __cdecl c_close(int fd)
{
	our_fd *f = ours(fd);
	if (!f) return g_close.load()(fd);
	AcquireSRWLockExclusive(&g_fd_lock);
	const bool used = f->used;
	f->used = false;
	ReleaseSRWLockExclusive(&g_fd_lock);
	if (!used) set_errno(EBADF);
	return used ? 0 : -1;
}

// ---------------------------------------------------------------------------------------------- the import entries
struct hook {
	const char *name;
	void *ours;
	std::atomic<void *> *real;   // the function it was, as the first module patched had it
	bool crt;                    // the C library's (gstcoreelements.dll's), else SDL's (any module's)
};

template <class F>
std::atomic<void *> *as_void(std::atomic<F> &a)
{
	static_assert(sizeof(std::atomic<F>) == sizeof(std::atomic<void *>), "a function pointer is a pointer");
	return reinterpret_cast<std::atomic<void *> *>(&a);
}

const hook *hooks(size_t &n)
{
	static const hook h[] = {
		{ "SDL_RWFromFile", reinterpret_cast<void *>(&rw_from_file), as_void(g_rw_from_file), false },
		{ "_wopen", reinterpret_cast<void *>(&c_wopen), as_void(g_wopen), true },
		{ "_read", reinterpret_cast<void *>(&c_read), as_void(g_read), true },
		{ "_lseeki64", reinterpret_cast<void *>(&c_lseeki64), as_void(g_lseeki64), true },
		{ "_fstat64", reinterpret_cast<void *>(&c_fstat64), as_void(g_fstat64), true },
		{ "_fstat64i32", reinterpret_cast<void *>(&c_fstat64i32), as_void(g_fstat64i32), true },
		{ "_close", reinterpret_cast<void *>(&c_close), as_void(g_close), true },
	};
	n = sizeof(h) / sizeof(h[0]);
	return h;
}

bool ends_with_i(const std::wstring &s, const wchar_t *tail)
{
	const size_t n = wcslen(tail);
	return s.size() >= n && _wcsicmp(s.c_str() + s.size() - n, tail) == 0;
}

// a module's import entries for the hooks put in place: how many
int patch_module(HMODULE m)
{
	wchar_t name[MAX_PATH * 2] = {};
	GetModuleFileNameW(m, name, DWORD(sizeof(name) / sizeof(name[0]) - 1));
	const bool file_source = ends_with_i(name, L"\\gstcoreelements.dll");
	uint8_t *base = reinterpret_cast<uint8_t *>(m);
	const IMAGE_DOS_HEADER *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
	if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
	const IMAGE_NT_HEADERS *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
	if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return 0;
	const IMAGE_DATA_DIRECTORY &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
	if (!dir.VirtualAddress || !dir.Size) return 0;
	size_t count = 0;
	const hook *h = hooks(count);
	int patched = 0;
	for (const IMAGE_IMPORT_DESCRIPTOR *d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(base + dir.VirtualAddress); d->Name; d++) {
		const char *dll = reinterpret_cast<const char *>(base + d->Name);
		const bool sdl = _stricmp(dll, "SDL2.dll") == 0;
		const bool crt = file_source && (_strnicmp(dll, "api-ms-win-crt-", 15) == 0 || _stricmp(dll, "ucrtbase.dll") == 0);
		if ((!sdl && !crt) || !d->OriginalFirstThunk || !d->FirstThunk) continue;
		const IMAGE_THUNK_DATA *names = reinterpret_cast<const IMAGE_THUNK_DATA *>(base + d->OriginalFirstThunk);
		IMAGE_THUNK_DATA *slots = reinterpret_cast<IMAGE_THUNK_DATA *>(base + d->FirstThunk);
		for (; names->u1.AddressOfData; names++, slots++) {
			if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
			const char *fn = reinterpret_cast<const char *>(reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(base + names->u1.AddressOfData)->Name);
			for (size_t i = 0; i < count; i++) {
				if (h[i].crt != crt || std::strcmp(fn, h[i].name) != 0) continue;
				void *now = reinterpret_cast<void *>(slots->u1.Function);
				if (now == h[i].ours) break;
				void *was = h[i].real->load();
				if (!was) {
					if (!h[i].crt) {
						// SDL's own SDL_RWFromConstMem, from the SDL the first module patched uses
						HMODULE sdl_dll = nullptr;
						if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
								reinterpret_cast<LPCWSTR>(now), &sdl_dll)) break;
						const auto mem = reinterpret_cast<rw_from_const_mem_fn>(GetProcAddress(sdl_dll, "SDL_RWFromConstMem"));
						if (!mem) break;
						g_rw_from_const_mem.store(mem);
					}
					h[i].real->store(now);
				} else if (was != now) {
					break;   // another copy of the library: left as it is
				}
				DWORD old = 0;
				if (VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), PAGE_READWRITE, &old)) {
					slots->u1.Function = reinterpret_cast<ULONG_PTR>(h[i].ours);
					VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), old, &old);
					patched++;
				}
				break;
			}
		}
	}
	return patched;
}

} // namespace

// the set's zip (its path as Python has it), and the folder for what the game writes in it (NULL: nowhere). 1, or
// 0 with why
EXPORT int vpmu_mpf_zip_open(const wchar_t *zip_path, const wchar_t *writes, char *error, int error_size)
{
	set_zip &z = zip();
	auto fail = [&](const std::string &why) {
		if (error && error_size > 0) snprintf(error, size_t(error_size), "%s", why.c_str());
		return 0;
	};
	if (z.open) return 1;
	if (!zip_path) return fail("no zip");
	z.path = full_path(zip_path);
	z.path_lower = spooky_zip::lower(z.path);
	z.writes = writes && *writes ? full_path(writes) : std::wstring();
	while (!z.writes.empty() && z.writes.back() == L'\\') z.writes.pop_back();
	std::string why;
	if (!z.index.open(z.path, why)) return fail(why);
	HANDLE f = z.index.reopen();
	if (f == INVALID_HANDLE_VALUE) return fail("the set's zip does not open (error " + std::to_string(GetLastError()) + ")");
	LARGE_INTEGER size {};
	FILETIME t {};
	GetFileSizeEx(f, &size);
	if (GetFileTime(f, nullptr, nullptr, &t))
		z.time = __time64_t(((uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime) - 116444736000000000ULL) / 10000000ULL);
	HANDLE m = CreateFileMappingW(f, nullptr, PAGE_READONLY, 0, 0, nullptr);
	const void *base = m ? MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0) : nullptr;
	if (!base) return fail("the set's zip cannot be mapped (error " + std::to_string(GetLastError()) + ")");
	z.base = static_cast<const uint8_t *>(base);
	z.size = uint64_t(size.QuadPart);
	z.open = true;
	// kept loaded, whatever Python does: its functions are in modules' import entries
	HMODULE self = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&vpmu_mpf_zip_open), &self);
	return 1;
}

// the game's working folder as Python has it, where a relative path starts (NULL or "": the process's own)
EXPORT void vpmu_mpf_zip_cwd(const wchar_t *cwd)
{
	set_zip &z = zip();
	AcquireSRWLockExclusive(&z.cwd_lock);
	z.cwd = cwd ? cwd : L"";
	while (!z.cwd.empty() && (z.cwd.back() == L'\\' || z.cwd.back() == L'/')) z.cwd.pop_back();
	ReleaseSRWLockExclusive(&z.cwd_lock);
}

// a library loaded now and kept loaded, so that patching reaches it before it is used (GStreamer's file source)
EXPORT int vpmu_mpf_zip_preload(const wchar_t *dll, char *error, int error_size)
{
	HMODULE m = dll ? LoadLibraryExW(dll, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH) : nullptr;
	if (!m) {
		if (error && error_size > 0) snprintf(error, size_t(error_size), "it does not load (error %lu)", GetLastError());
		return 0;
	}
	HMODULE pinned = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(m), &pinned);
	return 1;
}

// every module loaded so far: its import entries for SDL_RWFromFile (and, in GStreamer's file source, the C
// library's file functions) are ours. How many entries were put in place now
EXPORT int vpmu_mpf_zip_patch(void)
{
	static std::mutex mu;
	std::lock_guard<std::mutex> lk(mu);
	if (!zip().open) return 0;
	HMODULE self = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&vpmu_mpf_zip_patch), &self);
	std::vector<HMODULE> mods(1024);
	DWORD need = 0;
	for (;;) {
		if (!K32EnumProcessModules(GetCurrentProcess(), mods.data(), DWORD(mods.size() * sizeof(HMODULE)), &need)) return 0;
		if (need <= mods.size() * sizeof(HMODULE)) break;
		mods.resize(need / sizeof(HMODULE) + 64);
	}
	mods.resize(need / sizeof(HMODULE));
	int patched = 0;
	for (HMODULE m : mods)
		if (m != self) patched += patch_module(m);
	g_n[n_patched] += uint64_t(patched);
	return patched;
}

// the counts: files of the zip SDL loaded, other files it loaded, files of the zip GStreamer opened, other files it
// opened, files not in the zip, writes and written copies, import entries patched. How many there are
EXPORT int vpmu_mpf_zip_counts(unsigned long long *out, int n)
{
	const int k = std::min(n, int(n_counts));
	for (int i = 0; i < k; i++) out[i] = g_n[i].load();
	return k;
}

// the first files asked for that the zip does not have, a line each
EXPORT int vpmu_mpf_zip_missed(char *out, int n)
{
	if (!out || n <= 0) return 0;
	std::lock_guard<std::mutex> lk(g_missed_mu);
	std::string all;
	for (const std::string &s : g_missed) all += s + "\n";
	snprintf(out, size_t(n), "%s", all.c_str());
	return int(g_missed.size());
}
