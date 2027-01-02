// license:BSD-3-Clause

// VPMU's ELF host - the program's files: its paths over the game's folders, file descriptors, folders, sockets,
// pipes, waiting on them (select, poll) and memory mappings.
//
// Paths: the program sees the machine's tree. Reads come from the root (the game's files, never written), or from
// the upper folder when the program has written that file; writes always go to the upper folder (a copy first when
// the program changes a file of the root). A map gives a whole Linux folder a host folder of its own (the game's
// settings). /dev and /proc hold only what the host gives: null, zero, urandom and a few lines of /proc.
// fds 1 and 2 go to the log, a line at a time.

#include "elf_host.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include "../../spooky/host/spooky_zip_fs.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "ws2_32.lib")

namespace elf_host {

char *dup_string(const char *s, size_t n);
void *libc_malloc(size_t n);
void libc_free(void *p);

namespace {

// ---- paths

std::mutex g_fs_lock;
std::string g_root, g_upper;
std::vector<std::pair<std::string, std::string>> g_maps; // linux prefix (no trailing /) -> host folder
std::string g_cwd = "/";

std::wstring wide(const std::string &s)
{
	std::wstring w(s.size() + 1, L'\0');
	const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), int(w.size()));
	w.resize(n > 0 ? size_t(n - 1) : 0);
	return w;
}
std::string narrow(const wchar_t *w)
{
	char buf[1024];
	const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, sizeof buf, nullptr, nullptr);
	return n > 0 ? std::string(buf, size_t(n - 1)) : std::string();
}

// A file call that took long, in the log: a game's rules run on one thread (Pth's), so that what waits for the disk
// stops them all. VPMU_ELF_SLOW_MS=n: from n ms (100; 0 = never)
struct slow_call {
	const char *what;
	const std::string &path;
	bool disk = true;   // not a pipe, which waits for its other end
	uint64_t t0 = now_ns_monotonic();
	~slow_call()
	{
		static const int from = [] { const char *e = getenv("VPMU_ELF_SLOW_MS"); return e && *e ? atoi(e) : 100; }();
		static std::atomic<int> left{ 500 };
		const uint64_t ms = (now_ns_monotonic() - t0) / 1000000;
		if (disk && from > 0 && ms >= uint64_t(from) && left-- > 0) {
			const DWORD e = GetLastError();
			log("[elf] slow: %s %s took %llu ms (thread %lu)", what, path.c_str(), (unsigned long long)ms, GetCurrentThreadId());
			SetLastError(e);
		}
	}
};

std::string normalize(const std::string &p)
{
	std::string full = !p.empty() && p[0] == '/' ? p : g_cwd + "/" + p;
	std::vector<std::string> parts;
	size_t i = 0;
	while (i <= full.size()) {
		size_t j = full.find('/', i);
		if (j == std::string::npos) j = full.size();
		const std::string part = full.substr(i, j - i);
		if (part == "..") { if (!parts.empty()) parts.pop_back(); }
		else if (!part.empty() && part != ".") parts.push_back(part);
		i = j + 1;
	}
	std::string r;
	for (auto &s : parts) r += "/" + s;
	return r.empty() ? "/" : r;
}

// The root in the set's zip: a root path that runs through a .zip file (<set>.zip/game/root) is that zip's tree,
// each file read where it lies in the zip (the ROM builder stores every file as it is: spooky_zip_fs.h). A host
// path into it is the zip's own path, then the file's below the zip's top, as the Spooky host has it.
std::unique_ptr<spooky_zip::index> g_zip;
std::string g_zip_path;   // the zip, '/' between parts, as paths into it begin

// the zip's file or folder for a host path; nullptr when the zip has none. into: whether the path is into the zip
const spooky_zip::entry *zipped(const std::string &h, bool &into)
{
	const size_t n = g_zip_path.size();
	into = g_zip && h.size() >= n && !_strnicmp(h.c_str(), g_zip_path.c_str(), n) && (h.size() == n || h[n] == '/');
	return into ? g_zip->find(wide(h.size() > n ? h.substr(n + 1) : std::string())) : nullptr;
}

bool host_exists(const std::string &h)
{
	bool into;
	const spooky_zip::entry *z = zipped(h, into);
	return into ? z != nullptr : GetFileAttributesW(wide(h).c_str()) != INVALID_FILE_ATTRIBUTES;
}

// a host file's contents (in the zip or not) into a new file (to): the first write of a file of the root's
bool copy_host(const std::string &from, const std::string &to)
{
	bool into;
	const spooky_zip::entry *z = zipped(from, into);
	if (!into) return CopyFileW(wide(from).c_str(), wide(to).c_str(), TRUE) != 0;
	if (!z || z->dir) return false;
	HANDLE out = CreateFileW(wide(to).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (out == INVALID_HANDLE_VALUE) return false;
	std::vector<uint8_t> buf(1 << 20);
	uint64_t at = 0;
	bool ok = true;
	while (ok && at < z->size) {
		DWORD got = 0, put = 0;
		ok = g_zip->read(*z, at, buf.data(), DWORD(buf.size()), got) && got && WriteFile(out, buf.data(), got, &put, nullptr) && put == got;
		at += got;
	}
	CloseHandle(out);
	if (!ok) DeleteFileW(wide(to).c_str());
	return ok;
}

// a map's host path for a Linux path, or empty
std::string mapped(const std::string &n)
{
	size_t best = 0;
	std::string r;
	for (auto &[pre, host] : g_maps) {
		if (pre.size() > best && (n == pre || (n.size() > pre.size() && !n.compare(0, pre.size(), pre) && n[pre.size()] == '/'))) {
			best = pre.size();
			r = host + n.substr(pre.size());
		}
	}
	return r;
}

// VPMU_ELF_TRACE_PATHS=1: each path of the root the program reaches, once ("[path] /usr/lib/x"): what a set must hold
void trace_path(const std::string &n)
{
	static const bool on = getenv("VPMU_ELF_TRACE_PATHS") && !strcmp(getenv("VPMU_ELF_TRACE_PATHS"), "1");
	if (!on) return;
	static std::mutex mu;
	static std::set<std::string> seen;
	std::lock_guard<std::mutex> l(mu);
	if (seen.insert(n).second && host_exists(g_root + n)) log("[path] %s", n.c_str());
}

std::string read_path(const std::string &n)
{
	const std::string m = mapped(n);
	if (!m.empty()) return m;
	if (!g_upper.empty() && host_exists(g_upper + n)) return g_upper + n;
	trace_path(n);
	return g_root + n;
}

void make_dirs(const std::string &host_dir)
{
	std::string acc;
	for (size_t i = 0; i < host_dir.size(); i++) {
		acc += host_dir[i];
		if ((host_dir[i] == '/' || host_dir[i] == '\\') && acc.size() > 3) CreateDirectoryW(wide(acc).c_str(), nullptr);
	}
	CreateDirectoryW(wide(host_dir).c_str(), nullptr);
}

std::string write_path(const std::string &n, bool keep_contents)
{
	const std::string m = mapped(n);
	if (!m.empty()) return m;
	if (g_upper.empty()) return g_root + n;
	const std::string up = g_upper + n;
	if (!host_exists(up)) {
		make_dirs(up.substr(0, up.rfind('/')));
		const std::string low = g_root + n;
		if (keep_contents && host_exists(low)) copy_host(low, up);
	}
	return up;
}

// ---- file descriptors

enum class kind { file, dir, sock, pipe_r, pipe_w, null, zero, random, out, mem, dsp, zip, device };

struct fd_entry {
	kind k = kind::null;
	HANDLE h = INVALID_HANDLE_VALUE;
	SOCKET s = INVALID_SOCKET;
	int flags = 0;
	int fdflags = 0;
	std::string path;       // the Linux path
	std::string host;       // its host path
	std::string line;       // out: the line so far
	int out_fd = 0;
	std::string mem;        // mem: a file of the host's (/proc)
	size_t mem_pos = 0;
	bool listening = false;
	std::shared_ptr<dsp_device> dsp;   // dsp: the sound device (elf_dsp.cpp)
	std::shared_ptr<fd_device> dev;    // device: what its reads and writes go to (elf_epoll.cpp)
	const spooky_zip::entry *z = nullptr;   // zip: its file in the root's zip (h: a handle of its own on the zip)
	uint64_t z_pos = 0;
	bool tty = false;           // sock: a serial line to a board (serial_open): termios answers for it
	uint8_t termios[60] = {};   // tty: glibc's struct termios as the program last set it
};

void (*g_fd_told)(int fd, fd_use what) = nullptr;   // elf_epoll.cpp's, for a program that waits with epoll
void fd_used(int fd, fd_use what) { if (g_fd_told) g_fd_told(fd, what); }

std::mutex g_fd_lock;
std::map<int, std::shared_ptr<fd_entry>> g_fds;

int new_fd(std::shared_ptr<fd_entry> e, int from = 3)
{
	std::lock_guard<std::mutex> l(g_fd_lock);
	int fd = from;
	while (g_fds.count(fd)) fd++;
	g_fds[fd] = std::move(e);
	return fd;
}
std::shared_ptr<fd_entry> get_fd(int fd)
{
	std::lock_guard<std::mutex> l(g_fd_lock);
	auto it = g_fds.find(fd);
	return it == g_fds.end() ? nullptr : it->second;
}

void init_fds()
{
	auto in = std::make_shared<fd_entry>();
	in->k = kind::null;
	g_fds[0] = in;
	for (int fd : { 1, 2 }) {
		auto o = std::make_shared<fd_entry>();
		o->k = kind::out;
		o->out_fd = fd;
		o->flags = 1;
		g_fds[fd] = o;
	}
}

void out_write(fd_entry &e, const char *p, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (p[i] == '\n') { log("[%d] %s", e.out_fd, e.line.c_str()); e.line.clear(); }
		else if (p[i] != '\r') e.line += p[i];
	}
	if (e.line.size() > 4000) { log("[%d] %s", e.out_fd, e.line.c_str()); e.line.clear(); }
}

int err_last() { return fail(errno_from_windows(GetLastError())); }
int wsa_to_linux(int code)
{
	switch (code) {
	case WSAEWOULDBLOCK: return L_EAGAIN;
	case WSAEINPROGRESS: return L_EINPROGRESS;
	case WSAECONNREFUSED: return L_ECONNREFUSED;
	case WSAECONNRESET: return L_ECONNRESET;
	case WSAECONNABORTED: return L_ECONNABORTED;
	case WSAETIMEDOUT: return L_ETIMEDOUT;
	case WSAEADDRINUSE: return L_EADDRINUSE;
	case WSAEADDRNOTAVAIL: return L_EADDRNOTAVAIL;
	case WSAENOTCONN: return L_ENOTCONN;
	case WSAEISCONN: return L_EISCONN;
	case WSAENETUNREACH: return L_ENETUNREACH;
	case WSAEHOSTUNREACH: return L_EHOSTUNREACH;
	case WSAEAFNOSUPPORT: return L_EAFNOSUPPORT;
	case WSAEINVAL: return L_EINVAL;
	case WSAENOTSOCK: return L_ENOTSOCK;
	case WSAEALREADY: return L_EALREADY;
	case WSAEMSGSIZE: return L_EMSGSIZE;
	default: return L_EIO;
	}
}
int err_wsa() { return fail(wsa_to_linux(WSAGetLastError())); }

std::string g_program_path = "/opt/pinterface";

// what /proc gives
bool proc_file(const std::string &n, std::string &out)
{
	if (n == "/proc/self/exe") { out = g_program_path; return true; }
	if (n == "/proc/cpuinfo") {
		for (int i = 0; i < cpu_count(); i++)
			out += "processor\t: " + std::to_string(i) + "\nvendor_id\t: GenuineIntel\nmodel name\t: x86-64\nflags\t\t: fpu sse sse2 ssse3 sse4_1 sse4_2 avx avx2\n\n";
		return true;
	}
	if (n == "/proc/meminfo") {
		MEMORYSTATUSEX ms = { sizeof ms };
		GlobalMemoryStatusEx(&ms);
		out = "MemTotal: " + std::to_string(ms.ullTotalPhys >> 10) + " kB\nMemFree: " + std::to_string(ms.ullAvailPhys >> 10)
			+ " kB\nMemAvailable: " + std::to_string(ms.ullAvailPhys >> 10) + " kB\n";
		return true;
	}
	if (n == "/proc/self/maps" || n == "/proc/self/status" || n == "/proc/mounts" || n == "/proc/self/mountinfo"
		|| n == "/proc/self/cmdline" || n == "/proc/stat" || n == "/proc/uptime") {
		out = "";
		if (n == "/proc/uptime") out = std::to_string(GetTickCount64() / 1000) + ".00 0.00\n";
		return true;
	}
	return false;
}

// ---- Linux's stat, from Windows' file information

struct lstat_t {
	uint64_t dev, ino, nlink;
	uint32_t mode, uid, gid, pad0;
	uint64_t rdev;
	int64_t size, blksize, blocks;
	int64_t atime, atime_ns, mtime, mtime_ns, ctime, ctime_ns;
	int64_t reserved[3];
};
static_assert(sizeof(lstat_t) == 144, "struct stat");

void ft_to(const FILETIME &f, int64_t &sec, int64_t &ns)
{
	const uint64_t t = (uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime;
	const int64_t u = int64_t(t) - 116444736000000000ll;
	sec = u / 10000000;
	ns = (u % 10000000) * 100;
}

void fill_stat(lstat_t *st, DWORD attr, uint64_t size, const FILETIME &a, const FILETIME &m, const FILETIME &c, uint64_t ino)
{
	memset(st, 0, sizeof *st);
	st->dev = 0x801;
	st->ino = ino ? ino : 1;
	st->nlink = 1;
	const bool dir = attr & FILE_ATTRIBUTE_DIRECTORY;
	st->mode = dir ? (0040000 | 0755) : (0100000 | ((attr & FILE_ATTRIBUTE_READONLY) ? 0555 : 0755));
	st->size = dir ? 4096 : int64_t(size);
	st->blksize = 4096;
	st->blocks = (st->size + 511) / 512;
	ft_to(a, st->atime, st->atime_ns);
	ft_to(m, st->mtime, st->mtime_ns);
	ft_to(c, st->ctime, st->ctime_ns);
}

void fill_char_dev(lstat_t *st, uint32_t rdev)
{
	memset(st, 0, sizeof *st);
	st->dev = 5;
	st->ino = rdev;
	st->nlink = 1;
	st->mode = 0020000 | 0666;
	st->rdev = rdev;
	st->blksize = 4096;
}

uint64_t path_hash(const std::string &s) { uint64_t h = 1469598103934665603ull; for (char c : s) h = (h ^ uint8_t(c)) * 1099511628211ull; return h | 1; }

int stat_host(const std::string &host, const std::string &n, lstat_t *st)
{
	bool into;
	if (const spooky_zip::entry *z = zipped(host, into); into) {
		if (!z) return fail(L_ENOENT);
		fill_stat(st, z->dir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL, z->size, z->time, z->time, z->time, path_hash(n));
		return 0;
	}
	WIN32_FILE_ATTRIBUTE_DATA d;
	if (!GetFileAttributesExW(wide(host).c_str(), GetFileExInfoStandard, &d)) return err_last();
	fill_stat(st, d.dwFileAttributes, (uint64_t(d.nFileSizeHigh) << 32) | d.nFileSizeLow, d.ftLastAccessTime, d.ftLastWriteTime, d.ftLastWriteTime, path_hash(n));
	return 0;
}

int stat_path(const char *path, lstat_t *st)
{
	if (!path || !*path) return fail(L_ENOENT);
	std::string n, host;
	{
		std::lock_guard<std::mutex> l(g_fs_lock);
		n = normalize(path);
		host = read_path(n);
	}
	if (n == "/dev/null" || n == "/dev/zero" || n == "/dev/urandom" || n == "/dev/random") { fill_char_dev(st, 0x103); return 0; }
	if (n == "/dev/dsp") { fill_char_dev(st, 0xe03); return 0; }
	std::string pf;
	if (proc_file(n, pf)) { FILETIME z = {}; fill_stat(st, FILE_ATTRIBUTE_NORMAL, pf.size(), z, z, z, path_hash(n)); return 0; }
	if (n == "/" ) { FILETIME z = {}; fill_stat(st, FILE_ATTRIBUTE_DIRECTORY, 0, z, z, z, 2); return 0; }
	return stat_host(host, n, st);
}

int fstat_entry(fd_entry &e, lstat_t *st)
{
	switch (e.k) {
	case kind::file: case kind::dir: {
		BY_HANDLE_FILE_INFORMATION bi;
		if (e.h != INVALID_HANDLE_VALUE && GetFileInformationByHandle(e.h, &bi)) {
			fill_stat(st, bi.dwFileAttributes, (uint64_t(bi.nFileSizeHigh) << 32) | bi.nFileSizeLow, bi.ftLastAccessTime,
				bi.ftLastWriteTime, bi.ftLastWriteTime, (uint64_t(bi.nFileIndexHigh) << 32) | bi.nFileIndexLow);
			return 0;
		}
		return stat_host(e.host, e.path, st);
	}
	case kind::mem: { FILETIME z = {}; fill_stat(st, FILE_ATTRIBUTE_NORMAL, e.mem.size(), z, z, z, path_hash(e.path)); return 0; }
	case kind::zip: fill_stat(st, FILE_ATTRIBUTE_NORMAL, e.z->size, e.z->time, e.z->time, e.z->time, path_hash(e.path)); return 0;
	case kind::sock:
		if (e.tty) { fill_char_dev(st, 0xa600); return 0; } // a serial line: ttyACM's major 166
		memset(st, 0, sizeof *st); st->mode = 0140000 | 0777; st->blksize = 4096; return 0;
	case kind::pipe_r: case kind::pipe_w: memset(st, 0, sizeof *st); st->mode = 0010000 | 0600; st->blksize = 4096; return 0;
	default: fill_char_dev(st, 0x88); return 0;
	}
}

// ---- open, read, write

enum { O_ACCMODE_ = 3, O_CREAT_ = 0x40, O_EXCL_ = 0x80, O_TRUNC_ = 0x200, O_APPEND_ = 0x400, O_NONBLOCK_ = 0x800,
	O_DIRECTORY_ = 0x10000, O_CLOEXEC_ = 0x80000 };

// ---- serial lines: a board on a serial device of the machine's (Pinball Brothers' /dev/ttyACM0, USB CDC) whose
// other end is VPMU's model of it. VPMU_ELF_SERIAL="<device>=tcp:127.0.0.1:<port>#<token>[;<device>=...]": opening
// the device connects there and sends the token as the first line (as VPMU_PROC_LINK does); after that the link
// carries the line's bytes both ways, as they are. To the program the device is a tty (termios answers, raw 8N1,
// tcflush drops what it has not read); to the host it is a socket, so read, write, select and poll need nothing
// new. A device with no link, or a link that refuses, is no such device: as a cabinet with the board unplugged.

std::map<std::string, std::string> &serial_links()
{
	static std::map<std::string, std::string> m = [] {
		std::map<std::string, std::string> r;
		const char *v = getenv("VPMU_ELF_SERIAL");
		const std::string s = v ? v : "";
		for (size_t i = 0; i < s.size();) {
			size_t j = s.find(';', i);
			if (j == std::string::npos) j = s.size();
			const std::string item = s.substr(i, j - i);
			const size_t eq = item.find('=');
			if (eq != std::string::npos) r[item.substr(0, eq)] = item.substr(eq + 1);
			i = j + 1;
		}
		return r;
	}();
	return m;
}

// glibc's struct termios (60 bytes) for a raw 8N1 line at 115200, as cfmakeraw leaves one
void raw_termios(uint8_t *t)
{
	memset(t, 0, 60);
	const uint32_t cflag = 0x30 /* CS8 */ | 0x80 /* CREAD */ | 0x800 /* CLOCAL */ | 0x1002 /* B115200 */;
	memcpy(t + 8, &cflag, 4);
	t[17 + 6] = 1; // c_cc[VMIN]
	const uint32_t speed = 0x1002;
	memcpy(t + 52, &speed, 4);
	memcpy(t + 56, &speed, 4);
}

// true when n is a serial line of ours: result is its fd, or -1 with errno
bool serial_open(const std::string &n, int flags, std::shared_ptr<fd_entry> &e, int &result)
{
	const auto it = serial_links().find(n);
	if (it == serial_links().end()) return false;
	// a line the program has open already is the same line (Heighway Pinball's opens each once to write and once to
	// read): one more number for it, as a dup
	{
		std::shared_ptr<fd_entry> open;
		{
			std::lock_guard<std::mutex> l(g_fd_lock);
			for (const auto &f : g_fds) if (f.second->tty && f.second->path == n) { open = f.second; break; }
		}
		if (open) { result = new_fd(open); return true; }
	}
	const std::string &a = it->second;
	const size_t hash = a.find('#'), colon = a.rfind(':', hash);
	if (a.compare(0, 4, "tcp:") || hash == std::string::npos || colon == std::string::npos || colon < 4) {
		log("[elf] open %s: its link \"%s\" is not tcp:<host>:<port>#<token>", n.c_str(), a.c_str());
		result = fail(L_ENODEV);
		return true;
	}
	const std::string host = a.substr(4, colon - 4), port = a.substr(colon + 1, hash - colon - 1), token = a.substr(hash + 1);
	sockaddr_in sa = {};
	sa.sin_family = AF_INET;
	sa.sin_port = htons(uint16_t(atoi(port.c_str())));
	if (inet_pton(AF_INET, host.c_str(), &sa.sin_addr) != 1) { result = fail(L_ENODEV); return true; }
	const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (s == INVALID_SOCKET) { result = err_wsa(); return true; }
	if (connect(s, reinterpret_cast<const sockaddr *>(&sa), sizeof sa)) {
		log("[elf] open %s: its link at %s:%s is not there (%d)", n.c_str(), host.c_str(), port.c_str(), WSAGetLastError());
		closesocket(s);
		result = fail(L_ENOENT);
		return true;
	}
	const BOOL nodelay = TRUE; // the board's frames are small and each waits on the last one's answer
	setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&nodelay), sizeof nodelay);
	const std::string first = token + "\n";
	if (send(s, first.data(), int(first.size()), 0) != int(first.size())) { closesocket(s); result = fail(L_EIO); return true; }
	if (flags & O_NONBLOCK_) { u_long nb = 1; ioctlsocket(s, FIONBIO, &nb); }
	e->k = kind::sock;
	e->s = s;
	e->tty = true;
	e->path = n;
	e->flags = flags;
	raw_termios(e->termios);
	result = new_fd(e);
	log("[elf] open %s: the board, over its link (fd %d)", n.c_str(), result);
	return true;
}

int open_path(const char *path, int flags)
{
	if (!path || !*path) return fail(L_ENOENT);
	std::string n;
	{
		std::lock_guard<std::mutex> l(g_fs_lock);
		n = normalize(path);
	}
	static const bool trace = getenv("VPMU_ELF_TRACE_OPEN") && !strcmp(getenv("VPMU_ELF_TRACE_OPEN"), "1");
	if (trace) log("[elf] open %s (as %s) flags 0x%x", n.c_str(), path, unsigned(flags));
	auto e = std::make_shared<fd_entry>();
	e->flags = flags;
	e->path = n;
	if (n == "/dev/null") { e->k = kind::null; return new_fd(e); }
	if (n == "/dev/zero") { e->k = kind::zero; return new_fd(e); }
	if (n == "/dev/urandom" || n == "/dev/random") { e->k = kind::random; return new_fd(e); }
	// the sound out; no sound in (SDL looks for both)
	if (n == "/dev/dsp") {
		if ((flags & O_ACCMODE_) == 0) return fail(L_ENODEV);
		e->k = kind::dsp;
		e->dsp = dsp_open();
		return new_fd(e);
	}
	if (int r; serial_open(n, flags, e, r)) return r;
	if (!n.compare(0, 5, "/dev/") || !n.compare(0, 5, "/sys/")) {
		log("[elf] open %s: no such device", n.c_str());
		return fail(L_ENOENT);
	}
	if (!n.compare(0, 6, "/proc/")) {
		if (!proc_file(n, e->mem)) { log("[elf] open %s: not given", n.c_str()); return fail(L_ENOENT); }
		e->k = kind::mem;
		return new_fd(e);
	}
	slow_call timed{ "open", n };
	const int acc = flags & O_ACCMODE_;
	const bool writing = acc != 0 || (flags & (O_CREAT_ | O_TRUNC_));
	std::string host;
	{
		std::lock_guard<std::mutex> l(g_fs_lock);
		host = writing ? write_path(n, !(flags & O_TRUNC_)) : read_path(n);
	}
	e->host = host;
	bool into;
	if (const spooky_zip::entry *z = zipped(host, into); into) {
		if (!z) return fail(L_ENOENT);
		if (z->dir) {
			if (acc != 0) return fail(L_EISDIR);
			e->k = kind::dir;
			return new_fd(e);
		}
		if (flags & O_DIRECTORY_) return fail(L_ENOTDIR);
		e->h = g_zip->reopen();
		if (e->h == INVALID_HANDLE_VALUE) return err_last();
		e->k = kind::zip;
		e->z = z;
		return new_fd(e);
	}
	const DWORD attr = GetFileAttributesW(wide(host).c_str());
	if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
		if (acc != 0) return fail(L_EISDIR);
		e->k = kind::dir;
		e->h = CreateFileW(wide(host).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
			OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
		return new_fd(e);
	}
	if (flags & O_DIRECTORY_) return fail(attr == INVALID_FILE_ATTRIBUTES ? L_ENOENT : L_ENOTDIR);
	DWORD access = acc == 0 ? GENERIC_READ : acc == 1 ? GENERIC_WRITE : (GENERIC_READ | GENERIC_WRITE);
	DWORD disp;
	if (flags & O_CREAT_) disp = (flags & O_EXCL_) ? CREATE_NEW : (flags & O_TRUNC_) ? CREATE_ALWAYS : OPEN_ALWAYS;
	else disp = (flags & O_TRUNC_) ? TRUNCATE_EXISTING : OPEN_EXISTING;
	e->h = CreateFileW(wide(host).c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, disp,
		FILE_ATTRIBUTE_NORMAL, nullptr);
	if (e->h == INVALID_HANDLE_VALUE) {
		const int r = err_last();
		// a missing file is the program's business, unless asked (VPMU_ELF_TRACE_OPEN=1: every open and its failure)
		if (linux_errno() != L_ENOENT || trace)
			log("[elf] open %s (%s) flags 0x%x: %d", n.c_str(), host.c_str(), unsigned(flags), linux_errno());
		return r;
	}
	e->k = kind::file;
	if (writing) log("[elf] open %s for writing: %s", n.c_str(), host.c_str());
	return new_fd(e);
}

int64_t read_entry(fd_entry &e, void *buf, size_t n)
{
	DWORD got = 0;
	switch (e.k) {
	case kind::file: case kind::pipe_r: {
		slow_call timed{ "read", e.path, e.k == kind::file };
		if (!ReadFile(e.h, buf, DWORD(std::min<size_t>(n, 1u << 30)), &got, nullptr)) {
			if (GetLastError() == ERROR_BROKEN_PIPE) return 0;
			return err_last();
		}
		return got;
	}
	case kind::zip: {
		slow_call timed{ "read", e.path };
		if (!g_zip->read(*e.z, e.z_pos, buf, DWORD(std::min<size_t>(n, 1u << 30)), got, e.h)) return fail(L_EIO);
		e.z_pos += got;
		return got;
	}
	case kind::dir: return fail(L_EISDIR);
	case kind::null: case kind::out: return 0;
	case kind::zero: memset(buf, 0, n); return int64_t(n);
	case kind::random: BCryptGenRandom(nullptr, static_cast<PUCHAR>(buf), ULONG(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG); return int64_t(n);
	case kind::mem: {
		const size_t c = std::min(n, e.mem.size() - std::min(e.mem.size(), e.mem_pos));
		memcpy(buf, e.mem.data() + e.mem_pos, c);
		e.mem_pos += c;
		return int64_t(c);
	}
	case kind::device: return e.dev->read(buf, n);
	case kind::sock: {
		const int r = recv(e.s, static_cast<char *>(buf), int(std::min<size_t>(n, 1 << 30)), 0);
		return r == SOCKET_ERROR ? err_wsa() : r;
	}
	default: return fail(L_EBADF);
	}
}

int64_t write_entry(fd_entry &e, const void *buf, size_t n)
{
	DWORD put = 0;
	switch (e.k) {
	case kind::out: out_write(e, static_cast<const char *>(buf), n); return int64_t(n);
	case kind::null: case kind::zero: case kind::random: return int64_t(n);
	case kind::dsp: return dsp_write(*e.dsp, buf, n);
	case kind::file: case kind::pipe_w: {
		slow_call timed{ "write", e.path, e.k == kind::file };
		if (e.flags & O_APPEND_) { LARGE_INTEGER z = {}; SetFilePointerEx(e.h, z, nullptr, FILE_END); }
		if (!WriteFile(e.h, buf, DWORD(std::min<size_t>(n, 1u << 30)), &put, nullptr)) return err_last();
		return put;
	}
	case kind::device: return e.dev->write(buf, n);
	case kind::sock: {
		const int r = send(e.s, static_cast<const char *>(buf), int(std::min<size_t>(n, 1 << 30)), 0);
		return r == SOCKET_ERROR ? err_wsa() : r;
	}
	default: return fail(L_EBADF);
	}
}

int l_open(const char *path, int flags, sysv_va *va)
{
	(void)va;
	return open_path(path, flags);
}
int l_open_2(const char *path, int flags) { return open_path(path, flags); }
int l_creat(const char *path, int) { return open_path(path, 1 | O_CREAT_ | O_TRUNC_); }
int l_openat(int dirfd, const char *path, int flags, sysv_va *)
{
	if (path && path[0] != '/' && dirfd != -100) {
		auto d = get_fd(dirfd);
		if (!d) return fail(L_EBADF);
		return open_path((d->path + "/" + path).c_str(), flags);
	}
	return open_path(path, flags);
}
int l_openat_2(int dirfd, const char *path, int flags) { return l_openat(dirfd, path, flags, nullptr); }
int l_close(int fd)
{
	std::shared_ptr<fd_entry> e;
	fd_used(fd, fd_use::close);
	{
		std::lock_guard<std::mutex> l(g_fd_lock);
		auto it = g_fds.find(fd);
		if (it == g_fds.end()) return fail(L_EBADF);
		e = it->second;
		g_fds.erase(it);
	}
	if (e.use_count() == 1) {
		if (e->h != INVALID_HANDLE_VALUE) CloseHandle(e->h);
		if (e->s != INVALID_SOCKET) closesocket(e->s);
		if (e->k == kind::out && !e->line.empty()) log("[%d] %s", e->out_fd, e->line.c_str());
	}
	return 0;
}
// dup and dup2: a second number for the same open file (its offset, flags and handle shared, closed with the last)
int l_dup(int fd)
{
	auto e = get_fd(fd);
	return e ? new_fd(e, 0) : fail(L_EBADF);
}
int l_dup2(int fd, int to)
{
	auto e = get_fd(fd);
	if (!e) return fail(L_EBADF);
	if (to < 0) return fail(L_EBADF);
	if (to == fd) return to;
	if (get_fd(to)) l_close(to);
	std::lock_guard<std::mutex> l(g_fd_lock);
	g_fds[to] = e;
	return to;
}
int l_dup3(int fd, int to, int) { return to == fd ? fail(L_EINVAL) : l_dup2(fd, to); }
int64_t l_read(int fd, void *buf, size_t n) { input_or_cancel(fd); cancel_point(); fd_used(fd, fd_use::read); auto e = get_fd(fd); return e ? read_entry(*e, buf, n) : fail(L_EBADF); }
int64_t l_write(int fd, const void *buf, size_t n) { auto e = get_fd(fd); return e ? write_entry(*e, buf, n) : fail(L_EBADF); }
struct liovec { void *base; size_t len; };
int64_t l_writev(int fd, const liovec *v, int n)
{
	auto e = get_fd(fd);
	if (!e) return fail(L_EBADF);
	int64_t total = 0;
	for (int i = 0; i < n; i++) {
		const int64_t r = write_entry(*e, v[i].base, v[i].len);
		if (r < 0) return total ? total : r;
		total += r;
		if (size_t(r) < v[i].len) break;
	}
	return total;
}
int64_t l_lseek(int fd, int64_t off, int whence)
{
	auto e = get_fd(fd);
	if (!e) return fail(L_EBADF);
	if (e->k == kind::mem) {
		const int64_t base = whence == 0 ? 0 : whence == 1 ? int64_t(e->mem_pos) : int64_t(e->mem.size());
		if (base + off < 0) return fail(L_EINVAL);
		e->mem_pos = size_t(base + off);
		return int64_t(e->mem_pos);
	}
	if (e->k == kind::zip) {
		const int64_t base = whence == 0 ? 0 : whence == 1 ? int64_t(e->z_pos) : int64_t(e->z->size);
		if (base + off < 0) return fail(L_EINVAL);
		e->z_pos = uint64_t(base + off);
		return int64_t(e->z_pos);
	}
	if (e->k != kind::file) return e->k == kind::null || e->k == kind::zero ? 0 : fail(L_ESPIPE);
	LARGE_INTEGER d, out;
	d.QuadPart = off;
	if (!SetFilePointerEx(e->h, d, &out, whence == 0 ? FILE_BEGIN : whence == 1 ? FILE_CURRENT : FILE_END)) return err_last();
	return out.QuadPart;
}
int l_fstat(int fd, lstat_t *st) { auto e = get_fd(fd); return e ? fstat_entry(*e, st) : fail(L_EBADF); }
int l_stat(const char *p, lstat_t *st) { return stat_path(p, st); }
std::string at_path(int dirfd, const char *path)
{
	if (!path) return {};
	if (path[0] == '/' || dirfd == -100) return path;
	auto d = get_fd(dirfd);
	return d ? d->path + "/" + path : std::string(path);
}
int l_fstatat(int dirfd, const char *path, lstat_t *st, int flags)
{
	if ((flags & 0x1000) && (!path || !*path)) return l_fstat(dirfd, st); // AT_EMPTY_PATH
	return stat_path(at_path(dirfd, path).c_str(), st);
}
// glibc before 2.33 compiles stat(2) and its kin to __xstat64(_STAT_VER, ...) (Pinball Brothers' glibc 2.30); on
// x86-64 the version is 1 and the struct is struct stat itself
int l_xstat(int, const char *p, lstat_t *st) { return l_stat(p, st); }
int l_fxstat(int, int fd, lstat_t *st) { return l_fstat(fd, st); }
int l_fxstatat(int, int dirfd, const char *path, lstat_t *st, int flags) { return l_fstatat(dirfd, path, st, flags); }
struct lstatx_ts { int64_t sec; uint32_t nsec; int32_t pad; };
struct lstatx {
	uint32_t mask, blksize; uint64_t attributes; uint32_t nlink, uid, gid; uint16_t mode, pad1; uint64_t ino, size, blocks, attributes_mask;
	lstatx_ts atime, btime, ctime, mtime; uint32_t rdev_major, rdev_minor, dev_major, dev_minor; uint64_t mnt_id; uint32_t dio_mem, dio_off; uint64_t spare[12];
};
static_assert(sizeof(lstatx) == 256, "struct statx");
int l_statx(int dirfd, const char *path, int flags, unsigned, lstatx *sx)
{
	lstat_t st;
	const int r = l_fstatat(dirfd, path, &st, flags);
	if (r) return r;
	memset(sx, 0, sizeof *sx);
	sx->mask = 0x7ff;
	sx->blksize = uint32_t(st.blksize);
	sx->nlink = uint32_t(st.nlink);
	sx->mode = uint16_t(st.mode);
	sx->ino = st.ino;
	sx->size = uint64_t(st.size);
	sx->blocks = uint64_t(st.blocks);
	sx->atime = { st.atime, uint32_t(st.atime_ns), 0 };
	sx->btime = { st.mtime, uint32_t(st.mtime_ns), 0 };
	sx->ctime = { st.ctime, uint32_t(st.ctime_ns), 0 };
	sx->mtime = { st.mtime, uint32_t(st.mtime_ns), 0 };
	sx->rdev_major = uint32_t(st.rdev >> 8);
	sx->rdev_minor = uint32_t(st.rdev & 0xff);
	sx->dev_major = 8;
	sx->dev_minor = 1;
	return 0;
}
struct lstatfs { int64_t type, bsize; uint64_t blocks, bfree, bavail, files, ffree; int32_t fsid[2]; int64_t namelen, frsize, flags, spare[4]; };
static_assert(sizeof(lstatfs) == 120, "struct statfs");
void fill_statfs(lstatfs *s)
{
	memset(s, 0, sizeof *s);
	s->type = 0xEF53; // ext4
	s->bsize = s->frsize = 4096;
	s->blocks = 2072576;
	s->bfree = s->bavail = 1000000;
	s->files = 1000000;
	s->ffree = 900000;
	s->namelen = 255;
}
int l_statfs(const char *, lstatfs *s) { fill_statfs(s); return 0; }
int l_fstatfs(int, lstatfs *s) { fill_statfs(s); return 0; }
struct lstatvfs { uint64_t bsize, frsize, blocks, bfree, bavail, files, ffree, favail, fsid, flag, namemax; int spare[6]; };
static_assert(sizeof(lstatvfs) == 112, "struct statvfs");
int l_statvfs(const char *, lstatvfs *s)
{
	memset(s, 0, sizeof *s);
	s->bsize = s->frsize = 4096;
	s->blocks = 2072576;
	s->bfree = s->bavail = 1000000;
	s->files = 1000000;
	s->ffree = s->favail = 900000;
	s->namemax = 255;
	return 0;
}

int l_access(const char *path, int mode)
{
	// a serial line with a board on it: there, to read and to write
	if (path && !strncmp(path, "/dev/", 5) && serial_links().count(path)) return 0;
	lstat_t st;
	if (stat_path(path, &st)) return -1;
	if ((mode & 2) && !(st.mode & 0200)) return fail(L_EACCES);
	return 0;
}

int l_faccessat(int dirfd, const char *path, int mode, int) { return l_access(at_path(dirfd, path).c_str(), mode); }

int l_mkdir(const char *path, unsigned)
{
	std::string n, host;
	{
		std::lock_guard<std::mutex> l(g_fs_lock);
		n = normalize(path);
		if (host_exists(read_path(n))) return fail(L_EEXIST);
		host = write_path(n, false);
	}
	if (!CreateDirectoryW(wide(host).c_str(), nullptr)) return err_last();
	log("[elf] mkdir %s: %s", n.c_str(), host.c_str());
	return 0;
}
// fsync and fdatasync: a thread of ours sees the file onto the disk, the program goes on at once. Pinball Brothers' games
// sync their settings every two seconds and their log every ten, on the one thread their rules run on; a hard disk takes
// 0.1 to 1 s for it, and Queen lost the ball it was serving to that (its trough counted in the middle of it). What the
// program wrote is Windows' by then: it outlives the program, and the disk has it as soon as a sync would have given it
class late_flush {
public:
	void add(const fd_entry &e)
	{
		HANDLE h;
		if (!DuplicateHandle(GetCurrentProcess(), e.h, GetCurrentProcess(), &h, 0, FALSE, DUPLICATE_SAME_ACCESS)) return;
		std::lock_guard<std::mutex> l(m_lock);
		if (!m_waiting.emplace(e.host, h).second) { CloseHandle(h); return; }   // one waits already: it takes these writes too
		if (!m_runs) { m_runs = true; std::thread([this] { run(); }).detach(); }
		m_more.notify_one();
	}
	// before a file is renamed, replaced or deleted: what was synced of it is on the disk, and no handle of ours is on it.
	// Windows replaces no file that is open, and a program that saves to a new file and renames it over the old one
	// counts on the new one's contents being there
	void finish(const std::string &host)
	{
		std::unique_lock<std::mutex> l(m_lock);
		m_done.wait(l, [&] { return m_now != host && !m_waiting.count(host); });
	}
private:
	void run()
	{
		std::unique_lock<std::mutex> l(m_lock);
		for (;;) {
			m_more.wait(l, [this] { return !m_waiting.empty(); });
			const auto one = *m_waiting.begin();
			m_waiting.erase(m_waiting.begin());
			m_now = one.first;
			l.unlock();
			FlushFileBuffers(one.second);
			CloseHandle(one.second);
			l.lock();
			m_now.clear();
			m_done.notify_all();
		}
	}
	std::mutex m_lock;
	std::condition_variable m_more, m_done;
	std::map<std::string, HANDLE> m_waiting;   // by host path
	std::string m_now;                         // the one being flushed
	bool m_runs = false;
};
late_flush &g_late = *new late_flush;   // never destroyed: its thread runs to the end
// a change to the tree: only in the upper folder or a map; the root is never changed
std::string changeable(const char *path, std::string *n_out = nullptr)
{
	std::lock_guard<std::mutex> l(g_fs_lock);
	const std::string n = normalize(path);
	if (n_out) *n_out = n;
	const std::string m = mapped(n);
	if (!m.empty()) return m;
	if (!g_upper.empty() && host_exists(g_upper + n)) return g_upper + n;
	return {};
}
int l_rmdir(const char *path)
{
	std::string n;
	const std::string h = changeable(path, &n);
	if (h.empty()) { log("[elf] rmdir %s: refused (the game's own files)", n.c_str()); return fail(L_EROFS); }
	if (!RemoveDirectoryW(wide(h).c_str())) return err_last();
	return 0;
}
int l_unlink(const char *path)
{
	std::string n;
	const std::string h = changeable(path, &n);
	if (h.empty()) {
		lstat_t st;
		if (stat_path(path, &st)) return -1;
		log("[elf] unlink %s: refused (the game's own files)", n.c_str());
		return fail(L_EROFS);
	}
	g_late.finish(h);
	if (!DeleteFileW(wide(h).c_str())) return err_last();
	return 0;
}
int l_unlinkat(int dirfd, const char *path, int flags)
{
	const std::string p = at_path(dirfd, path);
	return (flags & 0x200) ? l_rmdir(p.c_str()) : l_unlink(p.c_str());
}
int l_remove(const char *path)
{
	lstat_t st;
	if (stat_path(path, &st)) return -1;
	return (st.mode & 0170000) == 0040000 ? l_rmdir(path) : l_unlink(path);
}
int l_rename(const char *from, const char *to)
{
	std::string nf, nt, hf, ht;
	{
		std::lock_guard<std::mutex> l(g_fs_lock);
		nf = normalize(from);
		nt = normalize(to);
		hf = write_path(nf, true);
		ht = write_path(nt, false);
	}
	g_late.finish(hf);
	g_late.finish(ht);
	if (!MoveFileExW(wide(hf).c_str(), wide(ht).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) return err_last();
	return 0;
}
int l_link(const char *, const char *) { return fail(L_EPERM); }
int l_symlink(const char *a, const char *b) { log("[elf] symlink %s -> %s: refused", b, a); return fail(L_EPERM); }
int64_t l_readlink(const char *path, char *buf, size_t n)
{
	std::string s;
	{
		std::lock_guard<std::mutex> l(g_fs_lock);
		s = normalize(path);
	}
	if (s == "/proc/self/exe") {
		// the program's own path (vidprog finds its media/ beside itself by it)
		const char *t = g_program_path.c_str();
		const size_t c = std::min(n, strlen(t));
		memcpy(buf, t, c);
		return int64_t(c);
	}
	lstat_t st;
	if (stat_path(path, &st)) return -1;
	return fail(L_EINVAL);
}
int l_ok0() { return 0; }
int l_truncate(const char *path, int64_t len)
{
	const int fd = open_path(path, 1);
	if (fd < 0) return -1;
	auto e = get_fd(fd);
	LARGE_INTEGER d;
	d.QuadPart = len;
	const bool ok = SetFilePointerEx(e->h, d, nullptr, FILE_BEGIN) && SetEndOfFile(e->h);
	l_close(fd);
	return ok ? 0 : err_last();
}
int l_ftruncate(int fd, int64_t len)
{
	auto e = get_fd(fd);
	if (!e || e->k != kind::file) return fail(L_EBADF);
	LARGE_INTEGER d, cur, z = {};
	SetFilePointerEx(e->h, z, &cur, FILE_CURRENT);
	d.QuadPart = len;
	const bool ok = SetFilePointerEx(e->h, d, nullptr, FILE_BEGIN) && SetEndOfFile(e->h);
	SetFilePointerEx(e->h, cur, nullptr, FILE_BEGIN);
	return ok ? 0 : err_last();
}
int l_fsync(int fd)
{
	auto e = get_fd(fd);
	if (!e) return fail(L_EBADF);
	if (e->k == kind::file) g_late.add(*e);
	return 0;
}
int64_t l_sendfile(int out, int in, int64_t *off, size_t n)
{
	auto ei = get_fd(in), eo = get_fd(out);
	if (!ei || !eo) return fail(L_EBADF);
	if (off) l_lseek(in, *off, 0);
	std::vector<char> buf(std::min<size_t>(n, 1 << 20));
	int64_t total = 0;
	while (size_t(total) < n) {
		const int64_t r = read_entry(*ei, buf.data(), std::min(buf.size(), n - size_t(total)));
		if (r <= 0) break;
		const int64_t w = write_entry(*eo, buf.data(), size_t(r));
		if (w <= 0) break;
		total += w;
	}
	if (off) *off += total;
	return total;
}
unsigned l_umask(unsigned m) { static unsigned cur = 022; const unsigned o = cur; cur = m & 0777; return o; }
int l_chdir(const char *path)
{
	lstat_t st;
	if (stat_path(path, &st)) return -1;
	if ((st.mode & 0170000) != 0040000) return fail(L_ENOTDIR);
	std::lock_guard<std::mutex> l(g_fs_lock);
	g_cwd = normalize(path);
	return 0;
}
char *l_getcwd(char *buf, size_t n)
{
	std::string c;
	{
		std::lock_guard<std::mutex> l(g_fs_lock);
		c = g_cwd;
	}
	if (!buf) return dup_string(c.c_str(), c.size());
	if (c.size() + 1 > n) { linux_errno() = L_ERANGE; return nullptr; }
	memcpy(buf, c.c_str(), c.size() + 1);
	return buf;
}
char *l_get_current_dir_name() { return l_getcwd(nullptr, 0); }
char *l_realpath(const char *path, char *out)
{
	lstat_t st;
	if (stat_path(path, &st)) return nullptr;
	std::string n;
	{
		std::lock_guard<std::mutex> l(g_fs_lock);
		n = normalize(path);
	}
	if (!out) return dup_string(n.c_str(), n.size());
	snprintf(out, 4096, "%s", n.c_str());
	return out;
}
char *l_realpath_chk(const char *path, char *out, size_t) { return l_realpath(path, out); }
char *l_dirname(char *p)
{
	static char dot[] = ".";
	if (!p || !*p) return dot;
	char *s = p + strlen(p) - 1;
	while (s > p && *s == '/') *s-- = 0;
	char *slash = strrchr(p, '/');
	if (!slash) return dot;
	while (slash > p && *slash == '/') slash--;
	if (slash == p && *p == '/') { p[1] = 0; return p; }
	slash[1] = 0;
	return p;
}
int l_posix_openpt(int) { linux_errno() = L_ENOENT; return -1; }   // no pseudo-terminals (pinprog's stand-in for its boards)
int l_isatty(int fd) { auto e = get_fd(fd); if (e && e->tty) return 1; linux_errno() = e ? L_ENOTTY : L_EBADF; return 0; }

// ---- folders

struct ldirent { uint64_t ino; int64_t off; uint16_t reclen; uint8_t type; char name[256]; uint8_t pad[5]; };
static_assert(sizeof(ldirent) == 280, "struct dirent64");
struct ldir {
	int fd = -1;
	std::vector<std::pair<std::string, uint8_t>> names;
	size_t pos = 0;
	ldirent ent;
};

void list_host_dir(const std::string &host, std::map<std::string, uint8_t> &out)
{
	bool into;
	if (const spooky_zip::entry *z = zipped(host, into); into) {
		if (z && z->dir)
			for (uint32_t k : z->kids) out[narrow(g_zip->at(k).name.c_str())] = g_zip->at(k).dir ? 4 : 8;
		return;
	}
	WIN32_FIND_DATAW fd;
	HANDLE h = FindFirstFileW(wide(host + "/*").c_str(), &fd);
	if (h == INVALID_HANDLE_VALUE) return;
	do {
		const std::string n = narrow(fd.cFileName);
		if (n == "." || n == "..") continue;
		out[n] = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 4 : 8;
	} while (FindNextFileW(h, &fd));
	FindClose(h);
}

ldir *open_dir_path(const std::string &n, int fd)
{
	std::map<std::string, uint8_t> names;
	std::string m, root, up;
	{
		std::lock_guard<std::mutex> l(g_fs_lock);
		m = mapped(n);
		root = g_root + n;
		up = g_upper.empty() ? std::string() : g_upper + n;
	}
	if (!m.empty()) list_host_dir(m, names);
	else {
		list_host_dir(root, names);
		if (!up.empty()) list_host_dir(up, names);
	}
	lstat_t st;
	if (names.empty() && stat_path(n.c_str(), &st)) return nullptr;
	ldir *d = new ldir;
	d->names.push_back({ ".", uint8_t(4) });
	d->names.push_back({ "..", uint8_t(4) });
	for (auto &[k, v] : names) d->names.push_back({ k, v });
	d->fd = fd;
	return d;
}
ldir *l_opendir(const char *path)
{
	std::string n;
	{
		std::lock_guard<std::mutex> l(g_fs_lock);
		n = normalize(path);
	}
	lstat_t st;
	if (stat_path(n.c_str(), &st)) return nullptr;
	if ((st.mode & 0170000) != 0040000) { linux_errno() = L_ENOTDIR; return nullptr; }
	auto e = std::make_shared<fd_entry>();
	e->k = kind::dir;
	e->path = n;
	const int fd = new_fd(e);
	ldir *d = open_dir_path(n, fd);
	if (!d) { l_close(fd); return nullptr; }
	return d;
}
ldir *l_fdopendir(int fd)
{
	auto e = get_fd(fd);
	if (!e) { linux_errno() = L_EBADF; return nullptr; }
	return open_dir_path(e->path, fd);
}
ldirent *l_readdir(ldir *d)
{
	if (d->pos >= d->names.size()) return nullptr;
	auto &[n, t] = d->names[d->pos++];
	memset(&d->ent, 0, sizeof d->ent);
	d->ent.ino = path_hash(n);
	d->ent.off = int64_t(d->pos);
	d->ent.reclen = sizeof(ldirent);
	d->ent.type = t;
	snprintf(d->ent.name, sizeof d->ent.name, "%s", n.c_str());
	return &d->ent;
}
int l_closedir(ldir *d) { if (d->fd >= 0) l_close(d->fd); delete d; return 0; }
void l_rewinddir(ldir *d) { d->pos = 0; }
int l_dirfd(ldir *d) { return d->fd; }
int l_alphasort(const ldirent **a, const ldirent **b) { return strcmp((*a)->name, (*b)->name); }
int l_scandir(const char *path, ldirent ***list, const void *filter, const void *cmp)
{
	ldir *d = l_opendir(path);
	if (!d) return -1;
	std::vector<ldirent *> v;
	while (ldirent *e = l_readdir(d)) {
		if (filter && !call(filter, { uint64_t(e) })) continue;
		ldirent *c = static_cast<ldirent *>(libc_malloc(sizeof *c));
		*c = *e;
		v.push_back(c);
	}
	l_closedir(d);
	if (cmp) {
		std::sort(v.begin(), v.end(), [&](ldirent *a, ldirent *b) { return int(call(cmp, { uint64_t(&a), uint64_t(&b) })) < 0; });
	}
	*list = static_cast<ldirent **>(libc_malloc(sizeof(ldirent *) * (v.size() + 1)));
	for (size_t i = 0; i < v.size(); i++) (*list)[i] = v[i];
	return int(v.size());
}
int l_glob(const char *pat, int, const void *, void *g) { log("[elf] glob %s: no match", pat); memset(g, 0, 72); return 3; }
void l_globfree(void *) {}
bool match(const char *p, const char *s)
{
	for (; *p; p++, s++) {
		if (*p == '*') { while (p[1] == '*') p++; if (!p[1]) return true; for (; *s; s++) if (match(p + 1, s)) return true; return false; }
		if (!*s) return false;
		if (*p == '?') continue;
		if (*p == '[') {
			const char *q = p + 1;
			const bool neg = *q == '!' || *q == '^';
			if (neg) q++;
			bool hit = false;
			for (; *q && *q != ']'; q++) {
				if (q[1] == '-' && q[2] && q[2] != ']') { if (*s >= *q && *s <= q[2]) hit = true; q += 2; }
				else if (*q == *s) hit = true;
			}
			if (hit == neg) return false;
			p = *q ? q : q - 1;
			continue;
		}
		if (*p == '\\' && p[1]) p++;
		if (*p != *s) return false;
	}
	return !*s;
}
int l_fnmatch(const char *p, const char *s, int) { return match(p, s) ? 0 : 1; }

// ---- fcntl, ioctl, terminals

int l_fcntl(int fd, int cmd, sysv_va *va)
{
	auto e = get_fd(fd);
	if (!e) return fail(L_EBADF);
	switch (cmd) {
	case 0: case 1030: { // F_DUPFD, F_DUPFD_CLOEXEC
		const int from = int(va_u64(va));
		std::lock_guard<std::mutex> l(g_fd_lock);
		int n = from;
		while (g_fds.count(n)) n++;
		g_fds[n] = e;
		return n;
	}
	case 1: return e->fdflags; // F_GETFD
	case 2: e->fdflags = int(va_u64(va)); return 0;
	case 3: return e->flags; // F_GETFL
	case 4: { // F_SETFL
		const int f = int(va_u64(va));
		e->flags = (e->flags & ~(O_APPEND_ | O_NONBLOCK_)) | (f & (O_APPEND_ | O_NONBLOCK_));
		if (e->k == kind::sock) { u_long nb = (f & O_NONBLOCK_) ? 1 : 0; ioctlsocket(e->s, FIONBIO, &nb); }
		return 0;
	}
	case 5: case 6: case 7: case 36: case 37: case 38: return 0; // locks
	}
	log("[elf] fcntl(%d, %d): not done", fd, cmd);
	return fail(L_EINVAL);
}
int l_tcflush(int fd, int queue);
int l_ioctl(int fd, uint64_t req, sysv_va *va)
{
	auto e = get_fd(fd);
	if (!e) return fail(L_EBADF);
	if (req == 0x541B && e->k == kind::sock) { // FIONREAD
		int *out = reinterpret_cast<int *>(va_u64(va));
		u_long n = 0;
		ioctlsocket(e->s, FIONREAD, &n);
		*out = int(n);
		return 0;
	}
	if (e->k == kind::dsp) return dsp_ioctl(*e->dsp, req, reinterpret_cast<void *>(va_u64(va)));
	if (req == 0x5421 && e->k == kind::sock) { // FIONBIO
		int *on = reinterpret_cast<int *>(va_u64(va));
		u_long nb = *on ? 1 : 0;
		ioctlsocket(e->s, FIONBIO, &nb);
		return 0;
	}
	if (e->tty) {
		switch (req) {
		case 0x5415: // TIOCMGET: the modem lines a USB CDC line reports up
			*reinterpret_cast<int *>(va_u64(va)) = 0x002 | 0x004 | 0x020 | 0x040 | 0x100; // DTR RTS CTS CAR DSR
			return 0;
		case 0x5416: case 0x5417: case 0x5418: // TIOCMBIS, TIOCMBIC, TIOCMSET
		case 0x540C: case 0x540D:              // TIOCEXCL, TIOCNXCL
			return 0;
		case 0x540B: return l_tcflush(fd, int(va_u64(va))); // TCFLSH
		}
		log("[elf] ioctl 0x%llx on serial line %s: not done", (unsigned long long)req, e->path.c_str());
	}
	return fail(L_ENOTTY);
}
// termios: only a serial line (serial_open) is a tty; it keeps the struct the program set
int l_tcgetattr(int fd, void *t)
{
	auto e = get_fd(fd);
	if (!e) return fail(L_EBADF);
	if (!e->tty) return fail(L_ENOTTY);
	memcpy(t, e->termios, sizeof e->termios);
	return 0;
}
int l_tcsetattr(int fd, int, const void *t)
{
	auto e = get_fd(fd);
	if (!e) return fail(L_EBADF);
	if (!e->tty) return fail(L_ENOTTY);
	memcpy(e->termios, t, sizeof e->termios);
	return 0;
}
// TCIFLUSH (0) and TCIOFLUSH (2) drop what came in and was not read, as a line's driver does; what was written
// is already on its way
int l_tcflush(int fd, int queue)
{
	auto e = get_fd(fd);
	if (!e) return fail(L_EBADF);
	if (!e->tty) return fail(L_ENOTTY);
	if (queue == 0 || queue == 2) {
		u_long nb = 1;
		ioctlsocket(e->s, FIONBIO, &nb);
		char junk[512];
		while (recv(e->s, junk, sizeof junk, 0) > 0) {}
		nb = (e->flags & O_NONBLOCK_) ? 1 : 0;
		ioctlsocket(e->s, FIONBIO, &nb);
	}
	return 0;
}
int l_tcdrain(int fd) { auto e = get_fd(fd); return !e ? fail(L_EBADF) : e->tty ? 0 : fail(L_ENOTTY); }
int l_cfsetspeed(void *t, unsigned s) { if (t) { uint32_t *c = static_cast<uint32_t *>(t); c[2] = (c[2] & ~0x100fu) | (s & 0x100f); } return 0; }
unsigned l_cfgetspeed(const void *t) { return t ? static_cast<const uint32_t *>(t)[2] & 0x100f : 0; }
// glibc's cfmakeraw: no input or output processing, no echo or signals, 8 bits, no parity, read returns each byte
void l_cfmakeraw(void *t)
{
	uint32_t *c = static_cast<uint32_t *>(t);
	c[0] &= ~uint32_t(0x1 | 0x2 | 0x8 | 0x20 | 0x40 | 0x80 | 0x100 | 0x400); // IGNBRK BRKINT PARMRK ISTRIP INLCR IGNCR ICRNL IXON
	c[1] &= ~uint32_t(0x1);                                                 // OPOST
	c[3] &= ~uint32_t(0x8 | 0x40 | 0x2 | 0x1 | 0x8000);                    // ECHO ECHONL ICANON ISIG IEXTEN
	c[2] = (c[2] & ~uint32_t(0x30 | 0x100)) | 0x30;                         // CSIZE PARENB off, CS8
	uint8_t *cc = static_cast<uint8_t *>(t) + 17;
	cc[6] = 1; // VMIN
	cc[5] = 0; // VTIME
}

// ---- pipes

int l_pipe2(int *fds, int flags);
int l_pipe(int *fds) { return l_pipe2(fds, 0); }
int l_pipe2(int *fds, int flags)
{
	HANDLE r, w;
	if (!CreatePipe(&r, &w, nullptr, 1 << 16)) return err_last();
	auto er = std::make_shared<fd_entry>(), ew = std::make_shared<fd_entry>();
	er->k = kind::pipe_r; er->h = r;
	ew->k = kind::pipe_w; ew->h = w; ew->flags = 1 | (flags & O_NONBLOCK_);
	er->flags |= flags & O_NONBLOCK_;
	fds[0] = new_fd(er);
	fds[1] = new_fd(ew);
	return 0;
}

// ---- sockets (Linux's numbers, Winsock's calls; servers listen on this computer only)

bool g_wsa = [] { WSADATA d; return WSAStartup(MAKEWORD(2, 2), &d) == 0; }();

struct lsockaddr { uint16_t family; uint8_t data[126]; };
int family_to_win(int f) { return f == 10 ? AF_INET6 : f; }
int family_to_linux(int f) { return f == AF_INET6 ? 10 : f; }
std::vector<uint8_t> addr_to_win(const void *a, int len)
{
	std::vector<uint8_t> v(static_cast<const uint8_t *>(a), static_cast<const uint8_t *>(a) + len);
	if (len >= 2) { uint16_t f; memcpy(&f, v.data(), 2); f = uint16_t(family_to_win(f)); memcpy(v.data(), &f, 2); }
	return v;
}
void addr_to_linux(void *a, int len)
{
	if (len >= 2) { uint16_t f; memcpy(&f, a, 2); f = uint16_t(family_to_linux(f)); memcpy(a, &f, 2); }
}
SOCKET sock_of(int fd, int &err)
{
	auto e = get_fd(fd);
	if (!e) { err = L_EBADF; return INVALID_SOCKET; }
	if (e->k != kind::sock) { err = L_ENOTSOCK; return INVALID_SOCKET; }
	return e->s;
}

int l_socket(int family, int type, int proto)
{
	const int base = type & 0xf;
	const SOCKET s = socket(family_to_win(family), base, proto);
	if (s == INVALID_SOCKET) return err_wsa();
	auto e = std::make_shared<fd_entry>();
	e->k = kind::sock;
	e->s = s;
	e->flags = 2 | ((type & 0x800) ? O_NONBLOCK_ : 0);
	if (type & 0x800) { u_long nb = 1; ioctlsocket(s, FIONBIO, &nb); }
	const int fd = new_fd(e);
	log("[elf] socket(%d, %d, %d): fd %d", family, type, proto, fd);
	return fd;
}
// VPMU_ELF_PORT=<the program's>=<another>: where it listens in place of its own, which another program may have
uint16_t port_for(uint16_t port)
{
	const char *v = getenv("VPMU_ELF_PORT");
	unsigned its = 0, other = 0;
	return v && sscanf(v, "%u=%u", &its, &other) == 2 && its == port && other && other < 65536 ? uint16_t(other) : port;
}
int l_bind(int fd, const void *addr, uint32_t len)
{
	int err;
	const SOCKET s = sock_of(fd, err);
	if (s == INVALID_SOCKET) return fail(err);
	auto a = addr_to_win(addr, int(len));
	uint16_t f;
	memcpy(&f, a.data(), 2);
	if (f == AF_INET && len >= 8) {
		uint32_t ip;
		memcpy(&ip, a.data() + 4, 4);
		if (ip == 0) { ip = htonl(INADDR_LOOPBACK); memcpy(a.data() + 4, &ip, 4); }
		uint16_t port;
		memcpy(&port, a.data() + 2, 2);
		port = htons(port_for(ntohs(port)));
		memcpy(a.data() + 2, &port, 2);
		log("[elf] bind fd %d: 127.0.0.1:%u", fd, ntohs(port));
	}
	return bind(s, reinterpret_cast<const sockaddr *>(a.data()), int(len)) ? err_wsa() : 0;
}
int l_listen(int fd, int backlog)
{
	int err;
	const SOCKET s = sock_of(fd, err);
	if (s == INVALID_SOCKET) return fail(err);
	return listen(s, backlog) ? err_wsa() : 0;
}
int l_accept(int fd, void *addr, uint32_t *len)
{
	int err;
	const SOCKET s = sock_of(fd, err);
	if (s == INVALID_SOCKET) return fail(err);
	sockaddr_storage ss;
	int sl = sizeof ss;
	fd_used(fd, fd_use::read);
	const SOCKET c = accept(s, reinterpret_cast<sockaddr *>(&ss), &sl);
	if (c == INVALID_SOCKET) return err_wsa();
	// Linux's accepted socket blocks whatever the listener's mode; Windows' takes the listener's (pinprog listens
	// without blocking, then reads the connection with fgets on a thread of its own: EAGAIN ended it)
	u_long blocking = 0;
	ioctlsocket(c, FIONBIO, &blocking);
	if (addr && len) { const int n = std::min<int>(sl, int(*len)); memcpy(addr, &ss, size_t(n)); addr_to_linux(addr, n); *len = uint32_t(sl); }
	auto e = std::make_shared<fd_entry>();
	e->k = kind::sock;
	e->s = c;
	e->flags = 2;
	return new_fd(e);
}
// A program may connect before the other one listens (Alien's display program does, once): Windows tries for 2 s, and the
// listener is reached. In Windows' container (src/vpmu_common/vpmu_container.h, VPMU_CONTAINER) such a try is never taken,
// and ends after 20 s: so each try is refused at once here (no SYN again), and there are more for those 2 s
int connect_late(SOCKET s, const sockaddr *a, int len)
{
	static const bool contained = getenv("VPMU_CONTAINER") && !strcmp(getenv("VPMU_CONTAINER"), "1");
	int type = 0, size = sizeof type;
	if (!contained || getsockopt(s, SOL_SOCKET, SO_TYPE, reinterpret_cast<char *>(&type), &size) || type != SOCK_STREAM) return connect(s, a, len);
	TCP_INITIAL_RTO_PARAMETERS once {};
	once.Rtt = 300;
	once.MaxSynRetransmissions = TCP_INITIAL_RTO_NO_SYN_RETRANSMISSIONS;
	DWORD got = 0;
	WSAIoctl(s, SIO_TCP_INITIAL_RTO, &once, sizeof once, nullptr, 0, &got, nullptr, nullptr);
	const ULONGLONG until = GetTickCount64() + 2000;
	for (;;) {
		const int r = connect(s, a, len);
		if (!r || WSAGetLastError() != WSAECONNREFUSED || GetTickCount64() > until) return r;
		Sleep(50);
	}
}
int l_connect(int fd, const void *addr, uint32_t len)
{
	int err;
	const SOCKET s = sock_of(fd, err);
	if (s == INVALID_SOCKET) return fail(err);
	auto a = addr_to_win(addr, int(len));
	const int r = connect_late(s, reinterpret_cast<const sockaddr *>(a.data()), int(len)) ? err_wsa() : 0;
	// where the program connects, and how it went: the first few (a program that retries each second says so once)
	static std::atomic<int> told { 0 };
	uint16_t f;
	memcpy(&f, a.data(), 2);
	if (f == AF_INET && len >= 8 && (r == 0 || told++ < 3)) {
		uint8_t ip[4];
		uint16_t port;
		memcpy(ip, a.data() + 4, 4);
		memcpy(&port, a.data() + 2, 2);
		log("[elf] connect fd %d: %u.%u.%u.%u:%u, %s", fd, ip[0], ip[1], ip[2], ip[3], ntohs(port),
			r == 0 ? "connected" : ("error " + std::to_string(linux_errno())).c_str());
	}
	return r;
}
int win_flags(int f) { return (f & 2) | ((f & 0x100) ? MSG_WAITALL : 0) | (f & 1); }
int64_t l_send(int fd, const void *buf, size_t n, int flags)
{
	int err;
	const SOCKET s = sock_of(fd, err);
	if (s == INVALID_SOCKET) return fail(err);
	const int r = send(s, static_cast<const char *>(buf), int(n), win_flags(flags));
	if (r != SOCKET_ERROR) return r;
	err_wsa();
	if (linux_errno() == L_EAGAIN) fd_used(fd, fd_use::full);
	return -1;
}
int64_t l_sendto(int fd, const void *buf, size_t n, int flags, const void *addr, uint32_t len)
{
	int err;
	const SOCKET s = sock_of(fd, err);
	if (s == INVALID_SOCKET) return fail(err);
	std::vector<uint8_t> a;
	if (addr) a = addr_to_win(addr, int(len));
	const int r = sendto(s, static_cast<const char *>(buf), int(n), win_flags(flags), addr ? reinterpret_cast<const sockaddr *>(a.data()) : nullptr, int(len));
	return r == SOCKET_ERROR ? err_wsa() : r;
}
int64_t l_recv(int fd, void *buf, size_t n, int flags)
{
	int err;
	const SOCKET s = sock_of(fd, err);
	if (s == INVALID_SOCKET) return fail(err);
	fd_used(fd, fd_use::read);
	const int r = recv(s, static_cast<char *>(buf), int(n), win_flags(flags));
	return r == SOCKET_ERROR ? err_wsa() : r;
}
int64_t l_recvfrom(int fd, void *buf, size_t n, int flags, void *addr, uint32_t *len)
{
	int err;
	const SOCKET s = sock_of(fd, err);
	if (s == INVALID_SOCKET) return fail(err);
	sockaddr_storage ss;
	int sl = sizeof ss;
	const int r = recvfrom(s, static_cast<char *>(buf), int(n), win_flags(flags), reinterpret_cast<sockaddr *>(&ss), &sl);
	if (r == SOCKET_ERROR) return err_wsa();
	if (addr && len) { const int c = std::min<int>(sl, int(*len)); memcpy(addr, &ss, size_t(c)); addr_to_linux(addr, c); *len = uint32_t(sl); }
	return r;
}
int l_shutdown(int fd, int how)
{
	int err;
	const SOCKET s = sock_of(fd, err);
	if (s == INVALID_SOCKET) return fail(err);
	return shutdown(s, how) ? err_wsa() : 0;
}
bool sockopt_to_win(int level, int name, int &wl, int &wn)
{
	if (level == 1) { // SOL_SOCKET
		wl = SOL_SOCKET;
		switch (name) {
		case 2: wn = SO_REUSEADDR; return true;
		case 4: wn = SO_ERROR; return true;
		case 6: wn = SO_BROADCAST; return true;
		case 7: wn = SO_SNDBUF; return true;
		case 8: wn = SO_RCVBUF; return true;
		case 9: wn = SO_KEEPALIVE; return true;
		case 13: wn = SO_LINGER; return true;
		case 20: wn = SO_RCVTIMEO; return true;
		case 21: wn = SO_SNDTIMEO; return true;
		case 3: wn = SO_TYPE; return true;
		}
		return false;
	}
	wl = level;
	wn = name;
	return level == 6 || level == 0 || level == 41;
}
int l_setsockopt(int fd, int level, int name, const void *val, uint32_t len)
{
	int err;
	const SOCKET s = sock_of(fd, err);
	if (s == INVALID_SOCKET) return fail(err);
	int wl, wn;
	if (!sockopt_to_win(level, name, wl, wn)) { log("[elf] setsockopt(%d, %d): left", level, name); return 0; }
	if (wl == SOL_SOCKET && (wn == SO_RCVTIMEO || wn == SO_SNDTIMEO) && len >= 16) {
		const int64_t *tv = static_cast<const int64_t *>(val);
		const DWORD ms = DWORD(tv[0] * 1000 + tv[1] / 1000);
		return setsockopt(s, wl, wn, reinterpret_cast<const char *>(&ms), 4) ? err_wsa() : 0;
	}
	return setsockopt(s, wl, wn, static_cast<const char *>(val), int(len)) ? err_wsa() : 0;
}
int l_getsockopt(int fd, int level, int name, void *val, uint32_t *len)
{
	int err;
	const SOCKET s = sock_of(fd, err);
	if (s == INVALID_SOCKET) return fail(err);
	int wl, wn;
	if (!sockopt_to_win(level, name, wl, wn)) { memset(val, 0, *len); return 0; }
	int l = int(*len);
	if (getsockopt(s, wl, wn, static_cast<char *>(val), &l)) return err_wsa();
	if (wl == SOL_SOCKET && wn == SO_ERROR && l >= 4) {
		int *v = static_cast<int *>(val);
		if (*v) *v = wsa_to_linux(*v);
	}
	*len = uint32_t(l);
	return 0;
}
int name_of(int fd, void *addr, uint32_t *len, bool peer)
{
	int err;
	const SOCKET s = sock_of(fd, err);
	if (s == INVALID_SOCKET) return fail(err);
	sockaddr_storage ss;
	int sl = sizeof ss;
	if ((peer ? getpeername : getsockname)(s, reinterpret_cast<sockaddr *>(&ss), &sl)) return err_wsa();
	const int c = std::min<int>(sl, int(*len));
	memcpy(addr, &ss, size_t(c));
	addr_to_linux(addr, c);
	*len = uint32_t(sl);
	return 0;
}
int l_getpeername(int fd, void *a, uint32_t *l) { return name_of(fd, a, l, true); }
int l_getsockname(int fd, void *a, uint32_t *l) { return name_of(fd, a, l, false); }
uint32_t l_inet_addr(const char *s) { in_addr a; return inet_pton(AF_INET, s, &a) == 1 ? a.s_addr : 0xffffffffu; }

struct laddrinfo { int flags, family, socktype, protocol; uint32_t addrlen; uint32_t pad; void *addr; char *canonname; laddrinfo *next; };
int l_getaddrinfo(const char *node, const char *service, const laddrinfo *hints, laddrinfo **res)
{
	addrinfo h = {}, *wr = nullptr;
	if (hints) { h.ai_flags = hints->flags & 0x7; h.ai_family = family_to_win(hints->family); h.ai_socktype = hints->socktype; h.ai_protocol = hints->protocol; }
	const int r = getaddrinfo(node, service, hints ? &h : nullptr, &wr);
	log("[elf] getaddrinfo %s %s: %d", node ? node : "-", service ? service : "-", r);
	if (r) return -2; // EAI_NONAME
	laddrinfo *head = nullptr, **tail = &head;
	for (addrinfo *p = wr; p; p = p->ai_next) {
		laddrinfo *l = static_cast<laddrinfo *>(libc_malloc(sizeof(laddrinfo) + p->ai_addrlen));
		memset(l, 0, sizeof *l);
		l->flags = p->ai_flags; l->family = family_to_linux(p->ai_family); l->socktype = p->ai_socktype; l->protocol = p->ai_protocol;
		l->addrlen = uint32_t(p->ai_addrlen);
		l->addr = l + 1;
		memcpy(l->addr, p->ai_addr, p->ai_addrlen);
		addr_to_linux(l->addr, int(p->ai_addrlen));
		*tail = l;
		tail = &l->next;
	}
	freeaddrinfo(wr);
	*res = head;
	return 0;
}
void l_freeaddrinfo(laddrinfo *p) { while (p) { laddrinfo *n = p->next; libc_free(p); p = n; } }
const char *l_gai_strerror(int) { return "Name or service not known"; }
int l_getnameinfo(const void *sa, uint32_t len, char *host, uint32_t hl, char *serv, uint32_t sl, int flags)
{
	auto a = addr_to_win(sa, int(len));
	return getnameinfo(reinterpret_cast<const sockaddr *>(a.data()), int(len), host, hl, serv, sl, flags & 0x1f) ? -2 : 0;
}
struct lhostent { char *name; char **aliases; int addrtype; int length; char **addr_list; };
lhostent *l_gethostbyname(const char *name)
{
	thread_local lhostent h;
	thread_local char hname[256];
	thread_local uint32_t addr;
	thread_local char *list[2], *aliases[1];
	in_addr a;
	if (inet_pton(AF_INET, name, &a) != 1) {
		addrinfo hints = {}, *r = nullptr;
		hints.ai_family = AF_INET;
		if (getaddrinfo(name, nullptr, &hints, &r) || !r) return nullptr;
		a = reinterpret_cast<sockaddr_in *>(r->ai_addr)->sin_addr;
		freeaddrinfo(r);
	}
	addr = a.s_addr;
	snprintf(hname, sizeof hname, "%s", name);
	list[0] = reinterpret_cast<char *>(&addr);
	list[1] = nullptr;
	aliases[0] = nullptr;
	h = { hname, aliases, 2, 4, list };
	return &h;
}

// ---- select and poll: when every fd is a socket, one wait in the kernel for all of them (WSAPoll, the program's
// own timeout); else every fd's state, checked each millisecond. (A look each millisecond woke each of vidprog's
// GStreamer threads a thousand times a second: most of its time.)

// Linux's poll events to WSAPoll's and back. A closed peer: Windows says POLLHUP, Linux POLLIN (a read gives 0)
short events_to_win(int16_t e) { return short(((e & 1) ? POLLRDNORM : 0) | ((e & 4) ? POLLWRNORM : 0)); }
int16_t events_from_win(short r, int16_t asked)
{
	int16_t out = 0;
	if (r & (POLLRDNORM | POLLRDBAND)) out |= 1;
	if (r & POLLWRNORM) out |= 4;
	if (r & POLLERR) out |= 8;
	if (r & POLLHUP) out |= int16_t(0x10 | (asked & 1));
	if (r & POLLNVAL) out |= 0x20;
	return out;
}

bool readable(fd_entry &e)
{
	switch (e.k) {
	case kind::sock: { WSAPOLLFD p = { e.s, POLLRDNORM, 0 }; return WSAPoll(&p, 1, 0) > 0 && (p.revents & (POLLRDNORM | POLLHUP | POLLERR)); }
	case kind::pipe_r: { DWORD avail = 0; return !PeekNamedPipe(e.h, nullptr, 0, nullptr, &avail, nullptr) || avail > 0; }
	case kind::out: return false;
	default: return true;
	}
}
bool writable(fd_entry &e)
{
	if (e.k == kind::sock) { WSAPOLLFD p = { e.s, POLLWRNORM, 0 }; return WSAPoll(&p, 1, 0) > 0 && (p.revents & (POLLWRNORM | POLLHUP | POLLERR)); }
	return e.k != kind::pipe_r;
}
struct ltimeval { int64_t sec, usec; };
// WSAPoll for ms (-1: no limit), in turns short enough that a pthread_cancel is seen
int wait_socks(WSAPOLLFD *p, ULONG n, int64_t ms)
{
	const uint64_t start = now_ns_monotonic();
	for (int64_t left = ms;;) {
		const int turn = int(left < 0 ? k_cancel_look_ms : std::min(left, k_cancel_look_ms));
		const int r = WSAPoll(p, n, turn);
		if (r) return r;
		cancel_point();
		if (ms < 0) continue;
		left = ms - int64_t(now_ns_monotonic() - start) / 1000000;
		if (left <= 0) return 0;
	}
}
int l_select(int n, uint64_t *r, uint64_t *w, uint64_t *x, ltimeval *tv)
{
	cancel_point();
	const uint64_t start = now_ns_monotonic();
	const int64_t limit = tv ? tv->sec * 1000000000 + tv->usec * 1000 : -1;
	uint64_t ri[16] = {}, wi[16] = {};
	const int words = (n + 63) / 64;
	for (int i = 0; i < words && i < 16; i++) { if (r) ri[i] = r[i]; if (w) wi[i] = w[i]; }
	{
		// all sockets: one WSAPoll
		WSAPOLLFD wp[64];
		int fds[64], m = 0;
		bool socks = true;
		for (int fd = 0; fd < n && fd < 1024 && socks; fd++) {
			const bool wr = (ri[fd / 64] >> (fd % 64)) & 1, ww = (wi[fd / 64] >> (fd % 64)) & 1;
			if (!wr && !ww) continue;
			auto e = get_fd(fd);
			if (!e) return fail(L_EBADF);
			if (e->k != kind::sock || m == 64) { socks = false; break; }
			wp[m] = { e->s, short((wr ? POLLRDNORM : 0) | (ww ? POLLWRNORM : 0)), 0 };
			fds[m++] = fd;
		}
		if (socks && m) {
			if (wait_socks(wp, ULONG(m), limit < 0 ? -1 : (limit + 999999) / 1000000) == SOCKET_ERROR) return err_wsa();
			int count = 0;
			uint64_t ro[16] = {}, wo[16] = {};
			for (int j = 0; j < m; j++) {
				const int fd = fds[j];
				const short rv = wp[j].revents;
				if ((wp[j].events & POLLRDNORM) && (rv & (POLLRDNORM | POLLRDBAND | POLLHUP | POLLERR))) { ro[fd / 64] |= 1ull << (fd % 64); count++; }
				if ((wp[j].events & POLLWRNORM) && (rv & (POLLWRNORM | POLLHUP | POLLERR))) { wo[fd / 64] |= 1ull << (fd % 64); count++; }
			}
			for (int i = 0; i < words && i < 16; i++) { if (r) r[i] = ro[i]; if (w) w[i] = wo[i]; if (x) x[i] = 0; }
			return count;
		}
	}
	for (;;) {
		int count = 0;
		uint64_t ro[16] = {}, wo[16] = {};
		for (int fd = 0; fd < n && fd < 1024; fd++) {
			const bool wr = (ri[fd / 64] >> (fd % 64)) & 1, ww = (wi[fd / 64] >> (fd % 64)) & 1;
			if (!wr && !ww) continue;
			auto e = get_fd(fd);
			if (!e) return fail(L_EBADF);
			if (wr && readable(*e)) { ro[fd / 64] |= 1ull << (fd % 64); count++; }
			if (ww && writable(*e)) { wo[fd / 64] |= 1ull << (fd % 64); count++; }
		}
		if (count || (limit >= 0 && int64_t(now_ns_monotonic() - start) >= limit)) {
			for (int i = 0; i < words && i < 16; i++) { if (r) r[i] = ro[i]; if (w) w[i] = wo[i]; if (x) x[i] = 0; }
			return count;
		}
		Sleep(1);
		cancel_point();
	}
}
struct lpollfd { int fd; int16_t events, revents; };
int l_poll(lpollfd *p, uint64_t n, int timeout)
{
	cancel_point();
	const uint64_t start = now_ns_monotonic();
	if (n && n <= 64) {
		// all sockets: one WSAPoll
		WSAPOLLFD wp[64];
		uint64_t at[64];
		ULONG m = 0;
		bool socks = true;
		for (uint64_t i = 0; i < n && socks; i++) {
			p[i].revents = 0;
			if (p[i].fd < 0) continue;
			auto e = get_fd(p[i].fd);
			const short ev = events_to_win(p[i].events);
			if (!e || e->k != kind::sock || !ev) { socks = false; break; }
			wp[m] = { e->s, ev, 0 };
			at[m++] = i;
		}
		if (socks && m) {
			if (wait_socks(wp, m, timeout < 0 ? -1 : timeout) == SOCKET_ERROR) return err_wsa();
			int count = 0;
			for (ULONG j = 0; j < m; j++) {
				p[at[j]].revents = events_from_win(wp[j].revents, p[at[j]].events);
				if (p[at[j]].revents) count++;
			}
			return count;
		}
	}
	for (;;) {
		int count = 0;
		for (uint64_t i = 0; i < n; i++) {
			p[i].revents = 0;
			if (p[i].fd < 0) continue;
			auto e = get_fd(p[i].fd);
			if (!e) { p[i].revents = 0x20; count++; continue; } // POLLNVAL
			if ((p[i].events & 1) && readable(*e)) p[i].revents |= 1;
			if ((p[i].events & 4) && writable(*e)) p[i].revents |= 4;
			if (p[i].revents) count++;
		}
		if (count || timeout == 0 || (timeout > 0 && int64_t(now_ns_monotonic() - start) >= int64_t(timeout) * 1000000)) return count;
		Sleep(1);
		cancel_point();
	}
}

// ppoll: poll with a timespec (the signal mask: none here, no signals come)
struct ltimespec { int64_t sec, nsec; };
int l_ppoll(lpollfd *p, uint64_t n, const ltimespec *ts, const void *)
{
	const int timeout = ts ? int(std::min<int64_t>(ts->sec * 1000 + (ts->nsec + 999999) / 1000000, INT32_MAX)) : -1;
	return l_poll(p, n, timeout);
}

// socketpair (GStreamer's GstPoll wakes its loops through one): two connected sockets of the loopback, as an
// AF_UNIX pair would be
int l_socketpair(int family, int type, int, int *sv)
{
	if (family != 1 || (type & 0xf) != 1) return fail(L_EOPNOTSUPP);
	SOCKET l = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), a = INVALID_SOCKET, b = INVALID_SOCKET;
	sockaddr_in in {};
	in.sin_family = AF_INET;
	in.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	int len = sizeof in;
	bool ok = l != INVALID_SOCKET && !bind(l, reinterpret_cast<sockaddr *>(&in), sizeof in) && !listen(l, 1) &&
		!getsockname(l, reinterpret_cast<sockaddr *>(&in), &len);
	if (ok) b = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	ok = ok && b != INVALID_SOCKET && !connect(b, reinterpret_cast<sockaddr *>(&in), sizeof in);
	if (ok) a = accept(l, nullptr, nullptr);
	if (l != INVALID_SOCKET) closesocket(l);
	if (!ok || a == INVALID_SOCKET) {
		const int e = WSAGetLastError();
		if (a != INVALID_SOCKET) closesocket(a);
		if (b != INVALID_SOCKET) closesocket(b);
		return fail(wsa_to_linux(e));
	}
	for (SOCKET s : { a, b }) {
		BOOL one = TRUE;
		setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&one), sizeof one);
		u_long nb = (type & 0x800) ? 1 : 0;
		ioctlsocket(s, FIONBIO, &nb);
	}
	for (int i = 0; i < 2; i++) {
		auto e = std::make_shared<fd_entry>();
		e->k = kind::sock;
		e->s = i ? b : a;
		e->flags = 2 | ((type & 0x800) ? O_NONBLOCK_ : 0);
		sv[i] = new_fd(e);
	}
	return 0;
}

// ---- memory mappings

struct mapping { uint8_t *base; size_t size; };
std::mutex g_map_lock;
std::map<uintptr_t, mapping> g_mappings;

DWORD prot_to_win(int p)
{
	const bool r = p & 1, w = p & 2, x = p & 4;
	if (x) return w ? PAGE_EXECUTE_READWRITE : r ? PAGE_EXECUTE_READ : PAGE_EXECUTE;
	if (w) return PAGE_READWRITE;
	if (r) return PAGE_READONLY;
	return PAGE_NOACCESS;
}
void *l_mmap(void *addr, size_t len, int prot, int flags, int fd, int64_t off)
{
	const size_t size = (len + 4095) & ~size_t(4095);
	if (flags & 0x10) { // MAP_FIXED: inside a mapping of ours, made fresh
		std::lock_guard<std::mutex> l(g_map_lock);
		auto it = g_mappings.upper_bound(uintptr_t(addr));
		if (it != g_mappings.begin()) {
			--it;
			if (uintptr_t(addr) + size <= it->first + it->second.size) {
				VirtualAlloc(addr, size, MEM_COMMIT, PAGE_READWRITE);
				memset(addr, 0, size);
				DWORD old;
				VirtualProtect(addr, size, prot_to_win(prot), &old);
				return addr;
			}
		}
		log("[elf] mmap MAP_FIXED at %p: not in a mapping of ours", addr);
		linux_errno() = L_ENOMEM;
		return reinterpret_cast<void *>(-1);
	}
	uint8_t *p = static_cast<uint8_t *>(VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
	if (!p) { linux_errno() = L_ENOMEM; return reinterpret_cast<void *>(-1); }
	if (!(flags & 0x20) && fd >= 0) { // a file's contents, a copy
		auto e = get_fd(fd);
		if (!e) { VirtualFree(p, 0, MEM_RELEASE); linux_errno() = L_EBADF; return reinterpret_cast<void *>(-1); }
		if (flags & 1) log("[elf] mmap MAP_SHARED of %s: a copy (changes stay here)", e->path.c_str());
		const int64_t at = l_lseek(fd, 0, 1);
		l_lseek(fd, off, 0);
		size_t got = 0;
		while (got < len) {
			const int64_t r = read_entry(*e, p + got, len - got);
			if (r <= 0) break;
			got += size_t(r);
		}
		l_lseek(fd, at, 0);
	}
	DWORD old;
	if (prot != 3) VirtualProtect(p, size, prot_to_win(prot), &old);
	std::lock_guard<std::mutex> l(g_map_lock);
	g_mappings[uintptr_t(p)] = { p, size };
	return p;
}
int l_munmap(void *addr, size_t len)
{
	const size_t size = (len + 4095) & ~size_t(4095);
	std::lock_guard<std::mutex> l(g_map_lock);
	auto it = g_mappings.find(uintptr_t(addr));
	if (it != g_mappings.end() && size >= it->second.size) {
		VirtualFree(it->second.base, 0, MEM_RELEASE);
		g_mappings.erase(it);
		return 0;
	}
	it = g_mappings.upper_bound(uintptr_t(addr));
	if (it != g_mappings.begin()) {
		--it;
		if (uintptr_t(addr) >= it->first && uintptr_t(addr) + size <= it->first + it->second.size) {
			VirtualFree(addr, size, MEM_DECOMMIT);
			return 0;
		}
	}
	return fail(L_EINVAL);
}
int l_mprotect(void *addr, size_t len, int prot)
{
	DWORD old;
	if (!VirtualProtect(addr, (len + 4095) & ~size_t(4095), prot_to_win(prot), &old)) return fail(L_ENOMEM);
	return 0;
}

} // namespace

// ---- for the rest of the host

bool set_root(const std::string &host_dir, std::string &error)
{
	std::lock_guard<std::mutex> l(g_fs_lock);
	g_root = host_dir;
	while (g_root.size() > 1 && g_root.back() == '/') g_root.pop_back();
	// a root through a zip: the zip's tree
	for (size_t at = g_root.find('/'); ; at = g_root.find('/', at + 1)) {
		const std::string part = g_root.substr(0, at);
		if (part.size() > 4 && !_stricmp(part.c_str() + part.size() - 4, ".zip")) {
			const DWORD a = GetFileAttributesW(wide(part).c_str());
			if (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY)) {
				auto z = std::make_unique<spooky_zip::index>();
				if (!z->open(wide(part), error)) return false;
				g_zip = std::move(z);
				g_zip_path = part;
				bool into;
				const spooky_zip::entry *top = zipped(g_root, into);
				if (!top || !top->dir) { error = "the set's zip has no " + g_root.substr(part.size()); return false; }
				log("[elf] the root: %s in the set's zip (%zu files, %.1f GB, read where they lie)%s", g_root.substr(part.size() + 1).c_str(),
					g_zip->files(), double(g_zip->bytes()) / 1e9, g_zip->packed() ? "; some files are compressed and not served" : "");
				return true;
			}
		}
		if (at == std::string::npos) break;
	}
	return true;
}
void set_upper(const std::string &host_dir) { std::lock_guard<std::mutex> l(g_fs_lock); g_upper = host_dir; make_dirs(host_dir); }
void add_map(const std::string &linux_prefix, const std::string &host_dir)
{
	std::lock_guard<std::mutex> l(g_fs_lock);
	std::string p = linux_prefix;
	while (p.size() > 1 && p.back() == '/') p.pop_back();
	g_maps.push_back({ p, host_dir });
	make_dirs(host_dir);
}
bool host_file(const std::string &host) { std::lock_guard<std::mutex> l(g_fs_lock); return host_exists(host); }
bool read_host(const std::string &host, std::vector<uint8_t> &out, size_t most)
{
	bool into;
	const spooky_zip::entry *z;
	{
		std::lock_guard<std::mutex> l(g_fs_lock);
		z = zipped(host, into);
	}
	if (!into) {
		HANDLE f = CreateFileW(wide(host).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
		if (f == INVALID_HANDLE_VALUE) return false;
		LARGE_INTEGER size;
		GetFileSizeEx(f, &size);
		out.resize(std::min(most, size_t(size.QuadPart)));
		DWORD got = 0;
		size_t at = 0;
		while (at < out.size() && ReadFile(f, out.data() + at, DWORD(std::min<size_t>(out.size() - at, 1 << 30)), &got, nullptr) && got) at += got;
		CloseHandle(f);
		return at == out.size();
	}
	if (!z || z->dir) return false;
	out.resize(std::min(most, size_t(z->size)));
	size_t at = 0;
	while (at < out.size()) {
		DWORD got = 0;
		if (!g_zip->read(*z, at, out.data() + at, DWORD(std::min<size_t>(out.size() - at, 1 << 30)), got) || !got) return false;
		at += got;
	}
	return true;
}

namespace {
struct file_view {
	HANDLE file = INVALID_HANDLE_VALUE, map = nullptr;
	const uint8_t *base = nullptr;
	uint64_t size = 0;
	explicit file_view(const std::string &host)
	{
		file = CreateFileW(wide(host).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		LARGE_INTEGER n;
		if (file == INVALID_HANDLE_VALUE || !GetFileSizeEx(file, &n) || n.QuadPart <= 0) return;
		size = uint64_t(n.QuadPart);
		map = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
		if (map) base = static_cast<const uint8_t *>(MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0));
	}
	file_view(const file_view &) = delete;
	file_view &operator=(const file_view &) = delete;
	~file_view()
	{
		if (base) UnmapViewOfFile(base);
		if (map) CloseHandle(map);
		if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
	}
};
}
std::shared_ptr<const void> map_host(const std::string &host, const uint8_t *&data, size_t &size)
{
	bool into;
	const spooky_zip::entry *z;
	std::shared_ptr<file_view> v;
	{
		std::lock_guard<std::mutex> l(g_fs_lock);
		z = zipped(host, into);
		if (into) {   // one view of the set for all its files
			static std::weak_ptr<file_view> set;
			if (!z || z->dir) return nullptr;
			v = set.lock();
			if (!v) set = v = std::make_shared<file_view>(g_zip_path);
		}
	}
	if (!into) v = std::make_shared<file_view>(host);
	if (!v->base) return nullptr;
	uint64_t at = 0, n = v->size;
	if (into) {
		const uint8_t *h = v->base + z->local;
		if (z->local + 30 > v->size || memcmp(h, "PK\3\4", 4)) return nullptr;
		at = z->local + 30 + (h[26] | h[27] << 8) + (h[28] | h[29] << 8);
		n = z->size;
		if (!n || at > v->size || n > v->size - at) return nullptr;
	}
	data = v->base + at;
	size = size_t(n);
	return v;
}
void read_ahead(const std::string &linux_dir)
{
	std::thread([linux_dir] {
		const uint64_t t0 = now_ns_monotonic();
		std::vector<uint8_t> buf(1 << 20);
		size_t files = 0;
		uint64_t bytes = 0;
		// behind what the game itself reads
		auto behind = [](HANDLE h) { alignas(8) FILE_IO_PRIORITY_HINT_INFO p = { IoPriorityHintLow }; SetFileInformationByHandle(h, FileIoPriorityHintInfo, &p, sizeof p); };
		HANDLE in_zip = INVALID_HANDLE_VALUE;
		if (g_zip) { in_zip = g_zip->reopen(); behind(in_zip); }
		std::vector<std::string> dirs{ host_path(linux_dir) };
		while (!dirs.empty()) {
			const std::string dir = dirs.back();
			dirs.pop_back();
			std::map<std::string, uint8_t> names;
			list_host_dir(dir, names);
			for (auto &[name, type] : names) {
				const std::string host = dir + "/" + name;
				if (type == 4) { dirs.push_back(host); continue; }
				DWORD got = 0;
				uint64_t at = 0;
				bool into;
				if (const spooky_zip::entry *z = zipped(host, into); into) {
					while (z && at < z->size && g_zip->read(*z, at, buf.data(), DWORD(buf.size()), got, in_zip) && got) at += got;
				} else {
					HANDLE h = CreateFileW(wide(host).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
						OPEN_EXISTING, 0, nullptr);   // no FILE_FLAG_SEQUENTIAL_SCAN: Windows drops those pages first
					if (h == INVALID_HANDLE_VALUE) continue;
					behind(h);
					while (ReadFile(h, buf.data(), DWORD(buf.size()), &got, nullptr) && got) at += got;
					CloseHandle(h);
				}
				files++;
				bytes += at;
			}
		}
		if (in_zip != INVALID_HANDLE_VALUE) CloseHandle(in_zip);
		log("[elf] read ahead: %s, %zu files, %.0f MB in %.1f s", linux_dir.c_str(), files, double(bytes) / 1e6, double(now_ns_monotonic() - t0) / 1e9);
	}).detach();
}
std::string host_path(const std::string &linux_path)
{
	std::lock_guard<std::mutex> l(g_fs_lock);
	return read_path(normalize(linux_path));
}
std::string &cwd() { return g_cwd; }
int fd_open(const char *path, int flags) { return open_path(path, flags); }
int64_t fd_read(int fd, void *buf, size_t n) { return l_read(fd, buf, n); }
bool input_or_cancel(int fd)
{
	SOCKET s;
	{
		auto e = get_fd(fd);
		if (!e || !e->tty || e->k != kind::sock || (e->flags & O_NONBLOCK_)) return true;
		s = e->s;   // not the entry: a thread that ends here would keep it, and its line, open
	}
	for (;;) {
		if (cancel_asked()) return false;
		WSAPOLLFD p = { s, POLLRDNORM, 0 };
		if (WSAPoll(&p, 1, int(k_cancel_look_ms))) return true;
	}
}
int64_t fd_write(int fd, const void *buf, size_t n) { return l_write(fd, buf, n); }
int64_t fd_seek(int fd, int64_t off, int whence) { return l_lseek(fd, off, whence); }
int fd_close(int fd) { return l_close(fd); }
bool fd_valid(int fd) { return get_fd(fd) != nullptr; }
bool fd_is_tty(int fd) { auto e = get_fd(fd); return e && e->tty; }
int fd_pipe(int *fds) { return l_pipe(fds); }
int fd_of_device(std::shared_ptr<fd_device> d, int flags)
{
	auto e = std::make_shared<fd_entry>();
	e->k = kind::device;
	e->dev = std::move(d);
	e->flags = flags;
	return new_fd(e);
}
std::shared_ptr<fd_device> fd_device_of(int fd)
{
	auto e = get_fd(fd);
	return e && e->k == kind::device ? e->dev : nullptr;
}
uintptr_t fd_socket(int fd)
{
	auto e = get_fd(fd);
	return e && e->k == kind::sock ? uintptr_t(e->s) : uintptr_t(INVALID_SOCKET);
}
void tell_fd_use(void (*told)(int fd, fd_use what)) { g_fd_told = told; }
std::string root_dir() { std::lock_guard<std::mutex> l(g_fs_lock); return g_root; }

void register_files()
{
	init_fds();
#define S(n, f, sig) { n, reinterpret_cast<void *>(&f), sig }
	static const fn_entry fns[] = {
		S("open", l_open, "i:pi."),
		S("open64", l_open, "i:pi."),
		S("__open64_2", l_open_2, "i:pi"),
		S("__open_2", l_open_2, "i:pi"),
		S("creat", l_creat, "i:pi"),
		S("creat64", l_creat, "i:pi"),
		S("openat64", l_openat, "i:ipi."),
		S("openat", l_openat, "i:ipi."),
		S("__openat64_2", l_openat_2, "i:ipi"),
		S("__openat_2", l_openat_2, "i:ipi"),
		S("close", l_close, "i:i"),
		S("read", l_read, "i:ipi"),
		S("__read_chk", l_read, "i:ipi"),
		S("write", l_write, "i:ipi"),
		S("writev", l_writev, "i:ipi"),
		S("lseek64", l_lseek, "i:iii"),
		S("lseek", l_lseek, "i:iii"),
		S("fstat64", l_fstat, "i:ip"),
		S("fstat", l_fstat, "i:ip"),
		S("stat64", l_stat, "i:pp"),
		S("stat", l_stat, "i:pp"),
		S("lstat64", l_stat, "i:pp"),
		S("lstat", l_stat, "i:pp"),
		S("fstatat64", l_fstatat, "i:ippi"),
		S("fstatat", l_fstatat, "i:ippi"),
		S("__xstat64", l_xstat, "i:ipp"),
		S("__xstat", l_xstat, "i:ipp"),
		S("__lxstat64", l_xstat, "i:ipp"),
		S("__lxstat", l_xstat, "i:ipp"),
		S("__fxstat64", l_fxstat, "i:iip"),
		S("__fxstat", l_fxstat, "i:iip"),
		S("__fxstatat64", l_fxstatat, "i:iippi"),
		S("statx", l_statx, "i:ipiip"),
		S("statfs64", l_statfs, "i:pp"),
		S("fstatfs64", l_fstatfs, "i:ip"),
		S("statvfs64", l_statvfs, "i:pp"),
		S("statvfs", l_statvfs, "i:pp"),
		S("access", l_access, "i:pi"),
		S("eaccess", l_access, "i:pi"),
		S("faccessat", l_faccessat, "i:ipii"),
		S("mkdir", l_mkdir, "i:pi"),
		S("rmdir", l_rmdir, "i:p"),
		S("unlink", l_unlink, "i:p"),
		S("unlinkat", l_unlinkat, "i:ipi"),
		S("remove", l_remove, "i:p"),
		S("rename", l_rename, "i:pp"),
		S("link", l_link, "i:pp"),
		S("symlink", l_symlink, "i:pp"),
		S("readlink", l_readlink, "i:ppi"),
		S("chmod", l_ok0, "i:"),
		S("fchmod", l_ok0, "i:"),
		S("fchmodat", l_ok0, "i:"),
		S("chown", l_ok0, "i:"),
		S("fchown", l_ok0, "i:"),
		S("lchown", l_ok0, "i:"),
		S("utimensat", l_ok0, "i:"),
		S("futimens", l_ok0, "i:"),
		S("utime", l_ok0, "i:"),
		S("utimes", l_ok0, "i:"),
		S("posix_fadvise64", l_ok0, "i:"),
		S("posix_fadvise", l_ok0, "i:"),
		S("posix_madvise", l_ok0, "i:"),
		S("munlock", l_ok0, "i:"),
		S("msync", l_ok0, "i:"),
		S("fdatasync", l_fsync, "i:i"),
		S("fsync", l_fsync, "i:i"),
		S("truncate64", l_truncate, "i:pi"),
		S("truncate", l_truncate, "i:pi"),
		S("ftruncate64", l_ftruncate, "i:ii"),
		S("ftruncate", l_ftruncate, "i:ii"),
		S("sendfile64", l_sendfile, "i:iipi"),
		S("sendfile", l_sendfile, "i:iipi"),
		S("umask", l_umask, "i:i"),
		S("chdir", l_chdir, "i:p"),
		S("getcwd", l_getcwd, "p:pi"),
		S("get_current_dir_name", l_get_current_dir_name, "p:"),
		S("realpath", l_realpath, "p:pp"),
		S("__realpath_chk", l_realpath_chk, "p:ppi"),
		S("dirname", l_dirname, "p:p"),
		S("isatty", l_isatty, "i:i"),
		S("opendir", l_opendir, "p:p"),
		S("fdopendir", l_fdopendir, "p:i"),
		S("readdir64", l_readdir, "p:p"),
		S("readdir", l_readdir, "p:p"),
		S("closedir", l_closedir, "i:p"),
		S("dirfd", l_dirfd, "i:p"),
		S("rewinddir", l_rewinddir, "v:p"),
		S("alphasort64", l_alphasort, "i:pp"),
		S("alphasort", l_alphasort, "i:pp"),
		S("scandir64", l_scandir, "i:pppp"),
		S("scandir", l_scandir, "i:pppp"),
		S("glob64", l_glob, "i:pipp"),
		S("globfree64", l_globfree, "v:p"),
		S("fnmatch", l_fnmatch, "i:ppi"),
		S("dup", l_dup, "i:i"),
		S("dup2", l_dup2, "i:ii"),
		S("dup3", l_dup3, "i:iii"),
		S("fcntl64", l_fcntl, "i:ii."),
		S("fcntl", l_fcntl, "i:ii."),
		S("ioctl", l_ioctl, "i:ii."),
		S("tcgetattr", l_tcgetattr, "i:ip"),
		S("posix_openpt", l_posix_openpt, "i:i"),
		S("tcsetattr", l_tcsetattr, "i:iip"),
		S("tcflush", l_tcflush, "i:ii"),
		S("cfsetispeed", l_cfsetspeed, "i:pi"),
		S("cfsetospeed", l_cfsetspeed, "i:pi"),
		S("cfsetspeed", l_cfsetspeed, "i:pi"),
		S("cfgetispeed", l_cfgetspeed, "i:p"),
		S("cfgetospeed", l_cfgetspeed, "i:p"),
		S("cfmakeraw", l_cfmakeraw, "v:p"),
		S("tcdrain", l_tcdrain, "i:i"),
		S("pipe", l_pipe, "i:p"),
		S("pipe2", l_pipe2, "i:pi"),
		S("socket", l_socket, "i:iii"),
		S("bind", l_bind, "i:ipi"),
		S("listen", l_listen, "i:ii"),
		S("accept", l_accept, "i:ipp"),
		S("connect", l_connect, "i:ipi"),
		S("send", l_send, "i:ipii"),
		S("sendto", l_sendto, "i:ipiipi"),
		S("recv", l_recv, "i:ipii"),
		S("recvfrom", l_recvfrom, "i:ipiipp"),
		S("shutdown", l_shutdown, "i:ii"),
		S("setsockopt", l_setsockopt, "i:iiipi"),
		S("getsockopt", l_getsockopt, "i:iiipp"),
		S("getpeername", l_getpeername, "i:ipp"),
		S("getsockname", l_getsockname, "i:ipp"),
		S("inet_addr", l_inet_addr, "i:p"),
		S("getaddrinfo", l_getaddrinfo, "i:pppp"),
		S("freeaddrinfo", l_freeaddrinfo, "v:p"),
		S("gai_strerror", l_gai_strerror, "p:i"),
		S("getnameinfo", l_getnameinfo, "i:pipipii"),
		S("gethostbyname", l_gethostbyname, "p:p"),
		S("select", l_select, "i:ipppp"),
		S("poll", l_poll, "i:pii"),
		S("ppoll", l_ppoll, "i:pipp"),
		S("socketpair", l_socketpair, "i:iiip"),
		S("mmap64", l_mmap, "p:piiiii"),
		S("mmap", l_mmap, "p:piiiii"),
		S("munmap", l_munmap, "i:pi"),
		S("mprotect", l_mprotect, "i:pii"),
		S("madvise", l_ok0, "i:"),
		S("mlock", l_ok0, "i:"),
	};
#undef S
	provide("libc.so.6", fns, sizeof fns / sizeof fns[0]);
}

void set_program_path(const std::string &linux_path) { g_program_path = linux_path; }

} // namespace elf_host
