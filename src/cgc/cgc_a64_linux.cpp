// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - Linux for a 64-bit game, emulated at the system-call level. See
// cgc_a64_linux.h
//
// cgc_linux is the same for the 32-bit games: the scheduler, signals, futexes and files work alike;
// the numbers, structure layouts and the start of a program are AArch64's.

#include "cgc_a64_linux.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cmath>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
// the host's mmap protection, before the macros go: they would rename cgc_a64_memory's PROT_* members
static constexpr int HOST_PROT_READ = PROT_READ;
#undef PROT_READ
#undef PROT_WRITE
#undef PROT_EXEC
#undef PAGE_SIZE
#endif

namespace fs = std::filesystem;

namespace {

// Linux errno values (asm-generic)
enum : int64_t {
	E_PERM = 1, E_NOENT = 2, E_SRCH = 3, E_INTR = 4, E_IO = 5, E_BADF = 9, E_AGAIN = 11, E_NOMEM = 12,
	E_ACCES = 13, E_FAULT = 14, E_EXIST = 17, E_XDEV = 18, E_NODEV = 19, E_NOTDIR = 20, E_ISDIR = 21,
	E_INVAL = 22, E_MFILE = 24, E_NOTTY = 25, E_SPIPE = 29, E_ROFS = 30, E_RANGE = 34, E_NOSYS = 38,
	E_NOTEMPTY = 39, E_NOTSOCK = 88, E_OPNOTSUPP = 95, E_AFNOSUPPORT = 97, E_NETUNREACH = 101,
	E_NOTCONN = 107, E_TIMEDOUT = 110, E_CONNREFUSED = 111
};

// arm64 open() flags (its fcntl.h keeps ARM's values)
enum : uint64_t {
	O_ACCMODE_ = 3, O_WRONLY_ = 1, O_RDWR_ = 2, O_CREAT_ = 0x40, O_EXCL_ = 0x80, O_TRUNC_ = 0x200,
	O_APPEND_ = 0x400, O_NONBLOCK_ = 0x800, O_DIRECTORY_ = 0x4000
};

enum : uint32_t { S_IFDIR_ = 0040000, S_IFCHR_ = 0020000, S_IFREG_ = 0100000, S_IFLNK_ = 0120000 };

constexpr int64_t AT_FDCWD_ = -100;
constexpr uint64_t AT_SYMLINK_NOFOLLOW_ = 0x100, AT_EMPTY_PATH_ = 0x1000;
// a thread waiting for input looks again this often: input has no wake-up of its own yet
constexpr uint64_t POLL_RECHECK_NS = 1000000;
// the kernel had been up this long when the game started: no clock reads 0
constexpr uint64_t BOOT_NS = 8000000000ull;
// fp, asimd, evtstrm, crc32: a Raspberry Pi 4's Cortex-A72 has no crypto extensions. No cpuid: reading
// the ID registers from user mode is the kernel's emulation, which glibc then uses
constexpr uint64_t PROGRAM_HWCAP = 0x1 | 0x2 | 0x4 | 0x80;
// A read-only file mapping this large is lazy
constexpr uint64_t LAZY_MAP_MIN = 1u << 20;
// A page below the program for the signal return trampoline: mov x8, #139 (rt_sigreturn); svc #0
constexpr uint64_t SIGRETURN_TRAMPOLINE = cgc_a64_memory::PROGRAM_BASE - cgc_a64_memory::PAGE_SIZE;

struct syscall_name { uint32_t nr; const char *name; };
const syscall_name SYSCALL_NAMES[] = {
	{17,"getcwd"},{19,"eventfd2"},{20,"epoll_create1"},{21,"epoll_ctl"},{22,"epoll_pwait"},{23,"dup"},
	{24,"dup3"},{25,"fcntl"},{29,"ioctl"},{32,"flock"},{33,"mknodat"},{34,"mkdirat"},{35,"unlinkat"},
	{36,"symlinkat"},{37,"linkat"},{38,"renameat"},{43,"statfs"},{44,"fstatfs"},{45,"truncate"},
	{46,"ftruncate"},{47,"fallocate"},{48,"faccessat"},{49,"chdir"},{50,"fchdir"},{52,"fchmod"},
	{53,"fchmodat"},{54,"fchownat"},{55,"fchown"},{56,"openat"},{57,"close"},{59,"pipe2"},
	{61,"getdents64"},{62,"lseek"},{63,"read"},{64,"write"},{65,"readv"},{66,"writev"},{67,"pread64"},
	{68,"pwrite64"},{72,"pselect6"},{73,"ppoll"},{78,"readlinkat"},{79,"newfstatat"},{80,"fstat"},
	{81,"sync"},{82,"fsync"},{83,"fdatasync"},{88,"utimensat"},{93,"exit"},{94,"exit_group"},
	{96,"set_tid_address"},{98,"futex"},{99,"set_robust_list"},{101,"nanosleep"},{102,"getitimer"},
	{103,"setitimer"},{107,"timer_create"},{108,"timer_gettime"},{109,"timer_getoverrun"},
	{110,"timer_settime"},{111,"timer_delete"},{112,"clock_settime"},{113,"clock_gettime"},{114,"clock_getres"},
	{115,"clock_nanosleep"},{116,"syslog"},{118,"sched_setparam"},{119,"sched_setscheduler"},
	{120,"sched_getscheduler"},{121,"sched_getparam"},{122,"sched_setaffinity"},{123,"sched_getaffinity"},
	{124,"sched_yield"},{125,"sched_get_priority_max"},{126,"sched_get_priority_min"},{129,"kill"},
	{130,"tkill"},{131,"tgkill"},{132,"sigaltstack"},{133,"rt_sigsuspend"},{134,"rt_sigaction"},
	{135,"rt_sigprocmask"},{136,"rt_sigpending"},{137,"rt_sigtimedwait"},{139,"rt_sigreturn"},
	{140,"setpriority"},{141,"getpriority"},{142,"reboot"},{153,"times"},{154,"setpgid"},{155,"getpgid"},
	{157,"setsid"},{160,"uname"},{163,"getrlimit"},{164,"setrlimit"},{165,"getrusage"},{166,"umask"},
	{167,"prctl"},{169,"gettimeofday"},{170,"settimeofday"},{172,"getpid"},{173,"getppid"},
	{174,"getuid"},{175,"geteuid"},{176,"getgid"},{177,"getegid"},{178,"gettid"},{179,"sysinfo"},
	{198,"socket"},{199,"socketpair"},{200,"bind"},{201,"listen"},{202,"accept"},{203,"connect"},
	{204,"getsockname"},{205,"getpeername"},{206,"sendto"},{207,"recvfrom"},{208,"setsockopt"},
	{209,"getsockopt"},{210,"shutdown"},{211,"sendmsg"},{212,"recvmsg"},{214,"brk"},{215,"munmap"},
	{216,"mremap"},{220,"clone"},{221,"execve"},{222,"mmap"},{226,"mprotect"},{227,"msync"},
	{228,"mlock"},{230,"mlockall"},{233,"madvise"},{242,"accept4"},{260,"wait4"},{261,"prlimit64"},
	{278,"getrandom"},{279,"memfd_create"},{283,"membarrier"},{291,"statx"},{293,"rseq"},{435,"clone3"},{267,"syncfs"},
	{223,"fadvise64"},
};

const char *name_of(uint32_t nr)
{
	for (const auto &s : SYSCALL_NAMES) if (s.nr == nr) return s.name;
	return nullptr;
}

std::string hex(uint64_t v) { char b[24]; std::snprintf(b, sizeof(b), "0x%llx", (unsigned long long)v); return b; }

uint64_t host_wall_ns()
{
	return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
		std::chrono::system_clock::now().time_since_epoch()).count());
}

// A printable excerpt of guest bytes for the log
std::string excerpt(const uint8_t *p, uint64_t len)
{
	std::string s;
	const uint64_t n = std::min<uint64_t>(len, 48);
	bool text = true;
	for (uint64_t i = 0; i < n; i++) if ((p[i] < 0x20 && p[i] != '\n' && p[i] != '\r' && p[i] != '\t') || p[i] > 0x7e) text = false;
	if (text) {
		s.push_back('"');
		for (uint64_t i = 0; i < n; i++) {
			if (p[i] == '\n') s += "\\n"; else if (p[i] == '\r') s += "\\r"; else if (p[i] == '\t') s += "\\t"; else s.push_back(char(p[i]));
		}
		s.push_back('"');
	} else {
		char b[4];
		for (uint64_t i = 0; i < n; i++) { std::snprintf(b, sizeof(b), "%02x", p[i]); s += b; }
	}
	if (len > n) s += "...";
	return s;
}

// A host file mapped read-only into the host's address space, whole, for as long as the process
// runs: what the game reads and maps of its files comes from here (a lazy guest mapping points
// into it, so the host's own cache brings in only what the game touches)
struct host_view
{
	const uint8_t *data = nullptr;
	uint64_t size = 0;
};

host_view open_view(const std::string &utf8)
{
	host_view v;
#if defined(_WIN32)
	HANDLE f = CreateFileW(fs::u8path(utf8).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (f == INVALID_HANDLE_VALUE) return v;
	LARGE_INTEGER size;
	if (!GetFileSizeEx(f, &size)) { CloseHandle(f); return v; }
	v.size = uint64_t(size.QuadPart);
	if (v.size) {
		HANDLE m = CreateFileMappingW(f, nullptr, PAGE_READONLY, 0, 0, nullptr);
		if (m) {
			v.data = static_cast<const uint8_t *>(MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0));
			CloseHandle(m);
		}
		if (!v.data) v.size = 0;
	} else {
		static const uint8_t nothing = 0;
		v.data = &nothing;
	}
	CloseHandle(f);
#else
	const int fd = ::open(utf8.c_str(), O_RDONLY);
	if (fd < 0) return v;
	struct stat st;
	if (fstat(fd, &st) == 0) {
		v.size = uint64_t(st.st_size);
		if (v.size) {
			void *p = mmap(nullptr, v.size, HOST_PROT_READ, MAP_PRIVATE, fd, 0);
			if (p != MAP_FAILED) v.data = static_cast<const uint8_t *>(p); else v.size = 0;
		} else {
			static const uint8_t nothing = 0;
			v.data = &nothing;
		}
	}
	::close(fd);
#endif
	return v;
}

// The target of a symlink on the host, as written (relative or absolute); false when the path is
// not one. On Windows through the reparse point itself: MinGW's std::filesystem sees no symlinks
bool host_readlink(const std::string &utf8, std::string &target)
{
#if defined(_WIN32)
	HANDLE h = CreateFileW(fs::u8path(utf8).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
		OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
	if (h == INVALID_HANDLE_VALUE) return false;
	std::vector<uint8_t> buf(16384);
	DWORD got = 0;
	const BOOL ok = DeviceIoControl(h, 0x000900a8 /* FSCTL_GET_REPARSE_POINT */, nullptr, 0, buf.data(), DWORD(buf.size()), &got, nullptr);
	CloseHandle(h);
	if (!ok || got < 20) return false;
	uint32_t tag; std::memcpy(&tag, &buf[0], 4);
	if (tag != 0xa000000c) return false; // IO_REPARSE_TAG_SYMLINK (a junction is not a link of the card's)
	uint16_t print_off, print_len; // SymbolicLinkReparseBuffer: substitute name offset/length, print name offset/length, flags
	std::memcpy(&print_off, &buf[12], 2); std::memcpy(&print_len, &buf[14], 2);
	const wchar_t *w = reinterpret_cast<const wchar_t *>(&buf[20 + print_off]);
	const int n = WideCharToMultiByte(CP_UTF8, 0, w, print_len / 2, nullptr, 0, nullptr, nullptr);
	target.assign(size_t(n), '\0');
	WideCharToMultiByte(CP_UTF8, 0, w, print_len / 2, target.data(), n, nullptr, nullptr);
	std::replace(target.begin(), target.end(), '\\', '/');
	return true;
#else
	char b[4096];
	const ssize_t n = ::readlink(utf8.c_str(), b, sizeof(b));
	if (n < 0) return false;
	target.assign(b, size_t(n));
	return true;
#endif
}

std::map<std::string, host_view> g_views; // by host path; never unmapped while the process runs

const host_view *view_of(const std::string &host_path)
{
	auto it = g_views.find(host_path);
	if (it != g_views.end()) return it->second.data ? &it->second : nullptr;
	const host_view v = open_view(host_path);
	g_views[host_path] = v;
	return v.data ? &g_views[host_path] : nullptr;
}

} // anonymous namespace

// ---------------------------------------------------------------- files

struct cgc_a64_linux::file
{
	// data: a base file (host view or generated); written: one the game wrote; device: a /dev node,
	// the title's (cgc_a64_devices) or else a stub that logs
	enum class kind { data, written, directory, device, null, zero, random, console, pipe_read, pipe_write, eventfd } type = kind::data;
	bool title = false;
	std::string guest;
	const uint8_t *data = nullptr;
	uint64_t size = 0;
	std::shared_ptr<std::vector<uint8_t>> written;
	uint64_t flags = 0;
	struct dirent { std::string name; uint8_t type; uint64_t inode; };
	std::vector<dirent> entries;
	std::shared_ptr<std::deque<uint8_t>> pipe;
	uint64_t event_count = 0;
	bool event_semaphore = false;
	uint64_t position = 0;
};

// ---------------------------------------------------------------- setup

cgc_a64_linux::cgc_a64_linux(cgc_a64_cpu &cpu, cgc_a64_memory &mem) : m_cpu(cpu), m_mem(mem), m_hle(cpu, mem)
{
	m_mem.on_change([this](uint64_t addr, uint64_t len) { m_cpu.invalidate(addr, len); });
	m_cpu.set_fault([this](const std::string &what) { fault(what); });
	m_cpu.set_note([this](const std::string &what) { log(what); });
	m_cpu.set_counter([this]() { return now_ns() / 1000 * cgc_a64_cpu::COUNTER_HZ / 1000000; });
}

cgc_a64_linux::~cgc_a64_linux() = default;

void cgc_a64_linux::log(const std::string &line) const
{
	if (m_cfg.log) m_cfg.log(line);
}

void cgc_a64_linux::stop(const std::string &reason)
{
	m_status = status::stopped;
	m_stop_reason = reason;
	m_cpu.end_slice();
	log("stop: " + reason);
}

uint64_t cgc_a64_linux::now_ns() const
{
	return m_cycles / m_cfg.clock_hz * 1000000000ull + m_cycles % m_cfg.clock_hz * 1000000000ull / m_cfg.clock_hz;
}

size_t cgc_a64_linux::thread_count() const
{
	size_t n = 0;
	for (const auto &t : m_threads) if (t->st != thread::state::done) n++;
	return n;
}

void cgc_a64_linux::fault(const std::string &what)
{
	if (m_status != status::running) return;
	stop(what + ", thread " + std::to_string(m_current ? m_current->tid : 0) + (m_current ? " (" + m_current->name + ")" : "") +
		"\n  callers:" + guess_backtrace());
}

uint64_t cgc_a64_linux::elf_span(const std::vector<uint8_t> &elf)
{
	uint64_t span = 0, phoff;
	uint16_t phnum, phentsize;
	std::memcpy(&phoff, &elf[32], 8);
	std::memcpy(&phentsize, &elf[54], 2);
	std::memcpy(&phnum, &elf[56], 2);
	for (uint32_t k = 0; k < phnum; k++) {
		const size_t o = phoff + size_t(k) * phentsize;
		uint32_t t; uint64_t va, ms;
		std::memcpy(&t, &elf[o], 4); std::memcpy(&va, &elf[o + 16], 8); std::memcpy(&ms, &elf[o + 40], 8);
		if (t == 1) span = std::max(span, va + ms);
	}
	return span;
}

bool cgc_a64_linux::load_elf(const std::vector<uint8_t> &elf, uint64_t bias, uint64_t &entry, uint64_t &phdr, uint64_t &phnum,
	uint64_t &image_end, std::string &interp, std::string &error)
{
	auto u16 = [&](size_t o) { uint16_t v; std::memcpy(&v, &elf[o], 2); return v; };
	auto u32 = [&](size_t o) { uint32_t v; std::memcpy(&v, &elf[o], 4); return v; };
	auto u64 = [&](size_t o) { uint64_t v; std::memcpy(&v, &elf[o], 8); return v; };
	if (elf.size() < 64 || std::memcmp(elf.data(), "\x7f" "ELF", 4) || elf[4] != 2 || elf[5] != 1 || u16(18) != 183) {
		error = "not a 64-bit little-endian AArch64 ELF"; return false;
	}
	const uint16_t type = u16(16);
	if (type != 2 && type != 3) { error = "neither a program nor a shared object"; return false; }
	entry = bias + u64(24);
	const uint64_t phoff = u64(32);
	const uint16_t phentsize = u16(54);
	phnum = u16(56);
	phdr = 0;
	image_end = 0;
	interp.clear();
	for (uint32_t i = 0; i < phnum; i++) {
		const size_t o = phoff + size_t(i) * phentsize;
		if (o + 56 > elf.size()) { error = "truncated program headers"; return false; }
		const uint32_t ptype = u32(o), flags = u32(o + 4);
		const uint64_t offset = u64(o + 8), vaddr = bias + u64(o + 16), filesz = u64(o + 32), memsz = u64(o + 40);
		if (ptype == 3) { // PT_INTERP
			if (offset + filesz > elf.size()) { error = "PT_INTERP outside the file"; return false; }
			interp.assign(reinterpret_cast<const char *>(&elf[offset]), size_t(filesz));
			while (!interp.empty() && interp.back() == '\0') interp.pop_back();
			continue;
		}
		if (ptype == 6) phdr = vaddr; // PT_PHDR
		if (ptype != 1) continue;
		if (offset + filesz > elf.size() || filesz > memsz) { error = "segment outside the file"; return false; }
		const uint64_t page = vaddr & ~(cgc_a64_memory::PAGE_SIZE - 1);
		const uint8_t prot = uint8_t(((flags & 4) ? cgc_a64_memory::PROT_READ : 0) | ((flags & 2) ? cgc_a64_memory::PROT_WRITE : 0) | ((flags & 1) ? cgc_a64_memory::PROT_EXEC : 0));
		if (!m_mem.map(page, vaddr + memsz - page, prot)) { error = "no room for a segment at " + hex(vaddr); return false; }
		uint8_t *dst = m_mem.host(vaddr, memsz);
		std::memcpy(dst, &elf[offset], size_t(filesz));
		if (flags & 1) {
			m_code_ranges.push_back({ vaddr, vaddr + memsz });
			if (!bias || bias == cgc_a64_memory::PROGRAM_BASE) { if (!m_text_lo || vaddr < m_text_lo) m_text_lo = vaddr; m_text_hi = std::max(m_text_hi, vaddr + memsz); }
		}
		if (!phdr && offset <= phoff && phoff < offset + filesz) phdr = vaddr + (phoff - offset);
		image_end = std::max(image_end, vaddr + memsz);
	}
	return true;
}

bool cgc_a64_linux::build_stack(uint64_t entry, uint64_t phdr, uint64_t phnum, uint64_t interp_base, uint64_t &sp, std::string &error)
{
	if (!m_mem.map(cgc_a64_memory::STACK_TOP - cgc_a64_memory::STACK_SIZE, cgc_a64_memory::STACK_SIZE, cgc_a64_memory::PROT_READ | cgc_a64_memory::PROT_WRITE)) {
		error = "no room for the stack"; return false;
	}
	uint64_t cursor = cgc_a64_memory::STACK_TOP;
	auto push_bytes = [&](const void *p, uint64_t n) { cursor -= n; return m_mem.write(cursor, p, n) ? cursor : 0ull; };
	auto push_string = [&](const std::string &s) { return push_bytes(s.c_str(), s.size() + 1); };

	const uint64_t execfn = push_string(m_cfg.executable);
	std::vector<uint64_t> env;
	for (const auto &e : m_cfg.environment) env.push_back(push_string(e));
	std::vector<uint64_t> argv{ push_string(m_cfg.executable) };
	for (const auto &a : m_cfg.arguments) argv.push_back(push_string(a));
	const uint64_t platform = push_string("aarch64");
	static const uint8_t random_bytes[16] = { 0x3c, 0x91, 0x07, 0xe2, 0x5a, 0x6d, 0xb4, 0x18, 0xc7, 0x2f, 0x80, 0x4e, 0x93, 0x15, 0xa9, 0x66 };
	const uint64_t random = push_bytes(random_bytes, 16);
	cursor &= ~15ull;

	std::vector<uint64_t> v;
	v.push_back(argv.size());                    // argc
	for (uint64_t a : argv) v.push_back(a);
	v.push_back(0);
	for (uint64_t e : env) v.push_back(e);
	v.push_back(0);
	const uint64_t aux[][2] = {
		{3, phdr}, {4, 56}, {5, phnum}, {6, cgc_a64_memory::PAGE_SIZE}, {7, interp_base}, {8, 0}, {9, entry},
		{11, 0}, {12, 0}, {13, 0}, {14, 0}, {23, 0}, {17, 100}, {16, PROGRAM_HWCAP}, {26, 0},
		{51, 5120}, {25, random}, {15, platform}, {31, execfn}, {0, 0} };
	for (const auto &a : aux) { v.push_back(a[0]); v.push_back(a[1]); }
	if (v.size() & 1) v.push_back(0); // sp stays 16-byte aligned
	cursor -= v.size() * 8;
	cursor &= ~15ull;
	if (!m_mem.write(cursor, v.data(), v.size() * 8)) { error = "initial stack does not fit"; return false; }
	sp = cursor;
	return true;
}

void cgc_a64_linux::add_generated(const std::string &path, const std::string &text)
{
	m_generated.emplace_back(text.begin(), text.end());
	m_vfs.add_file(path, m_generated.back().data(), m_generated.back().size());
}

bool cgc_a64_linux::start(const config &cfg, std::string &error)
{
	m_cfg = cfg;
	if (!m_cfg.clock_hz) m_cfg.clock_hz = 1500000000;
	if (m_cfg.exe_link.empty()) m_cfg.exe_link = m_cfg.executable;
	if (!m_mem.ok()) { error = "the host would not reserve the guest's address space"; return false; }
	m_vfs = cgc_vfs();
	m_generated.clear();
	m_generated.reserve(64); // add_generated() hands out pointers into these
	m_vfs.set_root(m_cfg.root);
	m_resolve.clear();
	for (const auto &f : m_cfg.files) {
		m_vfs.add_file(f.path, f.data, f.size);
		if (f.resolve) m_resolve[f.path] = f.resolve;
	}
	// a link reads as the file it leads to (/games/game: the title's program)
	for (const auto &l : m_cfg.links) {
		const std::string target = l.second[0] == '/' ? l.second : l.first.substr(0, l.first.rfind('/') + 1) + l.second;
		for (const auto &f : m_cfg.files)
			if (f.path == target) { m_vfs.add_file(l.first, f.data, f.size); if (f.resolve) m_resolve[l.first] = f.resolve; }
	}
	for (const std::string &d : m_cfg.directories) m_vfs.add_directory(d);

	std::vector<uint8_t> elf;
	if (!read_whole(m_cfg.executable, elf)) { error = "game program not found: " + m_cfg.executable; return false; }

	// the libraries the host stands in for, where the dynamic linker looks for the machine's
	cgc_a64_hle::config hcfg;
	hcfg.trace = m_cfg.trace_hle;
	hcfg.log = m_cfg.log;
	hcfg.stand_ins = m_cfg.stand_ins;
	hcfg.read_file = [this](const std::string &path, std::vector<uint8_t> &out) { return read_whole(path, out); };
	m_hle.start(hcfg);
	for (const auto &lib : m_hle.libraries()) m_vfs.add_file(lib.path, lib.image.data(), lib.image.size());

	// what the C library reads of /proc and /sys: a Raspberry Pi 4
	std::string cpuinfo;
	for (int i = 0; i < 4; i++)
		cpuinfo += "processor\t: " + std::to_string(i) + "\nBogoMIPS\t: 108.00\nFeatures\t: fp asimd evtstrm crc32 cpuid\n"
			"CPU implementer\t: 0x41\nCPU architecture: 8\nCPU variant\t: 0x0\nCPU part\t: 0xd08\nCPU revision\t: 3\n\n";
	cpuinfo += "Revision\t: c03114\nSerial\t\t: 10000000c0ffee00\nModel\t\t: Raspberry Pi 4 Model B Rev 1.4\n";
	add_generated("/proc/cpuinfo", cpuinfo);
	add_generated("/proc/meminfo", "MemTotal:        3884096 kB\nMemFree:         3000000 kB\nMemAvailable:    3200000 kB\n");
	add_generated("/sys/devices/system/cpu/online", "0-3\n");
	add_generated("/sys/devices/system/cpu/possible", "0-3\n");

	uint64_t entry, phdr, phnum, image_end, sp;
	std::string interp;
	// a position-independent program loads where the kernel's ELF_ET_DYN_BASE would put it
	uint16_t etype; std::memcpy(&etype, &elf[16], 2);
	const uint64_t bias = etype == 3 ? cgc_a64_memory::PROGRAM_BASE : 0;
	if (!load_elf(elf, bias, entry, phdr, phnum, image_end, interp, error)) return false;
	m_mem.set_brk_base(image_end);
	m_program_bias = bias;
	const uint64_t program_entry = entry;
	uint64_t interp_base = 0, start_pc = entry;
	if (!interp.empty()) {
		std::vector<uint8_t> ld;
		if (!read_whole(interp, ld)) { error = "dynamic linker not found: " + interp; return false; }
		interp_base = m_mem.map(0, elf_span(ld), cgc_a64_memory::PROT_READ);
		if (!interp_base) { error = "no room for the dynamic linker"; return false; }
		uint64_t ld_entry, ld_phdr, ld_phnum, ld_end;
		std::string none;
		if (!load_elf(ld, interp_base, ld_entry, ld_phdr, ld_phnum, ld_end, none, error)) return false;
		start_pc = ld_entry;
		log("start: dynamic linker " + interp + " at " + hex(interp_base));
	}
	install_probes();
	if (!build_stack(program_entry, phdr, phnum, interp_base, sp, error)) return false;
	if (!m_mem.map(SIGRETURN_TRAMPOLINE, cgc_a64_memory::PAGE_SIZE, cgc_a64_memory::PROT_READ | cgc_a64_memory::PROT_EXEC)) { error = "no room for the signal trampoline"; return false; }
	m_mem.put<uint32_t>(SIGRETURN_TRAMPOLINE, 0xd2801168);     // mov x8, #139
	m_mem.put<uint32_t>(SIGRETURN_TRAMPOLINE + 4, 0xd4000001); // svc #0

	m_wall_base_ns = host_wall_ns();
	m_fds.clear();
	for (int fd = 0; fd < 3; fd++) {
		auto f = std::make_shared<file>();
		f->type = file::kind::console;
		f->guest = fd == 0 ? "stdin" : fd == 1 ? "stdout" : "stderr";
		f->flags = fd == 0 ? 0 : O_WRONLY_;
		m_fds[fd] = f;
	}
	m_cwd = m_cfg.directory.empty() ? "/" : m_cfg.directory;
	m_cycles = BOOT_NS / 1000 * (m_cfg.clock_hz / 1000000); // the uptime the kernel would show
	m_idle_cycles = 0;

	m_threads.clear();
	auto main_thread = std::make_unique<thread>();
	main_thread->tid = 100;
	main_thread->name = "game";
	main_thread->ctx.sp = sp;
	main_thread->ctx.pc = start_pc;
	main_thread->ctx.pstate = 0; // EL0
	m_current = main_thread.get();
	m_threads.push_back(std::move(main_thread));
	m_next_tid = 101;
	m_cpu.load_context(m_current->ctx);
	m_cpu.set_svc([this](uint32_t imm) { on_svc(imm); });
	m_status = status::running;
	m_stop_reason.clear();
	log("start: " + m_cfg.executable + " at " + hex(bias) + ", entry " + hex(program_entry) + " (start at " + hex(start_pc) + ") sp " + hex(sp) + " brk " + hex(m_mem.brk(0)));
	return true;
}

// ---------------------------------------------------------------- scheduler

cgc_a64_linux::status cgc_a64_linux::run(int64_t cycles)
{
	constexpr int QUANTUM = 500000;
	int64_t budget = cycles;
	while (budget > 0 && m_status == status::running) {
		wake_due();
		thread *t = pick_next();
		if (!t) {
			const uint64_t next = next_wake_ns();
			if (!next) { stop("deadlock: every thread waits with no timeout\n" + thread_summary()); break; }
			const uint64_t now = now_ns();
			uint64_t idle = next > now ? uint64_t(double(next - now) * double(m_cfg.clock_hz) / 1e9) + 1 : 1;
			if (idle > uint64_t(budget)) idle = uint64_t(budget);
			m_cycles += idle;
			m_idle_cycles += idle;
			budget -= int64_t(idle);
			continue;
		}
		switch_to(*t);
		int used = m_cpu.run(int(std::min<int64_t>(budget, QUANTUM)));
		if (used < 1) used = 1;
		m_cycles += uint64_t(used);
		t->cycles += uint64_t(used);
		budget -= used;
		if (t->st != thread::state::done) m_cpu.save_context(t->ctx);
	}
	return m_status;
}

cgc_a64_linux::thread *cgc_a64_linux::pick_next()
{
	m_threads.erase(std::remove_if(m_threads.begin(), m_threads.end(), [this](const std::unique_ptr<thread> &t) {
		return t->st == thread::state::done && t.get() != m_current;
	}), m_threads.end());
	const size_t n = m_threads.size();
	size_t first = 0;
	for (size_t i = 0; i < n; i++)
		if (m_threads[i].get() == m_current) { first = i + 1; break; }
	for (size_t k = 0; k < n; k++) {
		thread *t = m_threads[(first + k) % n].get();
		if (t->st == thread::state::runnable) return t;
	}
	return nullptr;
}

void cgc_a64_linux::switch_to(thread &t)
{
	m_current = &t;
	m_cpu.load_context(t.ctx);
	deliver_signal();
}

// Runs the handler of the current thread's lowest pending, unmasked signal as arm64 Linux does: an
// rt_sigframe below the stack (siginfo, then a ucontext with the interrupted registers and an
// fpsimd record), x0 = the signal, x1 = the siginfo, x2 = the ucontext, x30 = the restorer glibc
// always gives (SA_RESTORER: mov x8, #139; svc #0). The interrupted state also stays on the host
// side, which is where rt_sigreturn takes it from
void cgc_a64_linux::deliver_signal()
{
	thread &t = *m_current;
	const uint64_t ready = t.sig_pending & ~t.sigmask;
	if (!ready || t.st != thread::state::runnable) return;
	uint32_t sig = 1;
	while (!((ready >> (sig - 1)) & 1)) sig++;
	t.sig_pending &= ~(1ull << (sig - 1));
	const sigaction_entry sa = m_sigactions[sig];
	if (sa.handler <= 1) return; // default or ignored: nothing runs
	// the guest's: macOS's <signal.h> has macros of some of these names
	constexpr uint64_t SA_RESTORER_ = 0x04000000, SA_NODEFER_ = 0x40000000, SA_RESETHAND_ = 0x80000000;
	constexpr uint64_t SIGINFO_ = 128, UC_MCONTEXT_ = 176, MCONTEXT_RESERVED_ = 288, FRAME_ = SIGINFO_ + UC_MCONTEXT_ + MCONTEXT_RESERVED_ + 4096;
	cgc_a64_cpu::context ctx;
	m_cpu.save_context(ctx);
	t.sig_frames.push_back({ ctx, t.sigmask });
	const uint64_t sp = (ctx.sp - FRAME_) & ~15ull;
	const uint64_t info = sp, uc = sp + SIGINFO_, mc = uc + UC_MCONTEXT_;
	std::vector<uint8_t> zero(FRAME_, 0);
	m_mem.write(sp, zero.data(), FRAME_);
	auto stored = t.sig_info.find(sig);
	if (stored != t.sig_info.end()) { m_mem.write(info, stored->second.data(), std::min<uint64_t>(stored->second.size(), SIGINFO_)); t.sig_info.erase(stored); }
	m_mem.put<uint32_t>(info, sig);
	m_mem.put<uint64_t>(uc + 40, t.sigmask);               // uc_sigmask
	m_mem.write(mc + 8, ctx.x, 31 * 8);                    // regs[31]
	m_mem.put<uint64_t>(mc + 256, ctx.sp);
	m_mem.put<uint64_t>(mc + 264, ctx.pc);
	m_mem.put<uint64_t>(mc + 272, ctx.pstate);
	const uint64_t fp = mc + MCONTEXT_RESERVED_;            // struct fpsimd_context, then the terminator
	m_mem.put<uint32_t>(fp, 0x46508001);
	m_mem.put<uint32_t>(fp + 4, 528);
	m_mem.put<uint32_t>(fp + 8, ctx.fpsr);
	m_mem.put<uint32_t>(fp + 12, ctx.fpcr);
	m_mem.write(fp + 16, ctx.v.data(), 512);
	cgc_a64_cpu::context h = ctx;
	h.x[0] = sig;
	h.x[1] = info;
	h.x[2] = uc;
	h.x[29] = sp;
	// without SA_RESTORER_ (glibc on arm64 never gives one) the kernel returns through the vDSO's
	// sigreturn trampoline; ours is the same two instructions on a page of its own
	h.x[30] = (sa.flags & SA_RESTORER_) ? sa.restorer : SIGRETURN_TRAMPOLINE;
	h.sp = sp;
	h.pc = sa.handler;
	m_cpu.load_context(h);
	t.sigmask |= sa.mask | ((sa.flags & SA_NODEFER_) ? 0 : 1ull << (sig - 1));
	if (sa.flags & SA_RESETHAND_) m_sigactions[sig].handler = 0;
	log("signal " + std::to_string(sig) + " handled by thread " + std::to_string(t.tid) + " (" + t.name + ")");
}

void cgc_a64_linux::block(uint64_t wake_ns, bool retry, int64_t timeout_result)
{
	thread &t = *m_current;
	t.st = thread::state::blocked;
	t.blocked_at_ns = now_ns();
	t.wake_ns = wake_ns;
	t.retry = retry;
	t.timeout_result = timeout_result;
	m_block = retry ? block_kind::retry : block_kind::result_later;
	m_cpu.end_slice();
}

void cgc_a64_linux::wake(thread &t, int64_t result)
{
	if (!t.retry) t.ctx.x[0] = uint64_t(result);
	t.st = thread::state::runnable;
	t.wake_ns = 0;
	t.futex_addr = 0;
}

void cgc_a64_linux::wake_due()
{
	fire_timers();
	const uint64_t now = now_ns();
	for (auto &t : m_threads)
		if (t->st == thread::state::blocked && t->wake_ns && t->wake_ns <= now)
			wake(*t, t->timeout_result);
}

uint64_t cgc_a64_linux::next_wake_ns() const
{
	uint64_t next = 0;
	for (const auto &t : m_threads)
		if (t->st == thread::state::blocked && t->wake_ns && (!next || t->wake_ns < next))
			next = t->wake_ns;
	for (const auto &tm : m_timers)
		if (tm.second.next_ns && (!next || tm.second.next_ns < next))
			next = tm.second.next_ns;
	return next;
}

cgc_a64_linux::thread *cgc_a64_linux::find_thread(uint32_t tid)
{
	for (auto &t : m_threads) if (t->tid == tid && t->st != thread::state::done) return t.get();
	return nullptr;
}

void cgc_a64_linux::send_signal(thread &t, uint32_t sig, const std::vector<uint8_t> &info)
{
	const uint64_t bit = 1ull << (sig - 1);
	t.sig_pending |= bit;
	t.sig_info[sig] = info;
	if (t.st != thread::state::blocked) return;
	if (t.retry) { t.st = thread::state::runnable; t.wake_ns = 0; t.futex_addr = 0; return; }
	if (!(t.sigmask & bit) && m_sigactions[sig].handler > 1) wake(t, -E_INTR);
}

void cgc_a64_linux::fire_timers()
{
	const uint64_t now = now_ns();
	for (auto &it : m_timers) {
		posix_timer &tm = it.second;
		if (!tm.next_ns || tm.next_ns > now) continue;
		uint32_t overrun = 0;
		if (tm.interval_ns) {
			tm.next_ns += tm.interval_ns;
			if (tm.next_ns <= now) {
				const uint64_t missed = (now - tm.next_ns) / tm.interval_ns + 1;
				overrun = uint32_t(missed);
				tm.next_ns += missed * tm.interval_ns;
			}
		} else {
			tm.next_ns = 0;
		}
		if (tm.notify == 1) continue; // SIGEV_NONE
		thread *target = (tm.notify & 4) ? find_thread(tm.tid) : nullptr;
		if (!target)
			for (auto &t : m_threads) if (t->st != thread::state::done) { target = t.get(); break; }
		if (!target) continue;
		// siginfo for SI_TIMER: si_signo, si_errno, si_code, then (64-bit) si_timerid, si_overrun, si_value
		std::vector<uint8_t> info(128, 0);
		const int32_t code = -2, id = it.first;
		std::memcpy(&info[0], &tm.signo, 4);
		std::memcpy(&info[8], &code, 4);
		std::memcpy(&info[16], &id, 4);
		std::memcpy(&info[20], &overrun, 4);
		std::memcpy(&info[24], &tm.value, 8);
		tm.overrun = overrun;
		send_signal(*target, tm.signo, info);
	}
}

int64_t cgc_a64_linux::sys_timer(uint32_t nr, const uint64_t a[6], std::string &note)
{
	auto to_ns = [](const int64_t ts[2]) { return uint64_t(ts[0]) * 1000000000ull + uint64_t(ts[1]); };
	switch (nr) {
	case 107: { // timer_create(clock, sigevent*, timer_t*)
		posix_timer tm;
		tm.clock = uint32_t(a[0]);
		if (a[1]) {
			uint8_t ev[20];
			if (!m_mem.read(a[1], ev, 20)) return -E_FAULT;
			std::memcpy(&tm.value, ev, 8); std::memcpy(&tm.signo, ev + 8, 4); std::memcpy(&tm.notify, ev + 12, 4); std::memcpy(&tm.tid, ev + 16, 4);
		} else {
			tm.signo = 14; // SIGALRM
		}
		if (tm.notify != 1 && (tm.signo < 1 || tm.signo > 64)) return -E_INVAL;
		const int32_t id = m_next_timer++;
		m_timers[id] = tm;
		if (!m_mem.put<int32_t>(a[2], id)) return -E_FAULT;
		note = "timer " + std::to_string(id) + ": clock " + std::to_string(tm.clock) + ", signal " + std::to_string(tm.signo) +
			", notify " + std::to_string(tm.notify) + ((tm.notify & 4) ? " to thread " + std::to_string(tm.tid) : "");
		return 0;
	}
	case 110: { // timer_settime(id, flags, new*, old*)
		auto it = m_timers.find(int32_t(a[0]));
		if (it == m_timers.end()) return -E_INVAL;
		posix_timer &tm = it->second;
		const uint64_t now = now_ns();
		if (a[3]) {
			const uint64_t left = tm.next_ns > now ? tm.next_ns - now : 0;
			const int64_t old[4] = { int64_t(tm.interval_ns / 1000000000ull), int64_t(tm.interval_ns % 1000000000ull), int64_t(left / 1000000000ull), int64_t(left % 1000000000ull) };
			if (!m_mem.write(a[3], old, 32)) return -E_FAULT;
		}
		int64_t v[4];
		if (!m_mem.read(a[2], v, 32)) return -E_FAULT;
		tm.interval_ns = to_ns(v);
		const uint64_t value = to_ns(v + 2);
		if (!value) tm.next_ns = 0;
		else if (a[1] & 1) // TIMER_ABSTIME, on the timer's clock
			tm.next_ns = tm.clock == 0 ? (value > m_wall_base_ns ? value - m_wall_base_ns : 1) : value;
		else tm.next_ns = now + value;
		if (tm.next_ns && tm.next_ns <= now) tm.next_ns = now + 1;
		if (m_cfg.trace) note = "timer " + std::to_string(a[0]) + " in " + std::to_string(value / 1000) + " us, every " + std::to_string(tm.interval_ns / 1000) + " us";
		return 0;
	}
	case 108: { // timer_gettime(id, cur*)
		auto it = m_timers.find(int32_t(a[0]));
		if (it == m_timers.end()) return -E_INVAL;
		const uint64_t now = now_ns(), left = it->second.next_ns > now ? it->second.next_ns - now : 0;
		const int64_t cur[4] = { int64_t(it->second.interval_ns / 1000000000ull), int64_t(it->second.interval_ns % 1000000000ull), int64_t(left / 1000000000ull), int64_t(left % 1000000000ull) };
		return m_mem.write(a[1], cur, 32) ? 0 : -E_FAULT;
	}
	case 109: { // timer_getoverrun(id)
		auto it = m_timers.find(int32_t(a[0]));
		return it == m_timers.end() ? -E_INVAL : int64_t(it->second.overrun);
	}
	default: // 111, timer_delete(id)
		return m_timers.erase(int32_t(a[0])) ? 0 : -E_INVAL;
	}
}

int64_t cgc_a64_linux::sys_sigtimedwait(const uint64_t a[6], std::string &note)
{
	thread &t = *m_current;
	uint64_t set;
	if (!m_mem.get(a[0], set)) return -E_FAULT;
	const uint64_t ready = t.sig_pending & set;
	if (ready) {
		uint32_t sig = 1;
		while (!((ready >> (sig - 1)) & 1)) sig++;
		t.sig_pending &= ~(1ull << (sig - 1));
		auto it = t.sig_info.find(sig);
		std::vector<uint8_t> info = it != t.sig_info.end() ? it->second : std::vector<uint8_t>(128, 0);
		if (it != t.sig_info.end()) t.sig_info.erase(it);
		if (info.size() < 128) info.resize(128, 0);
		std::memcpy(&info[0], &sig, 4);
		if (a[1] && !m_mem.write(a[1], info.data(), 128)) return -E_FAULT;
		t.poll_deadline = 0;
		if (m_cfg.trace) note = "signal " + std::to_string(sig) + " taken";
		return int64_t(sig);
	}
	uint64_t deadline = 0;
	if (a[2]) {
		int64_t ts[2];
		if (!m_mem.read(a[2], ts, 16)) return -E_FAULT;
		const uint64_t ns = uint64_t(ts[0]) * 1000000000ull + uint64_t(ts[1]);
		if (!ns) return -E_AGAIN;
		if (!t.poll_deadline) t.poll_deadline = now_ns() + ns;
		if (now_ns() >= t.poll_deadline) { t.poll_deadline = 0; return -E_AGAIN; }
		deadline = t.poll_deadline;
	}
	block(deadline, true);
	return 0;
}

int cgc_a64_linux::futex_wake(uint64_t addr, uint32_t count, uint32_t bitset)
{
	int woken = 0;
	for (auto &t : m_threads) {
		if (uint32_t(woken) >= count) break;
		if (t->st == thread::state::blocked && t->futex_addr == addr && (t->futex_bitset & bitset)) {
			wake(*t, 0);
			woken++;
		}
	}
	return woken;
}

// clone(flags, stack, parent_tid*, tls, child_tid*) for a new thread of this process
int64_t cgc_a64_linux::sys_clone(const uint64_t a[6], std::string &note)
{
	enum : uint64_t { SETTLS = 0x80000, PARENT_SETTID = 0x100000, CHILD_CLEARTID = 0x200000, CHILD_SETTID = 0x1000000 };
	const uint64_t flags = a[0], stack = a[1], ptid = a[2], tls = a[3], ctid = a[4];
	if (!stack) return -E_INVAL;
	auto t = std::make_unique<thread>();
	t->tid = m_next_tid++;
	m_cpu.save_context(t->ctx); // the parent's registers, with the PC already past the SVC
	t->ctx.x[0] = 0;
	t->ctx.sp = stack;
	if (flags & SETTLS) t->ctx.tpidr = tls;
	t->sigmask = m_current->sigmask;
	t->name = m_current->name;
	if (flags & CHILD_CLEARTID) t->clear_tid = ctid;
	if (flags & PARENT_SETTID) m_mem.put<uint32_t>(ptid, t->tid);
	if (flags & CHILD_SETTID) m_mem.put<uint32_t>(ctid, t->tid);
	const uint32_t tid = t->tid;
	m_threads.push_back(std::move(t));
	if (m_cfg.trace) note = "thread " + std::to_string(tid) + " created";
	return int64_t(tid);
}

void cgc_a64_linux::exit_thread(int64_t code, std::string &note)
{
	thread &t = *m_current;
	t.st = thread::state::done;
	if (t.clear_tid) { // what pthread_join waits for
		m_mem.put<uint32_t>(t.clear_tid, 0);
		futex_wake(t.clear_tid, 1, 0xffffffffu);
	}
	if (m_cfg.trace) note = "thread " + std::to_string(t.tid) + " (" + t.name + ") exited with " + std::to_string(code);
	m_cpu.end_slice();
	if (!thread_count()) {
		m_status = status::exited;
		m_stop_reason = "the last thread exited";
	}
}

// ---------------------------------------------------------------- system calls

// A call into one of the host's libraries: a retry goes back to the stub's svc
void cgc_a64_linux::on_hle(uint32_t imm)
{
	m_hle_calls++;
	cgc_a64_hle::call c(m_cpu, m_mem, m_hle, now_ns(), m_current->tid);
	std::string note;
	m_block = block_kind::none;
	if (!m_hle.dispatch(imm, c, note)) {
		stop("call into an unknown host library function " + hex(imm) + " at pc " + hex(m_cpu.pc() - 4));
		return;
	}
	if (c.wait_ns() > now_ns()) {
		block(c.wait_ns(), c.retry());
		if (c.retry()) m_cpu.set_pc(m_cpu.pc() - 4);
		m_current->waiting_in = m_hle.name_of(imm);
	}
	if (!note.empty()) {
		char t[64];
		std::snprintf(t, sizeof(t), "[%10.6f] %u ", double(now_ns()) / 1e9, m_current->tid);
		log(std::string(t) + m_current->name + ": " + note);
	}
}

void cgc_a64_linux::install_probes()
{
	m_probes.clear();
	const char *spec = std::getenv("CGC_A64_PROBE");
	if (!spec || !*spec) return;
	if (const char *l = std::getenv("CGC_A64_PROBE_LIMIT")) m_probe_limit = std::strtoull(l, nullptr, 10);
	std::string all(spec);
	// the trampolines: one page below the program (within a B's 128 MB of its code), 8 bytes each -
	// the instruction, then a branch back
	const uint64_t page = m_mem.map(cgc_a64_memory::PROGRAM_BASE - 0x10000, cgc_a64_memory::PAGE_SIZE, cgc_a64_memory::PROT_READ | cgc_a64_memory::PROT_EXEC);
	if (!page) { log("probe: no room for the trampolines"); return; }
	size_t at = 0;
	while (at < all.size() && m_probes.size() < cgc_a64_memory::PAGE_SIZE / 8) {
		size_t end = all.find(',', at);
		if (end == std::string::npos) end = all.size();
		const std::string item = all.substr(at, end - at);
		at = end + 1;
		const size_t colon = item.find(':');
		probe p;
		p.addr = cgc_a64_memory::PROGRAM_BASE + std::strtoull(item.substr(0, colon).c_str(), nullptr, 16);
		p.name = colon == std::string::npos ? item : item.substr(colon + 1);
		uint32_t insn = 0;
		if (!m_mem.get(p.addr, insn)) { log("probe " + p.name + ": " + hex(p.addr) + " is not mapped"); continue; }
		p.trampoline = page + 8 * m_probes.size();
		const int64_t back = int64_t(p.addr + 4) - int64_t(p.trampoline + 4);
		m_mem.put<uint32_t>(p.trampoline, insn);
		m_mem.put<uint32_t>(p.trampoline + 4, 0x14000000u | (uint32_t(back >> 2) & 0x3ffffff)); // B addr + 4
		m_mem.put<uint32_t>(p.addr, 0xd4000001u | ((PROBE_SVC + uint32_t(m_probes.size())) << 5)); // SVC #imm
		m_cpu.invalidate(p.addr, 4);
		log("probe " + p.name + " at " + hex(p.addr) + " (" + hex(insn) + ")");
		m_probes.push_back(p);
	}
}

void cgc_a64_linux::on_probe(uint32_t index)
{
	probe &p = m_probes[index];
	if (++p.hits <= m_probe_limit) {
		char b[240];
		std::snprintf(b, sizeof(b), "[%10.6f] probe %s #%llu thread %u x0 %llx x1 %llx x2 %llx x3 %llx x19 %llx x20 %llx lr %llx", double(now_ns()) / 1e9,
			p.name.c_str(), (unsigned long long)p.hits, unsigned(m_current->tid), (unsigned long long)m_cpu.reg(0),
			(unsigned long long)m_cpu.reg(1), (unsigned long long)m_cpu.reg(2), (unsigned long long)m_cpu.reg(3),
			(unsigned long long)m_cpu.reg(19), (unsigned long long)m_cpu.reg(20),
			(unsigned long long)(m_cpu.reg(30) >= m_program_bias ? m_cpu.reg(30) - m_program_bias : m_cpu.reg(30)));
		log(b);
	}
	m_cpu.set_pc(p.trampoline);
}

void cgc_a64_linux::on_svc(uint32_t imm)
{
	if (m_status != status::running) { m_cpu.end_slice(); return; }
	if (imm >= PROBE_SVC && imm < PROBE_SVC + m_probes.size()) { on_probe(imm - PROBE_SVC); return; }
	if (imm) {
		if (cgc_a64_hle::is_hle(imm)) on_hle(imm);
		else stop("svc #" + hex(imm) + " at pc " + hex(m_cpu.pc() - 4) + ": not a system call");
		return;
	}
	const uint32_t nr = uint32_t(m_cpu.reg(8));
	uint64_t a[6];
	for (int i = 0; i < 6; i++) a[i] = m_cpu.reg(i);
	m_syscalls++;
	m_current->syscalls++;
	bool handled = true;
	std::string note;
	m_block = block_kind::none;
	m_sigreturned = false;
	const int64_t result = syscall(nr, a, handled, note);
	if (!handled) {
		const char *n = name_of(nr);
		stop("unimplemented system call " + std::to_string(nr) + (n ? std::string(" (") + n + ")" : "") +
			"(" + hex(a[0]) + ", " + hex(a[1]) + ", " + hex(a[2]) + ", " + hex(a[3]) + ") at pc " + hex(m_cpu.pc() - 4) +
			"\n  callers:" + guess_backtrace());
		return;
	}
	if (m_block == block_kind::retry) // back to the SVC, so it runs again when the thread wakes
		m_cpu.set_pc(m_cpu.pc() - 4);
	else if (m_block == block_kind::none && m_current->st != thread::state::done && !m_sigreturned)
		m_cpu.set_reg(0, uint64_t(result));
	if (m_block != block_kind::none) {
		const char *n = name_of(nr);
		m_current->waiting_in = n ? n : "syscall " + std::to_string(nr);
	}
	if (m_block == block_kind::none) deliver_signal();
	if (!note.empty() || (m_cfg.trace && m_block != block_kind::retry)) {
		const char *n = name_of(nr);
		char t[64];
		std::snprintf(t, sizeof(t), "[%10.6f] %u ", double(now_ns()) / 1e9, m_current->tid);
		log(std::string(t) + m_current->name + ": " + (n ? n : ("syscall " + std::to_string(nr)).c_str()) + "(" + hex(a[0]) + ", " + hex(a[1]) + ", " + hex(a[2]) +
			")" + (m_block != block_kind::none ? " waits" : " = " + std::to_string(result)) + (note.empty() ? "" : "  " + note));
	}
}

std::string cgc_a64_linux::guess_backtrace()
{
	return guess_callers(m_cpu.sp(), m_cpu.reg(30)) + " (pc " + hex(m_cpu.pc()) + ")";
}

// Words on a stack that point into loaded code: a guess at the call chain. Addresses in the program
// are shown as offsets into its file (its load bias taken off), the way a disassembler numbers them
std::string cgc_a64_linux::guess_callers(uint64_t sp, uint64_t lr) const
{
	auto describe = [this](uint64_t a) {
		if (a >= m_text_lo && a < m_text_hi) return "game+" + hex(a - cgc_a64_memory::PROGRAM_BASE);
		return hex(a);
	};
	std::string s = " lr " + describe(lr);
	auto &mem = const_cast<cgc_a64_memory &>(m_mem);
	int found = 0;
	for (uint64_t i = 0; i < 1024 && found < 12; i++) {
		uint64_t w = 0;
		if (!mem.get(sp + 8 * i, w)) break;
		for (const auto &r : m_code_ranges)
			if (w >= r.first && w < r.second) { s += " " + describe(w); found++; break; }
	}
	return s;
}

std::string cgc_a64_linux::thread_summary() const
{
	std::string s;
	for (const auto &t : m_threads) {
		if (t->st == thread::state::done) continue;
		std::string wait;
		if (t->st == thread::state::blocked) {
			char b[64];
			std::snprintf(b, sizeof(b), " since %.3f s", double(t->blocked_at_ns) / 1e9);
			wait = "blocked in " + t->waiting_in + (t->futex_addr ? " " + hex(t->futex_addr) : std::string()) + b;
		}
		s += "  thread " + std::to_string(t->tid) + " (" + t->name + "): " +
			(t->st == thread::state::runnable ? std::string("runnable") : wait) + " pc " + hex(t->ctx.pc) +
			", " + std::to_string(t->cycles / 1000000) + " M cycles, " + std::to_string(t->syscalls) + " system calls\n";
		if (t->st == thread::state::blocked)
			s += "      callers:" + guess_callers(t->ctx.sp, t->ctx.x[30]) + "\n";
	}
	return s;
}

std::string cgc_a64_linux::device_summary() const
{
	std::string s;
	for (const auto &d : m_devices) {
		const device_use &u = d.second;
		s += "  " + d.first + ": " + std::to_string(u.opens) + " opens, " + std::to_string(u.reads) + " reads (" + std::to_string(u.read_bytes) +
			" bytes), " + std::to_string(u.writes) + " writes (" + std::to_string(u.written_bytes) + " bytes), " + std::to_string(u.ioctls) + " ioctls";
		if (!u.requests.empty()) {
			s += ":";
			for (uint32_t r : u.requests) s += " " + hex(r);
		}
		s += "\n";
	}
	return s;
}

int64_t cgc_a64_linux::syscall(uint32_t nr, const uint64_t a[6], bool &handled, std::string &note)
{
	switch (nr) {
	// ---- process
	case 93: exit_thread(int64_t(a[0]), note); return 0; // exit: this thread only
	case 94: // exit_group
		m_status = status::exited;
		m_stop_reason = "exit status " + std::to_string(int32_t(a[0]));
		m_cpu.end_slice();
		note = "process exited";
		return 0;
	case 172: return 100;                         // getpid
	case 178: return int64_t(m_current->tid);     // gettid
	case 173: return 1;                           // getppid
	case 174: case 175: case 176: case 177: return 0; // get[e]uid, get[e]gid
	case 166: return 022;                         // umask
	case 157: return 100;                         // setsid
	case 154: case 155: return 0;                 // setpgid, getpgid
	case 96: m_current->clear_tid = a[0]; return int64_t(m_current->tid); // set_tid_address
	case 99: return 0;                            // set_robust_list
	case 293: case 435: case 283: return -E_NOSYS; // rseq, clone3, membarrier: glibc goes without
	case 167: // prctl
		if (a[0] == 15) { std::string name; m_mem.read_string(a[1], name, 16); note = "thread name \"" + name + "\""; m_current->name = name; }
		if (a[0] == 16) { const std::string n = m_current->name.substr(0, 15); m_mem.write(a[1], n.c_str(), n.size() + 1); }
		return 0;
	case 160: { // uname
		char u[6][65] = {};
		std::strcpy(u[0], "Linux"); std::strcpy(u[1], "raspberrypi"); std::strcpy(u[2], "6.6.28-v8");
		std::strcpy(u[3], "#1 SMP PREEMPT"); std::strcpy(u[4], "aarch64"); std::strcpy(u[5], "(none)");
		return m_mem.write(a[0], u, sizeof(u)) ? 0 : -E_FAULT;
	}
	case 163: case 261: { // getrlimit(resource, rlim*), prlimit64(pid, resource, new*, old*)
		const uint64_t resource = nr == 163 ? a[0] : a[1], out = nr == 163 ? a[1] : a[3];
		if (out) {
			const uint64_t lim[2] = { resource == 3 ? cgc_a64_memory::STACK_SIZE : resource == 7 ? 1024 : ~0ull, resource == 7 ? 4096 : ~0ull };
			if (!m_mem.write(out, lim, 16)) return -E_FAULT;
		}
		return 0;
	}
	case 164: return 0; // setrlimit
	case 165: { // getrusage(who, usage): the CPU time is the emulated time this process ran
		uint64_t ru[18] = {};
		const uint64_t us = (m_cycles - m_idle_cycles) / (m_cfg.clock_hz / 1000000);
		ru[0] = us / 1000000; ru[1] = us % 1000000;
		return m_mem.write(a[1], ru, sizeof(ru)) ? 0 : -E_FAULT;
	}
	case 179: { // sysinfo
		uint8_t si[112] = {};
		const uint64_t uptime = now_ns() / 1000000000ull, totalram = 3884096ull << 10, freeram = 3000000ull << 10;
		const uint16_t procs = uint16_t(thread_count());
		const uint32_t unit = 1;
		std::memcpy(si + 0, &uptime, 8); std::memcpy(si + 32, &totalram, 8); std::memcpy(si + 40, &freeram, 8);
		std::memcpy(si + 80, &procs, 2); std::memcpy(si + 104, &unit, 4);
		return m_mem.write(a[0], si, sizeof(si)) ? 0 : -E_FAULT;
	}
	case 220: // clone
		if ((a[0] & 0x10100) != 0x10100) { note = "fork refused"; return -E_NOSYS; } // one process only
		return sys_clone(a, note);
	case 221: { std::string p; m_mem.read_string(a[0], p); note = "execve " + p + " refused"; return -E_NOSYS; }
	case 260: return -10; // wait4: no children (ECHILD)
	case 129: case 130: case 131: { // kill, tkill, tgkill
		const uint32_t sig = uint32_t(nr == 131 ? a[2] : a[1]);
		if (sig == 0) return 0;
		if (sig > 64) return -E_INVAL;
		thread *target = m_current;
		if (nr != 129) {
			target = find_thread(uint32_t(nr == 131 ? a[1] : a[0]));
			if (!target) return -E_SRCH;
		}
		if (m_sigactions[sig].handler <= 1 && !((target->sigmask >> (sig - 1)) & 1)) {
			note = "signal " + std::to_string(sig) + " to thread " + std::to_string(target->tid) + " (default action: ignored here)";
			if (sig == 6) { stop("the game aborted (SIGABRT)\n  callers:" + guess_backtrace()); return 0; }
			return 0;
		}
		std::vector<uint8_t> info(128, 0);
		const int32_t code = nr == 129 ? 0 : -6; // SI_USER, SI_TKILL
		std::memcpy(&info[0], &sig, 4);
		std::memcpy(&info[8], &code, 4);
		const uint32_t pid = 100;
		std::memcpy(&info[16], &pid, 4);
		send_signal(*target, sig, info);
		note = "signal " + std::to_string(sig) + " to thread " + std::to_string(target->tid);
		return 0;
	}
	case 139: { // rt_sigreturn
		thread &t = *m_current;
		if (t.sig_frames.empty()) return -E_INVAL;
		m_cpu.load_context(t.sig_frames.back().first);
		t.sigmask = t.sig_frames.back().second;
		t.sig_frames.pop_back();
		m_sigreturned = true;
		return 0;
	}

	// ---- signals
	case 134: { // rt_sigaction(sig, act*, old*, size): handler, flags, restorer, mask
		const uint64_t sig = a[0];
		if (sig < 1 || sig > 64) return -E_INVAL;
		if (a[2]) {
			const auto &o = m_sigactions[sig];
			const uint64_t old[4] = { o.handler, o.flags, o.restorer, o.mask };
			if (!m_mem.write(a[2], old, 32)) return -E_FAULT;
		}
		if (a[1]) {
			uint64_t act[4];
			if (!m_mem.read(a[1], act, 32)) return -E_FAULT;
			m_sigactions[sig] = { act[0], act[1], act[2], act[3] };
		}
		return 0;
	}
	case 135: { // rt_sigprocmask
		uint64_t &mask = m_current->sigmask;
		if (a[2] && !m_mem.put<uint64_t>(a[2], mask)) return -E_FAULT;
		if (a[1]) {
			uint64_t set;
			if (!m_mem.get(a[1], set)) return -E_FAULT;
			if (a[0] == 0) mask |= set; else if (a[0] == 1) mask &= ~set; else if (a[0] == 2) mask = set; else return -E_INVAL;
		}
		return 0;
	}
	case 132: return 0; // sigaltstack
	case 137: return sys_sigtimedwait(a, note);
	case 136: return m_mem.put<uint64_t>(a[0], m_current->sig_pending) ? 0 : -E_FAULT; // rt_sigpending
	case 107: case 108: case 109: case 110: case 111: return sys_timer(nr, a, note);

	// ---- memory
	case 214: return int64_t(m_mem.brk(a[0])); // brk
	case 222: return sys_mmap(a[0], a[1], a[2], a[3], int32_t(a[4]), a[5], note);
	case 215: m_mem.unmap(a[0], a[1]); return 0; // munmap
	case 226: m_mem.protect(a[0], a[1], uint8_t(a[2] & 7)); return 0; // mprotect
	case 233: case 227: case 228: case 230: return 0; // madvise, msync, mlock, mlockall
	case 216: return -E_NOMEM; // mremap: glibc's realloc copies instead
	case 43: case 44: { // statfs, fstatfs(path or fd, buf): a roomy ext4 volume, /dev/shm a tmpfs
		uint64_t st[15] = {};
		std::string p;
		if (nr == 43) m_mem.read_string(a[0], p);
		st[0] = (nr == 43 && guest_absolute(p).rfind("/dev/shm", 0) == 0) ? 0x01021994 : 0xef53;
		st[1] = 4096; st[2] = 1000000; st[3] = 500000; st[4] = 500000; st[5] = 100000; st[6] = 100000; st[8] = 255; st[9] = 4096;
		return m_mem.write(a[1], st, sizeof(st)) ? 0 : -E_FAULT;
	}
	case 278: { // getrandom(buf, len, flags)
		std::vector<uint8_t> b(size_t(std::min<uint64_t>(a[1], 1 << 20)));
		uint64_t x = m_cycles ^ 0x9e3779b97f4a7c15ull;
		for (auto &c : b) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; c = uint8_t(x); }
		return m_mem.write(a[0], b.data(), b.size()) ? int64_t(b.size()) : -E_FAULT;
	}

	// ---- time
	case 113: { // clock_gettime
		const uint64_t ns = (a[0] == 0 || a[0] == 5 ? m_wall_base_ns : 0) + now_ns(); // CLOCK_REALTIME[_COARSE] vs the rest
		const int64_t ts[2] = { int64_t(ns / 1000000000ull), int64_t(ns % 1000000000ull) };
		return m_mem.write(a[1], ts, 16) ? 0 : -E_FAULT;
	}
	case 114: { // clock_getres
		const int64_t ts[2] = { 0, 1 };
		return (!a[1] || m_mem.write(a[1], ts, 16)) ? 0 : -E_FAULT;
	}
	case 169: { // gettimeofday
		const uint64_t ns = m_wall_base_ns + now_ns();
		const int64_t tv[2] = { int64_t(ns / 1000000000ull), int64_t(ns % 1000000000ull / 1000) };
		return (!a[0] || m_mem.write(a[0], tv, 16)) ? 0 : -E_FAULT;
	}
	case 170: return 0; // settimeofday
	case 112: // clock_settime: the clock stays the host's
		note = "clock_settime(" + std::to_string(a[0]) + ") taken; the clock stays the host's";
		return 0;
	case 102: case 103: // getitimer, setitimer: never has to fire
		if (nr == 103 ? a[2] : a[1]) { const int64_t none[4] = {}; if (!m_mem.write(nr == 103 ? a[2] : a[1], none, sizeof(none))) return -E_FAULT; }
		return 0;
	case 153: { // times
		const uint64_t ticks = now_ns() / 10000000ull;
		if (a[0]) { const uint64_t tms[4] = { ticks, 0, 0, 0 }; m_mem.write(a[0], tms, 32); }
		return int64_t(ticks);
	}
	case 101: case 115: { // nanosleep(req, rem), clock_nanosleep(clock, flags, req, rem)
		const uint64_t req = nr == 101 ? a[0] : a[2];
		int64_t ts[2];
		if (!m_mem.read(req, ts, 16)) return -E_FAULT;
		const uint64_t ns = uint64_t(ts[0]) * 1000000000ull + uint64_t(ts[1]);
		const bool absolute = nr == 115 && (a[1] & 1);
		const uint64_t wake_ns = absolute ? (a[0] == 0 ? (ns > m_wall_base_ns ? ns - m_wall_base_ns : 0) : ns) : now_ns() + ns;
		if (wake_ns <= now_ns()) return 0;
		block(wake_ns, false, 0);
		return 0;
	}

	// ---- scheduling
	case 124: { // sched_yield: with no other thread ready, sleep to the next wake-up (at most 1 ms)
		for (const auto &t : m_threads)
			if (t.get() != m_current && t->st == thread::state::runnable) { m_cpu.end_slice(); return 0; }
		const uint64_t now = now_ns(), next = next_wake_ns();
		block(std::min<uint64_t>(next > now ? next : now + 1000, now + 1000000), false, 0);
		return 0;
	}
	case 118: case 119: case 140: case 122: return 0; // sched_setparam, sched_setscheduler, setpriority, sched_setaffinity
	case 121: return m_mem.put<uint32_t>(a[1], 0) ? 0 : -E_FAULT; // sched_getparam
	case 120: case 141: return 0; // sched_getscheduler, getpriority
	case 125: return 99; case 126: return 1;
	case 123: { // sched_getaffinity(pid, size, mask*): four cores
		const uint64_t mask = 0xf;
		return m_mem.put<uint64_t>(a[2], mask) ? 8 : -E_FAULT;
	}

	// ---- futex
	case 98: return sys_futex(a, note);

	// ---- files
	case 56: { // openat(dirfd, path, flags, mode)
		const int64_t fd = sys_openat(int64_t(a[0]), a[1], a[2], note);
		return fd;
	}
	case 57: { // close
		auto it = m_fds.find(int32_t(a[0]));
		if (it == m_fds.end()) return -E_BADF;
		if (it->second->type == file::kind::device && m_cfg.trace) note = "close " + it->second->guest;
		m_fds.erase(it);
		return 0;
	}
	case 63: return sys_read(int32_t(a[0]), a[1], a[2], note);
	case 64: return sys_write(int32_t(a[0]), a[1], a[2], note);
	case 65: case 66: { // readv, writev
		int64_t total = 0;
		for (uint64_t i = 0; i < a[2]; i++) {
			uint64_t iov[2];
			if (!m_mem.read(a[1] + 16 * i, iov, 16)) return -E_FAULT;
			const int64_t r = nr == 65 ? sys_read(int32_t(a[0]), iov[0], iov[1], note) : sys_write(int32_t(a[0]), iov[0], iov[1], note);
			if (r < 0) return total ? total : r;
			total += r;
			if (uint64_t(r) < iov[1]) break;
		}
		return total;
	}
	case 67: case 68: { // pread64, pwrite64(fd, buf, count, offset): the file position stays where it was
		auto f = get_fd(int32_t(a[0]));
		if (!f) return -E_BADF;
		if (f->type != file::kind::data && f->type != file::kind::written) return -E_SPIPE;
		const uint64_t saved = f->position;
		f->position = a[3];
		const int64_t r = nr == 67 ? sys_read(int32_t(a[0]), a[1], a[2], note) : sys_write(int32_t(a[0]), a[1], a[2], note);
		f->position = saved;
		return r;
	}
	case 29: return sys_ioctl(int32_t(a[0]), a[1], a[2], note);
	case 62: return sys_lseek(int32_t(a[0]), int64_t(a[1]), int32_t(a[2]));
	case 79: return sys_fstatat(int64_t(a[0]), a[1], a[2], a[3]); // newfstatat
	case 80: return sys_fstat(int32_t(a[0]), a[1]);
	case 291: return -E_NOSYS; // statx: glibc falls back to newfstatat
	case 46: { // ftruncate
		auto f = get_fd(int32_t(a[0]));
		if (!f) return -E_BADF;
		if (f->type != file::kind::written) return f->type == file::kind::directory ? -E_ISDIR : -E_INVAL;
		if (a[1] > (256u << 20)) return -E_INVAL;
		f->written->resize(size_t(a[1]));
		return 0;
	}
	case 48: { // faccessat(dirfd, path, mode, flags)
		std::string path;
		if (!m_mem.read_string(a[1], path)) return -E_FAULT;
		const std::string g = at_path(int64_t(a[0]), path);
		if (g.rfind("/dev/", 0) == 0) return m_cfg.devices && m_cfg.devices->absent(g) ? -E_NOENT : 0;
		const bool found = m_vfs.lookup(g) != cgc_vfs::type::none;
		if (m_cfg.trace || !found) note = "access " + g + (found ? "" : ": not found");
		return found ? 0 : -E_NOENT;
	}
	case 61: return sys_getdents64(int32_t(a[0]), a[1], a[2]);
	case 78: { // readlinkat(dirfd, path, buf, size)
		std::string path;
		if (!m_mem.read_string(a[1], path)) return -E_FAULT;
		const std::string g = at_path(int64_t(a[0]), path);
		std::string target;
		if (g == "/proc/self/exe") target = m_cfg.exe_link;
		else if (m_cfg.links.count(g)) target = m_cfg.links.at(g);
		else {
			if (!host_readlink(m_cfg.root + g, target)) { if (m_cfg.trace) note = "readlink " + g + ": not a link"; return -E_INVAL; }
			// an unpacker may have written an absolute link as an absolute host path under the root
			std::string root = m_cfg.root;
			std::replace(root.begin(), root.end(), '\\', '/');
			while (!root.empty() && root.back() == '/') root.pop_back();
			if (target.size() > root.size() && target.compare(0, root.size(), root) == 0) target = target.substr(root.size());
		}
		note = "readlink " + g + " -> " + target;
		const uint64_t n = std::min<uint64_t>(a[3], target.size());
		return m_mem.write(a[2], target.data(), n) ? int64_t(n) : -E_FAULT;
	}
	case 17: { // getcwd
		if (m_cwd.size() + 1 > a[1]) return -E_RANGE;
		return m_mem.write(a[0], m_cwd.c_str(), m_cwd.size() + 1) ? int64_t(m_cwd.size() + 1) : -E_FAULT;
	}
	case 49: { // chdir
		std::string path;
		if (!m_mem.read_string(a[0], path)) return -E_FAULT;
		const std::string g = guest_absolute(path);
		note = "chdir \"" + g + "\"";
		const cgc_vfs::type t = m_vfs.lookup(g);
		if (t == cgc_vfs::type::none) return -E_NOENT;
		if (t != cgc_vfs::type::directory) return -E_NOTDIR;
		m_cwd = g;
		return 0;
	}
	case 34: { // mkdirat(dirfd, path, mode)
		std::string path;
		if (!m_mem.read_string(a[1], path)) return -E_FAULT;
		const std::string g = at_path(int64_t(a[0]), path);
		if (m_vfs.lookup(g) != cgc_vfs::type::none) return -E_EXIST;
		note = "mkdir " + g;
		return m_vfs.make_directory(g) ? 0 : -E_NOENT;
	}
	case 38: { // renameat(olddirfd, old, newdirfd, new)
		std::string from, to;
		if (!m_mem.read_string(a[1], from) || !m_mem.read_string(a[3], to)) return -E_FAULT;
		const std::string f = at_path(int64_t(a[0]), from), t = at_path(int64_t(a[2]), to);
		if (m_vfs.lookup(f) == cgc_vfs::type::none) return -E_NOENT;
		if (m_cfg.trace) note = "rename " + f + " -> " + t;
		return m_vfs.rename(f, t) ? 0 : -E_INVAL;
	}
	case 35: { // unlinkat(dirfd, path, flags): AT_REMOVEDIR 0x200
		std::string path;
		if (!m_mem.read_string(a[1], path)) return -E_FAULT;
		const std::string g = at_path(int64_t(a[0]), path);
		const cgc_vfs::type t = m_vfs.lookup(g);
		if (t == cgc_vfs::type::none) return -E_NOENT;
		const bool dir = (a[2] & 0x200) != 0;
		if ((t == cgc_vfs::type::directory) != dir) return dir ? -E_NOTDIR : -E_ISDIR;
		return m_vfs.remove(g) ? 0 : -E_NOTEMPTY;
	}
	case 81: case 82: case 83: case 267: return 0; // sync, fsync, fdatasync, syncfs
	case 223: return get_fd(int32_t(a[0])) ? 0 : -E_BADF; // fadvise64: a hint
	case 32: case 52: case 53: case 54: case 55: case 88: return 0; // flock, fchmod, fchmodat, fchownat, fchown, utimensat
	case 23: { auto f = get_fd(int32_t(a[0])); if (!f) return -E_BADF; return alloc_fd(f); } // dup
	case 24: { // dup3
		auto f = get_fd(int32_t(a[0]));
		if (!f) return -E_BADF;
		m_fds[int32_t(a[1])] = f;
		return int64_t(a[1]);
	}
	case 25: { // fcntl
		auto f = get_fd(int32_t(a[0]));
		if (!f) return -E_BADF;
		switch (a[1]) {
		case 0: case 1030: return alloc_fd(f, int32_t(a[2]));  // F_DUPFD, F_DUPFD_CLOEXEC
		case 1: case 2: return 0;                              // F_GETFD, F_SETFD
		case 3: return int64_t(f->flags);                      // F_GETFL
		case 4: f->flags = (f->flags & ~O_NONBLOCK_) | (a[2] & O_NONBLOCK_); return 0; // F_SETFL
		default: return 0;                                     // locks: the only process
		}
	}
	case 72: case 73: return sys_ppoll(nr, a, note); // pselect6, ppoll
	case 19: { // eventfd2(count, flags)
		auto f = std::make_shared<file>();
		f->type = file::kind::eventfd;
		f->guest = "eventfd";
		f->event_count = a[0];
		f->flags = a[1] & O_NONBLOCK_;
		f->event_semaphore = (a[1] & 1) != 0;
		return alloc_fd(f, 3);
	}
	case 59: { // pipe2(fds*, flags)
		auto buffer = std::make_shared<std::deque<uint8_t>>();
		auto r = std::make_shared<file>(), w = std::make_shared<file>();
		r->type = file::kind::pipe_read; w->type = file::kind::pipe_write;
		r->guest = w->guest = "pipe";
		r->pipe = w->pipe = buffer;
		r->flags = a[1] & O_NONBLOCK_;
		w->flags = O_WRONLY_ | r->flags;
		const int32_t fds[2] = { alloc_fd(r, 3), alloc_fd(w, 3) };
		if (!m_mem.write(a[0], fds, 8)) return -E_FAULT;
		if (m_cfg.trace) note = "pipe fds " + std::to_string(fds[0]) + ", " + std::to_string(fds[1]);
		return 0;
	}
	case 198: // socket: the machine has no network here
		note = "socket(" + std::to_string(a[0]) + ", " + std::to_string(a[1]) + ", " + std::to_string(a[2]) + ") refused: no network";
		return -E_AFNOSUPPORT;
	case 200: case 201: case 202: case 203: case 204: case 205: case 206: case 207: case 208:
	case 209: case 210: case 211: case 212: case 242: return -E_NOTSOCK; // bind ... accept4: no socket to act on
	case 199: return -E_AFNOSUPPORT; // socketpair
	case 116: return 0; // syslog
	case 20: case 21: case 22: { // epoll: not yet
		handled = false;
		return -E_NOSYS;
	}
	default:
		handled = false;
		return -E_NOSYS;
	}
}

// ---------------------------------------------------------------- files

std::string cgc_a64_linux::guest_absolute(const std::string &path) const
{
	std::vector<std::string> parts;
	const std::string full = (!path.empty() && path[0] == '/') ? path : m_cwd + "/" + path;
	size_t i = 0;
	while (i < full.size()) {
		const size_t j = full.find('/', i);
		const std::string part = full.substr(i, j == std::string::npos ? std::string::npos : j - i);
		if (part == "..") { if (!parts.empty()) parts.pop_back(); }
		else if (!part.empty() && part != ".") parts.push_back(part);
		if (j == std::string::npos) break;
		i = j + 1;
	}
	std::string out;
	for (const auto &p : parts) out += "/" + p;
	return out.empty() ? "/" : out;
}

// A path an *at() call names: absolute, or relative to the directory dirfd is open on (or the cwd)
std::string cgc_a64_linux::at_path(int64_t dirfd, const std::string &path) const
{
	if ((!path.empty() && path[0] == '/') || dirfd == AT_FDCWD_) return guest_absolute(path);
	auto f = get_fd(int(dirfd));
	if (!f) return guest_absolute(path);
	return guest_absolute(f->guest + "/" + path);
}

bool cgc_a64_linux::open_file(const std::string &guest, cgc_vfs::source &src) const
{
	if (!m_vfs.open(guest, src)) return false;
	const auto r = m_resolve.find(guest);
	return r == m_resolve.end() || src.written || (src.data = r->second(src.data)) != nullptr;
}

bool cgc_a64_linux::read_whole(const std::string &guest, std::vector<uint8_t> &out) const
{
	cgc_vfs::source src;
	if (!open_file(guest, src)) return false;
	if (src.written) { out = *src.written; return true; }
	if (src.data) { out.assign(src.data, src.data + src.size); return true; }
	const host_view *v = view_of(src.host_path);
	if (!v) return false;
	out.assign(v->data, v->data + v->size);
	return true;
}

int cgc_a64_linux::alloc_fd(std::shared_ptr<file> f, int lowest)
{
	int fd = std::max(lowest, 0);
	while (m_fds.count(fd)) fd++;
	if (fd >= 1024) return int(-E_MFILE);
	m_fds[fd] = std::move(f);
	return fd;
}

std::shared_ptr<cgc_a64_linux::file> cgc_a64_linux::get_fd(int fd) const
{
	auto it = m_fds.find(fd);
	return it == m_fds.end() ? nullptr : it->second;
}

int64_t cgc_a64_linux::sys_openat(int64_t dirfd, uint64_t path_arg, uint64_t flags, std::string &note)
{
	std::string path;
	if (!m_mem.read_string(path_arg, path)) return -E_FAULT;
	const std::string g = at_path(dirfd, path);
	auto f = std::make_shared<file>();
	f->guest = g;
	f->flags = flags;
	if (g == "/dev/null") f->type = file::kind::null;
	else if (g == "/dev/zero") f->type = file::kind::zero;
	else if (g == "/dev/random" || g == "/dev/urandom") f->type = file::kind::random;
	else if (g == "/dev/console" || g == "/dev/tty") f->type = file::kind::console;
	else if (g.rfind("/dev/", 0) == 0 && g.rfind("/dev/shm/", 0) != 0) {
		f->type = file::kind::device;
		if (m_cfg.devices && m_cfg.devices->absent(g)) { note = "open device " + g + ": the machine has none"; return -E_NOENT; }
		f->title = m_cfg.devices && m_cfg.devices->claims(g);
		device_use &u = m_devices[g];
		u.opens++;
		if (f->title) m_cfg.devices->opened(g);
		const int fd = alloc_fd(f);
		note = "open device " + g + " flags " + hex(flags) + " -> fd " + std::to_string(fd);
		return fd;
	} else {
		const bool writing = (flags & O_ACCMODE_) != 0 || (flags & (O_CREAT_ | O_TRUNC_));
		const cgc_vfs::type t = m_vfs.lookup(g);
		if (t == cgc_vfs::type::directory) {
			if (writing) return -E_ISDIR;
			f->type = file::kind::directory;
			f->entries.push_back({ ".", 4, 1 });
			f->entries.push_back({ "..", 4, 1 });
			uint64_t inode = 2;
			for (const auto &e : m_vfs.list(g)) f->entries.push_back({ e.name, uint8_t(e.directory ? 4 : 8), inode++ });
			return alloc_fd(f);
		}
		if (flags & O_DIRECTORY_) return t == cgc_vfs::type::none ? -E_NOENT : -E_NOTDIR;
		if (writing) {
			if ((flags & O_CREAT_) && (flags & O_EXCL_) && t != cgc_vfs::type::none) return -E_EXIST;
			if (t == cgc_vfs::type::none && !(flags & O_CREAT_)) return -E_NOENT;
			f->written = m_vfs.open_write(g, (flags & O_TRUNC_) != 0);
			if (!f->written) { note = "open for writing " + g + ": no such directory"; return -E_NOENT; }
			f->type = file::kind::written;
			note = "open for writing " + g;
		} else {
			cgc_vfs::source src;
			if (!open_file(g, src)) {
				// the dynamic linker's search of the library directories is routine
				if (m_cfg.trace || (g.rfind("/lib/", 0) != 0 && g.rfind("/lib64/", 0) != 0 && g.rfind("/usr/lib/", 0) != 0)) note = "not found: " + g;
				return -E_NOENT;
			}
			if (src.written) { f->type = file::kind::written; f->written = src.written; }
			else if (src.data) { f->type = file::kind::data; f->data = src.data; f->size = src.size; }
			else {
				const host_view *v = view_of(src.host_path);
				if (!v) { note = "cannot read " + g; return -E_ACCES; }
				f->type = file::kind::data; f->data = v->data; f->size = v->size;
			}
			if (m_cfg.trace) note = "open " + g + " (" + std::to_string(f->size) + " bytes)";
		}
	}
	return alloc_fd(f);
}

int64_t cgc_a64_linux::sys_read(int fd, uint64_t buf, uint64_t len, std::string &note)
{
	auto f = get_fd(fd);
	if (!f) return -E_BADF;
	if (!len) return 0;
	uint8_t *p = m_mem.host(buf, len);
	if (!p) return -E_FAULT;
	switch (f->type) {
	case file::kind::eventfd: {
		if (len < 8) return -E_INVAL;
		if (!f->event_count) {
			if (f->flags & O_NONBLOCK_) return -E_AGAIN;
			block(now_ns() + POLL_RECHECK_NS, true);
			return 0;
		}
		const uint64_t taken = f->event_semaphore ? 1 : f->event_count;
		std::memcpy(p, &taken, 8);
		f->event_count -= taken;
		return 8;
	}
	case file::kind::data: case file::kind::written: {
		const uint8_t *src = f->written ? f->written->data() : f->data;
		const uint64_t size = f->written ? f->written->size() : f->size;
		const uint64_t n = f->position < size ? std::min<uint64_t>(len, size - f->position) : 0;
		if (n) std::memcpy(p, src + f->position, size_t(n));
		f->position += n;
		return int64_t(n);
	}
	case file::kind::zero: std::memset(p, 0, size_t(len)); return int64_t(len);
	case file::kind::pipe_read: {
		if (f->pipe->empty()) {
			if (f->flags & O_NONBLOCK_) return -E_AGAIN;
			block(now_ns() + POLL_RECHECK_NS, true);
			return 0;
		}
		const uint64_t n = std::min<uint64_t>(len, f->pipe->size());
		std::copy_n(f->pipe->begin(), n, p);
		f->pipe->erase(f->pipe->begin(), f->pipe->begin() + long(n));
		return int64_t(n);
	}
	case file::kind::random: {
		uint64_t x = m_cycles ^ 0x2545f4914f6cdd1dull;
		for (uint64_t i = 0; i < len; i++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; p[i] = uint8_t(x); }
		return int64_t(len);
	}
	case file::kind::device: {
		device_use &u = m_devices[f->guest];
		if (f->title) {
			const int64_t n = m_cfg.devices->read(f->guest, p, len, now_ns());
			if (n == 0) { // none yet
				if (f->flags & O_NONBLOCK_) return -E_AGAIN;
				block(now_ns() + POLL_RECHECK_NS, true);
				return 0;
			}
			if (n == cgc_a64_devices::EMPTY) return 0;
			if (n > 0) {
				u.reads++;
				u.read_bytes += uint64_t(n);
				if (m_cfg.trace) note = "read " + f->guest + " " + excerpt(p, uint64_t(n));
			}
			return n;
		}
		// a stub: nothing to read yet. A blocking read waits, as a quiet port would
		if (!u.reads++) note = "read " + std::to_string(len) + " from " + f->guest + ": no data (stub device)";
		if (f->flags & O_NONBLOCK_) return -E_AGAIN;
		block(now_ns() + POLL_RECHECK_NS, true);
		return 0;
	}
	case file::kind::directory: return -E_ISDIR;
	default: return 0;
	}
}

int64_t cgc_a64_linux::sys_write(int fd, uint64_t buf, uint64_t len, std::string &note)
{
	auto f = get_fd(fd);
	if (!f) return -E_BADF;
	const uint8_t *p = len ? m_mem.host(buf, len, false) : nullptr;
	if (len && !p) return -E_FAULT;
	switch (f->type) {
	case file::kind::eventfd: {
		if (len != 8) return -E_INVAL;
		uint64_t v = 0;
		std::memcpy(&v, p, 8);
		f->event_count += v;
		return 8;
	}
	case file::kind::pipe_write:
		f->pipe->insert(f->pipe->end(), p, p + len);
		return int64_t(len);
	case file::kind::console: {
		std::string text(reinterpret_cast<const char *>(p), size_t(len));
		while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
		log("[" + f->guest + "] " + text);
		return int64_t(len);
	}
	case file::kind::data: return -E_BADF; // the title's files are only ever open for reading
	case file::kind::written: {
		if ((f->flags & O_ACCMODE_) == 0) return -E_BADF;
		std::vector<uint8_t> &bytes = *f->written;
		if (f->flags & O_APPEND_) f->position = bytes.size();
		if (f->position + len > bytes.size()) bytes.resize(size_t(f->position + len));
		if (len) std::memcpy(bytes.data() + f->position, p, size_t(len));
		f->position += len;
		if (f->guest.rfind("/sys/", 0) == 0) note = "write " + f->guest + " " + excerpt(p, len);
		return int64_t(len);
	}
	case file::kind::device: {
		device_use &u = m_devices[f->guest];
		u.writes++;
		u.written_bytes += len;
		if (u.writes <= 20 || m_cfg.trace) note = "write " + f->guest + " " + std::to_string(len) + " bytes " + excerpt(p, len);
		if (f->title) return m_cfg.devices->write(f->guest, p, len, now_ns());
		return int64_t(len);
	}
	case file::kind::directory: return -E_ISDIR;
	default: return int64_t(len);
	}
}

int64_t cgc_a64_linux::sys_ioctl(int fd, uint64_t req, uint64_t arg, std::string &note)
{
	auto f = get_fd(fd);
	if (!f) return -E_BADF;
	const uint32_t r = uint32_t(req);
	if (f->type == file::kind::device) {
		device_use &u = m_devices[f->guest];
		u.ioctls++;
		const bool first = u.requests.insert(r).second;
		// a serial port's line: TCGETS gives back what TCSETS/W/F last set (the kernel's struct termios is
		// 36 bytes; the C library's own is longer)
		if (r == 0x5401) {
			if (first) note = "ioctl " + f->guest + " TCGETS";
			return m_mem.write(arg, u.termios.data(), u.termios.size()) ? 0 : -E_FAULT;
		}
		if (r == 0x5402 || r == 0x5403 || r == 0x5404) {
			if (first) note = "ioctl " + f->guest + " TCSETS";
			return m_mem.read(arg, u.termios.data(), u.termios.size()) ? 0 : -E_FAULT;
		}
		if (f->title) {
			const int64_t n = m_cfg.devices->ioctl(f->guest, r, arg, now_ns(), note);
			if (n != -E_NOTTY) return n;
		}
		if (r == 0x5409 || r == 0x540b || r == 0x5415 || r == 0x5416 || r == 0x5417 || r == 0x5418) { // TCSBRK, TCFLSH, TIOCM*
			if (r == 0x5415) return m_mem.put<uint32_t>(arg, 0x002 | 0x004 | 0x100) ? 0 : -E_FAULT; // DTR, RTS, DSR
			return 0;
		}
		if (first || m_cfg.trace) note = "ioctl " + f->guest + " " + hex(r) + " arg " + hex(arg) + ": not modelled (stub device)";
		return -E_NOTTY;
	}
	if (r == 0x541b) return m_mem.put<uint32_t>(arg, 0) ? 0 : -E_FAULT; // FIONREAD
	return -E_NOTTY;
}

// arm64's struct stat (asm-generic): 128 bytes
int64_t cgc_a64_linux::write_stat(uint64_t buf, uint32_t mode, uint64_t size, uint64_t inode)
{
	uint8_t st[128] = {};
	const uint64_t dev = 0xb302, blocks = (size + 511) / 512;
	const uint32_t nlink = 1, blksize = 4096;
	const int64_t mtime = int64_t(m_wall_base_ns / 1000000000ull) - 86400;
	std::memcpy(st + 0, &dev, 8);
	std::memcpy(st + 8, &inode, 8);
	std::memcpy(st + 16, &mode, 4);
	std::memcpy(st + 20, &nlink, 4);
	std::memcpy(st + 48, &size, 8);
	std::memcpy(st + 56, &blksize, 4);
	std::memcpy(st + 64, &blocks, 8);
	std::memcpy(st + 72, &mtime, 8);
	std::memcpy(st + 88, &mtime, 8);
	std::memcpy(st + 104, &mtime, 8);
	return m_mem.write(buf, st, sizeof(st)) ? 0 : -E_FAULT;
}

int64_t cgc_a64_linux::sys_fstatat(int64_t dirfd, uint64_t path_arg, uint64_t buf, uint64_t flags)
{
	std::string path;
	if (!m_mem.read_string(path_arg, path)) return -E_FAULT;
	if (path.empty() && (flags & AT_EMPTY_PATH_)) return sys_fstat(int(dirfd), buf);
	const std::string g = at_path(dirfd, path);
	const uint64_t inode = std::hash<std::string>()(g) | 1;
	if (g.rfind("/dev/", 0) == 0 && m_cfg.devices && m_cfg.devices->absent(g)) return -E_NOENT;
	if (g.rfind("/dev/", 0) == 0 && g.rfind("/dev/shm", 0) != 0) return write_stat(buf, S_IFCHR_ | 0666, 0, inode);
	uint64_t size = 0;
	const cgc_vfs::type t = m_vfs.lookup(g, &size);
	if (t == cgc_vfs::type::none) return -E_NOENT;
	if (t == cgc_vfs::type::directory) return write_stat(buf, S_IFDIR_ | 0755, 4096, inode);
	cgc_vfs::source src;
	if (m_vfs.open(g, src) && !src.host_path.empty()) {
		if (const host_view *v = view_of(src.host_path)) size = v->size;
	}
	return write_stat(buf, S_IFREG_ | 0755, size, inode);
}

int64_t cgc_a64_linux::sys_fstat(int fd, uint64_t buf)
{
	auto f = get_fd(fd);
	if (!f) return -E_BADF;
	const uint64_t inode = std::hash<std::string>()(f->guest) | 1;
	switch (f->type) {
	case file::kind::data: return write_stat(buf, S_IFREG_ | 0755, f->size, inode);
	case file::kind::written: return write_stat(buf, S_IFREG_ | 0755, f->written->size(), inode);
	case file::kind::directory: return write_stat(buf, S_IFDIR_ | 0755, 4096, inode);
	default: return write_stat(buf, S_IFCHR_ | 0666, 0, inode);
	}
}

int64_t cgc_a64_linux::sys_getdents64(int fd, uint64_t buf, uint64_t len)
{
	auto f = get_fd(fd);
	if (!f) return -E_BADF;
	if (f->type != file::kind::directory) return -E_NOTDIR;
	uint64_t used = 0;
	while (f->position < f->entries.size()) {
		const auto &e = f->entries[size_t(f->position)];
		const uint64_t reclen = (19 + e.name.size() + 1 + 7) & ~size_t(7);
		if (used + reclen > len) { if (!used) return -E_INVAL; break; }
		std::vector<uint8_t> rec(size_t(reclen), 0);
		const uint16_t rl = uint16_t(reclen);
		const int64_t off = int64_t(f->position + 1);
		std::memcpy(&rec[0], &e.inode, 8);
		std::memcpy(&rec[8], &off, 8);
		std::memcpy(&rec[16], &rl, 2);
		rec[18] = e.type;
		std::memcpy(&rec[19], e.name.c_str(), e.name.size());
		if (!m_mem.write(buf + used, rec.data(), reclen)) return -E_FAULT;
		used += reclen;
		f->position++;
	}
	return int64_t(used);
}

int64_t cgc_a64_linux::sys_lseek(int fd, int64_t offset, int whence)
{
	auto f = get_fd(fd);
	if (!f) return -E_BADF;
	if (f->type == file::kind::directory) { if (whence == 0) f->position = uint64_t(offset); return int64_t(f->position); }
	if (f->type == file::kind::data || f->type == file::kind::written) {
		const int64_t size = int64_t(f->written ? f->written->size() : f->size);
		const int64_t base = whence == 0 ? 0 : whence == 1 ? int64_t(f->position) : whence == 2 ? size : -1;
		if (base < 0 || base + offset < 0) return -E_INVAL;
		f->position = uint64_t(base + offset);
		return int64_t(f->position);
	}
	return f->type == file::kind::console ? -E_SPIPE : 0;
}

int64_t cgc_a64_linux::sys_mmap(uint64_t addr, uint64_t len, uint64_t prot, uint64_t flags, int fd, uint64_t offset, std::string &note)
{
	if (!len) return -E_INVAL;
	const bool fixed = (flags & 0x10) != 0 || (flags & 0x100000) != 0, anonymous = (flags & 0x20) != 0;
	std::shared_ptr<file> f;
	if (!anonymous) {
		f = get_fd(fd);
		if (!f) return -E_BADF;
	}
	const uint8_t p = uint8_t(prot & 7);
	// a large read-only mapping of one of the machine's files is lazy, as the kernel's is
	if (f && f->type == file::kind::data && !(p & cgc_a64_memory::PROT_WRITE) && len >= LAZY_MAP_MIN && offset < f->size) {
		const uint64_t where = m_mem.map_lazy(fixed ? addr : 0, len, p, f->data + offset, size_t(f->size - offset));
		if (!where) { note = "no room to map " + std::to_string(len) + " bytes" + (fixed ? " at " + hex(addr) : ""); return -E_NOMEM; }
		if (m_cfg.trace || len >= (64u << 20)) note = "map " + f->guest + " (" + std::to_string(len) + " bytes at " + std::to_string(offset) + ") lazily at " + hex(where);
		if (offset == 0) m_hle.mapped(f->guest, where); // a library: where its symbols are
		return int64_t(where);
	}
	// a title's device memory (a display's buffer) is where the device put it
	if (f && f->type == file::kind::device && f->title && !fixed)
		if (const uint64_t at = m_cfg.devices->memory(f->guest, offset, len)) {
			if (m_cfg.trace) note = "map " + f->guest + " offset " + hex(offset) + " at " + hex(at);
			return int64_t(at);
		}
	const uint64_t where = m_mem.map(fixed ? addr : 0, len, p);
	if (!where) { note = "no room to map " + std::to_string(len) + " bytes" + (fixed ? " at " + hex(addr) : ""); return -E_NOMEM; }
	if (anonymous) return int64_t(where);
	if (f->type == file::kind::written && (flags & 1) && f->guest.rfind("/dev/shm/", 0) == 0) {
		// POSIX shared memory: however often a file is mapped, it is one memory
		const auto view = m_shm_views.find(f->written);
		if (view != m_shm_views.end() && m_mem.mirror(where, len, view->second.addr + offset)) {
			note = "shared memory " + f->guest + " at " + hex(view->second.addr) + " again at " + hex(where);
			return int64_t(where);
		}
		// the first mapping (or one whose first is gone): the view the later ones show
		if (offset == 0) m_shm_views[f->written] = shm_view{ where, len, f->guest };
	}
	uint8_t *dst = m_mem.host(where, len);
	if (f->type == file::kind::device) {
		note = "mmap of device " + f->guest + " (" + std::to_string(len) + " bytes at offset " + hex(offset) + ") gives plain memory";
	} else if (f->type == file::kind::data || f->type == file::kind::written) {
		const uint8_t *src = f->written ? f->written->data() : f->data;
		const uint64_t size = f->written ? f->written->size() : f->size;
		if (offset < size) std::memcpy(dst, src + offset, size_t(std::min<uint64_t>(len, size - offset)));
		if (f->written && (flags & 1)) note = "shared mapping of " + f->guest + " is a private copy";
		if (offset == 0) m_hle.mapped(f->guest, where); // a library (the host's, or the machine's)
	} else {
		m_mem.unmap(where, len);
		return -E_INVAL;
	}
	return int64_t(where);
}

int64_t cgc_a64_linux::sys_futex(const uint64_t a[6], std::string &note)
{
	const uint64_t uaddr = a[0], timeout = a[3], uaddr2 = a[4];
	const uint32_t op = uint32_t(a[1]), val = uint32_t(a[2]), val3 = uint32_t(a[5]);
	const uint32_t cmd = op & 0x7f;
	switch (cmd) {
	case 0: case 9: { // FUTEX_WAIT, FUTEX_WAIT_BITSET
		uint32_t current;
		if (!m_mem.get(uaddr, current)) return -E_FAULT;
		if (current != val) return -E_AGAIN;
		uint64_t deadline = 0;
		if (timeout) {
			int64_t ts[2];
			if (!m_mem.read(timeout, ts, 16)) return -E_FAULT;
			const uint64_t ns = uint64_t(ts[0]) * 1000000000ull + uint64_t(ts[1]);
			if (cmd == 9) deadline = (op & 256) ? (ns > m_wall_base_ns ? ns - m_wall_base_ns : 1) : ns;
			else deadline = now_ns() + ns;
			if (deadline <= now_ns()) return -E_TIMEDOUT;
		}
		m_current->futex_addr = uaddr;
		m_current->futex_bitset = cmd == 9 ? val3 : 0xffffffffu;
		block(deadline, false, -E_TIMEDOUT);
		return 0;
	}
	case 1: case 10: // FUTEX_WAKE, FUTEX_WAKE_BITSET
		return futex_wake(uaddr, val, cmd == 10 ? val3 : 0xffffffffu);
	case 3: case 4: { // FUTEX_REQUEUE, FUTEX_CMP_REQUEUE; the requeue count comes in the timeout slot
		if (cmd == 4) {
			uint32_t current;
			if (!m_mem.get(uaddr, current)) return -E_FAULT;
			if (current != val3) return -E_AGAIN;
		}
		int done = futex_wake(uaddr, val, 0xffffffffu);
		uint64_t moved = 0;
		for (auto &t : m_threads)
			if (moved < timeout && t->st == thread::state::blocked && t->futex_addr == uaddr) { t->futex_addr = uaddr2; moved++; }
		return done + int64_t(moved);
	}
	case 5: { // FUTEX_WAKE_OP
		uint32_t old;
		if (!m_mem.get(uaddr2, old)) return -E_FAULT;
		auto sext12 = [](uint32_t v) { return int32_t(v << 20) >> 20; };
		const uint32_t opcode = (val3 >> 28) & 7, cmp = (val3 >> 24) & 15;
		int32_t oparg = sext12((val3 >> 12) & 0xfff);
		const int32_t cmparg = sext12(val3 & 0xfff);
		if (val3 & 0x80000000u) oparg = int32_t(1u << (oparg & 31));
		uint32_t value;
		switch (opcode) {
		case 0: value = uint32_t(oparg); break;
		case 1: value = old + uint32_t(oparg); break;
		case 2: value = old | uint32_t(oparg); break;
		case 3: value = old & ~uint32_t(oparg); break;
		case 4: value = old ^ uint32_t(oparg); break;
		default: return -E_NOSYS;
		}
		m_mem.put<uint32_t>(uaddr2, value);
		int done = futex_wake(uaddr, val, 0xffffffffu);
		const int32_t o = int32_t(old);
		bool pass = false;
		switch (cmp) {
		case 0: pass = o == cmparg; break;
		case 1: pass = o != cmparg; break;
		case 2: pass = o < cmparg; break;
		case 3: pass = o <= cmparg; break;
		case 4: pass = o > cmparg; break;
		case 5: pass = o >= cmparg; break;
		}
		if (pass) done += futex_wake(uaddr2, uint32_t(timeout), 0xffffffffu);
		return done;
	}
	default:
		note = "futex op " + hex(op) + " is not implemented";
		return -E_NOSYS;
	}
}

bool cgc_a64_linux::readable_now(int fd) const
{
	auto f = get_fd(fd);
	if (!f) return false;
	switch (f->type) {
	case file::kind::pipe_read: return !f->pipe->empty();
	case file::kind::device: return f->title && m_cfg.devices->readable(f->guest, now_ns());
	case file::kind::console: return false;
	case file::kind::eventfd: return f->event_count != 0;
	default: return true;
	}
}

// ---------------------------------------------------------------- waiting for input

int64_t cgc_a64_linux::sys_ppoll(uint32_t nr, const uint64_t a[6], std::string &note)
{
	thread &t = *m_current;
	const uint64_t now = now_ns();
	int64_t timeout_ns = -1; // forever
	const uint64_t ts_arg = nr == 73 ? a[2] : a[4];
	if (ts_arg) {
		int64_t ts[2];
		if (!m_mem.read(ts_arg, ts, 16)) return -E_FAULT;
		timeout_ns = ts[0] * 1000000000 + ts[1];
	}
	int64_t ready = 0;
	std::vector<uint64_t> in_r, in_w, out_r, out_w;
	if (nr == 73) {
		for (uint64_t i = 0; i < a[1]; i++) {
			uint8_t pfd[8];
			if (!m_mem.read(a[0] + 8 * i, pfd, 8)) return -E_FAULT;
			int32_t fd; uint16_t events, revents = 0;
			std::memcpy(&fd, pfd, 4);
			std::memcpy(&events, pfd + 4, 2);
			if (fd >= 0) {
				if (!get_fd(fd)) revents = 0x20; // POLLNVAL
				else {
					if ((events & 0x01) && readable_now(fd)) revents |= 0x01;
					if (events & 0x04) revents |= 0x04;
				}
			}
			m_mem.write(a[0] + 8 * i + 6, &revents, 2);
			if (revents) ready++;
		}
	} else {
		const uint64_t words = (a[0] + 63) / 64;
		in_r.assign(size_t(words), 0); in_w.assign(size_t(words), 0); out_r.assign(size_t(words), 0); out_w.assign(size_t(words), 0);
		if (a[1] && !m_mem.read(a[1], in_r.data(), words * 8)) return -E_FAULT;
		if (a[2] && !m_mem.read(a[2], in_w.data(), words * 8)) return -E_FAULT;
		for (uint64_t fd = 0; fd < a[0]; fd++) {
			const uint64_t bit = 1ull << (fd & 63);
			if ((in_r[fd / 64] & bit) && readable_now(int(fd))) { out_r[fd / 64] |= bit; ready++; }
			if ((in_w[fd / 64] & bit) && get_fd(int(fd))) { out_w[fd / 64] |= bit; ready++; }
		}
	}
	if (!t.poll_deadline) t.poll_deadline = timeout_ns < 0 ? UINT64_MAX : now + uint64_t(timeout_ns);
	if (ready || timeout_ns == 0 || now >= t.poll_deadline) {
		t.poll_deadline = 0;
		if (nr == 72) {
			const uint64_t bytes = out_r.size() * 8;
			std::vector<uint64_t> none(out_r.size(), 0);
			if (a[1]) m_mem.write(a[1], out_r.data(), bytes);
			if (a[2]) m_mem.write(a[2], out_w.data(), bytes);
			if (a[3]) m_mem.write(a[3], none.data(), bytes);
		}
		return ready;
	}
	block(std::min<uint64_t>(t.poll_deadline, now + POLL_RECHECK_NS), true);
	(void)note;
	return 0;
}
