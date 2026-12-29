// license:BSD-3-Clause

// VPMU's ELF host - stdio: FILE (ours, opaque: the program's libraries reach it only through calls), printf and
// scanf with Linux's sizes (long is 64-bit, long double 80-bit; %m, (nil)), and the shell: system() and popen()
// never run a command on this computer. Each is logged, and the few the game uses are done here (amixer: the
// volume; date +FORMAT: this computer's local time, with GNU's %- for no padding, never date -s); the rest report
// success.

#include "elf_host.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstring>
#include <ctime>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#pragma warning(disable : 4996 4774)

namespace elf_host {

std::atomic<int> g_master_volume{ 100 }; // amixer's PCM percent, for the sound

namespace {

// ---- FILE

struct lfile {
	uint32_t magic = 0x4c46494c;
	int fd = -1;
	bool can_read = false, can_write = false;
	int buffering = 0; // 0 full, 1 line, 2 none
	bool eof = false, err = false;
	std::string wbuf;
	std::vector<char> rbuf;
	size_t rpos = 0;
	std::recursive_mutex lock;
	// open_memstream
	bool memstream = false;
	char **mptr = nullptr;
	size_t *msize = nullptr;
	size_t mcap = 0, mlen = 0;
	// popen: what the command gives
	bool from_string = false;
	std::string text;
	bool is_popen = false;
};

std::mutex g_files_lock;
std::set<lfile *> g_files;
lfile *g_stdin = nullptr, *g_stdout = nullptr, *g_stderr = nullptr;

lfile *new_file(int fd, bool r, bool w)
{
	lfile *f = new lfile;
	f->fd = fd;
	f->can_read = r;
	f->can_write = w;
	std::lock_guard<std::mutex> l(g_files_lock);
	g_files.insert(f);
	return f;
}

bool mem_put(lfile *f, const char *p, size_t n)
{
	if (f->mlen + n + 1 > f->mcap) {
		size_t c = std::max<size_t>(f->mcap * 2, 256);
		while (c < f->mlen + n + 1) c *= 2;
		char *q = static_cast<char *>(libc_realloc(*f->mptr, c));
		if (!q) return false;
		*f->mptr = q;
		f->mcap = c;
	}
	memcpy(*f->mptr + f->mlen, p, n);
	f->mlen += n;
	(*f->mptr)[f->mlen] = 0;
	*f->msize = f->mlen;
	return true;
}

int flush_locked(lfile *f)
{
	if (f->wbuf.empty()) return 0;
	if (f->memstream) { mem_put(f, f->wbuf.data(), f->wbuf.size()); f->wbuf.clear(); return 0; }
	size_t at = 0;
	while (at < f->wbuf.size()) {
		const int64_t r = fd_write(f->fd, f->wbuf.data() + at, f->wbuf.size() - at);
		if (r <= 0) { f->err = true; f->wbuf.clear(); return -1; }
		at += size_t(r);
	}
	f->wbuf.clear();
	return 0;
}

size_t put_locked(lfile *f, const char *p, size_t n)
{
	if (!f->can_write) { f->err = true; linux_errno() = L_EBADF; return 0; }
	if (f->memstream) { mem_put(f, p, n); return n; }
	if (!f->rbuf.empty() && f->rpos < f->rbuf.size()) { // reading, then writing: the file position is where reading was
		fd_seek(f->fd, -int64_t(f->rbuf.size() - f->rpos), 1);
	}
	f->rbuf.clear();
	f->rpos = 0;
	f->wbuf.append(p, n);
	if (f->buffering == 2 || f->wbuf.size() >= 8192 || (f->buffering == 1 && memchr(p, '\n', n))) flush_locked(f);
	return n;
}

// a thread cancelled while it waits for a serial line's input ends without the stream's lock, as glibc leaves it: who
// cancelled it closes the stream next (Heighway Pinball's pinprog, whose board stopped answering)
void let_cancel(lfile *f)
{
	if (input_or_cancel(f->fd)) return;
	f->lock.unlock();
	cancel_point();
}
bool fill(lfile *f)
{
	if (f->eof) return false;
	if (f->from_string) {
		if (f->text.empty()) { f->eof = true; return false; }
		f->rbuf.assign(f->text.begin(), f->text.end());
		f->text.clear();
		f->rpos = 0;
		return true;
	}
	if (!f->can_read) { f->err = true; return false; }
	flush_locked(f);
	f->rbuf.resize(16384);
	let_cancel(f);
	const int64_t r = fd_read(f->fd, f->rbuf.data(), f->rbuf.size());
	if (r <= 0) { f->rbuf.clear(); f->rpos = 0; if (r < 0) f->err = true; else f->eof = true; return false; }
	f->rbuf.resize(size_t(r));
	f->rpos = 0;
	return true;
}
int getc_locked(lfile *f)
{
	if (f->rpos >= f->rbuf.size() && !fill(f)) return -1;
	return uint8_t(f->rbuf[f->rpos++]);
}

void close_file(lfile *f)
{
	{
		std::lock_guard<std::mutex> l(g_files_lock);
		g_files.erase(f);
	}
	if (f == g_stdin || f == g_stdout || f == g_stderr) return;
	delete f;
}

int open_flags(const char *mode, bool &r, bool &w)
{
	int flags = 0;
	const bool plus = strchr(mode, '+') != nullptr;
	switch (mode[0]) {
	case 'r': flags = plus ? 2 : 0; r = true; w = plus; break;
	case 'w': flags = (plus ? 2 : 1) | 0x40 | 0x200; w = true; r = plus; break;
	case 'a': flags = (plus ? 2 : 1) | 0x40 | 0x400; w = true; r = plus; break;
	default: return -1;
	}
	if (strchr(mode, 'x')) flags |= 0x80;
	return flags;
}

// a file on a number: a terminal's is written a line at a time, as glibc has it (a board's serial line is one)
lfile *fd_file(int fd, bool r, bool w)
{
	lfile *f = new_file(fd, r, w);
	if (fd_is_tty(fd)) f->buffering = 1;
	return f;
}
lfile *l_fopen(const char *path, const char *mode)
{
	bool r = false, w = false;
	const int flags = open_flags(mode, r, w);
	if (flags < 0) { linux_errno() = L_EINVAL; return nullptr; }
	const int fd = fd_open(path, flags);
	if (fd < 0) return nullptr;
	return fd_file(fd, r, w);
}
lfile *l_fdopen(int fd, const char *mode)
{
	if (!fd_valid(fd)) { linux_errno() = L_EBADF; return nullptr; }
	bool r = false, w = false;
	if (open_flags(mode, r, w) < 0) { linux_errno() = L_EINVAL; return nullptr; }
	return fd_file(fd, r, w);
}
int l_fclose(lfile *f)
{
	int r;
	{
		std::lock_guard<std::recursive_mutex> l(f->lock);
		r = flush_locked(f);
		if (!f->memstream && !f->from_string && f->fd > 2) fd_close(f->fd);
	}
	close_file(f);
	return r;
}
int l_fflush(lfile *f)
{
	if (!f) {
		std::vector<lfile *> all;
		{
			std::lock_guard<std::mutex> l(g_files_lock);
			all.assign(g_files.begin(), g_files.end());
		}
		for (lfile *x : all) { std::lock_guard<std::recursive_mutex> l(x->lock); flush_locked(x); }
		return 0;
	}
	std::lock_guard<std::recursive_mutex> l(f->lock);
	return flush_locked(f);
}
size_t l_fwrite(const void *p, size_t size, size_t n, lfile *f)
{
	if (!size || !n) return 0;
	std::lock_guard<std::recursive_mutex> l(f->lock);
	return put_locked(f, static_cast<const char *>(p), size * n) / size;
}
size_t l_fread(void *p, size_t size, size_t n, lfile *f)
{
	if (!size || !n) return 0;
	std::lock_guard<std::recursive_mutex> l(f->lock);
	const size_t want = size * n;
	size_t got = 0;
	char *out = static_cast<char *>(p);
	while (got < want) {
		if (f->rpos >= f->rbuf.size()) {
			if (want - got >= 16384 && !f->from_string && f->can_read && !f->eof) { // a big read: straight through
				flush_locked(f);
				let_cancel(f);
				const int64_t r = fd_read(f->fd, out + got, want - got);
				if (r <= 0) { if (r < 0) f->err = true; else f->eof = true; break; }
				got += size_t(r);
				continue;
			}
			if (!fill(f)) break;
		}
		const size_t c = std::min(want - got, f->rbuf.size() - f->rpos);
		memcpy(out + got, f->rbuf.data() + f->rpos, c);
		f->rpos += c;
		got += c;
	}
	return got / size;
}
int l_fgetc(lfile *f) { std::lock_guard<std::recursive_mutex> l(f->lock); return getc_locked(f); }
int l_ungetc(int c, lfile *f)
{
	if (c == -1) return -1;
	std::lock_guard<std::recursive_mutex> l(f->lock);
	if (f->rpos > 0) f->rbuf[--f->rpos] = char(c);
	else f->rbuf.insert(f->rbuf.begin(), char(c));
	f->eof = false;
	return uint8_t(c);
}
char *l_fgets(char *s, int n, lfile *f)
{
	if (n <= 0) return nullptr;
	std::lock_guard<std::recursive_mutex> l(f->lock);
	int i = 0;
	while (i < n - 1) {
		const int c = getc_locked(f);
		if (c < 0) break;
		s[i++] = char(c);
		if (c == '\n') break;
	}
	if (!i) return nullptr;
	s[i] = 0;
	return s;
}
int64_t l_getdelim(char **line, size_t *cap, int end, lfile *f)
{
	std::lock_guard<std::recursive_mutex> l(f->lock);
	std::string s;
	for (;;) {
		const int c = getc_locked(f);
		if (c < 0) break;
		s += char(c);
		if (c == end) break;
	}
	if (s.empty()) return -1;
	if (!*line || *cap < s.size() + 1) {
		char *p = static_cast<char *>(libc_realloc(*line, s.size() + 1));
		if (!p) return -1;
		*line = p;
		*cap = s.size() + 1;
	}
	memcpy(*line, s.c_str(), s.size() + 1);
	return int64_t(s.size());
}
int64_t l_getline(char **line, size_t *cap, lfile *f) { return l_getdelim(line, cap, '\n', f); }
int l_fputc(int c, lfile *f) { const char ch = char(c); std::lock_guard<std::recursive_mutex> l(f->lock); return put_locked(f, &ch, 1) ? uint8_t(ch) : -1; }
int l_fputs(const char *s, lfile *f) { std::lock_guard<std::recursive_mutex> l(f->lock); const size_t n = strlen(s); return put_locked(f, s, n) == n ? 1 : -1; }
int l_puts(const char *s)
{
	std::lock_guard<std::recursive_mutex> l(g_stdout->lock);
	put_locked(g_stdout, s, strlen(s));
	put_locked(g_stdout, "\n", 1);
	return 1;
}
int l_putchar(int c) { return l_fputc(c, g_stdout); }
int l_fseek(lfile *f, int64_t off, int whence)
{
	std::lock_guard<std::recursive_mutex> l(f->lock);
	if (f->memstream) return 0;
	flush_locked(f);
	if (whence == 1) off -= int64_t(f->rbuf.size() - f->rpos);
	f->rbuf.clear();
	f->rpos = 0;
	f->eof = false;
	return fd_seek(f->fd, off, whence) < 0 ? -1 : 0;
}
int64_t l_ftell(lfile *f)
{
	std::lock_guard<std::recursive_mutex> l(f->lock);
	if (f->memstream) return int64_t(f->mlen + f->wbuf.size());
	const int64_t at = fd_seek(f->fd, 0, 1);
	if (at < 0) return -1;
	return at - int64_t(f->rbuf.size() - f->rpos) + int64_t(f->wbuf.size());
}
int l_feof(lfile *f) { return f->eof && f->rpos >= f->rbuf.size(); }
int l_ferror(lfile *f) { return f->err; }
void l_clearerr(lfile *f) { f->eof = f->err = false; }
int l_fileno(lfile *f) { return f->fd; }
int l_setvbuf(lfile *f, char *, int mode, size_t) { f->buffering = mode == 2 ? 2 : mode == 1 ? 1 : 0; return 0; }
void l_setbuf(lfile *f, char *b) { f->buffering = b ? 0 : 2; }
void l_setlinebuf(lfile *f) { f->buffering = 1; }   // setvbuf(f, NULL, _IOLBF, 0)
int l_fsetlocking(lfile *, int) { return 1; }
lfile *l_open_memstream(char **ptr, size_t *size)
{
	lfile *f = new_file(-1, false, true);
	f->memstream = true;
	f->mptr = ptr;
	f->msize = size;
	*ptr = nullptr;
	mem_put(f, "", 0);
	return f;
}
int l_mkostemp(char *tmpl, int flags)
{
	const size_t n = strlen(tmpl);
	if (n < 6 || strcmp(tmpl + n - 6, "XXXXXX")) return fail(L_EINVAL);
	static const char cs[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
	for (int tries = 0; tries < 100; tries++) {
		for (size_t i = n - 6; i < n; i++) tmpl[i] = cs[rand() % 62];
		const int fd = fd_open(tmpl, 2 | 0x40 | 0x80 | (flags & ~3));
		if (fd >= 0 || linux_errno() != L_EEXIST) return fd;
	}
	return fail(L_EEXIST);
}
int l_mkstemp(char *tmpl) { return l_mkostemp(tmpl, 0); }

// ---- printf

void f80_from_double(double d, uint8_t *p)
{
	memset(p, 0, 16);
	uint64_t bits;
	memcpy(&bits, &d, 8);
	const bool neg = bits >> 63;
	const int ex = int((bits >> 52) & 0x7ff);
	uint64_t mant = bits & ((1ull << 52) - 1);
	uint16_t se;
	uint64_t m;
	if (ex == 0 && mant == 0) { se = 0; m = 0; }
	else if (ex == 0x7ff) { se = 0x7fff; m = (1ull << 63) | (mant << 11); }
	else if (ex == 0) { // subnormal: normalise
		int e = -1022;
		while (!(mant & (1ull << 52))) { mant <<= 1; e--; }
		se = uint16_t(e + 16383);
		m = mant << 11;
	} else { se = uint16_t(ex - 1023 + 16383); m = (1ull << 63) | (mant << 11); }
	if (neg) se |= 0x8000;
	memcpy(p, &m, 8);
	memcpy(p + 8, &se, 2);
}

std::string wide_to_narrow(const uint32_t *w, int max)
{
	std::string s;
	for (int i = 0; w[i] && (max < 0 || i < max); i++) {
		const uint32_t c = w[i];
		if (c < 0x80) s += char(c);
		else if (c < 0x800) { s += char(0xC0 | (c >> 6)); s += char(0x80 | (c & 0x3f)); }
		else if (c < 0x10000) { s += char(0xE0 | (c >> 12)); s += char(0x80 | ((c >> 6) & 0x3f)); s += char(0x80 | (c & 0x3f)); }
		else { s += char(0xF0 | (c >> 18)); s += char(0x80 | ((c >> 12) & 0x3f)); s += char(0x80 | ((c >> 6) & 0x3f)); s += char(0x80 | (c & 0x3f)); }
	}
	return s;
}

template <typename T> void append_fmt(std::string &out, const std::string &spec, T v)
{
	char buf[512];
	int n = snprintf(buf, sizeof buf, spec.c_str(), v);
	if (n < 0) return;
	if (size_t(n) < sizeof buf) { out.append(buf, size_t(n)); return; }
	std::string big(size_t(n) + 1, '\0');
	snprintf(big.data(), big.size(), spec.c_str(), v);
	out.append(big.data(), size_t(n));
}

int format(std::string &out, const char *fmt, sysv_va *va)
{
	const int saved_errno = linux_errno();
	for (const char *p = fmt; *p; p++) {
		if (*p != '%') { out += *p; continue; }
		const char *start = p++;
		if (*p == '%') { out += '%'; continue; }
		// a positional argument (%1$d): not used by the game's libraries; shown as written
		{
			const char *q = p;
			while (*q >= '0' && *q <= '9') q++;
			if (q != p && *q == '$') { log("[elf] printf: positional %s", start); out.append(start, size_t(q - start + 1)); p = q; continue; }
		}
		std::string flags;
		while (*p && strchr("-+ #0'I", *p)) { if (*p != '\'' && *p != 'I') flags += *p; p++; }
		int width = -1, prec = -1;
		if (*p == '*') { width = int(va_u64(va)); if (width < 0) { flags += '-'; width = -width; } p++; }
		else if (*p >= '0' && *p <= '9') { width = 0; while (*p >= '0' && *p <= '9') width = width * 10 + (*p++ - '0'); }
		if (*p == '.') {
			p++;
			prec = 0;
			if (*p == '*') { prec = int(va_u64(va)); p++; }
			else while (*p >= '0' && *p <= '9') prec = prec * 10 + (*p++ - '0');
		}
		int len = 0; // 1 hh, 2 h, 3 64-bit, 4 L
		for (;;) {
			if (*p == 'h') { len = len == 2 ? 1 : 2; p++; }
			else if (*p == 'l' || *p == 'q' || *p == 'j' || *p == 'z' || *p == 'Z' || *p == 't') { len = 3; p++; }
			else if (*p == 'L') { len = 4; p++; }
			else break;
		}
		char c = *p;
		if (!c) break;
		if (c == 'C') { c = 'c'; len = 3; }
		if (c == 'S') { c = 's'; len = 3; }
		std::string spec = "%" + flags;
		if (width >= 0) spec += std::to_string(width);
		std::string spec_np = spec; // without the precision
		if (prec >= 0) spec += "." + std::to_string(prec);
		switch (c) {
		case 'd': case 'i': {
			const uint64_t v = va_u64(va);
			if (len == 3 || len == 4) append_fmt(out, spec + "lld", (long long)v);
			else if (len == 1) append_fmt(out, spec + "d", int(int8_t(v)));
			else if (len == 2) append_fmt(out, spec + "d", int(int16_t(v)));
			else append_fmt(out, spec + "d", int(int32_t(v)));
			break;
		}
		case 'u': case 'o': case 'x': case 'X': {
			const uint64_t v = va_u64(va);
			const std::string conv(1, c);
			if (len == 3 || len == 4) append_fmt(out, spec + "ll" + conv, (unsigned long long)v);
			else if (len == 1) append_fmt(out, spec + conv, unsigned(uint8_t(v)));
			else if (len == 2) append_fmt(out, spec + conv, unsigned(uint16_t(v)));
			else append_fmt(out, spec + conv, unsigned(uint32_t(v)));
			break;
		}
		case 'c': {
			const uint64_t v = va_u64(va);
			if (len == 3) append_fmt(out, spec_np + "s", wide_to_narrow(reinterpret_cast<const uint32_t *>(&v), 1).c_str());
			else append_fmt(out, spec_np + "c", int(uint8_t(v)));
			break;
		}
		case 's': {
			const void *v = reinterpret_cast<const void *>(va_u64(va));
			if (!v) append_fmt(out, spec_np + "s", prec >= 0 && prec < 6 ? "" : "(null)");
			else if (len == 3) append_fmt(out, spec_np + "s", wide_to_narrow(static_cast<const uint32_t *>(v), prec).c_str());
			else append_fmt(out, spec + "s", static_cast<const char *>(v));
			break;
		}
		case 'p': {
			const uint64_t v = va_u64(va);
			char b[32];
			if (v) snprintf(b, sizeof b, "0x%llx", (unsigned long long)v);
			else strcpy(b, "(nil)");
			append_fmt(out, spec_np + "s", b);
			break;
		}
		case 'm': append_fmt(out, spec + "s", strerror_text(saved_errno)); break;
		case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A': {
			const double v = len == 4 ? va_f80(va) : va_f64(va);
			append_fmt(out, spec + std::string(1, c), v);
			break;
		}
		case 'n': {
			void *ptr = reinterpret_cast<void *>(va_u64(va));
			const int64_t n = int64_t(out.size());
			if (len == 3) *static_cast<int64_t *>(ptr) = n;
			else if (len == 2) *static_cast<int16_t *>(ptr) = int16_t(n);
			else if (len == 1) *static_cast<int8_t *>(ptr) = int8_t(n);
			else *static_cast<int32_t *>(ptr) = int32_t(n);
			break;
		}
		default:
			out.append(start, size_t(p - start + 1));
		}
	}
	return int(out.size());
}

int l_vsnprintf(char *buf, size_t n, const char *fmt, sysv_va *va_in)
{
	sysv_va va = *va_in;
	std::string s;
	format(s, fmt, &va);
	if (n) { const size_t c = std::min(n - 1, s.size()); memcpy(buf, s.data(), c); buf[c] = 0; }
	return int(s.size());
}
int l_snprintf(char *buf, size_t n, const char *fmt, sysv_va *va) { return l_vsnprintf(buf, n, fmt, va); }
int l_sprintf(char *buf, const char *fmt, sysv_va *va) { return l_vsnprintf(buf, SIZE_MAX, fmt, va); }
int l_vsprintf(char *buf, const char *fmt, sysv_va *va) { return l_vsnprintf(buf, SIZE_MAX, fmt, va); }
int l_sprintf_chk(char *buf, int, size_t slen, const char *fmt, sysv_va *va)
{
	sysv_va v = *va;
	std::string s;
	format(s, fmt, &v);
	if (s.size() >= slen) fatal("[elf] __sprintf_chk: %zu characters into %zu", s.size(), slen);
	memcpy(buf, s.c_str(), s.size() + 1);
	return int(s.size());
}
int l_vasprintf(char **out, const char *fmt, sysv_va *va_in)
{
	sysv_va va = *va_in;
	std::string s;
	format(s, fmt, &va);
	*out = dup_string(s.data(), s.size());
	return *out ? int(s.size()) : -1;
}
int l_asprintf(char **out, const char *fmt, sysv_va *va) { return l_vasprintf(out, fmt, va); }
int l_vfprintf(lfile *f, const char *fmt, sysv_va *va_in)
{
	sysv_va va = *va_in;
	std::string s;
	format(s, fmt, &va);
	std::lock_guard<std::recursive_mutex> l(f->lock);
	put_locked(f, s.data(), s.size());
	return int(s.size());
}
int l_fprintf(lfile *f, const char *fmt, sysv_va *va) { return l_vfprintf(f, fmt, va); }
int l_printf(const char *fmt, sysv_va *va) { return l_vfprintf(g_stdout, fmt, va); }
// glibc's fortified forms (-D_FORTIFY_SOURCE): a flag, and the room there is
int l_vsprintf_chk(char *buf, int flag, size_t slen, const char *fmt, sysv_va *va) { return l_sprintf_chk(buf, flag, slen, fmt, va); }
int l_snprintf_chk(char *buf, size_t n, int, size_t slen, const char *fmt, sysv_va *va)
{
	if (n > slen) fatal("[elf] __snprintf_chk: %zu characters into %zu", n, slen);
	return l_vsnprintf(buf, n, fmt, va);
}
int l_vsnprintf_chk(char *buf, size_t n, int, size_t slen, const char *fmt, sysv_va *va)
{
	if (n > slen) fatal("[elf] __vsnprintf_chk: %zu characters into %zu", n, slen);
	return l_vsnprintf(buf, n, fmt, va);
}
int l_vasprintf_chk(char **out, int, const char *fmt, sysv_va *va) { return l_vasprintf(out, fmt, va); }
int l_vprintf(const char *fmt, sysv_va *va) { return l_vfprintf(g_stdout, fmt, va); }
// a program's own conversions (GStreamer 0.10's, for its debug lines): taken, and never asked for - no line of
// theirs is printed, as its debugging is off
int l_register_printf(int, void *, void *) { return 0; }
int l_vfprintf_chk(lfile *f, int, const char *fmt, sysv_va *va) { return l_vfprintf(f, fmt, va); }
int l_printf_chk(int, const char *fmt, sysv_va *va) { return l_vfprintf(g_stdout, fmt, va); }
size_t l_fread_chk(void *p, size_t room, size_t size, size_t n, lfile *f)
{
	if (size && n > room / size) fatal("[elf] __fread_chk: %zu x %zu bytes into %zu", n, size, room);
	return l_fread(p, size, n, f);
}
void l_syslog_chk(int pri, int, const char *fmt, sysv_va *va)
{
	sysv_va v = *va;
	std::string s;
	format(s, fmt, &v);
	log("[syslog %d] %s", pri, s.c_str());
}
void l_perror(const char *s)
{
	std::string m = s && *s ? std::string(s) + ": " : std::string();
	m += strerror_text(linux_errno());
	m += "\n";
	std::lock_guard<std::recursive_mutex> l(g_stderr->lock);
	put_locked(g_stderr, m.data(), m.size());
}

// ---- scanf

struct source {
	const char *s = nullptr; // a string, or
	lfile *f = nullptr;      // a file
	int count = 0;
	int get()
	{
		int c;
		if (s) c = *s ? uint8_t(*s++) : -1;
		else c = getc_locked(f);
		if (c >= 0) count++;
		return c;
	}
	void unget(int c)
	{
		if (c < 0) return;
		count--;
		if (s) s--;
		else l_ungetc(c, f);
	}
};

bool in_set(const std::string &set, bool neg, int c)
{
	const bool hit = set.find(char(c)) != std::string::npos;
	return hit != neg;
}

int scan(source &src, const char *fmt, sysv_va *va)
{
	int assigned = 0;
	bool any_input = false;
	for (const char *p = fmt; *p; p++) {
		if (isspace(uint8_t(*p))) {
			int c;
			while ((c = src.get()) >= 0 && isspace(c)) {}
			src.unget(c);
			continue;
		}
		if (*p != '%') {
			const int c = src.get();
			if (c != uint8_t(*p)) { src.unget(c); return c < 0 && !any_input ? -1 : assigned; }
			any_input = true;
			continue;
		}
		p++;
		if (*p == '%') {
			int c;
			while ((c = src.get()) >= 0 && isspace(c)) {}
			if (c != '%') { src.unget(c); return assigned; }
			continue;
		}
		bool suppress = false;
		if (*p == '*') { suppress = true; p++; }
		int width = 0;
		while (*p >= '0' && *p <= '9') width = width * 10 + (*p++ - '0');
		int len = 0;
		for (;;) {
			if (*p == 'h') { len = len == 2 ? 1 : 2; p++; }
			else if (*p == 'l') { len = len == 3 ? 5 : 3; p++; }
			else if (*p == 'q' || *p == 'j' || *p == 'z' || *p == 't') { len = 5; p++; }
			else if (*p == 'L') { len = 4; p++; }
			else break;
		}
		const char conv = *p;
		if (!conv) break;
		if (conv == 'n') {
			if (!suppress) {
				void *ptr = reinterpret_cast<void *>(va_u64(va));
				if (len >= 3) *static_cast<int64_t *>(ptr) = src.count;
				else *static_cast<int32_t *>(ptr) = src.count;
			}
			continue;
		}
		if (conv != 'c' && conv != '[') {
			int c;
			while ((c = src.get()) >= 0 && isspace(c)) {}
			if (c < 0) return !any_input && assigned == 0 ? -1 : assigned;
			src.unget(c);
		}
		if (conv == 'c') {
			const int w = width ? width : 1;
			char *out = suppress ? nullptr : reinterpret_cast<char *>(va_u64(va));
			for (int i = 0; i < w; i++) {
				const int c = src.get();
				if (c < 0) return assigned ? assigned : -1;
				if (out) out[i] = char(c);
			}
			any_input = true;
			if (out) assigned++;
			continue;
		}
		if (conv == 's' || conv == '[') {
			std::string set;
			bool neg = false;
			if (conv == '[') {
				p++;
				if (*p == '^') { neg = true; p++; }
				if (*p == ']') { set += ']'; p++; }
				while (*p && *p != ']') {
					if (p[1] == '-' && p[2] && p[2] != ']') { for (int ch = uint8_t(p[0]); ch <= uint8_t(p[2]); ch++) set += char(ch); p += 3; }
					else set += *p++;
				}
			}
			char *out = suppress ? nullptr : reinterpret_cast<char *>(va_u64(va));
			int n = 0, c;
			while ((!width || n < width) && (c = src.get()) >= 0) {
				const bool ok = conv == 's' ? !isspace(c) : in_set(set, neg, c);
				if (!ok) { src.unget(c); break; }
				if (out) out[n] = char(c);
				n++;
			}
			if (!n) return assigned;
			if (out) { out[n] = 0; assigned++; }
			any_input = true;
			continue;
		}
		// numbers
		std::string num;
		const int maxw = width ? width : 4096;
		int c = src.get();
		auto take = [&]() { num += char(c); c = src.get(); };
		const bool is_float = strchr("eEfFgGaA", conv) != nullptr;
		if ((c == '+' || c == '-') && int(num.size()) < maxw) take();
		if (is_float) {
			if (c == 'i' || c == 'I' || c == 'n' || c == 'N') {
				while (c >= 0 && isalpha(c) && int(num.size()) < maxw) take();
			} else {
				while (c >= 0 && isdigit(c) && int(num.size()) < maxw) take();
				if (c == '.' && int(num.size()) < maxw) { take(); while (c >= 0 && isdigit(c) && int(num.size()) < maxw) take(); }
				if ((c == 'e' || c == 'E') && int(num.size()) < maxw) {
					take();
					if ((c == '+' || c == '-') && int(num.size()) < maxw) take();
					while (c >= 0 && isdigit(c) && int(num.size()) < maxw) take();
				}
			}
		} else {
			int base = conv == 'o' ? 8 : (conv == 'x' || conv == 'X' || conv == 'p') ? 16 : conv == 'i' ? 0 : 10;
			if ((base == 16 || base == 0) && c == '0' && int(num.size()) < maxw) {
				take();
				if ((c == 'x' || c == 'X') && int(num.size()) < maxw) { take(); base = 16; }
				else if (base == 0) base = 8;
			}
			if (base == 0) base = 10;
			auto digit = [&](int ch) {
				if (ch < 0) return false;
				if (base == 16) return isxdigit(ch) != 0;
				if (base == 8) return ch >= '0' && ch <= '7';
				return isdigit(ch) != 0;
			};
			while (digit(c) && int(num.size()) < maxw) take();
		}
		src.unget(c);
		if (num.empty() || num == "+" || num == "-") return assigned;
		any_input = true;
		if (suppress) continue;
		void *ptr = reinterpret_cast<void *>(va_u64(va));
		if (is_float) {
			const double v = strtod(num.c_str(), nullptr);
			if (len == 4) f80_from_double(v, static_cast<uint8_t *>(ptr));
			else if (len == 3) *static_cast<double *>(ptr) = v;
			else *static_cast<float *>(ptr) = float(v);
		} else {
			const int base = conv == 'o' ? 8 : (conv == 'x' || conv == 'X' || conv == 'p') ? 16 : conv == 'i' ? 0 : 10;
			const uint64_t v = (conv == 'd' || conv == 'i') ? uint64_t(_strtoi64(num.c_str(), nullptr, base)) : _strtoui64(num.c_str(), nullptr, base);
			if (conv == 'p' || len >= 3) *static_cast<uint64_t *>(ptr) = v;
			else if (len == 2) *static_cast<uint16_t *>(ptr) = uint16_t(v);
			else if (len == 1) *static_cast<uint8_t *>(ptr) = uint8_t(v);
			else *static_cast<uint32_t *>(ptr) = uint32_t(v);
		}
		assigned++;
	}
	return assigned;
}

int l_vsscanf(const char *s, const char *fmt, sysv_va *va_in) { sysv_va va = *va_in; source src; src.s = s; return scan(src, fmt, &va); }
int l_sscanf(const char *s, const char *fmt, sysv_va *va) { return l_vsscanf(s, fmt, va); }
int l_vfscanf(lfile *f, const char *fmt, sysv_va *va_in)
{
	std::lock_guard<std::recursive_mutex> l(f->lock);
	sysv_va va = *va_in;
	source src;
	src.f = f;
	return scan(src, fmt, &va);
}
int l_fscanf(lfile *f, const char *fmt, sysv_va *va_in)
{
	sysv_va va = *va_in;
	std::lock_guard<std::recursive_mutex> l(f->lock);
	source src;
	src.f = f;
	return scan(src, fmt, &va);
}

// ---- the shell: never run here

// the game's own commands, done here; true when the command is one of them
bool shell_command(const char *cmd, std::string &output)
{
	const std::string c = cmd;
	if (c.find("amixer") != std::string::npos) {
		const size_t at = c.find(" PCM ");
		if (at != std::string::npos) {
			const int v = atoi(c.c_str() + at + 5);
			if (v >= 0 && v <= 100) { g_master_volume = v; log("[elf] volume %d%%", v); }
		}
		output = "Simple mixer control 'PCM',0\n";
		return true;
	}
	// date +FORMAT: reading the clock (Pinball Brothers' "/usr/bin/date +"%-y %-m %-d %H %M""); setting it is not done
	{
		const size_t name = c.find("date");
		const bool is_date = name != std::string::npos && (name == 0 || c[name - 1] == '/' || c[name - 1] == ' ') &&
			(name + 4 == c.size() || c[name + 4] == ' ');
		if (is_date && c.find(" -s") == std::string::npos && c.find("--set") == std::string::npos) {
			const size_t plus = c.find(" +", name);
			std::string fmt = plus == std::string::npos ? "%a %b %d %H:%M:%S %Z %Y" : c.substr(plus + 2);
			if (fmt.size() >= 2 && (fmt[0] == '"' || fmt[0] == '\'') && fmt.back() == fmt[0]) fmt = fmt.substr(1, fmt.size() - 2);
			const time_t now = time(nullptr);
			tm t {};
			localtime_s(&t, &now);
			std::string out;
			for (size_t i = 0; i < fmt.size(); i++) {
				if (fmt[i] != '%' || i + 1 == fmt.size()) { out += fmt[i]; continue; }
				const bool unpadded = fmt[i + 1] == '-' && i + 2 < fmt.size();
				const char conv = fmt[i + (unpadded ? 2 : 1)];
				i += unpadded ? 2 : 1;
				if (conv == '%') { out += '%'; continue; }
				if (conv == 'n') { out += '\n'; continue; }
				char spec[3] = { '%', conv, 0 }, buf[64] = {};
				if (!strftime(buf, sizeof buf, spec, &t)) continue;
				const char *b = buf;
				if (unpadded) while ((*b == '0' || *b == ' ') && b[1]) b++;
				out += b;
			}
			output = out + "\n";
			return true;
		}
	}
	return false;
}

int l_system(const char *cmd)
{
	if (!cmd) return 1;
	log("[elf] system: %s", cmd);
	std::string out;
	shell_command(cmd, out);
	return 0;
}
lfile *l_popen(const char *cmd, const char *mode)
{
	log("[elf] popen (%s): %s", mode, cmd);
	std::string out;
	shell_command(cmd, out);
	lfile *f = new_file(-1, mode[0] == 'r', mode[0] == 'w');
	f->is_popen = true;
	if (mode[0] == 'r') { f->from_string = true; f->text = out; }
	else { f->fd = fd_open("/dev/null", 1); }
	return f;
}
int l_pclose(lfile *f) { l_fclose(f); return 0; }

uint32_t l_getwc(lfile *f) { const int c = l_fgetc(f); return c < 0 ? 0xffffffffu : uint32_t(c); }
uint32_t l_putwc(uint32_t c, lfile *f) { char b[4]; const std::string s = wide_to_narrow(&c, 1); (void)b; return l_fputs(s.c_str(), f) >= 0 ? c : 0xffffffffu; }
uint32_t l_ungetwc(uint32_t c, lfile *f) { return c < 256 && l_ungetc(int(c), f) >= 0 ? c : 0xffffffffu; }

} // namespace

void flush_all_files() { l_fflush(nullptr); }

void register_stdio()
{
	g_stdin = new_file(0, true, false);
	g_stdout = new_file(1, false, true);
	g_stdout->buffering = 2;
	g_stderr = new_file(2, false, true);
	g_stderr->buffering = 2;
	static lfile *in = g_stdin, *out = g_stdout, *err = g_stderr;
	static const data_entry data[] = { { "stdin", &in, 8 }, { "stdout", &out, 8 }, { "stderr", &err, 8 } };
	provide_data("libc.so.6", data, 3);
#define S(n, f, sig) { n, reinterpret_cast<void *>(&f), sig }
	static const fn_entry fns[] = {
		S("fopen64", l_fopen, "p:pp"),
		S("fopen", l_fopen, "p:pp"),
		S("fdopen", l_fdopen, "p:ip"),
		S("fclose", l_fclose, "i:p"),
		S("fflush", l_fflush, "i:p"),
		S("fwrite", l_fwrite, "i:piip"),
		S("fread", l_fread, "i:piip"),
		S("fgetc", l_fgetc, "i:p"),
		S("getc", l_fgetc, "i:p"),
		S("_IO_getc", l_fgetc, "i:p"),
		S("getc_unlocked", l_fgetc, "i:p"),
		S("ungetc", l_ungetc, "i:ip"),
		S("fgets", l_fgets, "p:pip"),
		S("getline", l_getline, "i:ppp"),
		S("__getdelim", l_getdelim, "i:ppip"),
		S("fputc", l_fputc, "i:ip"),
		S("putc", l_fputc, "i:ip"),
		S("_IO_putc", l_fputc, "i:ip"),
		S("fputs", l_fputs, "i:pp"),
		S("puts", l_puts, "i:p"),
		S("putchar", l_putchar, "i:i"),
		S("fseek", l_fseek, "i:pii"),
		S("fseeko64", l_fseek, "i:pii"),
		S("fseeko", l_fseek, "i:pii"),
		S("ftell", l_ftell, "i:p"),
		S("ftello64", l_ftell, "i:p"),
		S("ftello", l_ftell, "i:p"),
		S("feof", l_feof, "i:p"),
		S("ferror", l_ferror, "i:p"),
		S("clearerr", l_clearerr, "v:p"),
		S("fileno", l_fileno, "i:p"),
		S("setvbuf", l_setvbuf, "i:ppii"),
		S("setbuf", l_setbuf, "v:pp"),
		S("setlinebuf", l_setlinebuf, "v:p"),
		S("__fsetlocking", l_fsetlocking, "i:pi"),
		S("open_memstream", l_open_memstream, "p:pp"),
		S("mkstemp64", l_mkstemp, "i:p"),
		S("mkstemp", l_mkstemp, "i:p"),
		S("mkostemp64", l_mkostemp, "i:pi"),
		S("mkostemp", l_mkostemp, "i:pi"),
		S("vsnprintf", l_vsnprintf, "i:pipp"),
		S("vsprintf", l_vsprintf, "i:ppp"),
		S("snprintf", l_snprintf, "i:pip."),
		S("sprintf", l_sprintf, "i:pp."),
		S("__sprintf_chk", l_sprintf_chk, "i:piip."),
		S("__vsprintf_chk", l_vsprintf_chk, "i:piipp"),
		S("__snprintf_chk", l_snprintf_chk, "i:piiip."),
		S("__vsnprintf_chk", l_vsnprintf_chk, "i:piiipp"),
		S("__fprintf_chk", l_vfprintf_chk, "i:pip."),
		S("__vfprintf_chk", l_vfprintf_chk, "i:pipp"),
		S("__printf_chk", l_printf_chk, "i:ip."),
		S("__fread_chk", l_fread_chk, "i:piiip"),
		S("__vasprintf_chk", l_vasprintf_chk, "i:pipp"),
		S("__asprintf_chk", l_vasprintf_chk, "i:pip."),
		S("vasprintf", l_vasprintf, "i:ppp"),
		S("asprintf", l_asprintf, "i:pp."),
		S("vfprintf", l_vfprintf, "i:ppp"),
		S("fprintf", l_fprintf, "i:pp."),
		S("printf", l_printf, "i:p."),
		S("vprintf", l_vprintf, "i:pp"),
		S("register_printf_specifier", l_register_printf, "i:ipp"),
		S("register_printf_function", l_register_printf, "i:ipp"),
		S("__syslog_chk", l_syslog_chk, "v:iip."),
		S("__vsyslog_chk", l_syslog_chk, "v:iipp"),
		S("perror", l_perror, "v:p"),
		S("vsscanf", l_vsscanf, "i:ppp"),
		S("sscanf", l_sscanf, "i:pp."),
		S("__isoc99_vsscanf", l_vsscanf, "i:ppp"),
		S("__isoc99_sscanf", l_sscanf, "i:pp."),
		S("__isoc99_vfscanf", l_vfscanf, "i:ppp"),
		S("vfscanf", l_vfscanf, "i:ppp"),
		S("fscanf", l_fscanf, "i:pp."),
		S("__isoc99_fscanf", l_fscanf, "i:pp."),
		S("__isoc23_vsscanf", l_vsscanf, "i:ppp"),   // C23's: "0b" in %i too
		S("__isoc23_sscanf", l_sscanf, "i:pp."),
		S("__isoc23_vfscanf", l_vfscanf, "i:ppp"),
		S("__isoc23_fscanf", l_fscanf, "i:pp."),
		S("system", l_system, "i:p"),
		S("popen", l_popen, "p:pp"),
		S("pclose", l_pclose, "i:p"),
		S("getwc", l_getwc, "i:p"),
		S("putwc", l_putwc, "i:ip"),
		S("ungetwc", l_ungetwc, "i:ip"),
	};
#undef S
	provide("libc.so.6", fns, sizeof fns / sizeof fns[0]);
}

void register_io()
{
	register_files();
	register_stdio();
}

} // namespace elf_host
