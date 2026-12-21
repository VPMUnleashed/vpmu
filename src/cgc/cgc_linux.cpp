// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - Linux, emulated at the system-call level. See cgc_linux.h

#include "cgc_linux.h"

#include <algorithm>
#include <deque>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace {

// Linux errno values (asm-generic)
enum : int32_t {
	E_PERM = 1, E_NOENT = 2, E_INTR = 4, E_IO = 5, E_BADF = 9, E_AGAIN = 11, E_NOMEM = 12,
	E_ACCES = 13, E_FAULT = 14, E_EXIST = 17, E_NOTDIR = 20, E_ISDIR = 21, E_INVAL = 22,
	E_SRCH = 3, E_MFILE = 24, E_NOTTY = 25, E_SPIPE = 29, E_ROFS = 30, E_RANGE = 34, E_NOSYS = 38,
	E_XDEV = 18, E_NOTEMPTY = 39, E_AFNOSUPPORT = 97, E_TIMEDOUT = 110,
	E_NOTSOCK = 88, E_NOTCONN = 107, E_CONNREFUSED = 111
};

// ARM open() flags
enum : uint32_t {
	O_ACCMODE_ = 3, O_WRONLY_ = 1, O_RDWR_ = 2, O_CREAT_ = 0x40, O_EXCL_ = 0x80, O_TRUNC_ = 0x200,
	O_APPEND_ = 0x400, O_NONBLOCK_ = 0x800, O_DIRECTORY_ = 0x4000
};

enum : uint32_t { S_IFDIR_ = 0040000, S_IFCHR_ = 0020000, S_IFREG_ = 0100000, S_IFLNK_ = 0120000 };

constexpr int32_t AT_FDCWD_ = -100;
// a thread waiting for input looks again this often: input has no wake-up of its own yet
constexpr uint64_t POLL_RECHECK_NS = 1000000;
// swp, half, thumb, fast mult, vfp, edsp, neon, vfpv3, tls, vfpd32: a Cortex-A9
constexpr uint32_t PROGRAM_HWCAP = 0x1 | 0x2 | 0x4 | 0x10 | 0x40 | 0x80 | 0x1000 | 0x2000 | 0x8000 | 0x80000;

struct syscall_name { uint32_t nr; const char *name; };
const syscall_name SYSCALL_NAMES[] = {
	{1,"exit"},{3,"read"},{4,"write"},{5,"open"},{6,"close"},{10,"unlink"},{12,"chdir"},{13,"time"},
	{15,"chmod"},{19,"lseek"},{20,"getpid"},{33,"access"},{36,"sync"},{37,"kill"},{38,"rename"},
	{39,"mkdir"},{40,"rmdir"},{41,"dup"},{42,"pipe"},{43,"times"},{45,"brk"},{54,"ioctl"},{55,"fcntl"},
	{57,"setpgid"},{60,"umask"},{63,"dup2"},{64,"getppid"},{66,"setsid"},{77,"getrusage"},
	{78,"gettimeofday"},{85,"readlink"},{91,"munmap"},{93,"ftruncate"},{96,"getpriority"},
	{97,"setpriority"},{106,"stat"},{108,"fstat"},{114,"wait4"},{116,"sysinfo"},{118,"fsync"},
	{120,"clone"},{122,"uname"},{125,"mprotect"},{140,"_llseek"},{141,"getdents"},{142,"_newselect"},
	{143,"flock"},{144,"msync"},{145,"readv"},{146,"writev"},{148,"fdatasync"},{150,"mlock"},
	{152,"mlockall"},{154,"sched_setparam"},{155,"sched_getparam"},{156,"sched_setscheduler"},
	{157,"sched_getscheduler"},{158,"sched_yield"},{159,"sched_get_priority_max"},
	{160,"sched_get_priority_min"},{162,"nanosleep"},{163,"mremap"},{168,"poll"},{172,"prctl"},
	{173,"rt_sigreturn"},{174,"rt_sigaction"},{175,"rt_sigprocmask"},{176,"rt_sigpending"},
	{177,"rt_sigtimedwait"},{179,"rt_sigsuspend"},{180,"pread64"},{181,"pwrite64"},{183,"getcwd"},
	{186,"sigaltstack"},{190,"vfork"},{191,"ugetrlimit"},{192,"mmap2"},{193,"truncate64"},
	{194,"ftruncate64"},{195,"stat64"},{196,"lstat64"},{197,"fstat64"},{199,"getuid32"},
	{200,"getgid32"},{201,"geteuid32"},{202,"getegid32"},{217,"getdents64"},{220,"madvise"},
	{221,"fcntl64"},{224,"gettid"},{238,"tkill"},{240,"futex"},{241,"sched_setaffinity"},
	{242,"sched_getaffinity"},{248,"exit_group"},{256,"set_tid_address"},{257,"timer_create"},
	{258,"timer_settime"},{262,"timer_delete"},{263,"clock_gettime"},{264,"clock_getres"},
	{265,"clock_nanosleep"},{268,"tgkill"},{281,"socket"},{282,"bind"},{283,"connect"},
	{322,"openat"},{327,"fstatat64"},{334,"faccessat"},{338,"set_robust_list"},{351,"eventfd"},
	{356,"eventfd2"},{359,"pipe2"},{373,"syncfs"},{266,"statfs64"},{267,"fstatfs64"},{332,"readlinkat"},
	{369,"prlimit64"},{335,"pselect6"},{336,"ppoll"},{290,"sendto"},{294,"setsockopt"},
	{0xf0002,"cacheflush"},{0xf0005,"set_tls"},
	{282,"bind"},{284,"listen"},{286,"getsockname"},{287,"getpeername"},{289,"send"},{291,"recv"},
	{292,"recvfrom"},{293,"shutdown"},{295,"getsockopt"},{296,"sendmsg"},{297,"recvmsg"},
	{323,"mkdirat"},{328,"unlinkat"},{345,"getcpu"},{358,"dup3"},{384,"getrandom"},{397,"statx"},
	{398,"rseq"},{403,"clock_gettime64"},{404,"clock_settime64"},{406,"clock_getres_time64"},
	{407,"clock_nanosleep_time64"},{408,"timer_gettime64"},{409,"timer_settime64"},
	{412,"utimensat_time64"},{413,"pselect6_time64"},{414,"ppoll_time64"},
	{421,"rt_sigtimedwait_time64"},{422,"futex_time64"},{423,"sched_rr_get_interval_time64"},
	{435,"clone3"},{439,"faccessat2"},{259,"timer_gettime"},{260,"timer_getoverrun"},{261,"timer_delete"},
	{79,"settimeofday"},{99,"statfs"},{100,"fstatfs"},{119,"sigreturn"},
};

const char *name_of(uint32_t nr)
{
	for (const auto &s : SYSCALL_NAMES) if (s.nr == nr) return s.name;
	return nullptr;
}

std::string hex(uint32_t v) { char b[16]; std::snprintf(b, sizeof(b), "0x%x", v); return b; }

// 64-bit file positions and UTF-8 paths on every host
std::FILE *host_fopen(const std::string &utf8, bool write, bool truncate)
{
#if defined(_WIN32)
	return _wfopen(fs::u8path(utf8).c_str(), write ? (truncate ? L"w+b" : L"r+b") : L"rb");
#else
	return std::fopen(utf8.c_str(), write ? (truncate ? "w+b" : "r+b") : "rb");
#endif
}

int host_seek(std::FILE *fp, int64_t offset, int whence)
{
#if defined(_WIN32)
	return _fseeki64(fp, offset, whence);
#else
	return fseeko(fp, off_t(offset), whence);
#endif
}

int64_t host_tell(std::FILE *fp)
{
#if defined(_WIN32)
	return _ftelli64(fp);
#else
	return int64_t(ftello(fp));
#endif
}

// A host file's size, through any symlinks: the extracted root of the harness has the board's
// library links, and std::filesystem on Windows hosts reports a link's own size
uint64_t host_file_size(const std::string &utf8)
{
	std::FILE *fp = host_fopen(utf8, false, false);
	if (!fp) return 0;
	host_seek(fp, 0, SEEK_END);
	const int64_t size = host_tell(fp);
	std::fclose(fp);
	return size > 0 ? uint64_t(size) : 0;
}

uint64_t host_wall_ns()
{
	return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
		std::chrono::system_clock::now().time_since_epoch()).count());
}

// A printable excerpt of guest bytes for the log
std::string excerpt(const uint8_t *p, uint32_t len)
{
	std::string s;
	const uint32_t n = std::min<uint32_t>(len, 48);
	bool text = true;
	for (uint32_t i = 0; i < n; i++) if ((p[i] < 0x20 && p[i] != '\n' && p[i] != '\r' && p[i] != '\t') || p[i] > 0x7e) text = false;
	if (text) {
		s.push_back('"');
		for (uint32_t i = 0; i < n; i++) {
			if (p[i] == '\n') s += "\\n"; else if (p[i] == '\r') s += "\\r"; else if (p[i] == '\t') s += "\\t"; else s.push_back(char(p[i]));
		}
		s.push_back('"');
	} else {
		char b[4];
		for (uint32_t i = 0; i < n; i++) { std::snprintf(b, sizeof(b), "%02x", p[i]); s += b; }
	}
	if (len > n) s += "...";
	return s;
}

} // anonymous namespace

// ---------------------------------------------------------------- files

struct cgc_linux::file
{
	// host: a base file on the host; memory: a base file the host holds; written: one the game wrote
	enum class kind { host, memory, written, directory, device, null, zero, random, console, pipe_read, pipe_write, comm, socket } type = kind::host;
	uint32_t comm_tid = 0;          // comm: the thread whose name it is
	std::string guest;            // the path the guest opened
	std::string host;             // the host path behind a host file
	std::FILE *fp = nullptr;
	const uint8_t *data = nullptr;  // a memory file
	size_t size = 0;
	std::shared_ptr<std::vector<uint8_t>> written;
	uint32_t flags = 0;
	// directories: entries, filled at open
	struct dirent { std::string name; uint8_t type; uint64_t inode; };
	std::vector<dirent> entries;
	// pipes: both ends share the buffer
	std::shared_ptr<std::deque<uint8_t>> pipe;
	// devices: what the device layer keeps per open file
	cgc_devices::handle dev;
	size_t position = 0;

	~file() { if (fp) std::fclose(fp); }
};

// ---------------------------------------------------------------- setup

cgc_linux::cgc_linux(cgc_cpu &cpu, cgc_memory &mem) : m_cpu(cpu), m_mem(mem), m_devices(mem)
{
	// code the guest maps over, unmaps or changes must not run from the translation cache
	m_mem.on_change([this](uint32_t addr, uint32_t len) { m_cpu.invalidate(addr, len); });
	m_cpu.set_fault([this](const std::string &what) { fault(what); });
	m_cpu.set_undefined([this](uint32_t pc, uint32_t word) { return undefined_instruction(pc, word); });
	m_cpu.set_note([this](const std::string &what) { log(what); });
}

cgc_linux::~cgc_linux() = default;

void cgc_linux::log(const std::string &line) const
{
	if (m_cfg.log) m_cfg.log(line);
}

void cgc_linux::stop(const std::string &reason)
{
	m_status = status::stopped;
	m_stop_reason = reason;
	m_cpu.end_slice();
	log("stop: " + reason);
}

uint64_t cgc_linux::now_ns() const
{
	// split so the product cannot overflow however long the machine runs
	return m_cycles / m_cfg.clock_hz * 1000000000ull + m_cycles % m_cfg.clock_hz * 1000000000ull / m_cfg.clock_hz;
}

size_t cgc_linux::thread_count() const
{
	size_t n = 0;
	for (const auto &t : m_threads) if (t->st != thread::state::done) n++;
	return n;
}

void cgc_linux::fault(const std::string &what)
{
	if (m_status != status::running) return;
	stop(what + ", thread " + std::to_string(m_current ? m_current->tid : 0) + (m_current ? " (" + m_current->name + ")" : ""));
}

bool cgc_linux::load_elf(const std::vector<uint8_t> &elf, uint32_t bias, uint32_t &entry, uint32_t &phdr, uint32_t &phnum,
	uint32_t &image_end, std::string &interp, std::string &error)
{
	auto u16 = [&](size_t o) { uint16_t v; std::memcpy(&v, &elf[o], 2); return v; };
	auto u32 = [&](size_t o) { uint32_t v; std::memcpy(&v, &elf[o], 4); return v; };
	if (elf.size() < 52 || std::memcmp(elf.data(), "\x7f" "ELF", 4) || elf[4] != 1 || elf[5] != 1 || u16(18) != 40) {
		error = "not a 32-bit little-endian ARM ELF"; return false;
	}
	const uint16_t type = u16(16);
	if (type != 2 && type != 3) { error = "neither a program nor a shared object"; return false; }
	entry = bias + u32(24);
	const uint32_t phoff = u32(28);
	const uint16_t phentsize = u16(42);
	phnum = u16(44);
	phdr = 0;
	image_end = 0;
	interp.clear();
	for (uint32_t i = 0; i < phnum; i++) {
		const size_t o = phoff + size_t(i) * phentsize;
		if (o + 32 > elf.size()) { error = "truncated program headers"; return false; }
		const uint32_t ptype = u32(o), offset = u32(o + 4), vaddr = bias + u32(o + 8), filesz = u32(o + 16), memsz = u32(o + 20), flags = u32(o + 24);
		if (ptype == 3) { // PT_INTERP
			if (uint64_t(offset) + filesz > elf.size()) { error = "PT_INTERP outside the file"; return false; }
			interp.assign(reinterpret_cast<const char *>(&elf[offset]), filesz);
			while (!interp.empty() && interp.back() == '\0') interp.pop_back();
			continue;
		}
		if (ptype == 6) phdr = vaddr; // PT_PHDR
		if (ptype == 1 && (flags & 1) && bias == m_main_bias) { m_text_lo = vaddr; m_text_hi = vaddr + memsz; }
		if (ptype != 1) continue;
		if (uint64_t(offset) + filesz > elf.size() || filesz > memsz) { error = "segment outside the file"; return false; }
		const uint32_t page = vaddr & ~(cgc_memory::PAGE_SIZE - 1);
		const uint8_t prot = uint8_t(((flags & 4) ? cgc_memory::PROT_READ : 0) | ((flags & 2) ? cgc_memory::PROT_WRITE : 0) | ((flags & 1) ? cgc_memory::PROT_EXEC : 0));
		if (!m_mem.map(page, vaddr + memsz - page, prot)) { error = "no room for a segment at " + hex(vaddr); return false; }
		uint8_t *dst = m_mem.host(vaddr, memsz);
		std::memcpy(dst, &elf[offset], filesz);
		if (!phdr && offset <= phoff && phoff < offset + filesz) phdr = vaddr + (phoff - offset);
		image_end = std::max(image_end, vaddr + memsz);
	}
	return true;
}





// The pre-ARMv6 kernel helpers (Documentation/arm/kernel_user_helpers.rst), as real code so no
// per-instruction hook is needed. get_tls reads the word the thread switch keeps up to date
void cgc_linux::write_kuser_page()
{
	// glibc on ARMv7 reads the thread pointer from CP15 and uses LDREX/STREX, but libraries built
	// for older cores still call the kernel helpers; they work the same on a v7 core
	m_mem.map(cgc_memory::KUSER_BASE, cgc_memory::PAGE_SIZE, cgc_memory::PROT_READ | cgc_memory::PROT_EXEC);
	auto w = [&](uint32_t a, uint32_t v) { m_mem.write32(a, v); };
	w(0xffff0fa0, 0xe1a0f00e);                   // __kuser_memory_barrier: mov pc, lr
	const uint32_t cmpxchg[] = {                 // __kuser_cmpxchg: r0 old, r1 new, r2 ptr; r0 == 0 and C set on success
		0xe5923000,                              // ldr   r3, [r2]
		0xe0533000,                              // subs  r3, r3, r0
		0x05821000,                              // streq r1, [r2]
		0xe2730000,                              // rsbs  r0, r3, #0
		0xe1a0f00e };                            // mov   pc, lr
	for (int i = 0; i < 5; i++) w(0xffff0fc0 + 4 * i, cmpxchg[i]);
	w(0xffff0fe0, 0xe59f0008);                   // __kuser_get_tls: ldr r0, [pc, #8] (the word at 0xffff0ff0)
	w(0xffff0fe4, 0xe1a0f00e);                   //                  mov pc, lr
	w(0xffff0ff0, 0);
	w(0xffff0ffc, 2);                            // __kuser_helper_version: the three helpers above
}

bool cgc_linux::build_stack(uint32_t entry, uint32_t phdr, uint32_t phnum, uint32_t interp_base, uint32_t &sp, std::string &error)
{
	if (!m_mem.map(cgc_memory::STACK_TOP - cgc_memory::STACK_SIZE, cgc_memory::STACK_SIZE, cgc_memory::PROT_READ | cgc_memory::PROT_WRITE)) {
		error = "no room for the stack"; return false;
	}
	uint32_t cursor = cgc_memory::STACK_TOP;
	auto push_bytes = [&](const void *p, uint32_t n) { cursor -= n; return m_mem.write(cursor, p, n) ? cursor : 0u; };
	auto push_string = [&](const std::string &s) { return push_bytes(s.c_str(), uint32_t(s.size() + 1)); };

	const uint32_t execfn = push_string(m_cfg.executable);
	std::vector<uint32_t> env;
	for (const auto &e : m_cfg.environment) env.push_back(push_string(e));
	const uint32_t argv0 = push_string(m_cfg.executable);
	std::vector<uint32_t> args;
	for (const auto &a : m_cfg.arguments) args.push_back(push_string(a));
	const uint32_t platform = push_string(m_cfg.platform.empty() ? "v7l" : m_cfg.platform);
	static const uint8_t random_bytes[16] = { 0x3c, 0x91, 0x07, 0xe2, 0x5a, 0x6d, 0xb4, 0x18, 0xc7, 0x2f, 0x80, 0x4e, 0x93, 0x15, 0xa9, 0x66 };
	const uint32_t random = push_bytes(random_bytes, 16);
	cursor &= ~15u;

	std::vector<uint32_t> v;
	v.push_back(uint32_t(1 + args.size()));      // argc
	v.push_back(argv0);
	for (uint32_t a : args) v.push_back(a);
	v.push_back(0);
	for (uint32_t e : env) v.push_back(e);
	v.push_back(0);
	const uint32_t aux[][2] = {
		{3, phdr}, {4, 32}, {5, phnum}, {6, cgc_memory::PAGE_SIZE}, {7, interp_base}, {8, 0}, {9, entry},
		{11, 0}, {12, 0}, {13, 0}, {14, 0}, {23, 0}, {17, 100}, {16, m_cfg.hwcap ? m_cfg.hwcap : PROGRAM_HWCAP}, {26, m_cfg.hwcap2},
		{25, random}, {15, platform}, {31, execfn}, {0, 0} };
	for (const auto &a : aux) { v.push_back(a[0]); v.push_back(a[1]); }
	cursor -= uint32_t(v.size() * 4);
	cursor &= ~7u;
	if (!m_mem.write(cursor, v.data(), uint32_t(v.size() * 4))) { error = "initial stack does not fit"; return false; }
	sp = cursor;
	return true;
}

void cgc_linux::add_generated(const std::string &path, const std::string &text)
{
	m_generated.emplace_back(text.begin(), text.end());
	m_vfs.add_file(path, m_generated.back().data(), m_generated.back().size());
}

bool cgc_linux::start(const config &cfg, std::string &error)
{
	m_cfg = cfg;
	if (!m_cfg.clock_hz) m_cfg.clock_hz = 1000000000;
	if (!m_mem.ok()) { error = "the host would not reserve the guest's 4 GB address space"; return false; }
	m_vfs = cgc_vfs();
	m_generated.clear();
	m_generated.reserve(64); // add_generated() hands out pointers into these
	m_vfs.set_root(m_cfg.root);
	// the machine's tmpfs, empty at power-on
	m_vfs.add_directory("/tmp");
	m_resolve.clear();
	for (const auto &f : m_cfg.files) {
		m_vfs.add_file(f.path, f.data, f.size);
		if (f.resolve) m_resolve[f.path] = f.resolve;
	}

	std::vector<uint8_t> elf;
	if (!read_whole(m_cfg.executable, elf)) { error = "game program not found: " + m_cfg.executable; return false; }

	if (!m_cfg.cpuinfo.empty()) { // another board's
		add_generated("/proc/cpuinfo", m_cfg.cpuinfo);
		const std::string online = m_cfg.nprocs > 1 ? "0-" + std::to_string(m_cfg.nprocs - 1) + "\n" : "0\n";
		add_generated("/sys/devices/system/cpu/online", online);
		add_generated("/sys/devices/system/cpu/possible", online);
	} else {
	// what the game reads of /proc and /sys: the BeagleBone Black's AM335x (Cortex-A8)
	add_generated("/proc/cpuinfo",
		"processor\t: 0\nmodel name\t: ARMv7 Processor rev 2 (v7l)\nBogoMIPS\t: 990.68\n"
		"Features\t: swp half thumb fastmult vfp edsp thumbee neon vfpv3 tls\nCPU implementer\t: 0x41\n"
		"CPU architecture: 7\nCPU variant\t: 0x3\nCPU part\t: 0xc08\nCPU revision\t: 2\n\n"
		"Hardware\t: Generic AM33XX (Flattened Device Tree)\nRevision\t: 0000\nSerial\t\t: 0000000000000000\n");
	// the PRU subsystem's UIO device (uio_pruss, kernel 3.8): its memory regions, which the
	// program's PRU set-up reads before it maps /dev/uio0 - map0 the PRUSS, map1 the DDR pool (the
	// AM335x has no L3 SRAM pool, so the DDR pool is the second map; 256 KB by default)
	for (int n = 0; n < 8; n++) add_generated("/sys/class/uio/uio" + std::to_string(n) + "/name", "pruss_evt" + std::to_string(n) + "\n");
	add_generated("/sys/class/uio/uio0/maps/map0/addr", "0x4a300000\n");
	add_generated("/sys/class/uio/uio0/maps/map0/size", "0x80000\n");
	add_generated("/sys/class/uio/uio0/maps/map1/addr", "0x9c940000\n");
	add_generated("/sys/class/uio/uio0/maps/map1/size", "0x40000\n");
	}
	add_generated("/proc/meminfo", "MemTotal:        1019264 kB\nMemFree:          600000 kB\nMemAvailable:     700000 kB\n");

	uint32_t entry, phdr, phnum, image_end, sp;
	std::string interp;
	// a position-independent program (ET_DYN, linked at 0) loads where the kernel would put it; a
	// program at 0 would leave map()'s "anywhere" address meaning nothing
	m_main_bias = (elf.size() > 17 && elf[16] == 3) ? m_cfg.pie_base : 0u;
	m_census.clear();
	if (!load_elf(elf, m_main_bias, entry, phdr, phnum, image_end, interp, error)) return false;
	for (const auto &r : m_cfg.program_strings) {
		if (r.second.size() > r.first.size()) { error = "a program string may not grow: " + r.first; return false; }
		const std::string needle(r.first.c_str(), r.first.size() + 1); // with its NUL
		uint16_t phn; uint32_t pho;
		std::memcpy(&phn, &elf[44], 2); std::memcpy(&pho, &elf[28], 4);
		int replaced = 0;
		for (uint32_t k = 0; k < phn; k++) { // in each loaded segment's file part
			uint32_t t, va, fs;
			std::memcpy(&t, &elf[pho + 32 * k], 4); std::memcpy(&va, &elf[pho + 32 * k + 8], 4); std::memcpy(&fs, &elf[pho + 32 * k + 16], 4);
			if (t != 1 || fs < needle.size()) continue;
			uint8_t *seg = m_mem.host(m_main_bias + va, fs);
			if (!seg) continue;
			for (uint8_t *p = seg; (p = static_cast<uint8_t *>(std::memchr(p, needle[0], size_t(seg + fs - p)))) != nullptr && p + needle.size() <= seg + fs; p++)
				if (!std::memcmp(p, needle.data(), needle.size())) {
					std::memset(p, 0, needle.size());
					std::memcpy(p, r.second.data(), r.second.size());
					replaced++;
				}
		}
		log("start: \"" + r.first + "\" -> \"" + r.second + "\" in the program, " + std::to_string(replaced) + " time(s)");
	}
	m_mem.set_brk_base(image_end);
	const uint32_t program_entry = entry;
	uint32_t interp_base = 0, start_pc = entry;
	if (!interp.empty()) {
		// the board's dynamic linker, at the top of the mmap area as the kernel would put it
		std::vector<uint8_t> ld;
		if (!read_whole(interp, ld)) { error = "dynamic linker not found: " + interp; return false; }
		uint32_t span = 0;
		{
			uint32_t e, p, n, end; std::string i2;
			// size its image first: the highest segment end at bias 0
			uint16_t ph; std::memcpy(&ph, &ld[44], 2);
			uint32_t phoff; std::memcpy(&phoff, &ld[28], 4);
			for (uint32_t k = 0; k < ph; k++) {
				uint32_t t, va, ms; std::memcpy(&t, &ld[phoff + 32 * k], 4); std::memcpy(&va, &ld[phoff + 32 * k + 8], 4); std::memcpy(&ms, &ld[phoff + 32 * k + 20], 4);
				if (t == 1) span = std::max(span, va + ms);
			}
			(void)e; (void)p; (void)n; (void)end; (void)i2;
		}
		interp_base = m_mem.map(0, span, cgc_memory::PROT_READ);
		if (!interp_base) { error = "no room for the dynamic linker"; return false; }
		uint32_t ld_entry, ld_phdr, ld_phnum, ld_end;
		std::string none;
		if (!load_elf(ld, interp_base, ld_entry, ld_phdr, ld_phnum, ld_end, none, error)) return false;
		start_pc = ld_entry;
		log("start: dynamic linker " + interp + " at " + hex(interp_base));
	}
	if (!build_stack(program_entry, phdr, phnum, interp_base, sp, error)) return false;
	write_kuser_page();

	cgc_devices::config dev;
	dev.trace = m_cfg.trace;
	dev.log = m_cfg.log;
	m_wall_base_ns = host_wall_ns();
	dev.wall_base_ns = m_wall_base_ns;
	m_devices.start(dev);
	m_cpu.set_mmio([this](uint32_t addr, uint32_t size, bool write, uint32_t &value) { m_devices.pf_mmio_pc = m_cpu.pc(); return m_devices.mmio(addr, size, write, value); }); // the GPIO banks, a title's registers
	plant_hooks();

	m_fds.clear();
	for (int fd = 0; fd < 3; fd++) {
		auto f = std::make_shared<file>();
		f->type = file::kind::console;
		f->guest = fd == 0 ? "stdin" : fd == 1 ? "stdout" : "stderr";
		f->flags = fd == 0 ? 0 : O_WRONLY_;
		m_fds[fd] = f;
	}
	m_cwd = m_cfg.cwd.empty() ? "/" : m_cfg.cwd; // the machine's start-up script runs it from its own folder
	m_cycles = m_idle_cycles = 0;

	m_threads.clear();
	auto main_thread = std::make_unique<thread>();
	main_thread->tid = 100;
	main_thread->name = "main";
	main_thread->ctx.r[13] = sp;
	main_thread->ctx.r[15] = start_pc & ~1u;
	main_thread->ctx.cpsr = 0x10 | ((start_pc & 1) ? 0x20 : 0); // user mode
	main_thread->ctx.fpscr = 0;
	m_current = main_thread.get();
	m_threads.push_back(std::move(main_thread));
	m_next_tid = 101;
	m_cpu.load_context(m_current->ctx);
	m_cpu.set_tls(0);
	m_cpu.set_swi([this](uint32_t comment) { on_swi(comment); });
	m_status = status::running;
	m_stop_reason.clear();
	log("start: " + m_cfg.executable + " entry " + hex(program_entry) + " (start at " + hex(start_pc) + ") sp " + hex(sp) + " brk " + hex(m_mem.brk(0)));
	return true;
}



cgc_linux::status cgc_linux::run(int cycles)
{
	// a thread keeps the CPU for at most this long before the next runnable one gets it
	constexpr int QUANTUM = 500000;
	int64_t budget = cycles;
	while (budget > 0 && m_status == status::running) {
		wake_due();
		thread *t = pick_next();
		if (!t) {
			// every thread is blocked: let time pass up to the next wake-up without running anything
			const uint64_t next = next_wake_ns();
			if (!next) { stop("deadlock: every thread waits with no timeout"); break; }
			const uint64_t now = now_ns();
			uint64_t idle = next > now ? uint64_t(double(next - now) * m_cfg.clock_hz / 1e9) + 1 : 1;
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
		if (t->st != thread::state::done) {
			m_cpu.save_context(t->ctx);
			// preempted between __kuser_cmpxchg's load and its store: start the helper over, as the
			// kernel does on pre-v6 CPUs, so another thread's write in between is not lost
			if (t->ctx.r[15] - 0xffff0fc0u < 0xcu) t->ctx.r[15] = 0xffff0fc0u;
		}
	}
	return m_status;
}

// Round robin, starting after the thread that ran last
cgc_linux::thread *cgc_linux::pick_next()
{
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

void cgc_linux::switch_to(thread &t)
{
	m_current = &t;
	m_cpu.load_context(t.ctx);
	m_cpu.set_tls(t.tls);              // what CP15 TPIDRURO reads
	m_mem.write32(0xffff0ff0, t.tls); // what __kuser_get_tls returns
	deliver_signal();
}

// Runs the handler of the current thread's lowest pending, unmasked signal, the way ARM Linux does:
// a frame below the stack with a siginfo, a ucontext holding the interrupted registers and a return
// trampoline (mov r7, #173; svc 0 - rt_sigreturn) for a handler without SA_RESTORER; r0 = the
// signal, r1 = the siginfo, r2 = the ucontext. The interrupted registers also stay on the host side,
// which is where rt_sigreturn takes them from
void cgc_linux::deliver_signal()
{
	thread &t = *m_current;
	const uint64_t ready = t.sig_pending & ~t.sigmask;
	if (!ready || t.st != thread::state::runnable) return;
	uint32_t sig = 1;
	while (!((ready >> (sig - 1)) & 1)) sig++;
	t.sig_pending &= ~(1ull << (sig - 1));
	const sigaction_entry sa = m_sigactions[sig];
	if (sa.handler <= 1) return; // default or ignored: nothing runs
	constexpr uint32_t SA_RESTORER_ = 0x04000000, SA_NODEFER_ = 0x40000000, SA_RESETHAND_ = 0x80000000;
	constexpr uint32_t SIGINFO_ = 128, UCONTEXT_ = 512, TRAMPOLINE_ = 8, CPSR_T_ = 0x20;
	cgc_cpu::context ctx;
	m_cpu.save_context(ctx);
	t.sig_frames.push_back({ ctx, t.sigmask });
	const uint32_t sp = (ctx.r[13] - SIGINFO_ - UCONTEXT_ - TRAMPOLINE_) & ~7u;
	const uint32_t info = sp, uc = sp + SIGINFO_, tramp = uc + UCONTEXT_;
	const uint8_t zero[SIGINFO_ + UCONTEXT_] = {};
	m_mem.write(sp, zero, sizeof(zero));
	auto stored = t.sig_info.find(sig);
	if (stored != t.sig_info.end()) { m_mem.write(info, stored->second.data(), uint32_t(std::min<size_t>(stored->second.size(), SIGINFO_))); t.sig_info.erase(stored); }
	m_mem.write32(info, sig);                              // si_signo; si_errno and si_code (SI_USER) 0 unless stored
	m_mem.write32(uc + 20 + 8, uint32_t(t.sigmask));       // uc_mcontext.oldmask
	for (int i = 0; i < 16; i++) m_mem.write32(uc + 20 + 12 + 4 * i, ctx.r[i]); // arm_r0 .. arm_pc
	m_mem.write32(uc + 20 + 76, ctx.cpsr);                 // arm_cpsr
	m_mem.write64(uc + 104, t.sigmask);                    // uc_sigmask
	m_mem.write32(tramp, 0xe3a070ad);
	m_mem.write32(tramp + 4, 0xef000000);
	cgc_cpu::context h = ctx;
	h.r[0] = sig;
	h.r[1] = info;
	h.r[2] = uc;
	h.r[13] = sp;
	h.r[14] = (sa.flags & SA_RESTORER_) && sa.restorer ? sa.restorer : tramp;
	h.r[15] = sa.handler & ~1u;
	h.cpsr = (sa.handler & 1) ? (ctx.cpsr | CPSR_T_) : (ctx.cpsr & ~CPSR_T_);
	m_cpu.load_context(h);
	t.sigmask |= sa.mask | ((sa.flags & SA_NODEFER_) ? 0 : 1ull << (sig - 1));
	if (sa.flags & SA_RESETHAND_) m_sigactions[sig].handler = 0;
	log("signal " + std::to_string(sig) + " handled by thread " + std::to_string(t.tid) + " (" + t.name + ")");
}

// An instruction the CPU does not have raises SIGILL, as the kernel does: a program that catches it
// gets it at that instruction (si_code ILL_ILLOPC, si_addr the instruction). Libraries probe this
// way for what the CPU can do - OpenSSL runs an ARMv8 instruction under a SIGILL handler, then
// longjmps out of the handler (1.04's libraries: the BeagleBone's Cortex-A8 has no such
// instructions either). Uncaught, or with SIGILL blocked, it stops the machine as before
bool cgc_linux::undefined_instruction(uint32_t pc, uint32_t word)
{
	constexpr uint32_t SIGILL_ = 4; // the guest's; SIGILL is a macro of the Mac's <signal.h>
	if (!m_current || m_sigactions[SIGILL_].handler <= 1 || (m_current->sigmask & (1ull << (SIGILL_ - 1)))) return false;
	m_cpu.set_reg(15, pc); // the interrupted registers' pc: the instruction itself
	std::vector<uint8_t> info(128, 0);
	const int32_t signo = int32_t(SIGILL_), code = 1; // ILL_ILLOPC
	std::memcpy(&info[0], &signo, 4);
	std::memcpy(&info[8], &code, 4);
	std::memcpy(&info[12], &pc, 4);                // si_addr
	m_current->sig_pending &= ~(1ull << (SIGILL_ - 1)); // this one, not an older one queued
	send_signal(*m_current, SIGILL_, info);
	if (m_sigill_logged++ < 8) log("SIGILL: undefined instruction " + hex(word) + " at " + hex(pc) + ", thread " + std::to_string(m_current->tid) + " catches it");
	deliver_signal();
	return true;
}

void cgc_linux::block(uint64_t wake_ns, bool retry, int32_t timeout_result)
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

void cgc_linux::wake(thread &t, int32_t result)
{
	if (!t.retry) t.ctx.r[0] = uint32_t(result);
	t.st = thread::state::runnable;
	t.wake_ns = 0;
	t.futex_addr = 0;
}

void cgc_linux::wake_due()
{
	fire_timers();
	const uint64_t now = now_ns();
	for (auto &t : m_threads)
		if (t->st == thread::state::blocked && t->wake_ns && t->wake_ns <= now)
			wake(*t, t->timeout_result);
}

uint64_t cgc_linux::next_wake_ns() const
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

cgc_linux::thread *cgc_linux::find_thread(uint32_t tid)
{
	for (auto &t : m_threads) if (t->tid == tid && t->st != thread::state::done) return t.get();
	return nullptr;
}

void cgc_linux::send_signal(thread &t, uint32_t sig, const std::vector<uint8_t> &info)
{
	const uint64_t bit = 1ull << (sig - 1);
	t.sig_pending |= bit;
	t.sig_info[sig] = info;
	if (t.st != thread::state::blocked) return;
	// a retried call (sigtimedwait, a read) looks again - after the handler, if one runs
	if (t.retry) { t.st = thread::state::runnable; t.wake_ns = 0; t.futex_addr = 0; return; }
	if (!(t.sigmask & bit) && m_sigactions[sig].handler > 1) wake(t, -E_INTR); // the wait is interrupted
}

// Expired timers raise their signals; a periodic one comes back after its interval, counting the
// expiries a slow reader missed as overruns
void cgc_linux::fire_timers()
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
		// siginfo for SI_TIMER: si_signo, si_errno, si_code, si_timerid, si_overrun, si_value
		std::vector<uint8_t> info(128, 0);
		const int32_t code = -2;
		std::memcpy(&info[0], &tm.signo, 4);
		std::memcpy(&info[8], &code, 4);
		const int32_t id = it.first;
		std::memcpy(&info[12], &id, 4);
		std::memcpy(&info[16], &overrun, 4);
		std::memcpy(&info[20], &tm.value, 4);
		tm.overrun = overrun;
		send_signal(*target, tm.signo, info);
	}
}

int32_t cgc_linux::sys_timer(uint32_t nr, const uint32_t a[7], std::string &note)
{
	auto to_ns = [](const uint32_t ts[2]) { return uint64_t(ts[0]) * 1000000000ull + ts[1]; };
	switch (nr) {
	case 257: { // timer_create(clock, sigevent*, timer_t*)
		posix_timer tm;
		tm.clock = a[0];
		if (a[1]) {
			uint32_t ev[4];
			if (!m_mem.read(a[1], ev, 16)) return -E_FAULT;
			tm.value = ev[0]; tm.signo = ev[1]; tm.notify = ev[2]; tm.tid = ev[3];
		} else {
			tm.signo = 14; // SIGALRM
		}
		if (tm.notify != 1 && (tm.signo < 1 || tm.signo > 64)) return -E_INVAL;
		const int32_t id = m_next_timer++;
		m_timers[id] = tm;
		if (!m_mem.write32(a[2], uint32_t(id))) return -E_FAULT;
		note = "timer " + std::to_string(id) + ": clock " + std::to_string(tm.clock) + ", signal " + std::to_string(tm.signo) +
			", notify " + std::to_string(tm.notify) + ((tm.notify & 4) ? " to thread " + std::to_string(tm.tid) : "");
		return 0;
	}
	case 258: { // timer_settime(id, flags, new*, old*)
		auto it = m_timers.find(int32_t(a[0]));
		if (it == m_timers.end()) return -E_INVAL;
		posix_timer &tm = it->second;
		const uint64_t now = now_ns();
		if (a[3]) {
			const uint64_t left = tm.next_ns > now ? tm.next_ns - now : 0;
			const uint32_t old[4] = { uint32_t(tm.interval_ns / 1000000000ull), uint32_t(tm.interval_ns % 1000000000ull), uint32_t(left / 1000000000ull), uint32_t(left % 1000000000ull) };
			if (!m_mem.write(a[3], old, 16)) return -E_FAULT;
		}
		uint32_t v[4];
		if (!m_mem.read(a[2], v, 16)) return -E_FAULT;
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
	case 259: { // timer_gettime(id, cur*)
		auto it = m_timers.find(int32_t(a[0]));
		if (it == m_timers.end()) return -E_INVAL;
		const uint64_t now = now_ns(), left = it->second.next_ns > now ? it->second.next_ns - now : 0;
		const uint32_t cur[4] = { uint32_t(it->second.interval_ns / 1000000000ull), uint32_t(it->second.interval_ns % 1000000000ull), uint32_t(left / 1000000000ull), uint32_t(left % 1000000000ull) };
		return m_mem.write(a[1], cur, 16) ? 0 : -E_FAULT;
	}
	case 260: { // timer_getoverrun(id)
		auto it = m_timers.find(int32_t(a[0]));
		return it == m_timers.end() ? -E_INVAL : int32_t(it->second.overrun);
	}
	default: // 261, timer_delete(id)
		return m_timers.erase(int32_t(a[0])) ? 0 : -E_INVAL;
	}
}

// rt_sigtimedwait(set*, info*, timeout*, setsize): takes a pending signal of the set, or waits
// for one - looking again whenever a signal reaches the thread, or at the timeout
int32_t cgc_linux::sys_sigtimedwait(const uint32_t a[7], std::string &note, bool time64)
{
	thread &t = *m_current;
	uint64_t set;
	if (!m_mem.read(a[0], &set, 8)) return -E_FAULT;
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
		return int32_t(sig);
	}
	uint64_t deadline = 0;
	if (a[2]) {
		uint64_t ns;
		if (!read_timespec(a[2], time64, ns)) return -E_FAULT;
		if (!ns) return -E_AGAIN;
		if (!t.poll_deadline) t.poll_deadline = now_ns() + ns;
		if (now_ns() >= t.poll_deadline) { t.poll_deadline = 0; return -E_AGAIN; }
		deadline = t.poll_deadline;
	}
	block(deadline, true);
	return 0;
}


int cgc_linux::futex_wake(uint32_t addr, uint32_t count, uint32_t bitset)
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

int32_t cgc_linux::sys_clone(const uint32_t a[7], std::string &note)
{
	enum : uint32_t { SETTLS = 0x80000, PARENT_SETTID = 0x100000, CHILD_CLEARTID = 0x200000, CHILD_SETTID = 0x1000000 };
	const uint32_t flags = a[0], stack = a[1], ptid = a[2], tls = a[3], ctid = a[4];
	if (!stack) return -E_INVAL;
	auto t = std::make_unique<thread>();
	t->tid = m_next_tid++;
	m_cpu.save_context(t->ctx); // the parent's registers, with the PC already past the SWI
	t->ctx.r[0] = 0;
	t->ctx.r[13] = stack;
	t->tls = (flags & SETTLS) ? tls : m_current->tls;
	t->sigmask = m_current->sigmask;
	t->name = m_current->name;
	if (flags & CHILD_CLEARTID) t->clear_tid = ctid;
	if (flags & PARENT_SETTID) m_mem.write32(ptid, t->tid);
	if (flags & CHILD_SETTID) m_mem.write32(ctid, t->tid);
	const uint32_t tid = t->tid;
	m_threads.push_back(std::move(t));
	if (m_cfg.trace) note = "thread " + std::to_string(tid) + " created";
	return int32_t(tid);
}

void cgc_linux::exit_thread(int32_t code, std::string &note)
{
	thread &t = *m_current;
	t.st = thread::state::done;
	if (t.clear_tid) { // what pthread_join waits for
		m_mem.write32(t.clear_tid, 0);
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

void cgc_linux::on_swi(uint32_t comment)
{
	if (m_status != status::running) { m_cpu.end_slice(); return; }
	if (comment >= 0x800000 && comment < HOOK_SVC && m_cfg.hle && m_cfg.hle(comment)) return; // a host function
	if (comment >= HOOK_SVC && comment < HOOK_SVC + m_hooks.size()) {
		char t[96];
		std::snprintf(t, sizeof(t), "[%10.6f] %u ", double(now_ns()) / 1e9, m_current->tid);
		log(std::string(t) + m_current->name + ": hook " + hex(m_hooks[comment - HOOK_SVC]) + "(" + hex(m_cpu.reg(0)) + ", " + hex(m_cpu.reg(1)) + ", " +
			hex(m_cpu.reg(2)) + ", " + hex(m_cpu.reg(3)) + ") callers:" + guess_backtrace());
		return;
	}
	// EABI passes the number in r7 with SWI 0; the old ABI put 0x900000 + number in the instruction
	const uint32_t nr = comment ? comment - 0x900000 : m_cpu.reg(7);
	uint32_t a[7];
	for (int i = 0; i < 7; i++) a[i] = m_cpu.reg(i);
	m_syscalls++;
	m_current->syscalls++;
	bool handled = true;
	std::string note;
	m_block = block_kind::none;
	m_sigreturned = false;
	int32_t result = syscall(nr, a, handled, note);
	if (m_cfg.census) {
		census_entry &e = m_census[nr];
		if (!e.count++) {
			e.implemented = handled;
			e.first_pc = m_cpu.pc() - (m_cpu.thumb() ? 2 : 4);
			e.first_tid = m_current->tid;
			e.first_ns = now_ns();
		}
		if (handled && m_block == block_kind::none && result < 0 && result > -4096) e.errors++;
	}
	if (!handled && m_cfg.continue_unknown) {
		if (!m_cfg.census || m_census[nr].count == 1) {
			const char *n = name_of(nr);
			log("unimplemented system call " + std::to_string(nr) + (n ? std::string(" (") + n + ")" : "") + " answered -ENOSYS, thread " +
				std::to_string(m_current->tid) + " at pc " + hex(m_cpu.pc() - (m_cpu.thumb() ? 2 : 4)));
		}
		handled = true;
		result = -E_NOSYS;
	}
	if (!handled) {
		const char *n = name_of(nr);
		stop("unimplemented system call " + std::to_string(nr) + (n ? std::string(" (") + n + ")" : "") +
			"(" + hex(a[0]) + ", " + hex(a[1]) + ", " + hex(a[2]) + ", " + hex(a[3]) + ") at pc " + hex(m_cpu.pc() - (m_cpu.thumb() ? 2 : 4)));
		return;
	}
	if (m_block == block_kind::retry) // back to the SWI, so it runs again when the thread wakes
		m_cpu.set_reg(15, m_cpu.pc() - (m_cpu.thumb() ? 2 : 4));
	else if (m_block == block_kind::none && m_current->st != thread::state::done && !m_sigreturned)
		m_cpu.set_reg(0, uint32_t(result));
	if (m_block != block_kind::none) {
		const char *n = name_of(nr);
		m_current->waiting_in = n ? n : "syscall " + std::to_string(nr);
	}
	if (m_block == block_kind::none) deliver_signal(); // a signal the call sent to its own thread, say
	if (!note.empty() || (m_cfg.trace && m_block != block_kind::retry)) {
		const char *n = name_of(nr);
		char t[64];
		std::snprintf(t, sizeof(t), "[%10.6f] %u ", double(now_ns()) / 1e9, m_current->tid);
		log(std::string(t) + m_current->name + ": " + (n ? n : ("syscall " + std::to_string(nr)).c_str()) + "(" + hex(a[0]) + ", " + hex(a[1]) + ", " + hex(a[2]) +
			")" + (m_block != block_kind::none ? " waits" : " = " + std::to_string(result)) + (note.empty() ? "" : "  " + note));
	}
}

void cgc_linux::plant_hooks()
{
	m_hooks.clear();
	if (m_cfg.hooks.empty()) return;
	if (!m_mem.map(HOOK_PAGE, cgc_memory::PAGE_SIZE, cgc_memory::PROT_READ | cgc_memory::PROT_WRITE | cgc_memory::PROT_EXEC)) return;
	auto branch = [](uint32_t from, uint32_t to) { return 0xea000000u | (((to - from - 8) >> 2) & 0x00ffffffu); };
	for (uint32_t at : m_cfg.hooks) {
		const uint32_t i = uint32_t(m_hooks.size());
		const uint32_t tramp = HOOK_PAGE + 16 * i;
		uint32_t original = 0;
		if (i >= cgc_memory::PAGE_SIZE / 16 || !m_mem.read32(at, original)) continue;
		m_mem.write32(tramp, 0xef000000u | (HOOK_SVC + i)); // svc #HOOK_SVC + i
		m_mem.write32(tramp + 4, original);                  // the hooked instruction (not pc-relative)
		m_mem.write32(tramp + 8, branch(tramp + 8, at + 4)); // back
		m_mem.write32(at, branch(at, tramp));
		m_hooks.push_back(at);
		log("hook: " + hex(at) + " (" + hex(original) + ")");
	}
}

std::string cgc_linux::guess_backtrace()
{
	return guess_callers(m_cpu.reg(13), m_cpu.reg(14));
}

std::string cgc_linux::guess_callers(uint32_t sp, uint32_t lr) const
{
	std::string s;
	char b[16];
	std::snprintf(b, sizeof(b), " lr %x", lr);
	s += b;
	auto &mem = const_cast<cgc_memory &>(m_mem);
	int found = 0;
	for (uint32_t i = 0; i < 512 && found < 12; i++) {
		uint32_t w = 0;
		if (!mem.read32(sp + 4 * i, w)) break;
		if (w >= m_text_lo && w < m_text_hi) { std::snprintf(b, sizeof(b), " %x", w); s += b; found++; }
	}
	return s;
}

std::string cgc_linux::thread_summary() const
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
			(t->st == thread::state::runnable ? std::string("runnable") : wait) + " pc " + hex(t->ctx.r[15]) +
			", " + std::to_string(t->cycles / 1000000) + " M cycles, " + std::to_string(t->syscalls) + " system calls\n";
		if (t->st == thread::state::blocked)
			s += "      callers:" + guess_callers(t->ctx.r[13], t->ctx.r[14]) + "\n";
	}
	return s;
}

int32_t cgc_linux::syscall(uint32_t nr, const uint32_t a[7], bool &handled, std::string &note)
{
	switch (nr) {
	// ---- process
	case 1:   // exit: this thread only
		exit_thread(int32_t(a[0]), note);
		return 0;
	case 248: // exit_group
		m_status = status::exited;
		m_stop_reason = "exit status " + std::to_string(int32_t(a[0]));
		m_cpu.end_slice();
		note = "process exited";
		return 0;
	case 20:  return 100;   // getpid
	case 224: return int32_t(m_current->tid); // gettid
	case 64:  return 1;     // getppid
	case 199: case 200: case 201: case 202: return 0; // get[e]uid32/get[e]gid32
	case 60:  return 022;   // umask
	case 66:  return 100;   // setsid
	case 57:  return 0;     // setpgid
	case 256: m_current->clear_tid = a[0]; return int32_t(m_current->tid); // set_tid_address
	case 338: return 0;     // set_robust_list
	case 0xf0005: m_current->tls = a[0]; m_cpu.set_tls(a[0]); m_mem.write32(0xffff0ff0, a[0]); return 0; // set_tls
	case 0xf0002: if (a[1] > a[0]) m_cpu.invalidate(a[0], a[1] - a[0]); return 0; // cacheflush: code written at run time
	case 172: // prctl
		if (a[0] == 15) { std::string name; m_mem.read_string(a[1], name, 16); note = "thread name \"" + name + "\""; m_current->name = name; }
		return 0;
	case 122: { // uname
		char u[6][65] = {};
		std::strcpy(u[0], "Linux"); std::strcpy(u[1], "beaglesnes"); std::strcpy(u[2], "3.8.13-bone40.1");
		std::strcpy(u[3], "#1 SMP PREEMPT"); std::strcpy(u[4], "armv7l"); std::strcpy(u[5], "(none)");
		if (!m_cfg.uname_node.empty()) std::snprintf(u[1], sizeof(u[1]), "%s", m_cfg.uname_node.c_str());
		if (!m_cfg.uname_release.empty()) std::snprintf(u[2], sizeof(u[2]), "%s", m_cfg.uname_release.c_str());
		if (!m_cfg.uname_machine.empty()) std::snprintf(u[4], sizeof(u[4]), "%s", m_cfg.uname_machine.c_str());
		return m_mem.write(a[0], u, sizeof(u)) ? 0 : -E_FAULT;
	}
	case 191: { // ugetrlimit
		const uint32_t lim[2] = { a[0] == 3 ? cgc_memory::STACK_SIZE : 0xffffffffu, 0xffffffffu };
		return m_mem.write(a[1], lim, 8) ? 0 : -E_FAULT;
	}
	case 77: { // getrusage(who, usage): the CPU time is the emulated time this process ran
		uint32_t ru[18] = {};
		const uint64_t us = (m_cycles - m_idle_cycles) / (m_cfg.clock_hz / 1000000);
		ru[0] = uint32_t(us / 1000000); ru[1] = uint32_t(us % 1000000);
		return m_mem.write(a[1], ru, sizeof(ru)) ? 0 : -E_FAULT;
	}
	case 116: { // sysinfo
		uint8_t si[64] = {};
		const uint32_t uptime = uint32_t(now_ns() / 1000000000ull), totalram = 1024u << 20, freeram = 600u << 20, unit = 1;
		std::memcpy(si + 0, &uptime, 4); std::memcpy(si + 16, &totalram, 4); std::memcpy(si + 20, &freeram, 4);
		std::memcpy(si + 52, &unit, 4);
		return m_mem.write(a[0], si, sizeof(si)) ? 0 : -E_FAULT;
	}
	case 120: // clone
		if ((a[0] & 0x10100) != 0x10100) { // without CLONE_VM | CLONE_THREAD it is a fork: one process only
			note = "fork refused";
			return -E_NOSYS;
		}
		return sys_clone(a, note);
	case 190: note = "vfork refused"; return -E_NOSYS;
	case 37: case 238: case 268: { // kill, tkill, tgkill
		const uint32_t sig = nr == 268 ? a[2] : a[1];
		if (sig == 0) return 0;  // only asks whether the target exists
		if (sig > 64) return -E_INVAL;
		thread *target = m_current; // one process: a signal to it goes to the thread that sends it
		if (nr != 37) {
			target = find_thread(nr == 268 ? a[1] : a[0]);
			if (!target) return -E_SRCH;
		}
		// a signal nobody handles or waits for (a sigwait()ed one is blocked) changes nothing here:
		// its default action would end the process
		if (m_sigactions[sig].handler <= 1 && !((target->sigmask >> (sig - 1)) & 1)) { note = "signal " + std::to_string(sig) + " ignored"; return 0; }
		std::vector<uint8_t> info(128, 0);
		const int32_t code = nr == 37 ? 0 : -6; // SI_USER, SI_TKILL
		std::memcpy(&info[0], &sig, 4);
		std::memcpy(&info[8], &code, 4);
		const uint32_t pid = 100;
		std::memcpy(&info[12], &pid, 4);
		send_signal(*target, sig, info);
		note = "signal " + std::to_string(sig) + " to thread " + std::to_string(target->tid);
		return 0;
	}
	case 119: case 173: { // sigreturn, rt_sigreturn: back to what the handler interrupted
		thread &t = *m_current;
		if (t.sig_frames.empty()) return -E_INVAL;
		m_cpu.load_context(t.sig_frames.back().first);
		t.sigmask = t.sig_frames.back().second;
		t.sig_frames.pop_back();
		m_sigreturned = true;
		return 0;
	}

	// ---- signals
	case 174: { // rt_sigaction
		const uint32_t sig = a[0];
		if (sig < 1 || sig > 64) return -E_INVAL;
		if (a[2]) {
			const auto &o = m_sigactions[sig];
			uint32_t old[5] = { o.handler, o.flags, o.restorer, uint32_t(o.mask), uint32_t(o.mask >> 32) };
			if (!m_mem.write(a[2], old, 20)) return -E_FAULT;
		}
		if (a[1]) {
			uint32_t act[5];
			if (!m_mem.read(a[1], act, 20)) return -E_FAULT;
			m_sigactions[sig] = { act[0], act[1], act[2], uint64_t(act[3]) | (uint64_t(act[4]) << 32) };
		}
		return 0;
	}
	case 175: { // rt_sigprocmask
		uint64_t &mask = m_current->sigmask;
		if (a[2] && !m_mem.write64(a[2], mask)) return -E_FAULT;
		if (a[1]) {
			uint64_t set;
			if (!m_mem.read(a[1], &set, 8)) return -E_FAULT;
			if (a[0] == 0) mask |= set; else if (a[0] == 1) mask &= ~set; else if (a[0] == 2) mask = set; else return -E_INVAL;
		}
		return 0;
	}
	case 186: return 0; // sigaltstack
	case 177: return sys_sigtimedwait(a, note); // rt_sigtimedwait
	case 176: { // rt_sigpending
		const uint64_t pending = m_current->sig_pending;
		return m_mem.write64(a[0], pending) ? 0 : -E_FAULT;
	}
	case 257: case 258: case 259: case 260: case 261: return sys_timer(nr, a, note);

	// ---- memory
	case 45: return int32_t(m_mem.brk(a[0])); // brk
	case 192: return sys_mmap(a[0], a[1], a[2], a[3], int32_t(a[4]), uint64_t(a[5]) * 4096, note); // mmap2
	case 91: m_mem.unmap(a[0], a[1]); return 0; // munmap
	case 125: m_mem.protect(a[0], a[1], uint8_t(a[2] & 7)); return 0; // mprotect
	case 220: case 144: case 150: case 152: return 0; // madvise, msync, mlock, mlockall
	case 369: { // prlimit64(pid, resource, new, old)
		if (a[3]) { const uint64_t lim[2] = { a[1] == 3 ? cgc_memory::STACK_SIZE : ~0ull, ~0ull }; if (!m_mem.write(a[3], lim, 16)) return -E_FAULT; }
		return 0;
	}
	case 266: case 267: { // statfs64, fstatfs64(path or fd, size, buf): a roomy ext3 volume
		uint32_t st[21] = {};
		st[0] = 0xef53; st[1] = 4096; st[2] = 1000000; st[4] = 500000; st[6] = 500000; st[8] = 100000; st[10] = 100000; st[14] = 255; st[15] = 4096;
		return m_mem.write(a[2], st, std::min<uint32_t>(a[1], sizeof(st))) ? 0 : -E_FAULT;
	}
	case 99: case 100: { // statfs, fstatfs(path or fd, buf): the same volume, in 32-bit fields
		uint32_t st[16] = {};
		st[0] = 0xef53; st[1] = 4096; st[2] = 1000000; st[3] = 500000; st[4] = 500000; st[5] = 100000; st[6] = 100000; st[9] = 255; st[10] = 4096;
		return m_mem.write(a[1], st, sizeof(st)) ? 0 : -E_FAULT;
	}
	case 163: return -E_NOMEM; // mremap

	// ---- time
	case 263: { // clock_gettime
		const uint64_t ns = (a[0] == 0 ? m_wall_base_ns : 0) + now_ns(); // CLOCK_REALTIME vs the monotonic ones
		const uint32_t ts[2] = { uint32_t(ns / 1000000000ull), uint32_t(ns % 1000000000ull) };
		return m_mem.write(a[1], ts, 8) ? 0 : -E_FAULT;
	}
	case 264: { // clock_getres
		const uint32_t ts[2] = { 0, 1 };
		return (!a[1] || m_mem.write(a[1], ts, 8)) ? 0 : -E_FAULT;
	}
	case 79: { // settimeofday - Pulp Fiction sets the clock from its RTC at start; the host's clock stays
		uint32_t tv[2] = {};
		if (a[0] && m_mem.read(a[0], tv, 8)) note = "settimeofday " + std::to_string(tv[0]) + " (kept the host's clock)";
		return 0;
	}
	case 78: { // gettimeofday
		const uint64_t ns = m_wall_base_ns + now_ns();
		const uint32_t tv[2] = { uint32_t(ns / 1000000000ull), uint32_t(ns % 1000000000ull / 1000) };
		return (!a[0] || m_mem.write(a[0], tv, 8)) ? 0 : -E_FAULT;
	}
	case 13: { // time
		const uint32_t t = uint32_t((m_wall_base_ns + now_ns()) / 1000000000ull);
		if (a[0]) m_mem.write32(a[0], t);
		return int32_t(t);
	}
	case 43: { // times
		const uint32_t ticks = uint32_t(now_ns() / 10000000ull);
		if (a[0]) { const uint32_t tms[4] = { ticks, 0, 0, 0 }; m_mem.write(a[0], tms, 16); }
		return int32_t(ticks);
	}
	case 162: // nanosleep
	case 265: { // clock_nanosleep(clock, flags, req, rem)
		const uint32_t req = nr == 162 ? a[0] : a[2];
		uint32_t ts[2];
		if (!m_mem.read(req, ts, 8)) return -E_FAULT;
		const uint64_t ns = uint64_t(ts[0]) * 1000000000ull + ts[1];
		const bool absolute = nr == 265 && (a[1] & 1);
		uint64_t wake_ns = absolute ? (a[0] == 0 ? (ns > m_wall_base_ns ? ns - m_wall_base_ns : 0) : ns) : now_ns() + ns;
		if (wake_ns <= now_ns()) return 0;
		wake_ns += m_cfg.sleep_slack_ns;
		block(wake_ns, false, 0);
		return 0;
	}

	// ---- scheduling
	case 158: { // sched_yield
		// With another thread ready, it gets the CPU. With none, nothing the yielding thread waits
		// for can change before the next wake-up, so it sleeps until then (at most 1 ms) instead of
		// spinning through system calls that each cost the host far more than the board
		for (const auto &t : m_threads)
			if (t.get() != m_current && t->st == thread::state::runnable) { m_cpu.end_slice(); return 0; }
		const uint64_t now = now_ns(), next = next_wake_ns();
		block(std::min<uint64_t>(next > now ? next : now + 1000, now + 1000000), false, 0);
		return 0;
	}
	case 154: case 156: case 97: case 241: return 0;
	case 155: return m_mem.write32(a[1], 0) ? 0 : -E_FAULT;
	case 157: case 96: return 0;
	case 159: return 99; case 160: return 1;
	case 242: { const uint32_t mask = m_cfg.nprocs > 1 ? (1u << std::min(m_cfg.nprocs, 31)) - 1 : 1; return m_mem.write32(a[2], mask) ? 4 : -E_FAULT; }
	case 345: // getcpu
		if (a[0]) m_mem.write32(a[0], 0);
		if (a[1]) m_mem.write32(a[1], 0);
		return 0;

	// ---- futex
	case 240: return sys_futex(a, note);

	// ---- files
	case 5: case 322: { // open, openat
		const uint32_t path_arg = nr == 5 ? a[0] : a[1];
		std::string path;
		if (!m_mem.read_string(path_arg, path)) return -E_FAULT;
		if (nr == 322 && !dir_relative(int32_t(a[0]), path, path)) return -E_BADF;
		const int32_t fd = sys_open(path, nr == 5 ? a[1] : a[2], nr == 5 ? a[2] : a[3], note);
		if (note.empty() && m_cfg.trace) note = "\"" + path + "\"";
		return fd;
	}
	case 6: { // close
		auto it = m_fds.find(int32_t(a[0]));
		if (it == m_fds.end()) return -E_BADF;
		if (it->second->type == file::kind::device && m_cfg.trace) note = "close " + it->second->guest;
		m_fds.erase(it);
		return 0;
	}
	case 3: return sys_read(int32_t(a[0]), a[1], a[2], note);
	case 4: return sys_write(int32_t(a[0]), a[1], a[2], note);
	case 145: case 146: { // readv, writev
		int32_t total = 0;
		for (uint32_t i = 0; i < a[2]; i++) {
			uint32_t iov[2];
			if (!m_mem.read(a[1] + 8 * i, iov, 8)) return -E_FAULT;
			const int32_t r = nr == 145 ? sys_read(int32_t(a[0]), iov[0], iov[1], note) : sys_write(int32_t(a[0]), iov[0], iov[1], note);
			if (r < 0) return total ? total : r;
			total += r;
			if (uint32_t(r) < iov[1]) break;
		}
		return total;
	}
	case 180: case 181: { // pread64, pwrite64: fd, buf, count, pad, offset lo, hi - the file position stays where it was
		auto f = get_fd(int32_t(a[0]));
		if (!f) return -E_BADF;
		const int64_t offset = int64_t(uint64_t(a[4]) | (uint64_t(a[5]) << 32));
		if (offset < 0) return -E_INVAL;
		if (f->type == file::kind::memory || f->type == file::kind::written) {
			const size_t saved = f->position;
			f->position = size_t(offset);
			const int32_t r = nr == 180 ? sys_read(int32_t(a[0]), a[1], a[2], note) : sys_write(int32_t(a[0]), a[1], a[2], note);
			f->position = saved;
			return r;
		}
		if (f->type != file::kind::host || !f->fp) return -E_SPIPE;
		const int64_t saved = host_tell(f->fp);
		host_seek(f->fp, offset, SEEK_SET);
		const int32_t r = nr == 180 ? sys_read(int32_t(a[0]), a[1], a[2], note) : sys_write(int32_t(a[0]), a[1], a[2], note);
		host_seek(f->fp, saved, SEEK_SET);
		return r;
	}
	case 54: return sys_ioctl(int32_t(a[0]), a[1], a[2], note);
	case 19: { // lseek
		int64_t result;
		const int32_t r = sys_lseek(int32_t(a[0]), int32_t(a[1]), int32_t(a[2]), result);
		return r < 0 ? r : int32_t(result);
	}
	case 140: { // _llseek(fd, high, low, result*, whence)
		int64_t result;
		const int32_t r = sys_lseek(int32_t(a[0]), int64_t((uint64_t(a[1]) << 32) | a[2]), int32_t(a[4]), result);
		if (r < 0) return r;
		return m_mem.write64(a[3], uint64_t(result)) ? 0 : -E_FAULT;
	}
	case 195: case 196: case 106: { // stat64, lstat64, stat
		std::string path;
		if (!m_mem.read_string(a[0], path)) return -E_FAULT;
		return sys_stat(path, a[1], nr != 196);
	}
	case 327: { // fstatat64(dirfd, path, buf, flags)
		std::string path;
		if (!m_mem.read_string(a[1], path)) return -E_FAULT;
		if (path.empty() && (a[3] & 0x1000)) return sys_fstat(int32_t(a[0]), a[2]); // AT_EMPTY_PATH
		if (!dir_relative(int32_t(a[0]), path, path)) return -E_BADF;
		return sys_stat(path, a[2], !(a[3] & 0x100));
	}
	case 197: case 108: return sys_fstat(int32_t(a[0]), a[1]); // fstat64, fstat
	case 93: case 194: { // ftruncate, ftruncate64 (EABI: the 64-bit length in r2/r3)
		auto f = get_fd(int32_t(a[0]));
		if (!f) return -E_BADF;
		const uint64_t length = nr == 93 ? a[1] : (uint64_t(a[3]) << 32) | a[2];
		if (f->type != file::kind::written) return f->type == file::kind::directory ? -E_ISDIR : -E_INVAL; // not open for writing
		if (length > (256u << 20)) return -E_INVAL;
		f->written->resize(size_t(length));
		if (m_cfg.trace) note = "truncate " + f->guest + " to " + std::to_string(length);
		return 0;
	}
	case 33: case 334: { // access, faccessat
		std::string path;
		if (!m_mem.read_string(nr == 33 ? a[0] : a[1], path)) return -E_FAULT;
		const std::string g = guest_absolute(path);
		if (g.rfind("/dev/", 0) == 0) return 0;
		return m_vfs.lookup(g) == cgc_vfs::type::none ? -E_NOENT : 0;
	}
	case 217: case 141: return sys_getdents64(int32_t(a[0]), a[1], a[2], nr == 141); // getdents64, getdents
	case 85: case 332: { // readlink, readlinkat
		const uint32_t path_arg = nr == 85 ? a[0] : a[1], buf = nr == 85 ? a[1] : a[2], len = nr == 85 ? a[2] : a[3];
		std::string path;
		if (!m_mem.read_string(path_arg, path)) return -E_FAULT;
		if (nr == 332 && !dir_relative(int32_t(a[0]), path, path)) return -E_BADF;
		if (path.rfind("/proc/self/fd/", 0) == 0) { // the path an fd was opened with
			auto f = get_fd(std::atoi(path.c_str() + 14));
			if (!f) return -E_NOENT;
			const uint32_t n = std::min<uint32_t>(len, uint32_t(f->guest.size()));
			return m_mem.write(buf, f->guest.data(), n) ? int32_t(n) : -E_FAULT;
		}
		if (m_cfg.trace) note = "\"" + path + "\"";
		if (path == "/proc/self/exe") {
			const uint32_t n = std::min<uint32_t>(len, uint32_t(m_cfg.executable.size()));
			return m_mem.write(buf, m_cfg.executable.data(), n) ? int32_t(n) : -E_FAULT;
		}
		return -E_INVAL;
	}
	case 183: { // getcwd
		if (m_cwd.size() + 1 > a[1]) return -E_RANGE;
		return m_mem.write(a[0], m_cwd.c_str(), uint32_t(m_cwd.size() + 1)) ? int32_t(m_cwd.size() + 1) : -E_FAULT;
	}
	case 12: { // chdir
		std::string path;
		if (!m_mem.read_string(a[0], path)) return -E_FAULT;
		const std::string g = guest_absolute(path);
		if (m_cfg.trace) note = "\"" + g + "\"";
		const cgc_vfs::type t = m_vfs.lookup(g);
		if (t == cgc_vfs::type::none) return -E_NOENT;
		if (t != cgc_vfs::type::directory) return -E_NOTDIR;
		m_cwd = g;
		return 0;
	}
	case 39: { // mkdir
		std::string path;
		if (!m_mem.read_string(a[0], path)) return -E_FAULT;
		const std::string g = guest_absolute(path);
		if (m_vfs.lookup(g) != cgc_vfs::type::none) return -E_EXIST;
		note = "mkdir " + g;
		return m_vfs.make_directory(g) ? 0 : -E_NOENT;
	}
	case 38: { // rename: a file moves to its new name (a directory is not moved)
		std::string from, to;
		if (!m_mem.read_string(a[0], from) || !m_mem.read_string(a[1], to)) return -E_FAULT;
		const std::string f = guest_absolute(from), t = guest_absolute(to);
		const cgc_vfs::type ft = m_vfs.lookup(f);
		if (ft == cgc_vfs::type::none) return -E_NOENT;
		if (ft == cgc_vfs::type::directory) { note = "rename of a directory (" + f + ") is not modelled"; return -E_XDEV; }
		if (f == t) return 0;
		if (m_vfs.lookup(t) == cgc_vfs::type::directory) return -E_ISDIR;
		std::vector<uint8_t> bytes;
		if (!read_whole(f, bytes)) return -E_IO;
		auto dst = m_vfs.open_write(t, true);
		if (!dst) return -E_NOENT;
		*dst = std::move(bytes);
		m_vfs.remove(f);
		if (m_cfg.trace) note = "rename " + f + " -> " + t;
		return 0;
	}
	case 10: case 40: { // unlink, rmdir
		std::string path;
		if (!m_mem.read_string(a[0], path)) return -E_FAULT;
		const std::string g = guest_absolute(path);
		const cgc_vfs::type t = m_vfs.lookup(g);
		if (t == cgc_vfs::type::none) return -E_NOENT;
		if ((t == cgc_vfs::type::directory) != (nr == 40)) return nr == 40 ? -E_NOTDIR : -E_ISDIR;
		return m_vfs.remove(g) ? 0 : -E_NOTEMPTY;
	}
	case 36: case 373: return 0; // sync, syncfs
	case 118: case 148: return 0;          // fsync, fdatasync
	case 143: return 0; // flock
	case 15: return 0;  // chmod
	case 41: case 63: { // dup, dup2
		auto f = get_fd(int32_t(a[0]));
		if (!f) return -E_BADF;
		if (nr == 63) { m_fds[int32_t(a[1])] = f; return int32_t(a[1]); }
		return alloc_fd(f);
	}
	case 55: case 221: { // fcntl, fcntl64
		auto f = get_fd(int32_t(a[0]));
		if (!f) return -E_BADF;
		switch (a[1]) {
		case 0: case 1030: return alloc_fd(f, int32_t(a[2])); // F_DUPFD, F_DUPFD_CLOEXEC
		case 1: case 2: return 0;                          // F_GETFD, F_SETFD
		case 3: return int32_t(f->flags);                  // F_GETFL
		case 4: f->flags = (f->flags & ~O_NONBLOCK_) | (a[2] & O_NONBLOCK_); return 0; // F_SETFL
		default: return 0;                                 // locks always succeed for the only process
		}
	}
	case 142: case 168: return sys_poll(nr, a, note); // _newselect, poll
	case 281: case 282: case 283: case 284: case 286: case 287: case 289: case 290: case 291: case 292:
	case 293: case 294: case 295: // socket, bind, connect, listen, getsockname, getpeername, send(to), recv(from), shutdown, set/getsockopt
		if (!m_cfg.sockets) { if (nr == 281) return -E_AFNOSUPPORT; handled = false; return -E_NOSYS; }
		return sys_socket(nr, a, note);

	// ---- newer C libraries (glibc 2.33+): 64-bit time on 32-bit ARM, statx, clone3...
	case 397: return sys_statx(a, note);
	case 403: case 404: case 406: case 407: case 408: case 409: case 412: case 413: case 414: case 421: case 422: case 423:
		return sys_time64(nr, a, note);
	case 335: case 336: return sys_time64(nr, a, note); // pselect6, ppoll: the same, with a 32-bit timespec
	case 398: return -E_NOSYS; // rseq: glibc 2.35 registers one at start and carries on without, as on a kernel without CONFIG_RSEQ
	case 384: { // getrandom(buf, len, flags)
		uint8_t *p = a[1] ? m_mem.host(a[0], a[1]) : nullptr;
		if (a[1] && !p) return -E_FAULT;
		uint64_t x = 0x9e3779b97f4a7c15ull ^ m_cycles;
		for (uint32_t i = 0; i < a[1]; i++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; p[i] = uint8_t(x); }
		return int32_t(a[1]);
	}
	case 435: { // clone3(struct clone_args *, size): clone with the stack given as its base and size
		uint64_t ca[11] = {};
		if (a[1] < 64 || !m_mem.read(a[0], ca, std::min<uint32_t>(a[1], sizeof(ca)))) return -E_INVAL;
		const uint32_t flags = uint32_t(ca[0]);
		if ((flags & 0x10100) != 0x10100) { note = "fork refused"; return -E_NOSYS; }
		const uint32_t b[7] = { flags, uint32_t(ca[5] + ca[6]), uint32_t(ca[3]), uint32_t(ca[7]), uint32_t(ca[2]), 0, 0 };
		return sys_clone(b, note);
	}
	case 439: { // faccessat2(dirfd, path, mode, flags)
		std::string path;
		if (!m_mem.read_string(a[1], path)) return -E_FAULT;
		if (!dir_relative(int32_t(a[0]), path, path)) return -E_BADF;
		const std::string g = guest_absolute(path);
		if (g.rfind("/dev/", 0) == 0) return 0;
		return m_vfs.lookup(g) == cgc_vfs::type::none ? -E_NOENT : 0;
	}
	case 323: { // mkdirat
		std::string path;
		if (!m_mem.read_string(a[1], path)) return -E_FAULT;
		if (!dir_relative(int32_t(a[0]), path, path)) return -E_BADF;
		const std::string g = guest_absolute(path);
		if (m_vfs.lookup(g) != cgc_vfs::type::none) return -E_EXIST;
		note = "mkdir " + g;
		return m_vfs.make_directory(g) ? 0 : -E_NOENT;
	}
	case 328: { // unlinkat(dirfd, path, flags): AT_REMOVEDIR 0x200
		std::string path;
		if (!m_mem.read_string(a[1], path)) return -E_FAULT;
		if (!dir_relative(int32_t(a[0]), path, path)) return -E_BADF;
		const std::string g = guest_absolute(path);
		const cgc_vfs::type t = m_vfs.lookup(g);
		if (t == cgc_vfs::type::none) return -E_NOENT;
		const bool dir = (a[2] & 0x200) != 0;
		if ((t == cgc_vfs::type::directory) != dir) return dir ? -E_NOTDIR : -E_ISDIR;
		return m_vfs.remove(g) ? 0 : -E_NOTEMPTY;
	}
	case 358: { // dup3
		auto f = get_fd(int32_t(a[0]));
		if (!f) return -E_BADF;
		if (a[0] == a[1]) return -E_INVAL;
		m_fds[int32_t(a[1])] = f;
		return int32_t(a[1]);
	}
	case 42: case 359: { // pipe, pipe2
		auto buffer = std::make_shared<std::deque<uint8_t>>();
		auto r = std::make_shared<file>(), w = std::make_shared<file>();
		r->type = file::kind::pipe_read; w->type = file::kind::pipe_write;
		r->guest = w->guest = "pipe";
		r->pipe = w->pipe = buffer;
		r->flags = (nr == 359 ? a[1] : 0) & O_NONBLOCK_;
		w->flags = O_WRONLY_ | r->flags;
		const int32_t fds[2] = { alloc_fd(r, 3), alloc_fd(w, 3) };
		if (!m_mem.write(a[0], fds, 8)) return -E_FAULT;
		note = "pipe fds " + std::to_string(fds[0]) + ", " + std::to_string(fds[1]);
		return 0;
	}
	default:
		handled = false;
		return -E_NOSYS;
	}
}

// ---------------------------------------------------------------- paths

std::string cgc_linux::guest_absolute(const std::string &path) const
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

bool cgc_linux::open_file(const std::string &guest, cgc_vfs::source &src) const
{
	if (!m_vfs.open(guest, src)) return false;
	if (src.written || !src.data) return true;
	const auto r = m_resolve.find(guest);
	if (r != m_resolve.end() && !(src.data = r->second(src.data))) return false;
	return true;
}

bool cgc_linux::read_whole(const std::string &guest, std::vector<uint8_t> &out) const
{
	cgc_vfs::source src;
	if (!open_file(guest, src)) return false;
	if (src.written) { out = *src.written; return true; }
	if (src.data) { out.assign(src.data, src.data + src.size); return true; }
	std::ifstream in(fs::u8path(src.host_path), std::ios::binary);
	if (!in) return false;
	out.resize(size_t(host_file_size(src.host_path)));
	in.read(reinterpret_cast<char *>(out.data()), std::streamsize(out.size()));
	out.resize(size_t(in.gcount()));
	return true;
}

std::vector<std::pair<std::string, std::vector<uint8_t>>> cgc_linux::written_files() const
{
	// the written layer's own block (cgc_vfs::save()): records [kind][path, u16 length][data, u32 length]
	std::vector<std::pair<std::string, std::vector<uint8_t>>> out;
	const std::vector<uint8_t> b = m_vfs.save();
	for (size_t p = 5; p + 3 <= b.size(); ) {
		const uint8_t kind = b[p];
		const size_t plen = b[p + 1] | (b[p + 2] << 8);
		if (p + 3 + plen + 4 > b.size()) break;
		std::string path(reinterpret_cast<const char *>(&b[p + 3]), plen);
		const size_t at = p + 3 + plen;
		const size_t dlen = b[at] | (b[at + 1] << 8) | (b[at + 2] << 16) | (size_t(b[at + 3]) << 24);
		if (at + 4 + dlen > b.size()) break;
		if (kind == 1) out.push_back({ path, std::vector<uint8_t>(b.begin() + long(at + 4), b.begin() + long(at + 4 + dlen)) });
		p = at + 4 + dlen;
	}
	return out;
}

int cgc_linux::alloc_fd(std::shared_ptr<file> f, int lowest)
{
	int fd = std::max(lowest, 0);
	while (m_fds.count(fd)) fd++;
	if (fd >= 1024) return -E_MFILE;
	m_fds[fd] = std::move(f);
	return fd;
}

std::shared_ptr<cgc_linux::file> cgc_linux::get_fd(int fd) const
{
	auto it = m_fds.find(fd);
	return it == m_fds.end() ? nullptr : it->second;
}

// CGC_FILES=1: each of the machine's files the game opens or maps, and how much it has read of
// them so far (what a cold start reads from disk)
static const bool g_trace_files = std::getenv("CGC_FILES") != nullptr;
static uint64_t g_files_read;
// A read-only file mapping this large is lazy
static constexpr uint32_t LAZY_MAP_MIN = 1u << 20;

int32_t cgc_linux::sys_open(const std::string &path, uint32_t flags, uint32_t mode, std::string &note)
{
	(void)mode;
	const std::string g = guest_absolute(path);
	auto f = std::make_shared<file>();
	f->guest = g;
	f->flags = flags;
	if (g.rfind("/proc/self/task/", 0) == 0 && g.size() > 21 && g.compare(g.size() - 5, 5, "/comm") == 0) {
		// a thread's name, as pthread_setname_np/getname_np write and read it
		const uint32_t tid = uint32_t(std::strtoul(g.c_str() + 16, nullptr, 10));
		thread *t = find_thread(tid);
		if (!t) return -E_NOENT;
		f->type = file::kind::comm;
		f->comm_tid = tid;
		return alloc_fd(f);
	}
	if (g == "/dev/null") f->type = file::kind::null;
	else if (g == "/dev/zero") f->type = file::kind::zero;
	else if (g == "/dev/random" || g == "/dev/urandom") f->type = file::kind::random;
	else if (g == "/dev/console" || g == "/dev/tty") f->type = file::kind::console;
	else if (g.rfind("/dev/", 0) == 0) {
		if (m_devices.absent(g)) return -E_NOENT; // a device this machine does not have
		f->type = file::kind::device;
		f->dev.type = m_devices.kind_for_path(g);
		f->dev.path = g;
		m_devices.opened(f->dev);
		const int fd = alloc_fd(f);
		if (m_cfg.trace || m_opened_devices.insert(g).second) note = "open device " + g + " flags " + hex(flags) + " -> fd " + std::to_string(fd);
		return fd;
	}
	else {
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
			// the title's files are never written: the first write copies one into the written layer
			if ((flags & O_CREAT_) && (flags & O_EXCL_) && t != cgc_vfs::type::none) return -E_EXIST;
			if (t == cgc_vfs::type::none && !(flags & O_CREAT_)) return -E_NOENT;
			cgc_vfs::source base;
			if (!(flags & O_TRUNC_) && m_resolve.count(g) && open_file(g, base) && !base.written && base.data) {
				// copied up from its bytes, which the filesystem's own copy would not find
				f->written = m_vfs.open_write(g, true);
				if (f->written) f->written->assign(base.data, base.data + base.size);
			} else f->written = m_vfs.open_write(g, (flags & O_TRUNC_) != 0);
			if (!f->written) return -E_NOENT; // the directory it would go in is missing
			f->type = file::kind::written;
			note = "open for writing " + g;
		} else {
			cgc_vfs::source src;
			if (!open_file(g, src)) {
				// the dynamic linker's search of the library directories is routine
				if (m_cfg.trace || (g.rfind("/lib/", 0) != 0 && g.rfind("/usr/lib/", 0) != 0)) note = "not found: " + g;
				return -E_NOENT;
			}
			if (src.written) { f->type = file::kind::written; f->written = src.written; }
			else if (src.data) {
				f->type = file::kind::memory; f->data = src.data; f->size = src.size;
				if (g_trace_files) note = "open " + g + " (" + std::to_string(src.size) + " bytes; " + std::to_string((g_files_read + m_mem.lazy_bytes_read()) >> 20) + " MB read so far)";
			}
			else {
				f->fp = host_fopen(src.host_path, false, false);
				if (!f->fp) return -E_ACCES;
				f->host = src.host_path;
				f->size = size_t(host_file_size(src.host_path));
			}
		}
	}
	return alloc_fd(f);
}

int32_t cgc_linux::sys_read(int fd, uint32_t buf, uint32_t len, std::string &note)
{
	auto f = get_fd(fd);
	if (!f) return -E_BADF;
	if (!len) return 0;
	uint8_t *p = m_mem.host(buf, len);
	if (!p) return -E_FAULT;
	switch (f->type) {
	case file::kind::host: {
		if (!f->fp) return -E_BADF;
		return int32_t(std::fread(p, 1, len, f->fp));
	}
	case file::kind::memory: case file::kind::written: {
		const uint8_t *src = f->written ? f->written->data() : f->data;
		const size_t size = f->written ? f->written->size() : f->size;
		const uint32_t n = f->position < size ? uint32_t(std::min<size_t>(len, size - f->position)) : 0;
		if (n) std::memcpy(p, src + f->position, n);
		f->position += n;
		if (!f->written) g_files_read += n;
		return int32_t(n);
	}
	case file::kind::zero: std::memset(p, 0, len); return int32_t(len);
	case file::kind::comm: {
		thread *t = find_thread(f->comm_tid);
		if (!t || f->position) return 0;
		const std::string name = t->name + "\n";
		const uint32_t n = std::min<uint32_t>(len, uint32_t(name.size()));
		std::memcpy(p, name.data(), n);
		f->position = n;
		return int32_t(n);
	}
	case file::kind::pipe_read: {
		if (f->pipe->empty()) {
			if (f->flags & O_NONBLOCK_) return -E_AGAIN;
			block(now_ns() + POLL_RECHECK_NS, true); // try again until another thread writes
			return 0;
		}
		const uint32_t n = std::min<uint32_t>(len, uint32_t(f->pipe->size()));
		std::copy_n(f->pipe->begin(), n, p);
		f->pipe->erase(f->pipe->begin(), f->pipe->begin() + n);
		return int32_t(n);
	}
	case file::kind::random: for (uint32_t i = 0; i < len; i++) p[i] = uint8_t(m_cycles * 2654435761u >> (i % 24)) ^ uint8_t(i * 151); return int32_t(len);
	case file::kind::device: {
		std::string device_note;
		uint64_t wait_ns = 0;
		const int32_t r = m_devices.read(f->dev, buf, len, now_ns(), wait_ns, device_note);
		if (r == cgc_devices::WAIT) {
			if (f->flags & O_NONBLOCK_) return -E_AGAIN;
			block(wait_ns, true);
			return 0;
		}
		if (r == cgc_devices::EMPTY) { m_current->read_wait_fd = -1; note = device_note; return 0; } // a read that timed out
		if (r != 0) { m_current->read_wait_fd = -1; note = device_note; return r; }
		// no data yet: a blocking read waits for it, as the driver would
		if (f->flags & O_NONBLOCK_) return -E_AGAIN;
		if (m_current->read_wait_fd != fd) note = device_note.empty() ? "read " + std::to_string(len) + " from " + f->guest + " waits" : device_note;
		m_current->read_wait_fd = fd; // note the first attempt only
		block(now_ns() + POLL_RECHECK_NS, true);
		return 0;
	}
	case file::kind::directory: return -E_ISDIR;
	case file::kind::socket: return -E_NOTCONN;
	default: return 0;
	}
}

int32_t cgc_linux::sys_write(int fd, uint32_t buf, uint32_t len, std::string &note)
{
	auto f = get_fd(fd);
	if (!f) return -E_BADF;
	const uint8_t *p = len ? m_mem.host(buf, len, false) : nullptr;
	if (len && !p) return -E_FAULT;
	switch (f->type) {
	case file::kind::pipe_write:
		f->pipe->insert(f->pipe->end(), p, p + len);
		return int32_t(len);
	case file::kind::comm: {
		thread *t = find_thread(f->comm_tid);
		if (!t) return -E_NOENT;
		t->name.assign(reinterpret_cast<const char *>(p), std::min<uint32_t>(len, 15));
		while (!t->name.empty() && (t->name.back() == '\n' || t->name.back() == '\0')) t->name.pop_back();
		if (m_cfg.trace) note = "thread " + std::to_string(t->tid) + " is \"" + t->name + "\"";
		return int32_t(len);
	}
	case file::kind::console: {
		std::string text(reinterpret_cast<const char *>(p), len);
		while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
		log("[" + f->guest + "] " + text);
		return int32_t(len);
	}
	case file::kind::host: case file::kind::memory:
		return -E_BADF; // the title's files are only ever open for reading
	case file::kind::written: {
		if ((f->flags & O_ACCMODE_) == 0) return -E_BADF;
		std::vector<uint8_t> &bytes = *f->written;
		if (f->flags & O_APPEND_) f->position = bytes.size();
		if (f->position + len > bytes.size()) bytes.resize(f->position + len);
		if (len) std::memcpy(bytes.data() + f->position, p, len);
		f->position += len;
		if (len && m_cfg.copy_out && std::find(m_cfg.copy_out_files.begin(), m_cfg.copy_out_files.end(), f->guest) != m_cfg.copy_out_files.end())
			m_cfg.copy_out(f->guest, p, len);
		return int32_t(len);
	}
	case file::kind::device: {
		uint64_t wait_ns = 0;
		const int32_t r = m_devices.write(f->dev, buf, len, now_ns(), wait_ns, note);
		if (!m_cfg.backtrace_device.empty() && f->guest == m_cfg.backtrace_device) note += "  callers:" + guess_backtrace();
		if (r != cgc_devices::WAIT) return r;
		if (f->flags & O_NONBLOCK_) return -E_AGAIN;
		block(wait_ns, true);
		return 0;
	}
	case file::kind::directory: return -E_ISDIR;
	case file::kind::socket: return -E_NOTCONN;
	default: return int32_t(len);
	}
}

int32_t cgc_linux::sys_ioctl(int fd, uint32_t req, uint32_t arg, std::string &note)
{
	auto f = get_fd(fd);
	if (!f) return -E_BADF;
	if (req == 0x541b && !(f->type == file::kind::device && f->dev.type == cgc_devices::kind::title)) // FIONREAD
		return m_mem.write32(arg, 0) ? 0 : -E_FAULT;
	if (f->type == file::kind::device) {
		uint64_t wait_ns = 0;
		const int32_t r = m_devices.ioctl(f->dev, req, arg, now_ns(), wait_ns, note);
		if (!m_cfg.backtrace_device.empty() && f->guest == m_cfg.backtrace_device) note += "  callers:" + guess_backtrace();
		if (r != cgc_devices::WAIT) {
			if (wait_ns > now_ns()) block(wait_ns, false, r); // a result that takes time: the thread gets it then
			return r;
		}
		block(wait_ns, true);
		return 0;
	}
	// PF_TTY=1: stdout/stderr answer TCGETS like a terminal, so glibc line-buffers them and the
	// program's trace reaches the log as it happens instead of in 4 KB chunks
	static const bool tty = std::getenv("PF_TTY") != nullptr;
	if (tty && f->type == file::kind::console && req == 0x5401) {
		const uint8_t t[36] = {};
		return m_mem.write(arg, t, sizeof(t)) ? 0 : -E_FAULT;
	}
	return -E_NOTTY;
}

int32_t cgc_linux::write_stat64(uint32_t buf, uint32_t mode, uint64_t size, uint64_t inode)
{
	// glibc fails fstat() with EOVERFLOW when the inode does not fit its 32-bit st_ino
	inode = (inode & 0x7fffffff) | 1;
	// arch/arm stat64: 104 bytes, with the historical padding around the dev_t fields
	uint8_t st[104] = {};
	const uint64_t dev = 1;
	std::memcpy(st + 0, &dev, 8);
	const uint32_t ino32 = uint32_t(inode), nlink = 1, blksize = 4096;
	std::memcpy(st + 12, &ino32, 4);
	std::memcpy(st + 16, &mode, 4);
	std::memcpy(st + 20, &nlink, 4);
	std::memcpy(st + 48, &size, 8);
	std::memcpy(st + 56, &blksize, 4);
	const uint64_t blocks = (size + 511) / 512;
	std::memcpy(st + 64, &blocks, 8);
	std::memcpy(st + 96, &inode, 8);
	return m_mem.write(buf, st, sizeof(st)) ? 0 : -E_FAULT;
}

int32_t cgc_linux::sys_stat(const std::string &path, uint32_t buf, bool follow)
{
	(void)follow;
	const std::string g = guest_absolute(path);
	if (g.rfind("/dev/", 0) == 0) return write_stat64(buf, S_IFCHR_ | 0666, 0, std::hash<std::string>()(g));
	uint64_t size = 0;
	const cgc_vfs::type t = m_vfs.lookup(g, &size);
	cgc_vfs::source src;
	if (t == cgc_vfs::type::file && m_vfs.open(g, src) && !src.host_path.empty()) size = host_file_size(src.host_path);
	if (t == cgc_vfs::type::none) return -E_NOENT;
	if (t == cgc_vfs::type::directory) return write_stat64(buf, S_IFDIR_ | 0755, 4096, std::hash<std::string>()(g));
	return write_stat64(buf, S_IFREG_ | 0755, size, std::hash<std::string>()(g));
}

int32_t cgc_linux::sys_fstat(int fd, uint32_t buf)
{
	auto f = get_fd(fd);
	if (!f) return -E_BADF;
	const uint64_t inode = std::hash<std::string>()(f->guest);
	switch (f->type) {
	case file::kind::host: case file::kind::memory: return write_stat64(buf, S_IFREG_ | 0755, f->size, inode);
	case file::kind::written: return write_stat64(buf, S_IFREG_ | 0755, f->written->size(), inode);
	case file::kind::directory: return write_stat64(buf, S_IFDIR_ | 0755, 4096, inode);
	default: return write_stat64(buf, S_IFCHR_ | 0666, 0, inode);
	}
}

// getdents64's struct linux_dirent64, or with `old` getdents' struct linux_dirent: 32-bit inode and
// offset, the name, then the type in the record's last byte
int32_t cgc_linux::sys_getdents64(int fd, uint32_t buf, uint32_t len, bool old)
{
	auto f = get_fd(fd);
	if (!f) return -E_BADF;
	if (f->type != file::kind::directory) return -E_NOTDIR;
	uint32_t used = 0;
	while (f->position < f->entries.size()) {
		const auto &e = f->entries[f->position];
		const uint32_t reclen = old ? uint32_t((10 + e.name.size() + 2 + 3) & ~size_t(3)) : uint32_t((19 + e.name.size() + 1 + 7) & ~size_t(7));
		if (used + reclen > len) { if (!used) return -E_INVAL; break; }
		std::vector<uint8_t> rec(reclen, 0);
		const uint16_t rl = uint16_t(reclen);
		if (old) {
			const uint32_t ino = uint32_t(e.inode), off = uint32_t(f->position + 1);
			std::memcpy(&rec[0], &ino, 4);
			std::memcpy(&rec[4], &off, 4);
			std::memcpy(&rec[8], &rl, 2);
			std::memcpy(&rec[10], e.name.c_str(), e.name.size());
			rec[reclen - 1] = e.type;
		} else {
			const int64_t off = int64_t(f->position + 1);
			std::memcpy(&rec[0], &e.inode, 8);
			std::memcpy(&rec[8], &off, 8);
			std::memcpy(&rec[16], &rl, 2);
			rec[18] = e.type;
			std::memcpy(&rec[19], e.name.c_str(), e.name.size());
		}
		if (!m_mem.write(buf + used, rec.data(), reclen)) return -E_FAULT;
		used += reclen;
		f->position++;
	}
	return int32_t(used);
}

int32_t cgc_linux::sys_lseek(int fd, int64_t offset, int whence, int64_t &result)
{
	auto f = get_fd(fd);
	if (!f) return -E_BADF;
	if (f->type == file::kind::directory) { if (whence == 0) f->position = size_t(offset); result = int64_t(f->position); return 0; }
	if (f->type == file::kind::memory || f->type == file::kind::written) {
		const int64_t size = int64_t(f->written ? f->written->size() : f->size);
		const int64_t base = whence == 0 ? 0 : whence == 1 ? int64_t(f->position) : whence == 2 ? size : -1;
		if (base < 0 || base + offset < 0) return -E_INVAL;
		f->position = size_t(base + offset);
		result = int64_t(f->position);
		return 0;
	}
	if (f->type != file::kind::host || !f->fp) { result = 0; return f->type == file::kind::console ? -E_SPIPE : 0; }
	if (host_seek(f->fp, offset, whence) != 0) return -E_INVAL;
	result = host_tell(f->fp);
	return 0;
}

int32_t cgc_linux::sys_mmap(uint32_t addr, uint32_t len, uint32_t prot, uint32_t flags, int fd, uint64_t offset, std::string &note)
{
	if (!len) return -E_INVAL;
	const bool fixed = (flags & 0x10) != 0, anonymous = (flags & 0x20) != 0;
	std::shared_ptr<file> f;
	if (!anonymous) {
		f = get_fd(fd);
		if (!f) return -E_BADF;
	}
	const uint8_t p = uint8_t(prot & 7);
	// a large read-only mapping of one of the machine's files is lazy, as the kernel's is: the pages
	// fill from the file as the game touches them (cgc_memory.h)
	if (f && f->type == file::kind::memory && !(p & cgc_memory::PROT_WRITE) && len >= LAZY_MAP_MIN && offset < f->size) {
		const uint32_t where = m_mem.map_lazy(fixed ? addr : 0, len, p, f->data + offset, size_t(f->size - offset));
		if (!where) { note = "no room to map " + std::to_string(len) + " bytes" + (fixed ? " at " + hex(addr) : ""); return -E_NOMEM; }
		if (g_trace_files) note = "map " + f->guest + " (" + std::to_string(len) + " bytes at " + std::to_string(offset) + ", lazily)";
		return int32_t(where);
	}
	const uint32_t where = m_mem.map(fixed ? addr : 0, len, p);
	if (!where) { note = "no room to map " + std::to_string(len) + " bytes" + (fixed ? " at " + hex(addr) : ""); return -E_NOMEM; }
	if (anonymous) return int32_t(where);

	uint8_t *dst = m_mem.host(where, len);
	if (f->type == file::kind::device) {
		m_devices.mapped(f->dev, where, len, offset);
		if (m_devices.wants_mmio(f->dev, offset)) { // registers, not memory
			for (uint32_t p = 0; p < len; p += cgc_memory::PAGE_SIZE) m_cpu.add_mmio_page(where + p);
			note = "mmap of device " + f->guest + " (" + std::to_string(len) + " bytes at offset " + std::to_string(offset) + ") is memory-mapped I/O";
		} else
		note = "mmap of device " + f->guest + " (" + std::to_string(len) + " bytes at offset " + std::to_string(offset) + ") gives plain memory";
	} else if (f->type == file::kind::memory || f->type == file::kind::written) {
		const uint8_t *src = f->written ? f->written->data() : f->data;
		const size_t size = f->written ? f->written->size() : f->size;
		if (offset < size) std::memcpy(dst, src + offset, size_t(std::min<uint64_t>(len, size - offset)));
		if (!f->written && offset < size) {
			g_files_read += std::min<uint64_t>(len, size - offset);
			if (g_trace_files) note = "map " + f->guest + " (" + std::to_string(len) + " bytes at " + std::to_string(offset) + ")";
		}
	} else if (f->type == file::kind::host && f->fp) {
		// a private copy: the machine's files are read-only
		const int64_t saved = host_tell(f->fp);
		host_seek(f->fp, int64_t(offset), SEEK_SET);
		std::fread(dst, 1, len, f->fp);
		host_seek(f->fp, saved, SEEK_SET);
		if (len >= (16u << 20)) note = "mapped " + f->guest + " (" + std::to_string(len) + " bytes) at " + hex(where) + " as a copy";
	} else {
		m_mem.unmap(where, len);
		return -E_INVAL;
	}
	if ((flags & 1) && (f->type == file::kind::host || f->type == file::kind::memory)) note = "shared mapping of " + f->guest + " is a private copy";
	return int32_t(where);
}

int32_t cgc_linux::sys_futex(const uint32_t a[7], std::string &note, bool time64)
{
	const uint32_t uaddr = a[0], op = a[1], val = a[2], timeout = a[3], uaddr2 = a[4], val3 = a[5];
	const uint32_t cmd = op & 0x7f;
	// --backtrace futex:<address>: who wakes the threads waiting there (bring-up)
	if (cmd != 0 && cmd != 9 && !m_cfg.backtrace_device.empty() && m_cfg.backtrace_device == "futex:" + hex(uaddr)) note += "  callers:" + guess_backtrace();
	switch (cmd) {
	case 0: case 9: { // FUTEX_WAIT, FUTEX_WAIT_BITSET
		uint32_t current;
		if (!m_mem.read32(uaddr, current)) return -E_FAULT;
		if (current != val) return -E_AGAIN;
		uint64_t deadline = 0;
		if (timeout) {
			uint64_t ns;
			if (!read_timespec(timeout, time64, ns)) return -E_FAULT;
			// the bitset form takes an absolute time, on the realtime clock with FUTEX_CLOCK_REALTIME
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
			if (!m_mem.read32(uaddr, current)) return -E_FAULT;
			if (current != val3) return -E_AGAIN;
		}
		int done = futex_wake(uaddr, val, 0xffffffffu);
		uint32_t moved = 0;
		for (auto &t : m_threads)
			if (moved < timeout && t->st == thread::state::blocked && t->futex_addr == uaddr) { t->futex_addr = uaddr2; moved++; }
		return done + int(moved);
	}
	case 5: { // FUTEX_WAKE_OP: operate on uaddr2, wake on uaddr, and on uaddr2 if the old value passes the test
		uint32_t old;
		if (!m_mem.read32(uaddr2, old)) return -E_FAULT;
		auto sext12 = [](uint32_t v) { return int32_t(v << 20) >> 20; };
		const uint32_t opcode = (val3 >> 28) & 7, cmp = (val3 >> 24) & 15;
		int32_t oparg = sext12((val3 >> 12) & 0xfff);
		const int32_t cmparg = sext12(val3 & 0xfff);
		if (val3 & 0x80000000u) oparg = int32_t(1u << (oparg & 31)); // FUTEX_OP_OPARG_SHIFT
		uint32_t value;
		switch (opcode) {
		case 0: value = uint32_t(oparg); break;
		case 1: value = old + uint32_t(oparg); break;
		case 2: value = old | uint32_t(oparg); break;
		case 3: value = old & ~uint32_t(oparg); break;
		case 4: value = old ^ uint32_t(oparg); break;
		default: return -E_NOSYS;
		}
		m_mem.write32(uaddr2, value);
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
		if (pass) done += futex_wake(uaddr2, timeout, 0xffffffffu);
		return done;
	}
	default:
		note = "futex op " + hex(op) + " is not implemented";
		return -E_NOSYS;
	}
}

bool cgc_linux::readable_now(int fd) const
{
	auto f = get_fd(fd);
	if (!f) return false;
	switch (f->type) {
	case file::kind::pipe_read: return !f->pipe->empty();
	case file::kind::device: return m_devices.readable(f->dev, now_ns());
	case file::kind::console: return false; // no input yet
	default: return true;
	}
}

int32_t cgc_linux::sys_poll(uint32_t nr, const uint32_t a[7], std::string &note, int64_t timeout_override)
{
	thread &t = *m_current;
	const uint64_t now = now_ns();
	int64_t timeout_ns = -1; // forever
	if (timeout_override != -2) timeout_ns = timeout_override;
	else if (nr == 168) {
		if (int32_t(a[2]) >= 0) timeout_ns = int64_t(int32_t(a[2])) * 1000000;
	} else if (a[4]) {
		uint32_t tv[2];
		if (!m_mem.read(a[4], tv, 8)) return -E_FAULT;
		timeout_ns = int64_t(tv[0]) * 1000000000 + int64_t(tv[1]) * 1000;
	}

	int32_t ready = 0;
	std::vector<uint32_t> in_r, in_w, out_r, out_w;
	if (nr == 168) { // poll(fds, nfds, timeout_ms)
		for (uint32_t i = 0; i < a[1]; i++) {
			uint8_t pfd[8];
			if (!m_mem.read(a[0] + 8 * i, pfd, 8)) return -E_FAULT;
			int32_t fd; uint16_t events, revents = 0;
			std::memcpy(&fd, pfd, 4);
			std::memcpy(&events, pfd + 4, 2);
			if (fd >= 0) {
				if (!get_fd(fd)) revents = 0x20;                       // POLLNVAL
				else {
					if ((events & 0x01) && readable_now(fd)) revents |= 0x01; // POLLIN
					if (events & 0x04) revents |= 0x04;                      // POLLOUT: writes never wait
				}
			}
			m_mem.write(a[0] + 8 * i + 6, &revents, 2);
			if (revents) ready++;
		}
	} else { // select(nfds, readfds, writefds, exceptfds, timeout)
		const uint32_t words = (a[0] + 31) / 32;
		in_r.assign(words, 0); in_w.assign(words, 0); out_r.assign(words, 0); out_w.assign(words, 0);
		if (a[1] && !m_mem.read(a[1], in_r.data(), words * 4)) return -E_FAULT;
		if (a[2] && !m_mem.read(a[2], in_w.data(), words * 4)) return -E_FAULT;
		for (uint32_t fd = 0; fd < a[0]; fd++) {
			const uint32_t bit = 1u << (fd & 31);
			if ((in_r[fd / 32] & bit) && readable_now(int(fd))) { out_r[fd / 32] |= bit; ready++; }
			if ((in_w[fd / 32] & bit) && get_fd(int(fd))) { out_w[fd / 32] |= bit; ready++; }
		}
	}

	if (!t.poll_deadline) t.poll_deadline = timeout_ns < 0 ? UINT64_MAX : now + uint64_t(timeout_ns);
	if (ready || timeout_ns == 0 || now >= t.poll_deadline) {
		t.poll_deadline = 0;
		if (nr == 142) { // the sets change only when select returns
			const uint32_t bytes = uint32_t(out_r.size() * 4);
			std::vector<uint32_t> none(out_r.size(), 0);
			if (a[1]) m_mem.write(a[1], out_r.data(), bytes);
			if (a[2]) m_mem.write(a[2], out_w.data(), bytes);
			if (a[3]) m_mem.write(a[3], none.data(), bytes);
		}
		return ready;
	}
	block(std::min<uint64_t>(t.poll_deadline, now + POLL_RECHECK_NS), true); // look again soon
	(void)note;
	return 0;
}

// ---------------------------------------------------------------- newer C libraries

const char *cgc_linux::syscall_name(uint32_t nr) { return name_of(nr); }

// A timespec: 32-bit {sec, nsec}, or the time64 calls' {s64 sec, nsec in the low 32 bits} (the
// kernel ignores the upper half of a 32-bit task's tv_nsec: it is padding)
bool cgc_linux::read_timespec(uint32_t addr, bool time64, uint64_t &ns)
{
	uint32_t ts[4] = {};
	if (!m_mem.read(addr, ts, time64 ? 16 : 8)) return false;
	ns = time64 ? (uint64_t(ts[0]) | (uint64_t(ts[1]) << 32)) * 1000000000ull + ts[2] : uint64_t(ts[0]) * 1000000000ull + ts[1];
	return true;
}

bool cgc_linux::write_timespec64(uint32_t addr, uint64_t ns)
{
	const uint64_t v[2] = { ns / 1000000000ull, ns % 1000000000ull };
	return m_mem.write(addr, v, 16);
}

bool cgc_linux::dir_relative(int32_t dirfd, const std::string &path, std::string &out) const
{
	if ((!path.empty() && path[0] == '/') || dirfd == AT_FDCWD_) { out = path; return true; }
	auto f = get_fd(dirfd);
	if (!f || f->type != file::kind::directory) return false;
	out = path.empty() ? f->guest : f->guest + "/" + path;
	return true;
}

// statx(dirfd, path, flags, mask, buf): glibc 2.33+ stats through it, the dynamic linker included,
// with no fallback to stat64
int32_t cgc_linux::sys_statx(const uint32_t a[7], std::string &note)
{
	const int32_t dirfd = int32_t(a[0]);
	const uint32_t flags = a[2], buf = a[4];
	std::string path;
	if (a[1] && !m_mem.read_string(a[1], path)) return -E_FAULT;
	uint32_t mode = 0;
	uint64_t size = 0, inode = 0;
	if (path.empty() && (flags & 0x1000)) { // AT_EMPTY_PATH: the fd itself
		auto f = get_fd(dirfd);
		if (!f) return -E_BADF;
		inode = std::hash<std::string>()(f->guest);
		switch (f->type) {
		case file::kind::host: case file::kind::memory: mode = S_IFREG_ | 0755; size = f->size; break;
		case file::kind::written: mode = S_IFREG_ | 0755; size = f->written->size(); break;
		case file::kind::directory: mode = S_IFDIR_ | 0755; size = 4096; break;
		default: mode = S_IFCHR_ | 0666; break;
		}
	} else {
		std::string rel;
		if (!dir_relative(dirfd, path, rel)) return -E_BADF;
		const std::string g = guest_absolute(rel);
		if (m_cfg.trace) note = "\"" + g + "\"";
		inode = std::hash<std::string>()(g);
		if (g.rfind("/dev/", 0) == 0) mode = S_IFCHR_ | 0666;
		else {
			const cgc_vfs::type t = m_vfs.lookup(g, &size);
			if (t == cgc_vfs::type::none) return -E_NOENT;
			if (t == cgc_vfs::type::directory) { mode = S_IFDIR_ | 0755; size = 4096; }
			else {
				mode = S_IFREG_ | 0755;
				cgc_vfs::source src;
				if (m_vfs.open(g, src) && !src.host_path.empty()) size = host_file_size(src.host_path);
			}
		}
	}
	inode = (inode & 0x7fffffff) | 1;
	uint8_t st[256] = {};
	auto put32 = [&](size_t o, uint32_t v) { std::memcpy(st + o, &v, 4); };
	auto put64 = [&](size_t o, uint64_t v) { std::memcpy(st + o, &v, 8); };
	put32(0, 0x7ff);                     // stx_mask: STATX_BASIC_STATS
	put32(4, 4096);                      // stx_blksize
	put32(16, 1);                        // stx_nlink
	std::memcpy(st + 28, &mode, 2);      // stx_mode
	put64(32, inode);                    // stx_ino
	put64(40, size);                     // stx_size
	put64(48, (size + 511) / 512);       // stx_blocks
	for (size_t o : { 64, 80, 96, 112 }) put64(o, m_wall_base_ns / 1000000000ull); // a/b/c/mtime
	put32(136, 179); put32(140, 2);      // stx_dev_major/minor: the SD card's root partition
	return m_mem.write(buf, st, sizeof(st)) ? 0 : -E_FAULT;
}

// The calls glibc 2.34+ makes with 64-bit time on a 32-bit ARM, and pselect6/ppoll
int32_t cgc_linux::sys_time64(uint32_t nr, const uint32_t a[7], std::string &note)
{
	switch (nr) {
	case 403: { // clock_gettime64(clock, ts)
		const uint64_t ns = (a[0] == 0 ? m_wall_base_ns : 0) + now_ns(); // CLOCK_REALTIME vs the monotonic ones
		return write_timespec64(a[1], ns) ? 0 : -E_FAULT;
	}
	case 404: return 0; // clock_settime64: the host's clock stays
	case 406: return (!a[1] || write_timespec64(a[1], 1)) ? 0 : -E_FAULT; // clock_getres_time64
	case 407: { // clock_nanosleep_time64(clock, flags, req, rem)
		uint64_t ns;
		if (!read_timespec(a[2], true, ns)) return -E_FAULT;
		const bool absolute = (a[1] & 1) != 0;
		uint64_t wake_ns = absolute ? (a[0] == 0 ? (ns > m_wall_base_ns ? ns - m_wall_base_ns : 0) : ns) : now_ns() + ns;
		if (wake_ns <= now_ns()) return 0;
		wake_ns += m_cfg.sleep_slack_ns;
		block(wake_ns, false, 0);
		return 0;
	}
	case 408: { // timer_gettime64(id, cur)
		auto it = m_timers.find(int32_t(a[0]));
		if (it == m_timers.end()) return -E_INVAL;
		const uint64_t now = now_ns(), left = it->second.next_ns > now ? it->second.next_ns - now : 0;
		return (write_timespec64(a[1], it->second.interval_ns) && write_timespec64(a[1] + 16, left)) ? 0 : -E_FAULT;
	}
	case 409: { // timer_settime64(id, flags, new, old)
		auto it = m_timers.find(int32_t(a[0]));
		if (it == m_timers.end()) return -E_INVAL;
		posix_timer &tm = it->second;
		const uint64_t now = now_ns();
		if (a[3]) {
			const uint64_t left = tm.next_ns > now ? tm.next_ns - now : 0;
			if (!write_timespec64(a[3], tm.interval_ns) || !write_timespec64(a[3] + 16, left)) return -E_FAULT;
		}
		uint64_t interval, value;
		if (!read_timespec(a[2], true, interval) || !read_timespec(a[2] + 16, true, value)) return -E_FAULT;
		tm.interval_ns = interval;
		if (!value) tm.next_ns = 0;
		else if (a[1] & 1) tm.next_ns = tm.clock == 0 ? (value > m_wall_base_ns ? value - m_wall_base_ns : 1) : value;
		else tm.next_ns = now + value;
		if (tm.next_ns && tm.next_ns <= now) tm.next_ns = now + 1;
		return 0;
	}
	case 412: return 0; // utimensat_time64: file times are not kept
	case 335: case 413: { // pselect6(_time64)(nfds, r, w, e, ts, sigmask)
		uint64_t ns = 0;
		if (a[4] && !read_timespec(a[4], nr == 413, ns)) return -E_FAULT;
		return sys_poll(142, a, note, a[4] ? int64_t(ns) : -1);
	}
	case 336: case 414: { // ppoll(_time64)(fds, nfds, ts, sigmask, size)
		uint64_t ns = 0;
		if (a[2] && !read_timespec(a[2], nr == 414, ns)) return -E_FAULT;
		return sys_poll(168, a, note, a[2] ? int64_t(ns) : -1);
	}
	case 421: return sys_sigtimedwait(a, note, true); // rt_sigtimedwait_time64
	case 422: return sys_futex(a, note, true);        // futex_time64
	default: return write_timespec64(a[1], 10000000) ? 0 : -E_FAULT; // 423, sched_rr_get_interval_time64
	}
}

// Sockets, for a title whose machine talks to a daemon on loopback (FunHouse 2.0's PinSound XL at
// 127.0.0.1:2222): connect() reaches what the title's devices claim, and the socket is that device
// from then on; anything else is refused as no listener would answer
int32_t cgc_linux::sys_socket(uint32_t nr, const uint32_t a[7], std::string &note)
{
	if (nr == 281) { // socket(domain, type, protocol): unix, inet, inet6, netlink
		const uint32_t domain = a[0];
		if (domain != 1 && domain != 2 && domain != 10 && domain != 16) return -E_AFNOSUPPORT;
		auto f = std::make_shared<file>();
		f->type = file::kind::socket;
		f->guest = "socket";
		f->flags = O_RDWR_ | ((a[1] & 0x800) ? O_NONBLOCK_ : 0); // SOCK_NONBLOCK
		const int fd = alloc_fd(f);
		if (m_cfg.trace) note = "socket(" + std::to_string(domain) + ", " + hex(a[1]) + ") -> fd " + std::to_string(fd);
		return fd;
	}
	auto f = get_fd(int32_t(a[0]));
	if (!f) return -E_BADF;
	const bool connected = f->type == file::kind::device && f->guest.rfind("tcp:", 0) == 0;
	if (f->type != file::kind::socket && !connected) return -E_NOTSOCK;
	switch (nr) {
	case 283: { // connect(fd, addr, len)
		if (connected) return -106; // EISCONN
		uint8_t sa[112] = {};
		if (!m_mem.read(a[1], sa, std::min<uint32_t>(a[2], sizeof(sa)))) return -E_FAULT;
		const uint16_t family = uint16_t(sa[0] | (sa[1] << 8));
		std::string where;
		if (family == 2) {
			char b[48];
			std::snprintf(b, sizeof(b), "tcp:%u.%u.%u.%u:%u", sa[4], sa[5], sa[6], sa[7], (sa[2] << 8) | sa[3]);
			where = b;
		} else if (family == 1) where = "unix:" + std::string(reinterpret_cast<const char *>(sa + 2), strnlen(reinterpret_cast<const char *>(sa + 2), sizeof(sa) - 2));
		else where = "family " + std::to_string(family);
		note = "connect " + where;
		if (!m_devices.connect(f->dev, where)) return family == 1 ? -E_NOENT : -E_CONNREFUSED;
		f->type = file::kind::device;
		f->guest = where;
		return 0;
	}
	case 289: case 290: // send, sendto(fd, buf, len, flags, ...)
		return connected ? sys_write(int32_t(a[0]), a[1], a[2], note) : -E_NOTCONN;
	case 291: case 292: // recv, recvfrom(fd, buf, len, flags, from, fromlen)
		if (!connected) return -E_NOTCONN;
		if ((a[3] & 0x40) && !readable_now(int32_t(a[0]))) return -E_AGAIN; // MSG_DONTWAIT
		if (nr == 292 && a[5]) m_mem.write32(a[5], 0); // no address
		return sys_read(int32_t(a[0]), a[1], a[2], note);
	case 286: case 287: { // getsockname, getpeername: loopback
		const uint8_t sa[16] = { 2, 0, 0, 0, 127, 0, 0, 1 };
		if (a[1]) m_mem.write(a[1], sa, 16);
		if (a[2]) m_mem.write32(a[2], 16);
		return 0;
	}
	case 295: // getsockopt(fd, level, name, value, len): SO_ERROR and the rest read 0
		if (a[3]) m_mem.write32(a[3], 0);
		if (a[4]) m_mem.write32(a[4], 4);
		return 0;
	default: // bind, listen, shutdown, setsockopt
		return 0;
	}
}
