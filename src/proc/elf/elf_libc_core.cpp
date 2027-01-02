// license:BSD-3-Clause

// VPMU's ELF host - the C library, its core: the log, errno, memory, strings, character classes and the "C"
// locale (in glibc's layout, which the C++ library reads directly), wide strings (Linux's are 32-bit), the
// environment, exit, the dynamic linker's calls, time and the rest that touches no file.

#include "elf_host.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <string>

#pragma comment(lib, "bcrypt.lib")

extern "C" uint64_t elf_setjmp();
extern "C" uint64_t elf_longjmp();

namespace elf_host {

// ---- the log

namespace {
std::mutex g_log_lock;
FILE *g_log = nullptr;
uint64_t g_t0 = 0;
}

uint64_t now_ns_monotonic()
{
	static LARGE_INTEGER f = [] { LARGE_INTEGER v; QueryPerformanceFrequency(&v); return v; }();
	LARGE_INTEGER c;
	QueryPerformanceCounter(&c);
	return uint64_t(c.QuadPart / f.QuadPart) * 1000000000ull + uint64_t(c.QuadPart % f.QuadPart) * 1000000000ull / uint64_t(f.QuadPart);
}

void log_v(const char *fmt, va_list ap)
{
	std::lock_guard<std::mutex> l(g_log_lock);
	if (!g_log) {
		const char *p = getenv("VPMU_ELF_LOG");
		g_log = p && *p ? fopen(p, "a") : stderr;
		if (!g_log) g_log = stderr;
		g_t0 = now_ns_monotonic();
	}
	const uint64_t t = (now_ns_monotonic() - g_t0) / 1000000;
	fprintf(g_log, "%6llu.%03llu ", (unsigned long long)(t / 1000), (unsigned long long)(t % 1000));
	vfprintf(g_log, fmt, ap);
	fputc('\n', g_log);
	fflush(g_log);
}

void log(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	log_v(fmt, ap);
	va_end(ap);
}

void fatal(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	log_v(fmt, ap);
	va_end(ap);
	flush_all_files();
	TerminateProcess(GetCurrentProcess(), 127);
	for (;;) Sleep(1000);
}

// ---- errno

int &linux_errno()
{
	thread_local int e = 0;
	return e;
}

int errno_from_windows(unsigned long w)
{
	switch (w) {
	case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: case ERROR_INVALID_DRIVE: case ERROR_BAD_NETPATH:
	case ERROR_BAD_PATHNAME: case ERROR_MOD_NOT_FOUND: return L_ENOENT;
	case ERROR_ACCESS_DENIED: case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION: return L_EACCES;
	case ERROR_INVALID_HANDLE: return L_EBADF;
	case ERROR_NOT_ENOUGH_MEMORY: case ERROR_OUTOFMEMORY: return L_ENOMEM;
	case ERROR_FILE_EXISTS: case ERROR_ALREADY_EXISTS: return L_EEXIST;
	case ERROR_DIR_NOT_EMPTY: return L_ENOTEMPTY;
	case ERROR_DIRECTORY: return L_ENOTDIR;
	case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: return L_ENOSPC;
	case ERROR_BROKEN_PIPE: case ERROR_NO_DATA: return L_EPIPE;
	case ERROR_FILENAME_EXCED_RANGE: return L_ENAMETOOLONG;
	case ERROR_NOT_SAME_DEVICE: return L_EXDEV;
	case ERROR_WRITE_PROTECT: return L_EROFS;
	case ERROR_NEGATIVE_SEEK: return L_EINVAL;
	case ERROR_INVALID_PARAMETER: case ERROR_INVALID_NAME: return L_EINVAL;
	case ERROR_TIMEOUT: case WAIT_TIMEOUT: return L_ETIMEDOUT;
	default: return L_EIO;
	}
}

int errno_from_crt(int e)
{
	switch (e) {
	case EPERM: return L_EPERM; case ENOENT: return L_ENOENT; case EINTR: return L_EINTR; case EIO: return L_EIO;
	case EBADF: return L_EBADF; case EAGAIN: return L_EAGAIN; case ENOMEM: return L_ENOMEM; case EACCES: return L_EACCES;
	case EEXIST: return L_EEXIST; case EXDEV: return L_EXDEV; case ENOTDIR: return L_ENOTDIR; case EISDIR: return L_EISDIR;
	case EINVAL: return L_EINVAL; case EMFILE: return L_EMFILE; case ENOSPC: return L_ENOSPC; case ESPIPE: return L_ESPIPE;
	case EROFS: return L_EROFS; case EPIPE: return L_EPIPE; case EDOM: return L_EDOM; case ERANGE: return L_ERANGE;
	case EDEADLK: return L_EDEADLK; case ENAMETOOLONG: return L_ENAMETOOLONG; case ENOSYS: return L_ENOSYS;
	case ENOTEMPTY: return L_ENOTEMPTY; case EILSEQ: return L_EILSEQ;
	default: return L_EIO;
	}
}

namespace {

int *l_errno_location() { return &linux_errno(); }

const char *errno_text(int e)
{
	switch (e) {
	case 0: return "Success";
	case L_EPERM: return "Operation not permitted"; case L_ENOENT: return "No such file or directory";
	case L_ESRCH: return "No such process"; case L_EINTR: return "Interrupted system call";
	case L_EIO: return "Input/output error"; case L_ENXIO: return "No such device or address";
	case L_EBADF: return "Bad file descriptor"; case L_ECHILD: return "No child processes";
	case L_EAGAIN: return "Resource temporarily unavailable"; case L_ENOMEM: return "Cannot allocate memory";
	case L_EACCES: return "Permission denied"; case L_EBUSY: return "Device or resource busy";
	case L_EEXIST: return "File exists"; case L_ENODEV: return "No such device"; case L_ENOTDIR: return "Not a directory";
	case L_EISDIR: return "Is a directory"; case L_EINVAL: return "Invalid argument";
	case L_EMFILE: return "Too many open files"; case L_ENOTTY: return "Inappropriate ioctl for device";
	case L_ENOSPC: return "No space left on device"; case L_ESPIPE: return "Illegal seek";
	case L_EROFS: return "Read-only file system"; case L_EPIPE: return "Broken pipe";
	case L_EDOM: return "Numerical argument out of domain"; case L_ERANGE: return "Numerical result out of range";
	case L_ENAMETOOLONG: return "File name too long"; case L_ENOSYS: return "Function not implemented";
	case L_ENOTEMPTY: return "Directory not empty"; case L_ETIMEDOUT: return "Connection timed out";
	case L_ECONNREFUSED: return "Connection refused"; case L_EAFNOSUPPORT: return "Address family not supported by protocol";
	case L_ENOTSOCK: return "Socket operation on non-socket"; case L_EOPNOTSUPP: return "Operation not supported";
	case L_EINPROGRESS: return "Operation now in progress"; case L_ENOTCONN: return "Transport endpoint is not connected";
	case L_EILSEQ: return "Invalid or incomplete multibyte or wide character";
	default: return "Unknown error";
	}
}

} // namespace

const char *strerror_text(int e) { return errno_text(e); }

namespace {

char *l_strerror(int e)
{
	thread_local char buf[64];
	const char *t = errno_text(e);
	if (!strcmp(t, "Unknown error")) snprintf(buf, sizeof buf, "Unknown error %d", e);
	else snprintf(buf, sizeof buf, "%s", t);
	return buf;
}

char *l_strerror_r(int e, char *buf, size_t n) // GNU: may return its own string
{
	(void)buf; (void)n;
	return l_strerror(e);
}

int l_xpg_strerror_r(int e, char *buf, size_t n)
{
	if (!n) return L_ERANGE;
	snprintf(buf, n, "%s", l_strerror(e));
	return 0;
}

// ---- memory

struct alloc_hdr { void *raw; size_t size; }; // raw's low bit: a block of pages of its own (big_page_block)
HANDLE heap() { static HANDLE h = GetProcessHeap(); return h; }

// While a thread watches (watch_big_blocks), its big blocks are pages of their own, so that their memory can be given
// back and taken again at the same address (elf_sdl_pictures.cpp)
constexpr size_t k_big = 65536, k_page = 4096;
thread_local std::vector<big_block> *t_watch = nullptr;
std::atomic<void (*)(void *)> g_big_freed { nullptr };
void *big_page_block(size_t n)
{
	uint8_t *base = static_cast<uint8_t *>(VirtualAlloc(nullptr, k_page + n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
	if (!base) return nullptr;
	alloc_hdr *h = reinterpret_cast<alloc_hdr *>(base + k_page) - 1;
	h->raw = base + 1;
	h->size = n;
	t_watch->push_back({ base + k_page, n });
	return base + k_page;
}
void free_big_page_block(void *p, alloc_hdr *h)
{
	if (t_watch) for (size_t i = 0; i < t_watch->size(); i++) if ((*t_watch)[i].at == p) { t_watch->erase(t_watch->begin() + i); break; }
	if (auto told = g_big_freed.load()) told(p);
	VirtualFree(reinterpret_cast<void *>(uintptr_t(h->raw) & ~uintptr_t(1)), 0, MEM_RELEASE);
}

// Every block starts zeroed. On Linux a program's early blocks come from fresh memory, which is zero, and so do
// the big ones (mmap); a program may count on it without knowing - one game's switches keep their last level in a
// field their constructor leaves alone, and a stray level there opens the game's service menu at boot
void *alloc(size_t n, size_t align, bool)
{
	if (align < 16) align = 16;
	if (align & (align - 1)) { linux_errno() = L_EINVAL; return nullptr; }
	if (n > (size_t(1) << 46)) { linux_errno() = L_ENOMEM; return nullptr; }
	if (t_watch && n >= k_big && align <= k_page) if (void *p = big_page_block(n)) return p;
	uint8_t *raw = static_cast<uint8_t *>(HeapAlloc(heap(), HEAP_ZERO_MEMORY, n + align));
	if (!raw) { linux_errno() = L_ENOMEM; return nullptr; }
	uint8_t *user = reinterpret_cast<uint8_t *>((uintptr_t(raw) + 16 + align - 1) & ~uintptr_t(align - 1));
	alloc_hdr *h = reinterpret_cast<alloc_hdr *>(user) - 1;
	h->raw = raw;
	h->size = n;
	return user;
}

void *l_malloc(size_t n) { return alloc(n, 16, false); }
void *l_calloc(size_t a, size_t b)
{
	if (b && a > SIZE_MAX / b) { linux_errno() = L_ENOMEM; return nullptr; }
	return alloc(a * b, 16, true);
}
void l_free(void *p)
{
	if (!p) return;
	alloc_hdr *h = static_cast<alloc_hdr *>(p) - 1;
	if (uintptr_t(h->raw) & 1) { free_big_page_block(p, h); return; }
	HeapFree(heap(), 0, h->raw);
}
void *l_realloc(void *p, size_t n)
{
	if (!p) return l_malloc(n);
	if (!n) { l_free(p); return nullptr; }
	alloc_hdr *h = static_cast<alloc_hdr *>(p) - 1;
	if (h->raw == reinterpret_cast<uint8_t *>(p) - 16) {
		uint8_t *raw = static_cast<uint8_t *>(HeapReAlloc(heap(), 0, h->raw, n + 16));
		if (!raw) { linux_errno() = L_ENOMEM; return nullptr; }
		alloc_hdr *h2 = reinterpret_cast<alloc_hdr *>(raw);
		h2->raw = raw;
		h2->size = n;
		return raw + 16;
	}
	void *q = l_malloc(n);
	if (!q) return nullptr;
	memcpy(q, p, std::min(n, h->size));
	l_free(p);
	return q;
}
size_t l_malloc_usable_size(void *p) { return p ? (static_cast<alloc_hdr *>(p) - 1)->size : 0; }
void *l_memalign(size_t align, size_t n) { return alloc(n, align, false); }
void *l_aligned_alloc(size_t align, size_t n) { return alloc(n, align, false); }
int l_posix_memalign(void **out, size_t align, size_t n)
{
	if (align < 8 || (align & (align - 1))) return L_EINVAL;
	void *p = alloc(n, align, false);
	if (!p) return L_ENOMEM;
	*out = p;
	return 0;
}

} // namespace

char *dup_string(const char *s, size_t n)
{
	char *d = static_cast<char *>(l_malloc(n + 1));
	if (d) { memcpy(d, s, n); d[n] = 0; }
	return d;
}
void *libc_malloc(size_t n) { return l_malloc(n); }
void *libc_realloc(void *p, size_t n) { return l_realloc(p, n); }
void libc_free(void *p) { l_free(p); }
void watch_big_blocks(std::vector<big_block> *list) { t_watch = list; }
void big_block_freed(void (*told)(void *at)) { g_big_freed = told; }

namespace {

// ---- strings

char *l_strdup(const char *s) { return dup_string(s, strlen(s)); }
char *l_strndup(const char *s, size_t n) { return dup_string(s, strnlen(s, n)); }
char *l_stpcpy(char *d, const char *s) { const size_t n = strlen(s); memcpy(d, s, n + 1); return d + n; }
char *l_strcasestr(const char *h, const char *n)
{
	const size_t ln = strlen(n);
	for (; *h; h++) if (!_strnicmp(h, n, ln)) return const_cast<char *>(h);
	return ln ? nullptr : const_cast<char *>(h);
}
int l_strcoll(const char *a, const char *b, void *) { return strcmp(a, b); }
size_t l_strxfrm(char *d, const char *s, size_t n, void *)
{
	const size_t l = strlen(s);
	if (n) { memcpy(d, s, std::min(l + 1, n)); if (l >= n) d[n - 1] = 0; }
	return l;
}
void *l_memcpy_chk(void *d, const void *s, size_t n, size_t dl)
{
	if (n > dl) fatal("[elf] __memcpy_chk: %zu bytes into %zu", n, dl);
	return memcpy(d, s, n);
}
void *l_memset_chk(void *d, int c, size_t n, size_t dl)
{
	if (n > dl) fatal("[elf] __memset_chk: %zu bytes into %zu", n, dl);
	return memset(d, c, n);
}
char *l_strcpy_chk(char *d, const char *s, size_t dl)
{
	if (strlen(s) >= dl) fatal("[elf] __strcpy_chk: overflow");
	return strcpy(d, s);
}
char *l_strcat_chk(char *d, const char *s, size_t dl)
{
	if (strlen(d) + strlen(s) >= dl) fatal("[elf] __strcat_chk: overflow");
	return strcat(d, s);
}
int64_t l_fdelt_chk(int64_t d)
{
	if (d < 0 || d >= 1024) fatal("[elf] __fdelt_chk: %lld", (long long)d);
	return d / 64;
}
char *l_strtok_r(char *s, const char *delim, char **save) { return strtok_s(s, delim, save); }
char *l_strtok(char *s, const char *delim) { static char *save = nullptr; return strtok_s(s, delim, &save); }   // one for all threads, as glibc's
void *l_memchr(const void *s, int c, size_t n) { return const_cast<void *>(memchr(s, c, n)); }
char *l_strchr(const char *s, int c) { return const_cast<char *>(strchr(s, c)); }
char *l_strrchr(const char *s, int c) { return const_cast<char *>(strrchr(s, c)); }
char *l_strstr(const char *a, const char *b) { return const_cast<char *>(strstr(a, b)); }
char *l_strpbrk(const char *a, const char *b) { return const_cast<char *>(strpbrk(a, b)); }
int l_strcasecmp(const char *a, const char *b) { return _stricmp(a, b); }
int l_strncasecmp(const char *a, const char *b, size_t n) { return _strnicmp(a, b, n); }
int l_memcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }
void *l_memcpy(void *d, const void *s, size_t n) { return memcpy(d, s, n); }
void *l_memmove(void *d, const void *s, size_t n) { return memmove(d, s, n); }
void *l_memset(void *d, int c, size_t n) { return memset(d, c, n); }
size_t l_strlen(const char *s) { return strlen(s); }
size_t l_strnlen(const char *s, size_t n) { return strnlen(s, n); }
int l_strcmp(const char *a, const char *b) { return strcmp(a, b); }
int l_strncmp(const char *a, const char *b, size_t n) { return strncmp(a, b, n); }
char *l_strcpy(char *d, const char *s) { return strcpy(d, s); }
char *l_strncpy(char *d, const char *s, size_t n) { return strncpy(d, s, n); }
char *l_strcat(char *d, const char *s) { return strcat(d, s); }
size_t l_strspn(const char *a, const char *b) { return strspn(a, b); }
size_t l_strcspn(const char *a, const char *b) { return strcspn(a, b); }

// numbers: Linux's long is 64-bit
int64_t l_strtol(const char *s, char **e, int b) { return _strtoi64(s, e, b); }
uint64_t l_strtoul(const char *s, char **e, int b) { return _strtoui64(s, e, b); }
double l_strtod(const char *s, char **e) { return strtod(s, e); }
double l_strtod_l(const char *s, char **e, void *) { return strtod(s, e); }
float l_strtof(const char *s, char **e) { return strtof(s, e); }
float l_strtof_l(const char *s, char **e, void *) { return strtof(s, e); }
// with a locale (GLib's g_ascii_strtoull: the C locale's, which ours always is); out of range: ERANGE, as glibc
int64_t l_strtoll_l(const char *s, char **e, int b, void *)
{
	errno = 0;
	const int64_t r = _strtoi64(s, e, b);
	if (errno == ERANGE) linux_errno() = 34;
	return r;
}
uint64_t l_strtoull_l(const char *s, char **e, int b, void *)
{
	errno = 0;
	const uint64_t r = _strtoui64(s, e, b);
	if (errno == ERANGE) linux_errno() = 34;
	return r;
}
int l_atoi(const char *s) { return atoi(s); }
int64_t l_atol(const char *s) { return _strtoi64(s, nullptr, 10); }
double l_atof(const char *s) { return atof(s); }

// ---- character classes, the "C" locale (glibc's layout and bits)

enum : uint16_t { C_UPPER = 0x100, C_LOWER = 0x200, C_ALPHA = 0x400, C_DIGIT = 0x800, C_XDIGIT = 0x1000,
	C_SPACE = 0x2000, C_PRINT = 0x4000, C_GRAPH = 0x8000, C_BLANK = 0x1, C_CNTRL = 0x2, C_PUNCT = 0x4, C_ALNUM = 0x8 };

struct ctype_tables {
	uint16_t b[384];
	int32_t lower[384], upper[384];
	ctype_tables()
	{
		for (int i = -128; i < 256; i++) {
			uint16_t m = 0;
			const int c = i < 0 ? -1 : i;
			if (c >= 0 && c < 128) {
				if (isupper(c)) m |= C_UPPER;
				if (islower(c)) m |= C_LOWER;
				if (isalpha(c)) m |= C_ALPHA;
				if (isdigit(c)) m |= C_DIGIT;
				if (isxdigit(c)) m |= C_XDIGIT;
				if (isspace(c)) m |= C_SPACE;
				if (isprint(c)) m |= C_PRINT;
				if (isgraph(c)) m |= C_GRAPH;
				if (c == ' ' || c == '\t') m |= C_BLANK;
				if (iscntrl(c)) m |= C_CNTRL;
				if (ispunct(c)) m |= C_PUNCT;
				if (isalnum(c)) m |= C_ALNUM;
			}
			b[i + 128] = m;
			lower[i + 128] = (c >= 'A' && c <= 'Z') ? c + 32 : i;
			upper[i + 128] = (c >= 'a' && c <= 'z') ? c - 32 : i;
		}
	}
};
const ctype_tables &ct() { static ctype_tables t; return t; }

struct locale_struct { // glibc's __locale_struct
	void *locales[13];
	const uint16_t *ctype_b;
	const int32_t *ctype_tolower, *ctype_toupper;
	const char *names[13];
};
locale_struct &c_locale()
{
	static locale_struct l = [] {
		locale_struct v = {};
		v.ctype_b = ct().b + 128;
		v.ctype_tolower = ct().lower + 128;
		v.ctype_toupper = ct().upper + 128;
		for (auto &n : v.names) n = "C";
		return v;
	}();
	return l;
}

const uint16_t **l_ctype_b_loc() { thread_local const uint16_t *p = ct().b + 128; return &p; }
const int32_t **l_ctype_tolower_loc() { thread_local const int32_t *p = ct().lower + 128; return &p; }
const int32_t **l_ctype_toupper_loc() { thread_local const int32_t *p = ct().upper + 128; return &p; }
size_t l_ctype_get_mb_cur_max() { return 1; }
int l_isspace(int c) { return c >= -128 && c < 256 && (ct().b[c + 128] & C_SPACE) ? C_SPACE : 0; }
int l_tolower(int c) { return c >= -128 && c < 256 ? ct().lower[c + 128] : c; }
int l_toupper(int c) { return c >= -128 && c < 256 ? ct().upper[c + 128] : c; }

void *l_newlocale(int, const char *name, void *)
{
	if (name && *name && strcmp(name, "C") && strcmp(name, "POSIX") && strcmp(name, "C.UTF-8") && strcmp(name, "C.utf8"))
		log("[elf] locale %s asked: the \"C\" locale given", name);
	return &c_locale();
}
void *l_duplocale(void *l) { return l; }
void l_freelocale(void *) {}
void *l_uselocale(void *l)
{
	thread_local void *cur = reinterpret_cast<void *>(-1); // LC_GLOBAL_LOCALE
	void *old = cur;
	if (l) cur = l;
	return old;
}
char *l_setlocale(int, const char *name)
{
	static char c[] = "C";
	if (!name || !*name || !strcmp(name, "C") || !strcmp(name, "POSIX")) return c;
	return nullptr;
}
const char *langinfo(int item)
{
	static const char *const days[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sunday", "Monday", "Tuesday",
		"Wednesday", "Thursday", "Friday", "Saturday" };
	static const char *const months[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov",
		"Dec", "January", "February", "March", "April", "May", "June", "July", "August", "September", "October",
		"November", "December" };
	static const char empty[16] = {};
	switch (item) {
	case 14: return "ANSI_X3.4-1968";     // CODESET
	case 0x10000: return ".";             // RADIXCHAR
	case 0x10001: return empty;           // THOUSEP
	case 0x20026: return "AM";
	case 0x20027: return "PM";
	case 0x20028: return "%a %b %e %H:%M:%S %Y";
	case 0x20029: return "%m/%d/%y";
	case 0x2002A: return "%H:%M:%S";
	case 0x2002B: return "%I:%M:%S %p";
	case 0x50000: return "^[yY]";         // YESEXPR
	case 0x50001: return "^[nN]";
	}
	if (item >= 0x20000 && item < 0x2000E) return days[item - 0x20000];
	if (item >= 0x2000E && item < 0x20026) return months[item - 0x2000E];
	return empty;
}
const char *l_nl_langinfo(int item) { return langinfo(item); }
const char *l_nl_langinfo_l(int item, void *) { return langinfo(item); }

// ---- wide characters: 32-bit; the "C" locale's bytes are their own code points

using wc = uint32_t;
size_t l_wcslen(const wc *s) { size_t n = 0; while (s[n]) n++; return n; }
int l_wcscmp(const wc *a, const wc *b) { while (*a && *a == *b) a++, b++; return *a < *b ? -1 : *a > *b; }
int l_wcsncmp(const wc *a, const wc *b, size_t n)
{
	for (; n; n--, a++, b++) { if (*a != *b) return *a < *b ? -1 : 1; if (!*a) return 0; }
	return 0;
}
wc towl(wc c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
wc towu(wc c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }
int l_wcscasecmp(const wc *a, const wc *b) { while (*a && towl(*a) == towl(*b)) a++, b++; return towl(*a) < towl(*b) ? -1 : towl(*a) > towl(*b); }
int l_wcsncasecmp(const wc *a, const wc *b, size_t n)
{
	for (; n; n--, a++, b++) { if (towl(*a) != towl(*b)) return towl(*a) < towl(*b) ? -1 : 1; if (!*a) return 0; }
	return 0;
}
wc *l_wcsncpy(wc *d, const wc *s, size_t n)
{
	size_t i = 0;
	for (; i < n && s[i]; i++) d[i] = s[i];
	for (; i < n; i++) d[i] = 0;
	return d;
}
wc *l_wcsstr(const wc *h, const wc *n)
{
	const size_t ln = l_wcslen(n);
	for (; *h; h++) if (!l_wcsncmp(h, n, ln)) return const_cast<wc *>(h);
	return ln ? nullptr : const_cast<wc *>(h);
}
wc *l_wcsdup(const wc *s)
{
	const size_t n = l_wcslen(s) + 1;
	wc *d = static_cast<wc *>(l_malloc(n * 4));
	if (d) memcpy(d, s, n * 4);
	return d;
}
wc *l_wmemchr(const wc *s, wc c, size_t n) { for (; n; n--, s++) if (*s == c) return const_cast<wc *>(s); return nullptr; }
int l_wmemcmp(const wc *a, const wc *b, size_t n) { for (; n; n--, a++, b++) if (*a != *b) return *a < *b ? -1 : 1; return 0; }
wc *l_wmemcpy(wc *d, const wc *s, size_t n) { memcpy(d, s, n * 4); return d; }
wc *l_wmemmove(wc *d, const wc *s, size_t n) { memmove(d, s, n * 4); return d; }
wc *l_wmemset(wc *d, wc c, size_t n) { for (size_t i = 0; i < n; i++) d[i] = c; return d; }
int l_wcscoll_l(const wc *a, const wc *b, void *) { return l_wcscmp(a, b); }
size_t l_wcsxfrm_l(wc *d, const wc *s, size_t n, void *)
{
	const size_t l = l_wcslen(s);
	if (n) { const size_t c = std::min(l + 1, n); memcpy(d, s, c * 4); if (l >= n) d[n - 1] = 0; }
	return l;
}
wc l_btowc(int c) { return c >= 0 && c < 256 ? wc(c) : wc(-1); }
int l_wctob(wc c) { return c < 256 ? int(c) : -1; }
size_t l_mbrtowc(wc *pwc, const char *s, size_t n, void *)
{
	if (!s) return 0;
	if (!n) return size_t(-2);
	const uint8_t c = uint8_t(*s);
	if (pwc) *pwc = c;
	return c ? 1 : 0;
}
size_t l_wcrtomb(char *s, wc c, void *)
{
	if (!s) return 1;
	if (c > 255) { linux_errno() = L_EILSEQ; return size_t(-1); }
	*s = char(c);
	return 1;
}
size_t l_mbsnrtowcs(wc *d, const char **src, size_t nms, size_t len, void *)
{
	const char *s = *src;
	size_t i = 0;
	for (; i < nms && (!d || i < len); i++) {
		if (d) d[i] = uint8_t(s[i]);
		if (!s[i]) { if (d) *src = nullptr; return i; }
	}
	if (d) *src = s + i;
	return i;
}
size_t l_mbsrtowcs(wc *d, const char **src, size_t len, void *ps) { return l_mbsnrtowcs(d, src, SIZE_MAX, len, ps); }
size_t l_mbstowcs(wc *d, const char *s, size_t len) { return l_mbsnrtowcs(d, &s, SIZE_MAX, len, nullptr); }
size_t l_wcsnrtombs(char *d, const wc **src, size_t nwc, size_t len, void *)
{
	const wc *s = *src;
	size_t i = 0;
	for (; i < nwc && (!d || i < len); i++) {
		if (s[i] > 255) { linux_errno() = L_EILSEQ; return size_t(-1); }
		if (d) d[i] = char(s[i]);
		if (!s[i]) { if (d) *src = nullptr; return i; }
	}
	if (d) *src = s + i;
	return i;
}
enum { W_ALNUM = 1, W_ALPHA, W_BLANK, W_CNTRL, W_DIGIT, W_GRAPH, W_LOWER, W_PRINT, W_PUNCT, W_SPACE, W_UPPER, W_XDIGIT };
uint64_t l_wctype_l(const char *name, void *)
{
	static const char *const n[] = { "alnum", "alpha", "blank", "cntrl", "digit", "graph", "lower", "print", "punct", "space", "upper", "xdigit" };
	for (int i = 0; i < 12; i++) if (!strcmp(name, n[i])) return uint64_t(i + 1);
	return 0;
}
int l_iswctype_l(wc c, uint64_t t, void *)
{
	if (c > 255) return 0;
	const uint16_t m = ct().b[c + 128];
	static const uint16_t bit[] = { 0, C_ALNUM, C_ALPHA, C_BLANK, C_CNTRL, C_DIGIT, C_GRAPH, C_LOWER, C_PRINT, C_PUNCT, C_SPACE, C_UPPER, C_XDIGIT };
	return t >= 1 && t <= 12 && (m & bit[t]) ? 1 : 0;
}
wc l_towlower_l(wc c, void *) { return towl(c); }
wc l_towupper_l(wc c, void *) { return towu(c); }

// ---- the environment

std::mutex g_env_lock;
std::map<std::string, std::string> g_env;
std::vector<std::string> g_env_strings;
std::vector<char *> g_env_ptrs;
char **g_environ = nullptr;

void env_rebuild()
{
	g_env_strings.clear();
	for (auto &[k, v] : g_env) g_env_strings.push_back(k + "=" + v);
	g_env_ptrs.clear();
	for (auto &s : g_env_strings) g_env_ptrs.push_back(s.data());
	g_env_ptrs.push_back(nullptr);
	g_environ = g_env_ptrs.data();
}

char *l_getenv(const char *name)
{
	std::lock_guard<std::mutex> l(g_env_lock);
	const size_t n = strlen(name);
	for (char **e = g_environ; e && *e; e++)
		if (!strncmp(*e, name, n) && (*e)[n] == '=') return *e + n + 1;
	return nullptr;
}
int l_setenv(const char *name, const char *value, int overwrite)
{
	if (!name || !*name || strchr(name, '=')) return fail(L_EINVAL);
	std::lock_guard<std::mutex> l(g_env_lock);
	if (!overwrite && g_env.count(name)) return 0;
	g_env[name] = value;
	env_rebuild();
	return 0;
}
int l_unsetenv(const char *name)
{
	std::lock_guard<std::mutex> l(g_env_lock);
	g_env.erase(name);
	env_rebuild();
	return 0;
}

// ---- exit, atexit, assertions

int l_cxa_atexit(const void *fn, void *arg, void *dso) { at_exit(fn, arg, dso); return 0; }
void l_cxa_finalize(void *) {}
struct thread_dtor { const void *fn; void *obj; };
thread_local std::vector<thread_dtor> t_dtors;
int l_cxa_thread_atexit_impl(const void *fn, void *obj, void *) { t_dtors.push_back({ fn, obj }); return 0; }
void l_exit(int s) { exit_program(s); }
void l_quick_exit(int s)
{
	flush_all_files();
	log("[elf] the program ended (_exit): %d", s);
	TerminateProcess(GetCurrentProcess(), UINT(s));
}
void l_abort() { fatal("[elf] the program called abort"); }
void l_assert_fail(const char *a, const char *file, unsigned line, const char *fn)
{
	fatal("[elf] assertion failed: %s (%s:%u, %s)", a, file, line, fn);
}
void l_stack_chk_fail() { fatal("[elf] the program's stack guard failed"); }

// ---- the dynamic linker

thread_local std::string t_dlerror;
bool g_dlerror_set = false;
const char *const k_no_libs[] = { "libX11", "libXext", "libXcursor", "libXi", "libXfixes", "libXrandr", "libXss",
	"libGL", "libEGL", "libGLES", "libOpenGL", "libudev", "libdbus", "libwayland", "libpulse", "libpipewire",
	"libjack", "libsndio", "libdecor", "libxkbcommon", "libtiff", "libwebp", "libjxl", "libavif", "libibus",
	"libfcitx", "libsamplerate", "libdrm_intel", "libva", "libvdpau",
	"libgstopengl" };   // GStreamer's GL plugin: it needs mesa's GL, which the host gives no program

void *l_dlopen(const char *name, int)
{
	if (!name) return reinterpret_cast<void *>(1); // the program and its libraries
	for (const char *n : k_no_libs) {
		const char *b = strrchr(name, '/');
		if (!strncmp(b ? b + 1 : name, n, strlen(n))) {
			t_dlerror = std::string(name) + ": cannot open shared object file: No such file or directory";
			log("[elf] dlopen %s: not given", name);
			return nullptr;
		}
	}
	std::string err;
	module *m = load_library(name, err);
	if (!m) { t_dlerror = err; log("[elf] dlopen %s: %s", name, err.c_str()); return nullptr; }
	log("[elf] dlopen %s", name);
	return m;
}
void *l_dlsym(void *h, const char *name)
{
	void *r;
	if (h == reinterpret_cast<void *>(1) || h == nullptr || h == reinterpret_cast<void *>(-1)) r = find_symbol(nullptr, name);
	else r = find_symbol(static_cast<module *>(h), name);
	if (!r) t_dlerror = std::string("undefined symbol: ") + name;
	return r;
}
int l_dlclose(void *) { return 0; }
const char *l_dlerror()
{
	thread_local std::string last;
	if (t_dlerror.empty()) return nullptr;
	last = t_dlerror;
	t_dlerror.clear();
	return last.c_str();
}
struct dl_info { const char *fname; void *fbase; const char *sname; void *saddr; };
int l_dladdr(const void *addr, dl_info *info)
{
	module *m = module_at(addr);
	if (!m) return 0;
	info->fname = module_name(m);
	info->fbase = reinterpret_cast<void *>(module_base(m));
	void *sa = nullptr;
	info->sname = nearest_symbol(m, addr, &sa);
	info->saddr = sa;
	return 1;
}
struct dl_find_object_t { uint64_t flags; void *map_start, *map_end, *link_map, *eh_frame; uint64_t reserved[7]; };
int l_dl_find_object(void *pc, dl_find_object_t *r)
{
	void *ms, *me, *eh, *lm;
	if (!module_eh(pc, &ms, &me, &eh, &lm)) return -1;
	r->flags = 0;
	r->map_start = ms;
	r->map_end = me;
	r->link_map = lm;
	r->eh_frame = eh;
	return 0;
}
void *l_tls_get_addr(const uint64_t *ti) { return tls_get(ti[0], ti[1]); }

// ---- sorting with the program's comparisons

int __cdecl sort_cmp(void *fn, const void *a, const void *b) { return int(call(fn, { uint64_t(a), uint64_t(b) })); }
void l_qsort(void *base, size_t n, size_t size, const void *cmp) { qsort_s(base, n, size, sort_cmp, const_cast<void *>(cmp)); }
void *l_bsearch(const void *key, const void *base, size_t n, size_t size, const void *cmp)
{
	size_t lo = 0, hi = n;
	while (lo < hi) {
		const size_t mid = (lo + hi) / 2;
		const void *p = static_cast<const uint8_t *>(base) + mid * size;
		const int c = int(call(cmp, { uint64_t(key), uint64_t(p) }));
		if (!c) return const_cast<void *>(p);
		if (c < 0) hi = mid;
		else lo = mid + 1;
	}
	return nullptr;
}

// ---- random numbers: glibc's rand (TYPE_3), so the program's sequences are its own

struct glibc_rand {
	int32_t r[34];
	int pos = 0;
	std::mutex lock;
	void seed(uint32_t s)
	{
		int32_t t[344];
		t[0] = int32_t(s ? s : 1);
		for (int i = 1; i < 31; i++) {
			const int64_t hi = t[i - 1] / 127773, lo = t[i - 1] % 127773;
			int64_t w = 16807 * lo - 2836 * hi;
			if (w < 0) w += 2147483647;
			t[i] = int32_t(w);
		}
		for (int i = 31; i < 34; i++) t[i] = t[i - 31];
		for (int i = 34; i < 344; i++) t[i] = int32_t(uint32_t(t[i - 31]) + uint32_t(t[i - 3]));
		for (int i = 0; i < 34; i++) r[i] = t[310 + i];
		pos = 0;
	}
	int next()
	{
		// o_i = o_{i-31} + o_{i-3}, kept in a ring of the last 34
		const int32_t v = int32_t(uint32_t(r[(pos + 34 - 31) % 34]) + uint32_t(r[(pos + 34 - 3) % 34]));
		r[pos] = v;
		pos = (pos + 1) % 34;
		return int(uint32_t(v) >> 1);
	}
	glibc_rand() { seed(1); }
};
glibc_rand &grand() { static glibc_rand g; return g; }
int l_rand() { std::lock_guard<std::mutex> l(grand().lock); return grand().next(); }
void l_srand(unsigned s) { std::lock_guard<std::mutex> l(grand().lock); grand().seed(s); }
uint32_t l_arc4random() { uint32_t v; BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&v), 4, BCRYPT_USE_SYSTEM_PREFERRED_RNG); return v; }
int64_t l_getrandom(void *buf, size_t n, unsigned) { BCryptGenRandom(nullptr, static_cast<PUCHAR>(buf), ULONG(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG); return int64_t(n); }
int l_getentropy(void *buf, size_t n) { if (n > 256) return fail(L_EIO); l_getrandom(buf, n, 0); return 0; }

// ---- messages, the system's names

const char *l_gettext(const char *m) { return m; }
const char *l_dgettext(const char *, const char *m) { return m; }
const char *l_bindtextdomain(const char *, const char *d) { return d ? d : "/usr/share/locale"; }
const char *l_bind_textdomain_codeset(const char *, const char *c) { return c; }
void l_openlog(const char *, int, int) {}
void l_closelog() {}
struct utsname { char sysname[65], nodename[65], release[65], version[65], machine[65], domainname[65]; };
int l_uname(utsname *u)
{
	memset(u, 0, sizeof *u);
	strcpy(u->sysname, "Linux");
	strcpy(u->nodename, "pinball");
	strcpy(u->release, "6.12.0");
	strcpy(u->version, "#1 SMP PREEMPT_DYNAMIC");
	strcpy(u->machine, "x86_64");
	strcpy(u->domainname, "(none)");
	return 0;
}
int l_gethostname(char *n, size_t len) { if (len < 8) return fail(L_ENAMETOOLONG); strcpy(n, "pinball"); return 0; }
int l_getpid() { return int(GetCurrentProcessId()); }
int l_getpagesize() { return 4096; }
int l_get_nprocs() { return cpu_count(); }
int64_t l_sysconf(int name)
{
	MEMORYSTATUSEX ms = { sizeof ms };
	switch (name) {
	case 0: return 2097152;          // _SC_ARG_MAX
	case 2: return 100;              // _SC_CLK_TCK
	case 4: return 1024;             // _SC_OPEN_MAX
	case 30: return 4096;            // _SC_PAGESIZE
	case 69: case 70: return 1024;   // _SC_GETGR_R_SIZE_MAX, _SC_GETPW_R_SIZE_MAX
	case 75: return 16384;           // _SC_THREAD_STACK_MIN
	case 83: case 84: return cpu_count();
	case 85: GlobalMemoryStatusEx(&ms); return int64_t(ms.ullTotalPhys / 4096);
	case 86: GlobalMemoryStatusEx(&ms); return int64_t(ms.ullAvailPhys / 4096);
	case 149: return 200809;         // _SC_MONOTONIC_CLOCK
	case 190: case 191: case 193: case 194: return 64; // cache line sizes
	}
	log("[elf] sysconf(%d): -1", name);
	return fail(L_EINVAL);
}
uint64_t l_getauxval(uint64_t type)
{
	static const char platform[] = "x86_64";
	static uint8_t random16[16];
	switch (type) {
	case 6: return 4096;                          // AT_PAGESZ
	case 15: return uint64_t(platform);           // AT_PLATFORM
	case 16: { int r[4]; __cpuid(r, 1); return uint32_t(r[3]); } // AT_HWCAP
	case 23: return 0;                            // AT_SECURE
	case 25: return uint64_t(random16);           // AT_RANDOM
	case 26: return 2;                            // AT_HWCAP2: FSGSBASE
	case 51: return 2048;                         // AT_MINSIGSTKSZ
	}
	linux_errno() = L_ENOENT;
	return 0;
}
struct passwd_t { const char *name, *passwd; uint32_t uid, gid; const char *gecos, *dir, *shell; };
passwd_t g_root = { "root", "x", 0, 0, "root", "/root", "/bin/sh" };
passwd_t *l_getpwuid(uint32_t) { return &g_root; }
int l_getpwuid_r(uint32_t, passwd_t *p, char *, size_t, passwd_t **out) { *p = g_root; *out = p; return 0; }
int l_getpwnam_r(const char *n, passwd_t *p, char *, size_t, passwd_t **out)
{
	*out = nullptr;
	if (!strcmp(n, "root")) { *p = g_root; *out = p; }
	return 0;
}
passwd_t *l_getpwnam(const char *n) { return !strcmp(n, "root") ? &g_root : nullptr; }
struct group_t { const char *name, *passwd; uint32_t gid; char **mem; };
char *g_no_members[1] = { nullptr };
group_t g_root_group = { "root", "x", 0, g_no_members };
group_t *l_getgrgid(uint32_t) { return &g_root_group; }
group_t *l_getgrnam(const char *n) { return !strcmp(n, "root") ? &g_root_group : nullptr; }

// ---- time (Linux's struct tm has tm_gmtoff and tm_zone; its timespec is two 64-bit fields)

struct ltm { int sec, min, hour, mday, mon, year, wday, yday, isdst; int64_t gmtoff; const char *zone; };
struct lts { int64_t sec, nsec; };
struct ltv { int64_t sec, usec; };

int64_t realtime_ns()
{
	FILETIME ft;
	GetSystemTimePreciseAsFileTime(&ft);
	const uint64_t t = (uint64_t(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
	return int64_t((t - 116444736000000000ull) * 100);
}
int64_t l_time(int64_t *t) { const int64_t v = realtime_ns() / 1000000000; if (t) *t = v; return v; }
int l_gettimeofday(ltv *tv, void *)
{
	const int64_t n = realtime_ns();
	if (tv) { tv->sec = n / 1000000000; tv->usec = (n % 1000000000) / 1000; }
	return 0;
}
int l_settimeofday(const ltv *, const void *) { return fail(L_EPERM); }
int64_t cpu_ns(bool thread)
{
	FILETIME c, e, k, u;
	if (thread) GetThreadTimes(GetCurrentThread(), &c, &e, &k, &u);
	else GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
	const uint64_t kk = (uint64_t(k.dwHighDateTime) << 32) | k.dwLowDateTime, uu = (uint64_t(u.dwHighDateTime) << 32) | u.dwLowDateTime;
	return int64_t((kk + uu) * 100);
}
int l_clock_gettime(int clk, lts *ts)
{
	int64_t n;
	switch (clk) {
	case 0: case 5: n = realtime_ns(); break;
	case 1: case 4: case 6: case 7: n = int64_t(now_ns_monotonic()); break;
	case 2: n = cpu_ns(false); break;
	case 3: n = cpu_ns(true); break;
	default: return fail(L_EINVAL);
	}
	ts->sec = n / 1000000000;
	ts->nsec = n % 1000000000;
	return 0;
}
int64_t l_clock() { return cpu_ns(false) / 1000; } // CLOCKS_PER_SEC = 1000000
struct ltms { int64_t utime, stime, cutime, cstime; };
int64_t l_times(ltms *t)
{
	if (t) { t->utime = cpu_ns(false) / 10000000; t->stime = 0; t->cutime = t->cstime = 0; }
	return int64_t(now_ns_monotonic() / 10000000);
}

char *l_ctime(const int64_t *t)
{
	static char line[26];
	const __time64_t at = *t;
	return _ctime64_s(line, sizeof line, &at) ? nullptr : line;
}

void to_ltm(const tm &w, ltm *l, int64_t gmtoff, const char *zone)
{
	l->sec = w.tm_sec; l->min = w.tm_min; l->hour = w.tm_hour; l->mday = w.tm_mday; l->mon = w.tm_mon;
	l->year = w.tm_year; l->wday = w.tm_wday; l->yday = w.tm_yday; l->isdst = w.tm_isdst;
	l->gmtoff = gmtoff;
	l->zone = zone;
}
tm from_ltm(const ltm *l)
{
	tm w = {};
	w.tm_sec = l->sec; w.tm_min = l->min; w.tm_hour = l->hour; w.tm_mday = l->mday; w.tm_mon = l->mon;
	w.tm_year = l->year; w.tm_wday = l->wday; w.tm_yday = l->yday; w.tm_isdst = l->isdst;
	return w;
}
ltm *l_gmtime_r(const int64_t *t, ltm *r)
{
	tm w;
	const __time64_t v = *t;
	if (_gmtime64_s(&w, &v)) return nullptr;
	to_ltm(w, r, 0, "UTC");
	return r;
}
ltm *l_gmtime(const int64_t *t) { thread_local ltm r; return l_gmtime_r(t, &r); }
ltm *l_localtime_r(const int64_t *t, ltm *r)
{
	tm w;
	const __time64_t v = *t;
	if (_localtime64_s(&w, &v)) return nullptr;
	long tz = 0;
	_get_timezone(&tz);
	long dst = 0;
	_get_dstbias(&dst);
	static char names[2][64];
	size_t n;
	_get_tzname(&n, names[0], sizeof names[0], 0);
	_get_tzname(&n, names[1], sizeof names[1], 1);
	to_ltm(w, r, -int64_t(tz) - (w.tm_isdst > 0 ? dst : 0), names[w.tm_isdst > 0 ? 1 : 0]);
	return r;
}
ltm *l_localtime(const int64_t *t) { thread_local ltm r; return l_localtime_r(t, &r); }
int64_t l_mktime(ltm *l)
{
	tm w = from_ltm(l);
	const __time64_t v = _mktime64(&w);
	if (v != -1) l_localtime_r(reinterpret_cast<const int64_t *>(&v), l);
	return v;
}

} // namespace

size_t format_time(char *out, size_t max, const char *fmt, const void *ltm_p)
{
	const ltm *l = static_cast<const ltm *>(ltm_p);
	tm w = from_ltm(l);
	std::string f;
	for (const char *p = fmt; *p; p++) {
		if (*p != '%' || !p[1]) { f += *p; continue; }
		char c = *++p;
		while (c == 'E' || c == 'O' || c == '-' || c == '_' || c == '0' || c == '^' || c == '#') {
			if (c == 'E' || c == 'O') { c = *++p; break; }
			c = *++p;
		}
		size_t width = 0;   // glibc's "%2H": at least so many characters, zeros before a number
		while (c >= '0' && c <= '9') { width = std::min<size_t>(width * 10 + size_t(c - '0'), 255); c = *++p; }
		if (width && c && strchr("CdeFgGHIjklmMsSuUVwWyY", c)) {
			char one[64];
			const char conv[3] = { '%', c, 0 };
			const size_t n = format_time(one, sizeof one, conv, ltm_p);
			if (n < width) f.append(width - n, c == 'e' || c == 'k' || c == 'l' ? ' ' : '0');
			f.append(one, n);
			continue;
		}
		char tmp[32];
		switch (c) {
		case 's': snprintf(tmp, sizeof tmp, "%lld", (long long)_mkgmtime64(&w) - (long long)l->gmtoff); f += tmp; break;
		case 'z': snprintf(tmp, sizeof tmp, "%c%02d%02d", l->gmtoff < 0 ? '-' : '+', int(std::abs(l->gmtoff) / 3600), int(std::abs(l->gmtoff) % 3600 / 60)); f += tmp; break;
		case 'Z': f += l->zone ? l->zone : ""; break;
		case 'k': snprintf(tmp, sizeof tmp, "%2d", w.tm_hour); f += tmp; break;
		case 'l': snprintf(tmp, sizeof tmp, "%2d", w.tm_hour % 12 ? w.tm_hour % 12 : 12); f += tmp; break;
		case 'P': f += w.tm_hour < 12 ? "am" : "pm"; break;
		case '\0': p--; break;
		default:
			if (strchr("aAbBcCdDeFgGhHIjmMnprRStTuUVwWxXyY%", c)) { f += '%'; f += c; }
			else { f += "%%"; f += c; }
		}
	}
	if (!max) return 0;
	const size_t n = strftime(out, max, f.c_str(), &w);
	return n;
}

namespace {

size_t l_strftime(char *out, size_t max, const char *fmt, const ltm *t) { return format_time(out, max, fmt, t); }
size_t l_strftime_l(char *out, size_t max, const char *fmt, const ltm *t, void *) { return format_time(out, max, fmt, t); }
size_t l_wcsftime_l(wc *out, size_t max, const wc *fmt, const ltm *t, void *)
{
	std::string f;
	for (; *fmt; fmt++) f += char(*fmt < 256 ? *fmt : '?');
	std::string buf(max * 4 + 64, '\0');
	const size_t n = format_time(buf.data(), buf.size(), f.c_str(), t);
	if (!n || n >= max) return 0;
	for (size_t i = 0; i <= n; i++) out[i] = uint8_t(buf[i]);
	return n;
}

// ---- the program's start

int l_libc_start_main(const void *main_fn, int argc, char **argv, const void *a, const void *b, const void *c, void *d)
{
	return libc_start_main(main_fn, argc, argv, a, b, c, d);
}

} // namespace

void run_thread_exit_handlers()
{
	while (!t_dtors.empty()) {
		std::vector<thread_dtor> list;
		list.swap(t_dtors);
		for (auto it = list.rbegin(); it != list.rend(); ++it) call(it->fn, { uint64_t(it->obj) });
	}
}

std::vector<std::string> program_environment()
{
	std::lock_guard<std::mutex> l(g_env_lock);
	std::vector<std::string> v;
	for (auto &[k, val] : g_env) v.push_back(k + "=" + val);
	return v;
}

void set_program_env(const std::string &k, const std::string &v)
{
	std::lock_guard<std::mutex> l(g_env_lock);
	g_env[k] = v;
	env_rebuild();
}

char ***program_environ_slot() { return &g_environ; }

namespace {
char g_single_threaded = 0;
char g_progname_store[64] = "pinterface";
char *g_progname = g_progname_store;
}

void set_progname(const char *n) { snprintf(g_progname_store, sizeof g_progname_store, "%s", n); }

void register_core()
{
	env_rebuild();
#define S(n, f, sig) { n, reinterpret_cast<void *>(&f), sig }
	static const fn_entry fns[] = {
		S("__errno_location", l_errno_location, "p:"),
		S("strerror", l_strerror, "p:i"),
		S("strerror_r", l_strerror_r, "p:ipi"),
		S("__xpg_strerror_r", l_xpg_strerror_r, "i:ipi"),
		S("malloc", l_malloc, "p:i"),
		S("calloc", l_calloc, "p:ii"),
		S("realloc", l_realloc, "p:pi"),
		S("free", l_free, "v:p"),
		S("malloc_usable_size", l_malloc_usable_size, "i:p"),
		S("memalign", l_memalign, "p:ii"),
		S("aligned_alloc", l_aligned_alloc, "p:ii"),
		S("posix_memalign", l_posix_memalign, "i:pii"),
		S("strdup", l_strdup, "p:p"),
		S("strndup", l_strndup, "p:pi"),
		S("stpcpy", l_stpcpy, "p:pp"),
		S("strcasestr", l_strcasestr, "p:pp"),
		S("__strcoll_l", l_strcoll, "i:ppp"),
		S("__strxfrm_l", l_strxfrm, "i:ppip"),
		S("__memcpy_chk", l_memcpy_chk, "p:ppii"),
		S("__memset_chk", l_memset_chk, "p:piii"),
		S("__strcpy_chk", l_strcpy_chk, "p:ppi"),
		S("__strcat_chk", l_strcat_chk, "p:ppi"),
		S("__fdelt_chk", l_fdelt_chk, "i:i"),
		S("strtok_r", l_strtok_r, "p:ppp"),
		S("strtok", l_strtok, "p:pp"),
		S("memchr", l_memchr, "p:pii"),
		S("strchr", l_strchr, "p:pi"),
		S("strrchr", l_strrchr, "p:pi"),
		S("strstr", l_strstr, "p:pp"),
		S("strpbrk", l_strpbrk, "p:pp"),
		S("strcasecmp", l_strcasecmp, "i:pp"),
		S("strncasecmp", l_strncasecmp, "i:ppi"),
		S("memcmp", l_memcmp, "i:ppi"),
		S("memcpy", l_memcpy, "p:ppi"),
		S("memmove", l_memmove, "p:ppi"),
		S("memset", l_memset, "p:pii"),
		S("strlen", l_strlen, "i:p"),
		S("strnlen", l_strnlen, "i:pi"),
		S("strcmp", l_strcmp, "i:pp"),
		S("strncmp", l_strncmp, "i:ppi"),
		S("strcpy", l_strcpy, "p:pp"),
		S("strncpy", l_strncpy, "p:ppi"),
		S("strcat", l_strcat, "p:pp"),
		S("strspn", l_strspn, "i:pp"),
		S("strcspn", l_strcspn, "i:pp"),
		S("strtol", l_strtol, "i:ppi"),
		S("strtoll", l_strtol, "i:ppi"),
		S("strtoul", l_strtoul, "i:ppi"),
		S("__isoc23_strtol", l_strtol, "i:ppi"),   // C23's (glibc 2.38 on): "0b" too, which no game uses
		S("__isoc23_strtoul", l_strtoul, "i:ppi"),
		S("__isoc23_strtoll", l_strtol, "i:ppi"),
		S("__isoc23_strtoull", l_strtoul, "i:ppi"),
		S("__isoc23_strtoimax", l_strtol, "i:ppi"),
		S("__isoc23_strtoumax", l_strtoul, "i:ppi"),
		S("__isoc23_strtoll_l", l_strtoll_l, "i:ppip"),
		S("__isoc23_strtoull_l", l_strtoull_l, "i:ppip"),
		S("strtoull", l_strtoul, "i:ppi"),
		S("strtod_l", l_strtod_l, "d:ppp"),
		S("strtoll_l", l_strtoll_l, "i:ppip"),
		S("strtoull_l", l_strtoull_l, "i:ppip"),
		S("strtoul_l", l_strtoull_l, "i:ppip"),
		S("strtol_l", l_strtoll_l, "i:ppip"),
		S("strtoumax", l_strtoul, "i:ppi"),
		S("strtod", l_strtod, "d:pp"),
		S("strtof", l_strtof, "f:pp"),
		S("strtold", l_strtod, "L:pp"),
		S("__strtod_l", l_strtod_l, "d:ppp"),
		S("strtold_l", l_strtod_l, "L:ppp"),
		S("__strtof_l", l_strtof_l, "f:ppp"),
		S("atoi", l_atoi, "i:p"),
		S("atol", l_atol, "i:p"),
		S("atoll", l_atol, "i:p"),
		S("atof", l_atof, "d:p"),
		S("__ctype_b_loc", l_ctype_b_loc, "p:"),
		S("__ctype_tolower_loc", l_ctype_tolower_loc, "p:"),
		S("__ctype_toupper_loc", l_ctype_toupper_loc, "p:"),
		S("__ctype_get_mb_cur_max", l_ctype_get_mb_cur_max, "i:"),
		S("isspace", l_isspace, "i:i"),
		S("tolower", l_tolower, "i:i"),
		S("toupper", l_toupper, "i:i"),
		S("newlocale", l_newlocale, "p:ipp"),
		S("__newlocale", l_newlocale, "p:ipp"),
		S("__duplocale", l_duplocale, "p:p"),
		S("freelocale", l_freelocale, "v:p"),
		S("__freelocale", l_freelocale, "v:p"),
		S("uselocale", l_uselocale, "p:p"),
		S("__uselocale", l_uselocale, "p:p"),
		S("setlocale", l_setlocale, "p:ip"),
		S("nl_langinfo", l_nl_langinfo, "p:i"),
		S("__nl_langinfo_l", l_nl_langinfo_l, "p:ip"),
		S("wcslen", l_wcslen, "i:p"),
		S("wcscmp", l_wcscmp, "i:pp"),
		S("wcsncmp", l_wcsncmp, "i:ppi"),
		S("wcscasecmp", l_wcscasecmp, "i:pp"),
		S("wcsncasecmp", l_wcsncasecmp, "i:ppi"),
		S("wcsncpy", l_wcsncpy, "p:ppi"),
		S("wcsstr", l_wcsstr, "p:pp"),
		S("wcsdup", l_wcsdup, "p:p"),
		S("wmemchr", l_wmemchr, "p:pii"),
		S("wmemcmp", l_wmemcmp, "i:ppi"),
		S("wmemcpy", l_wmemcpy, "p:ppi"),
		S("wmemmove", l_wmemmove, "p:ppi"),
		S("__wmemmove_chk", l_wmemmove, "p:ppi"),
		S("wmemset", l_wmemset, "p:pii"),
		S("__wcscoll_l", l_wcscoll_l, "i:ppp"),
		S("__wcsxfrm_l", l_wcsxfrm_l, "i:ppip"),
		S("btowc", l_btowc, "i:i"),
		S("wctob", l_wctob, "i:i"),
		S("mbrtowc", l_mbrtowc, "i:ppip"),
		S("wcrtomb", l_wcrtomb, "i:pip"),
		S("mbsnrtowcs", l_mbsnrtowcs, "i:ppiip"),
		S("mbsrtowcs", l_mbsrtowcs, "i:ppip"),
		S("__mbsnrtowcs_chk", l_mbsnrtowcs, "i:ppiip"),   // (the checked ones' last argument, the room there is, is left)
		S("__mbsrtowcs_chk", l_mbsrtowcs, "i:ppip"),
		S("__wmemcpy_chk", l_wmemcpy, "p:ppi"),
		S("__wmemset_chk", l_wmemset, "p:pii"),
		S("mbstowcs", l_mbstowcs, "i:ppi"),
		S("wcsnrtombs", l_wcsnrtombs, "i:ppiip"),
		S("__wctype_l", l_wctype_l, "i:pp"),
		S("__iswctype_l", l_iswctype_l, "i:iip"),
		S("__towlower_l", l_towlower_l, "i:ip"),
		S("__towupper_l", l_towupper_l, "i:ip"),
		S("getenv", l_getenv, "p:p"),
		S("secure_getenv", l_getenv, "p:p"),
		S("setenv", l_setenv, "i:ppi"),
		S("unsetenv", l_unsetenv, "i:p"),
		S("__cxa_atexit", l_cxa_atexit, "i:ppp"),
		S("__cxa_finalize", l_cxa_finalize, "v:p"),
		S("__cxa_thread_atexit_impl", l_cxa_thread_atexit_impl, "i:ppp"),
		S("exit", l_exit, "v:i"),
		S("_exit", l_quick_exit, "v:i"),
		S("_Exit", l_quick_exit, "v:i"),
		S("abort", l_abort, "v:"),
		S("__assert_fail", l_assert_fail, "v:ppip"),
		S("__stack_chk_fail", l_stack_chk_fail, "v:"),
		S("dlopen", l_dlopen, "p:pi"),
		S("dlsym", l_dlsym, "p:pp"),
		S("dlclose", l_dlclose, "i:p"),
		S("dlerror", l_dlerror, "p:"),
		S("dladdr", l_dladdr, "i:pp"),
		S("_dl_find_object", l_dl_find_object, "i:pp"),
		S("dl_iterate_phdr", each_module, "i:pp"),   // an older libgcc_s's unwinder (Alien's) finds the frames with it
		S("qsort", l_qsort, "v:piip"),
		S("bsearch", l_bsearch, "p:ppiip"),
		S("rand", l_rand, "i:"),
		S("srand", l_srand, "v:i"),
		S("random", l_rand, "i:"),       // glibc's rand is its random
		S("srandom", l_srand, "v:i"),
		S("arc4random", l_arc4random, "i:"),
		S("getrandom", l_getrandom, "i:pii"),
		S("getentropy", l_getentropy, "i:pi"),
		S("gettext", l_gettext, "p:p"),
		S("dgettext", l_dgettext, "p:pp"),
		S("bindtextdomain", l_bindtextdomain, "p:pp"),
		S("bind_textdomain_codeset", l_bind_textdomain_codeset, "p:pp"),
		S("openlog", l_openlog, "v:pii"),
		S("closelog", l_closelog, "v:"),
		S("uname", l_uname, "i:p"),
		S("gethostname", l_gethostname, "i:pi"),
		S("getpid", l_getpid, "i:"),
		S("getpagesize", l_getpagesize, "i:"),
		S("get_nprocs", l_get_nprocs, "i:"),
		S("sysconf", l_sysconf, "i:i"),
		S("getauxval", l_getauxval, "i:i"),
		S("getpwuid", l_getpwuid, "p:i"),
		S("getpwnam", l_getpwnam, "p:p"),
		S("getpwuid_r", l_getpwuid_r, "i:ippip"),
		S("getpwnam_r", l_getpwnam_r, "i:pppip"),
		S("getgrgid", l_getgrgid, "p:i"),
		S("getgrnam", l_getgrnam, "p:p"),
		S("time", l_time, "i:p"),
		S("ctime", l_ctime, "p:p"),
		S("gettimeofday", l_gettimeofday, "i:pp"),
		S("settimeofday", l_settimeofday, "i:pp"),
		S("clock_gettime", l_clock_gettime, "i:ip"),
		S("clock", l_clock, "i:"),
		S("times", l_times, "i:p"),
		S("gmtime_r", l_gmtime_r, "p:pp"),
		S("gmtime", l_gmtime, "p:p"),
		S("localtime_r", l_localtime_r, "p:pp"),
		S("localtime", l_localtime, "p:p"),
		S("mktime", l_mktime, "i:p"),
		S("strftime", l_strftime, "i:pipp"),
		S("__strftime_l", l_strftime_l, "i:pippp"),
		S("__wcsftime_l", l_wcsftime_l, "i:pippp"),
		S("__libc_start_main", l_libc_start_main, "i:piipppp"),
	};
	provide("libc.so.6", fns, sizeof fns / sizeof fns[0]);
	static const fn_entry sysv[] = {
		{ "_setjmp", reinterpret_cast<void *>(&elf_setjmp), nullptr },
		{ "setjmp", reinterpret_cast<void *>(&elf_setjmp), nullptr },
		{ "__sigsetjmp", reinterpret_cast<void *>(&elf_setjmp), nullptr },
		{ "_longjmp", reinterpret_cast<void *>(&elf_longjmp), nullptr },
		{ "longjmp", reinterpret_cast<void *>(&elf_longjmp), nullptr },
		{ "siglongjmp", reinterpret_cast<void *>(&elf_longjmp), nullptr },
		{ "__longjmp_chk", reinterpret_cast<void *>(&elf_longjmp), nullptr },
	};
	provide("libc.so.6", sysv, sizeof sysv / sizeof sysv[0]);
	static const fn_entry ld[] = { S("__tls_get_addr", l_tls_get_addr, "p:p") };
	provide("ld-linux-x86-64.so.2", ld, 1);
	static const fn_entry dl[] = { S("dlopen", l_dlopen, "p:pi"), S("dlsym", l_dlsym, "p:pp"), S("dlclose", l_dlclose, "i:p"),
		S("dlerror", l_dlerror, "p:"), S("dladdr", l_dladdr, "i:pp") };
	provide("libdl.so.2", dl, sizeof dl / sizeof dl[0]);
#undef S
	static const data_entry data[] = {
		{ "environ", &g_environ, 8 },
		{ "__environ", &g_environ, 8 },
		{ "__libc_single_threaded", &g_single_threaded, 1 },
		{ "__progname", &g_progname, 8 },
		{ "program_invocation_short_name", &g_progname, 8 },
		{ "program_invocation_name", &g_progname, 8 },
	};
	provide_data("libc.so.6", data, sizeof data / sizeof data[0]);
}

void register_libc()
{
	register_core();
	register_math();
	register_thread();
	register_io();
	register_ftdi();
	register_more();
	register_newer();
	register_pthsem();
	for (const char *n : { "libpthread.so.0", "librt.so.1", "libutil.so.1", "libanl.so.1", "libresolv.so.2", "libmvec.so.1" }) provide(n, nullptr, 0);
}

// the CPUs the program sees: this PC's, or fewer (VPMU_ELF_CPUS: a program sizes its thread pools by them, and the
// cabinet's PC has few; vidprog's H.264 decoders took a thread per CPU each, 25 on a 24-core PC, all woken per frame)
int cpu_count()
{
	static const int n = [] {
		SYSTEM_INFO si;
		GetSystemInfo(&si);
		int c = int(si.dwNumberOfProcessors);
		if (const char *v = getenv("VPMU_ELF_CPUS"); v && atoi(v) > 0 && atoi(v) < c) c = atoi(v);
		return c;
	}();
	return n;
}

} // namespace elf_host
