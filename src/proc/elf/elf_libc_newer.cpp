// license:BSD-3-Clause

// VPMU's ELF host - more of glibc, for newer libraries (Debian 13's SDL, GLib and GStreamer: glibc 2.41).
//
// The BSD string functions glibc took in with 2.38, the fortified forms these are built with, and what a library
// asks at its start: who runs it (root, as on a machine), its limits, the C locale's numbers.
//
// What the host has no part of (epoll, inotify, extended attributes, sockets that pass descriptors, shared memory,
// other programs) fails with ENOSYS, as on a kernel without it: the libraries have another way or go without.

#include "elf_host.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>

namespace elf_host {

namespace {

// ---- strings and memory

size_t l_strlcpy(char *d, const char *s, size_t n)
{
	const size_t len = strlen(s);
	if (n) { const size_t c = len < n - 1 ? len : n - 1; memcpy(d, s, c); d[c] = 0; }
	return len;
}
size_t l_strlcat(char *d, const char *s, size_t n)
{
	const size_t at = strnlen(d, n);
	return at == n ? n + strlen(s) : at + l_strlcpy(d + at, s, n - at);
}
char *l_strncat(char *d, const char *s, size_t n) { const size_t c = strnlen(s, n); char *e = d + strlen(d); memcpy(e, s, c); e[c] = 0; return d; }
char *l_strchrnul(const char *s, int c) { while (*s && *s != char(c)) s++; return const_cast<char *>(s); }
char *l_strsep(char **at, const char *delim)
{
	char *s = *at;
	if (!s) return nullptr;
	char *e = s + strcspn(s, delim);
	*at = *e ? e + 1 : nullptr;
	*e = 0;
	return s;
}
void *l_mempcpy(void *d, const void *s, size_t n) { memcpy(d, s, n); return static_cast<char *>(d) + n; }
void *l_memccpy(void *d, const void *s, int c, size_t n)
{
	const void *e = memchr(s, c, n);
	const size_t k = e ? size_t(static_cast<const char *>(e) - static_cast<const char *>(s)) + 1 : n;
	memcpy(d, s, k);
	return e ? static_cast<char *>(d) + k : nullptr;
}
void *l_memmem(const void *h, size_t hn, const void *n, size_t nn)
{
	const char *p = static_cast<const char *>(h);
	if (!nn) return const_cast<char *>(p);
	while (hn >= nn) {
		const char *q = static_cast<const char *>(memchr(p, *static_cast<const unsigned char *>(n), hn - nn + 1));
		if (!q) return nullptr;
		if (!memcmp(q, n, nn)) return const_cast<char *>(q);
		hn -= size_t(q + 1 - p);
		p = q + 1;
	}
	return nullptr;
}
void *l_reallocarray(void *p, size_t n, size_t size)
{
	if (size && n > SIZE_MAX / size) { linux_errno() = L_ENOMEM; return nullptr; }
	return libc_realloc(p, n * size);
}
void *l_memmove_chk(void *d, const void *s, size_t n, size_t dl)
{
	if (n > dl) fatal("[elf] __memmove_chk: %zu bytes into %zu", n, dl);
	return memmove(d, s, n);
}
char *l_strncpy_chk(char *d, const char *s, size_t n, size_t dl)
{
	if (n > dl) fatal("[elf] __strncpy_chk: %zu bytes into %zu", n, dl);
	return strncpy(d, s, n);
}
char *l_stpcpy_chk(char *d, const char *s, size_t dl)
{
	const size_t n = strlen(s);
	if (n >= dl) fatal("[elf] __stpcpy_chk: overflow");
	memcpy(d, s, n + 1);
	return d + n;
}
char *l_strncat_chk(char *d, const char *s, size_t n, size_t dl)
{
	if (strlen(d) + strnlen(s, n) >= dl) fatal("[elf] __strncat_chk: overflow");
	return l_strncat(d, s, n);
}
void l_explicit_bzero_chk(void *d, size_t n, size_t dl)
{
	if (n > dl) fatal("[elf] __explicit_bzero_chk: %zu bytes of %zu", n, dl);
	SecureZeroMemory(d, n);
}
void l_arc4random_buf(void *p, size_t n) { BCryptGenRandom(nullptr, static_cast<PUCHAR>(p), ULONG(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG); }

struct sort_with { const void *cmp; void *arg; };
int sort_cmp_r(void *c, const void *a, const void *b)
{
	const sort_with *w = static_cast<const sort_with *>(c);
	return int(call(w->cmp, { uint64_t(a), uint64_t(b), uint64_t(w->arg) }));
}
void l_qsort_r(void *base, size_t n, size_t size, const void *cmp, void *arg) { sort_with w { cmp, arg }; qsort_s(base, n, size, sort_cmp_r, &w); }

// ---- the C locale; wide characters are 32 bits

struct lconv_t {
	const char *decimal_point, *thousands_sep, *grouping, *int_curr_symbol, *currency_symbol, *mon_decimal_point,
		*mon_thousands_sep, *mon_grouping, *positive_sign, *negative_sign;
	char unset[14];
};
lconv_t *l_localeconv()
{
	static lconv_t c = { ".", "", "", "", "", "", "", "", "", "",
		{ 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127 } };
	return &c;
}
int l_wcscoll(const uint32_t *a, const uint32_t *b)
{
	while (*a && *a == *b) a++, b++;
	return int32_t(*a) < int32_t(*b) ? -1 : *a != *b;
}
size_t l_wcslcpy(uint32_t *d, const uint32_t *s, size_t n)
{
	size_t len = 0;
	while (s[len]) len++;
	if (n) { const size_t c = len < n - 1 ? len : n - 1; memcpy(d, s, c * 4); d[c] = 0; }
	return len;
}
size_t l_wcslcat(uint32_t *d, const uint32_t *s, size_t n)
{
	size_t at = 0;
	while (at < n && d[at]) at++;
	return at + l_wcslcpy(d + at, s, n - at);
}
size_t l_wcsxfrm(uint32_t *d, const uint32_t *s, size_t n) { return l_wcslcpy(d, s, n); }
const char *l_strerror_l(int e, void *) { return strerror_text(e); }
const char *l_strsignal(int) { return "Signal"; }

// ---- time

struct ltm { int sec, min, hour, mday, mon, year, wday, yday, isdst; int64_t gmtoff; const char *zone; };
int64_t l_timegm(ltm *l)
{
	tm t {};
	t.tm_sec = l->sec; t.tm_min = l->min; t.tm_hour = l->hour; t.tm_mday = l->mday; t.tm_mon = l->mon; t.tm_year = l->year;
	const int64_t v = _mkgmtime64(&t);
	if (v == -1) return -1;
	*l = { t.tm_sec, t.tm_min, t.tm_hour, t.tm_mday, t.tm_mon, t.tm_year, t.tm_wday, t.tm_yday, 0, 0, "GMT" };
	return v;
}
void l_tzset() {}
int l_clock_getres(int, int64_t *ts) { if (ts) { ts[0] = 0; ts[1] = 1; } return 0; }

// ---- who runs it, its limits, its CPUs

int l_zero() { return 0; }
int l_getresuid(uint32_t *r, uint32_t *e, uint32_t *s) { *r = *e = *s = 0; return 0; }
int l_getppid() { return 1; }
int l_getrlimit(int what, uint64_t *lim)
{
	lim[0] = lim[1] = UINT64_MAX;             // RLIM_INFINITY
	if (what == 3) lim[0] = 8u << 20;         // RLIMIT_STACK
	if (what == 7) { lim[0] = 1024; lim[1] = 4096; } // RLIMIT_NOFILE
	return 0;
}
int l_getdtablesize() { return 1024; }
int l_sched_getcpu() { return int(GetCurrentProcessorNumber()); }
int l_getschedparam(int, int *priority) { *priority = 0; return 0; }   // SCHED_OTHER's
int l_pthread_getname_np(uint64_t, char *name, size_t n) { if (n < 5) return L_ERANGE; memcpy(name, "vpmu", 5); return 0; }

// ---- addresses (AF_INET 2; AF_INET6 is 10 on Linux, 23 here)

const char *l_inet_ntop(int af, const void *a, char *out, uint32_t n)
{
	if (af != 2 && af != 10) { linux_errno() = L_EAFNOSUPPORT; return nullptr; }
	const char *r = inet_ntop(af == 2 ? AF_INET : AF_INET6, a, out, n);
	if (!r) linux_errno() = L_ENOSPC;
	return r;
}
int l_inet_pton(int af, const char *s, void *out)
{
	if (af != 2 && af != 10) return fail(L_EAFNOSUPPORT);
	return inet_pton(af == 2 ? AF_INET : AF_INET6, s, out) == 1;
}
uint8_t g_in6_loopback[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 }, g_in6_any[16];

int64_t l_nosys() { return fail(L_ENOSYS); }

} // namespace

void register_newer()
{
	static const data_entry data[] = { { "in6addr_loopback", g_in6_loopback, 16 }, { "in6addr_any", g_in6_any, 16 } };
	provide_data("libc.so.6", data, sizeof data / sizeof data[0]);
#define S(n, f, sig) { n, reinterpret_cast<void *>(&f), sig }
#define NO(n) S(n, l_nosys, "i:")
	static const fn_entry fns[] = {
		S("strlcpy", l_strlcpy, "i:ppi"),
		S("strlcat", l_strlcat, "i:ppi"),
		S("strncat", l_strncat, "p:ppi"),
		S("strchrnul", l_strchrnul, "p:pi"),
		S("strsep", l_strsep, "p:pp"),
		S("mempcpy", l_mempcpy, "p:ppi"),
		S("memccpy", l_memccpy, "p:ppii"),
		S("memmem", l_memmem, "p:pipi"),
		S("reallocarray", l_reallocarray, "p:pii"),
		S("__memmove_chk", l_memmove_chk, "p:ppii"),
		S("__strncpy_chk", l_strncpy_chk, "p:ppii"),
		S("__stpcpy_chk", l_stpcpy_chk, "p:ppi"),
		S("__strncat_chk", l_strncat_chk, "p:ppii"),
		S("__explicit_bzero_chk", l_explicit_bzero_chk, "v:pii"),
		S("arc4random_buf", l_arc4random_buf, "v:pi"),
		S("qsort_r", l_qsort_r, "v:piipp"),
		S("localeconv", l_localeconv, "p:"),
		S("wcscoll", l_wcscoll, "i:pp"),
		S("wcsxfrm", l_wcsxfrm, "i:ppi"),
		S("wcslcpy", l_wcslcpy, "i:ppi"),
		S("wcslcat", l_wcslcat, "i:ppi"),
		S("strerror_l", l_strerror_l, "p:ip"),
		S("strsignal", l_strsignal, "p:i"),
		S("timegm", l_timegm, "i:p"),
		S("tzset", l_tzset, "v:"),
		S("clock_getres", l_clock_getres, "i:ip"),
		S("getuid", l_zero, "i:"),
		S("geteuid", l_zero, "i:"),
		S("getgid", l_zero, "i:"),
		S("getegid", l_zero, "i:"),
		S("getresuid", l_getresuid, "i:ppp"),
		S("getresgid", l_getresuid, "i:ppp"),
		S("getppid", l_getppid, "i:"),
		S("getrlimit", l_getrlimit, "i:ip"),
		S("getrlimit64", l_getrlimit, "i:ip"),
		S("setrlimit", l_zero, "i:"),
		S("setrlimit64", l_zero, "i:"),
		S("getdtablesize", l_getdtablesize, "i:"),
		S("sched_getcpu", l_sched_getcpu, "i:"),
		S("sched_getscheduler", l_zero, "i:"),
		S("sched_getparam", l_getschedparam, "i:ip"),
		S("sched_setscheduler", l_zero, "i:"),
		S("pthread_attr_setinheritsched", l_zero, "i:"),
		S("pthread_mutexattr_setprotocol", l_zero, "i:"),
		S("pthread_getname_np", l_pthread_getname_np, "i:ipi"),
		S("__register_atfork", l_zero, "i:"),   // the host never forks
		S("backtrace", l_zero, "i:"),
		S("inet_ntop", l_inet_ntop, "p:ippi"),
		S("inet_pton", l_inet_pton, "i:ipp"),
		NO("sendmsg"), NO("recvmsg"), NO("accept4"), NO("memfd_create"), NO("shm_open"), NO("shm_unlink"), NO("close_range"),
		NO("epoll_create"), NO("epoll_create1"), NO("epoll_ctl"), NO("epoll_wait"), NO("inotify_init"), NO("inotify_rm_watch"),
		NO("execv"), NO("execve"), NO("getxattr"), NO("lgetxattr"), NO("fgetxattr"), NO("setxattr"), NO("copy_file_range"),
		NO("mbind"), NO("setns"), NO("signalfd"),
	};
#undef NO
#undef S
	provide("libc.so.6", fns, sizeof fns / sizeof fns[0]);
}

} // namespace elf_host
