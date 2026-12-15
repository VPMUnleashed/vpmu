// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - Linux for a 64-bit game, emulated at the system-call level
//
// The same model as cgc_linux's, for a dynamically linked AArch64 program: the kernel's part of
// starting it - the program's segments, the machine's own dynamic linker (the program's PT_INTERP)
// beside it, the initial stack with argv/envp/auxv - is done here, and the dynamic linker does the
// rest with the machine's libraries through ordinary system calls (openat, mmap, mprotect). AArch64
// uses the generic system-call numbers (asm-generic/unistd.h) and the 64-bit structure layouts.
//
// Threads share the one emulated CPU in quanta; when every thread is blocked, time skips ahead to
// the next wake-up. Time is emulated time: CPU cycles at the configured clock. There is one process
// and no network: a program it tries to start, or a socket it tries to make, is refused.
//
// A system call that is not implemented stops the process with a message. The title's devices answer
// for the /dev nodes they claim (cgc_a64_devices); any other is a stub that logs what it is asked.

#pragma once

#include "cgc_a64_cpu.h"
#include "cgc_a64_hle.h"
#include "cgc_a64_memory.h"
#include "cgc_vfs.h"

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

// A 64-bit title's devices, reached through /dev: cgc_title_devices (cgc_devices.h) with 64-bit
// guest addresses. read() returns the bytes, 0 when there are none yet (a blocking read waits for
// them), EMPTY when the read is over with none (a tty in raw mode), or -errno; ioctl() gets its
// argument as the program passed it (a guest address, mostly) and returns -25 (ENOTTY) for a request
// that is not its own, which the generic tty then answers
class cgc_a64_devices
{
public:
	static constexpr int64_t EMPTY = INT64_MIN + 1;

	virtual ~cgc_a64_devices() = default;
	virtual bool claims(const std::string &path) const { (void)path; return false; }
	// a /dev node the machine does not have: opening it fails (ENOENT)
	virtual bool absent(const std::string &path) const { (void)path; return false; }
	virtual void opened(const std::string &path) { (void)path; }
	virtual int64_t read(const std::string &path, uint8_t *dst, uint64_t len, uint64_t now_ns) { (void)path; (void)dst; (void)len; (void)now_ns; return -19; }
	virtual int64_t write(const std::string &path, const uint8_t *src, uint64_t len, uint64_t now_ns) { (void)path; (void)src; (void)len; (void)now_ns; return -19; }
	virtual int64_t ioctl(const std::string &path, uint32_t req, uint64_t arg, uint64_t now_ns, std::string &note) { (void)path; (void)req; (void)arg; (void)now_ns; (void)note; return -25; }
	virtual bool readable(const std::string &path, uint64_t now_ns) const { (void)path; (void)now_ns; return false; }
	// mmap() of the device at `offset`: the guest address its memory is at already, 0 for none
	virtual uint64_t memory(const std::string &path, uint64_t offset, uint64_t len) { (void)path; (void)offset; (void)len; return 0; }
};

class cgc_a64_linux
{
public:
	// One of the machine's files in memory (a ROM set's): its guest path, its bytes - or, with
	// resolve, what leads to them (a zip entry's local header), followed when the game opens it
	struct memory_file { std::string path; const uint8_t *data = nullptr; size_t size = 0; const uint8_t *(*resolve)(const uint8_t *) = nullptr; };

	struct config
	{
		// The machine's files, never written: a host directory holding its root filesystem, and/or files
		// in memory by guest path (a ROM set's), and the links among them
		std::string root;
		std::vector<memory_file> files;
		std::map<std::string, std::string> links; // guest path -> what readlink() gives
		std::vector<std::string> directories;     // empty ones the program writes into (/tmp, /run, ...)
		std::string executable;  // guest path of the program
		std::string exe_link;    // what /proc/self/exe reads, when it is not that
		std::string directory;   // its working directory
		std::vector<std::string> arguments; // after argv[0]
		std::vector<std::string> environment;
		uint64_t clock_hz = 1500000000; // a Cortex-A72 at 1.5 GHz, one instruction a cycle
		bool trace = false;      // log every system call, not only the noteworthy ones
		bool trace_hle = false;  // log every call into a host-provided library
		std::function<void (const std::string &)> log;
		// The title's devices, which outlive the run; the libraries the host stands in for
		cgc_a64_devices *devices = nullptr;
		std::vector<cgc_a64_hle::stand_in> stand_ins;
	};

	enum class status { running, exited, stopped };

	cgc_a64_linux(cgc_a64_cpu &cpu, cgc_a64_memory &mem);
	~cgc_a64_linux();

	bool start(const config &cfg, std::string &error);
	status run(int64_t cycles);
	status state() const { return m_status; }
	const std::string &stop_reason() const { return m_stop_reason; }
	uint64_t cycles() const { return m_cycles; }
	uint64_t idle_cycles() const { return m_idle_cycles; }
	uint64_t now_ns() const;
	uint64_t syscall_count() const { return m_syscalls; }
	size_t thread_count() const;
	std::string thread_summary() const;
	void fault(const std::string &what);
	std::string guess_backtrace();
	std::string guess_callers(uint64_t sp, uint64_t lr) const;
	// The devices the game opened, and what it did with each (bring-up)
	std::string device_summary() const;
	uint64_t hle_count() const { return m_hle_calls; }
	cgc_a64_hle &hle() { return m_hle; }
	// The files as the program sees them, with what it wrote (its settings and scores among them)
	cgc_vfs &vfs() { return m_vfs; }

private:
	struct file;
	struct sigaction_entry { uint64_t handler = 0, flags = 0, restorer = 0, mask = 0; };
	struct thread
	{
		enum class state { runnable, blocked, done };
		uint32_t tid = 0;
		state st = state::runnable;
		cgc_a64_cpu::context ctx{};
		uint64_t clear_tid = 0;
		uint64_t sigmask = 0;
		uint64_t sig_pending = 0;
		std::vector<std::pair<cgc_a64_cpu::context, uint64_t>> sig_frames;
		std::map<uint32_t, std::vector<uint8_t>> sig_info;
		std::string name;
		uint64_t wake_ns = 0;
		bool retry = false;
		int64_t timeout_result = 0;
		uint64_t futex_addr = 0;
		uint32_t futex_bitset = 0;
		uint64_t poll_deadline = 0;
		std::string waiting_in;
		uint64_t blocked_at_ns = 0;
		uint64_t cycles = 0;
		uint64_t syscalls = 0;
	};
	enum class block_kind { none, result_later, retry };
	struct posix_timer
	{
		uint32_t clock = 0, notify = 0, signo = 0, tid = 0;
		uint64_t value = 0;
		uint64_t next_ns = 0, interval_ns = 0;
		uint32_t overrun = 0;
	};
	// What the game did with a device: for the bring-up summary
	struct device_use { uint64_t opens = 0, reads = 0, writes = 0, ioctls = 0, read_bytes = 0, written_bytes = 0; std::set<uint32_t> requests; std::array<uint8_t, 36> termios{}; };

	cgc_a64_cpu &m_cpu;
	cgc_a64_memory &m_mem;
	cgc_a64_hle m_hle;
	uint64_t m_hle_calls = 0;
	cgc_vfs m_vfs;
	config m_cfg;
	std::vector<std::vector<uint8_t>> m_generated;
	status m_status = status::stopped;
	std::string m_stop_reason;
	uint64_t m_cycles = 0, m_idle_cycles = 0;
	uint64_t m_wall_base_ns = 0;
	uint64_t m_syscalls = 0;
	uint64_t m_text_lo = 0, m_text_hi = 0;
	uint64_t m_program_bias = 0; // where the program was loaded
	std::vector<std::pair<uint64_t, uint64_t>> m_code_ranges; // every executable segment loaded, for backtraces
	std::vector<std::unique_ptr<thread>> m_threads;
	thread *m_current = nullptr;
	uint32_t m_next_tid = 101;
	block_kind m_block = block_kind::none;
	bool m_sigreturned = false;
	std::map<int, std::shared_ptr<file>> m_fds;
	// POSIX shared memory (/dev/shm): a file's first shared mapping, which every later one shows
	// (sys_mmap)
	struct shm_view { uint64_t addr = 0, length = 0; std::string guest; };
	std::map<std::shared_ptr<std::vector<uint8_t>>, shm_view> m_shm_views;
	std::map<std::string, device_use> m_devices;
	std::map<int32_t, posix_timer> m_timers;
	int32_t m_next_timer = 0;
	std::string m_cwd = "/";
	sigaction_entry m_sigactions[65];
	std::set<uint32_t> m_unknown_noted;

	void stop(const std::string &reason);
	void log(const std::string &line) const;
	void on_svc(uint32_t imm);
	void on_hle(uint32_t imm);
	// CGC_A64_PROBE=<offset hex>[:name],...: a debugging aid. The program's instruction at each offset
	// becomes an SVC (PROBE_SVC + its index); the handler logs the thread and x0-x3, then runs the
	// instruction from a trampoline (it must not be PC-relative: an ADRP, ADR, B or LDR literal) and
	// goes on. CGC_A64_PROBE_LIMIT: the hits logged per probe (default 50)
	static constexpr uint32_t PROBE_SVC = 0x100;
	struct probe { uint64_t addr = 0, trampoline = 0, hits = 0; std::string name; };
	std::vector<probe> m_probes;
	uint64_t m_probe_limit = 50;
	void install_probes();
	void on_probe(uint32_t index);
	int64_t syscall(uint32_t nr, const uint64_t a[6], bool &handled, std::string &note);

	thread *pick_next();
	void switch_to(thread &t);
	void deliver_signal();
	void wake_due();
	uint64_t next_wake_ns() const;
	void block(uint64_t wake_ns, bool retry, int64_t timeout_result = 0);
	void wake(thread &t, int64_t result);
	int futex_wake(uint64_t addr, uint32_t count, uint32_t bitset);
	void send_signal(thread &t, uint32_t sig, const std::vector<uint8_t> &info);
	thread *find_thread(uint32_t tid);
	void fire_timers();
	int64_t sys_timer(uint32_t nr, const uint64_t a[6], std::string &note);
	int64_t sys_sigtimedwait(const uint64_t a[6], std::string &note);
	int64_t sys_clone(const uint64_t a[6], std::string &note);
	void exit_thread(int64_t code, std::string &note);

	bool load_elf(const std::vector<uint8_t> &elf, uint64_t bias, uint64_t &entry, uint64_t &phdr, uint64_t &phnum,
		uint64_t &image_end, std::string &interp, std::string &error);
	static uint64_t elf_span(const std::vector<uint8_t> &elf);
	bool build_stack(uint64_t entry, uint64_t phdr, uint64_t phnum, uint64_t interp_base, uint64_t &sp, std::string &error);
	void add_generated(const std::string &path, const std::string &text);
	std::string guest_absolute(const std::string &path) const;
	std::string at_path(int64_t dirfd, const std::string &path) const;
	bool read_whole(const std::string &guest, std::vector<uint8_t> &out) const;
	// m_vfs.open(), with a set file's bytes found (memory_file::resolve); false when they cannot be
	bool open_file(const std::string &guest, cgc_vfs::source &src) const;
	std::map<std::string, const uint8_t *(*)(const uint8_t *)> m_resolve;
	int alloc_fd(std::shared_ptr<file> f, int lowest = 0);
	std::shared_ptr<file> get_fd(int fd) const;
	bool readable_now(int fd) const;

	int64_t sys_openat(int64_t dirfd, uint64_t path, uint64_t flags, std::string &note);
	int64_t sys_read(int fd, uint64_t buf, uint64_t len, std::string &note);
	int64_t sys_write(int fd, uint64_t buf, uint64_t len, std::string &note);
	int64_t sys_ioctl(int fd, uint64_t req, uint64_t arg, std::string &note);
	int64_t write_stat(uint64_t buf, uint32_t mode, uint64_t size, uint64_t inode);
	int64_t sys_fstatat(int64_t dirfd, uint64_t path, uint64_t buf, uint64_t flags);
	int64_t sys_fstat(int fd, uint64_t buf);
	int64_t sys_getdents64(int fd, uint64_t buf, uint64_t len);
	int64_t sys_lseek(int fd, int64_t offset, int whence);
	int64_t sys_mmap(uint64_t addr, uint64_t len, uint64_t prot, uint64_t flags, int fd, uint64_t offset, std::string &note);
	int64_t sys_futex(const uint64_t a[6], std::string &note);
	int64_t sys_ppoll(uint32_t nr, const uint64_t a[6], std::string &note);
};
