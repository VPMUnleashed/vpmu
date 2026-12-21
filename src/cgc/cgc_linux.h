// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - Linux, emulated at the system-call level
//
// The game is a dynamically linked ARMv7 Linux program. The kernel's part of starting it - the
// program's segments, the machine's own dynamic linker (the program's PT_INTERP) beside it, the
// initial stack with argv/envp/auxv - is done here, and the dynamic linker does the rest with the
// machine's libraries through ordinary system calls (open, mmap, mprotect).
//
// Threads share the one emulated CPU in quanta; when every thread is blocked, time skips ahead to
// the next wake-up. Time is emulated time: CPU cycles at the configured clock.
//
// Bring-up stage: a system call that is not implemented yet stops the process with a message.

#pragma once

#include "cgc_cpu.h"
#include "cgc_devices.h"
#include "cgc_memory.h"
#include "cgc_vfs.h"

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <memory>
#include <string>
#include <vector>

class cgc_linux
{
public:
	// with `resolve`, `data` only leads to the bytes, found when the game opens the file
	struct memory_file { std::string path; const uint8_t *data = nullptr; size_t size = 0; const uint8_t *(*resolve)(const uint8_t *) = nullptr; };
	struct config
	{
		// The machine's files, never written: a host directory holding the extracted root
		// filesystem, and/or files in memory by guest path
		std::string root;
		std::vector<memory_file> files;
		std::string executable;  // guest path of the game program, e.g. /home/ubuntu/pin/pin
		std::vector<std::string> arguments; // its arguments after its name (argv[1] on); none on the machines
		std::string cwd;         // its working directory at start ("/" when empty)
		std::vector<std::string> environment;
		uint32_t clock_hz = 1000000000; // one instruction a cycle
		// Added to every nanosleep, as Linux's timer slack (50 us) and wake-up latency stretch them
		// on the machine; Pulp Fiction's frame loop sleeps 930 us and needs its frame to come out at
		// a millisecond or more (0x21f60 truncates the frame to whole ms; 0 stops its ms waits)
		uint64_t sleep_slack_ns = 0;
		bool trace = false;      // log every system call, not only the noteworthy ones
		std::string backtrace_device; // log the likely callers of each write to this device (bring-up)
		std::vector<uint32_t> hooks;  // functions to log each call of: r0-r3 and the likely callers (bring-up)
		std::function<void (const std::string &)> log;
		// Files the program writes (guest paths) whose bytes are also handed to copy_out as they are
		// written: the game's own logs, for a debug run
		std::vector<std::string> copy_out_files;
		std::function<void (const std::string &path, const uint8_t *data, size_t size)> copy_out;

		// A newer board and C library (FunHouse 2.0: a Pi 4 and glibc 2.35). The defaults are Pulp
		// Fiction's BeagleBone
		uint32_t hwcap = 0, hwcap2 = 0;  // AT_HWCAP (0: a Cortex-A9's) and AT_HWCAP2
		std::string platform;           // AT_PLATFORM, "v7l" when empty
		std::string uname_release, uname_machine, uname_node; // uname(), the BeagleBone's when empty
		std::string cpuinfo;            // /proc/cpuinfo, the BeagleBone's when empty
		int nprocs = 1;                 // the CPUs the program sees (sched_getaffinity, /sys/devices/system/cpu)
		uint32_t pie_base = 0x00400000; // where a position-independent program (ET_DYN) loads
		// socket() makes sockets, and connect() reaches what the title's devices claim; false refuses
		// every family, as on Pulp Fiction's machine
		bool sockets = false;
		// Strings in the program's loaded image replaced before it runs, each NUL-terminated `first`
		// by `second` (no longer; NULs after it). FunHouse 2.0 asks for the Pi's hardware H.264 decoder
		// by name, which an emulated machine has not got: "h264_v4l2m2m" becomes FFmpeg's own "h264".
		// The set's files are untouched
		std::vector<std::pair<std::string, std::string>> program_strings;
		// Host functions (cgc_hle): an SVC from cgc_hle::BASE to cgc_hle::LIMIT goes here first; true
		// when it was one
		std::function<bool (uint32_t comment)> hle;
		// Bring-up: count each system call number (census()), and answer an unimplemented one with
		// -ENOSYS instead of stopping
		bool census = false, continue_unknown = false;
	};

	// Each system call number made, when config::census is on
	struct census_entry { uint64_t count = 0, errors = 0, first_ns = 0; uint32_t first_pc = 0, first_tid = 0; bool implemented = true; };
	const std::map<uint32_t, census_entry> &census() const { return m_census; }
	static const char *syscall_name(uint32_t nr);

	enum class status { running, exited, stopped };

	cgc_linux(cgc_cpu &cpu, cgc_memory &mem);
	~cgc_linux();

	bool start(const config &cfg, std::string &error);
	status run(int cycles);

	status state() const { return m_status; }
	const std::string &stop_reason() const { return m_stop_reason; }
	uint64_t cycles() const { return m_cycles; }
	uint64_t idle_cycles() const { return m_idle_cycles; }
	uint64_t now_ns() const;
	uint64_t syscall_count() const { return m_syscalls; }
	size_t thread_count() const;
	std::string thread_summary() const;

	void fault(const std::string &what);
	// Return addresses into the program's code found on the running thread's stack, newest first: a
	// guess at the call chain for bring-up logs
	std::string guess_backtrace();
	// Words on a stack that look like return addresses into the program
	std::string guess_callers(uint32_t sp, uint32_t lr) const;

	// The files the game has written (its written layer), for a test run: path and bytes
	std::vector<std::pair<std::string, std::vector<uint8_t>>> written_files() const;
	cgc_devices &devices() { return m_devices; }
	// The filesystem the game sees: a title keeps its written layer (FunHouse 2.0's EEPROM files) as NVRAM
	cgc_vfs &vfs() { return m_vfs; }
	// A file of the machine's by the game's path (from its working directory, as the game names it)
	bool read_file(const std::string &path, std::vector<uint8_t> &out) const { return read_whole(guest_absolute(path), out); }
	// From a host function (config::hle): the thread that called it sleeps until then, and finds
	// result in r0 when it wakes - a function that waits on the machine (a display's vertical blank)
	void sleep_caller_until(uint64_t wake_ns, int32_t result = 0) { if (wake_ns > now_ns()) block(wake_ns, false, result); }

private:
	struct file;
	struct sigaction_entry { uint32_t handler = 0, flags = 0, restorer = 0; uint64_t mask = 0; };

	struct thread
	{
		enum class state { runnable, blocked, done };
		uint32_t tid = 0;
		state st = state::runnable;
		cgc_cpu::context ctx{};
		uint32_t tls = 0;
		uint32_t clear_tid = 0;
		uint64_t sigmask = 0;
		uint64_t sig_pending = 0;
		std::vector<std::pair<cgc_cpu::context, uint64_t>> sig_frames;
		std::map<uint32_t, std::vector<uint8_t>> sig_info; // the siginfo of each pending signal that has one
		std::string name;
		uint64_t wake_ns = 0;
		bool retry = false;
		int32_t timeout_result = 0;
		uint32_t futex_addr = 0;
		uint32_t futex_bitset = 0;
		uint64_t poll_deadline = 0;
		int read_wait_fd = -1;
		std::string waiting_in;      // what it blocked in, for the summary
		uint64_t blocked_at_ns = 0;  // when it last blocked, for the summary
		uint64_t cycles = 0;         // CPU time it has had
		uint64_t syscalls = 0;
	};

	enum class block_kind { none, result_later, retry };

	// A POSIX timer (timer_create): it raises its signal at each expiry, as the kernel does
	struct posix_timer
	{
		uint32_t clock = 0, notify = 0, signo = 0, tid = 0, value = 0;
		uint64_t next_ns = 0;       // emulated time of the next expiry, 0 when disarmed
		uint64_t interval_ns = 0;
		uint32_t overrun = 0;
	};

	cgc_cpu &m_cpu;
	cgc_memory &m_mem;
	cgc_devices m_devices;
	cgc_vfs m_vfs;
	// the files whose `data` only leads to their bytes (memory_file::resolve), by guest path
	std::map<std::string, const uint8_t *(*)(const uint8_t *)> m_resolve;
	config m_cfg;
	std::vector<std::vector<uint8_t>> m_generated; // files made at start (/proc, /sys)

	status m_status = status::stopped;
	std::string m_stop_reason;
	uint64_t m_cycles = 0;
	uint64_t m_idle_cycles = 0;
	uint64_t m_wall_base_ns = 0;
	uint64_t m_syscalls = 0;
	uint32_t m_text_lo = 0, m_text_hi = 0; // the program's executable segment
	uint32_t m_main_bias = 0;              // where a position-independent program was loaded
	std::map<uint32_t, census_entry> m_census;

	std::vector<std::unique_ptr<thread>> m_threads;
	thread *m_current = nullptr;
	uint32_t m_next_tid = 101;
	block_kind m_block = block_kind::none;
	bool m_sigreturned = false;

	std::map<int, std::shared_ptr<file>> m_fds;
	std::set<std::string> m_opened_devices; // devices opened so far, to log each once
	std::map<int32_t, posix_timer> m_timers;
	int32_t m_next_timer = 0;
	std::string m_cwd = "/";
	sigaction_entry m_sigactions[65];
	unsigned m_sigill_logged = 0;

	void stop(const std::string &reason);
	void log(const std::string &line) const;
	void on_swi(uint32_t comment);
	// --hook: a function's first instruction becomes a branch to a trampoline (svc, the instruction, back)
	static constexpr uint32_t HOOK_PAGE = 0x1000, HOOK_SVC = 0x8ffe00; // below the program (at 0x8000)
	std::vector<uint32_t> m_hooks;
	void plant_hooks();
	int32_t syscall(uint32_t nr, const uint32_t a[7], bool &handled, std::string &note);

	thread *pick_next();
	void switch_to(thread &t);
	void deliver_signal();
	bool undefined_instruction(uint32_t pc, uint32_t word);
	void wake_due();
	uint64_t next_wake_ns() const;
	void block(uint64_t wake_ns, bool retry, int32_t timeout_result = 0);
	void wake(thread &t, int32_t result);
	int futex_wake(uint32_t addr, uint32_t count, uint32_t bitset);
	// Makes a signal pending on a thread, with its siginfo; a thread blocked where the signal can
	// reach it wakes (a waiting system call is interrupted, or retried after the handler)
	void send_signal(thread &t, uint32_t sig, const std::vector<uint8_t> &info);
	thread *find_thread(uint32_t tid);
	void fire_timers();
	int32_t sys_timer(uint32_t nr, const uint32_t a[7], std::string &note);
	// time64: the timeout is the 64-bit timespec of the *_time64 calls
	int32_t sys_sigtimedwait(const uint32_t a[7], std::string &note, bool time64 = false);
	int32_t sys_clone(const uint32_t a[7], std::string &note);
	void exit_thread(int32_t code, std::string &note);

	// Loads an ELF's PT_LOAD segments at `bias` (0 for the program); `phdr` is where its program
	// headers are in guest memory
	bool load_elf(const std::vector<uint8_t> &elf, uint32_t bias, uint32_t &entry, uint32_t &phdr, uint32_t &phnum,
		uint32_t &image_end, std::string &interp, std::string &error);
	bool build_stack(uint32_t entry, uint32_t phdr, uint32_t phnum, uint32_t interp_base, uint32_t &sp, std::string &error);
	void write_kuser_page();
	void add_generated(const std::string &path, const std::string &text);

	std::string guest_absolute(const std::string &path) const;
	bool read_whole(const std::string &guest, std::vector<uint8_t> &out) const;
	// m_vfs.open(), with a set file's bytes found (m_resolve); false when they cannot be
	bool open_file(const std::string &guest, cgc_vfs::source &src) const;
	int alloc_fd(std::shared_ptr<file> f, int lowest = 0);
	std::shared_ptr<file> get_fd(int fd) const;
	bool readable_now(int fd) const;

	int32_t sys_open(const std::string &path, uint32_t flags, uint32_t mode, std::string &note);
	int32_t sys_read(int fd, uint32_t buf, uint32_t len, std::string &note);
	int32_t sys_write(int fd, uint32_t buf, uint32_t len, std::string &note);
	int32_t sys_ioctl(int fd, uint32_t req, uint32_t arg, std::string &note);
	int32_t sys_stat(const std::string &guest, uint32_t buf, bool follow);
	int32_t sys_fstat(int fd, uint32_t buf);
	int32_t sys_getdents64(int fd, uint32_t buf, uint32_t len, bool old = false);
	int32_t sys_lseek(int fd, int64_t offset, int whence, int64_t &result);
	int32_t sys_mmap(uint32_t addr, uint32_t len, uint32_t prot, uint32_t flags, int fd, uint64_t offset, std::string &note);
	int32_t sys_futex(const uint32_t a[7], std::string &note, bool time64 = false);
	// timeout_ns: -2 takes the call's own timeout argument, -1 waits for ever, else nanoseconds
	int32_t sys_poll(uint32_t nr, const uint32_t a[7], std::string &note, int64_t timeout_ns = -2);
	int32_t sys_statx(const uint32_t a[7], std::string &note);
	int32_t sys_time64(uint32_t nr, const uint32_t a[7], std::string &note);
	int32_t sys_socket(uint32_t nr, const uint32_t a[7], std::string &note);
	// A path relative to a directory fd (or the working directory, AT_FDCWD); false when the fd is not one
	bool dir_relative(int32_t dirfd, const std::string &path, std::string &out) const;
	bool read_timespec(uint32_t addr, bool time64, uint64_t &ns);
	bool write_timespec64(uint32_t addr, uint64_t ns);
	int32_t write_stat64(uint32_t buf, uint32_t mode, uint64_t size, uint64_t inode);
};
