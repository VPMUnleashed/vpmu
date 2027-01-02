// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - Linux, emulated at the system-call level
//
// The same model as Spike 1's (src/spike1/spike1_linux.h), for a dynamically linked ARMv7
// program: the kernel's part of starting it - the program's segments, the board's own dynamic
// linker (the program's PT_INTERP) beside it, the initial stack with argv/envp/auxv - is done
// here, and the dynamic linker does the rest with the board's libraries through ordinary system
// calls (open, mmap, mprotect). The libraries the host provides in place of the board's hardware
// libraries (spike2_hle.h) sit in the filesystem under the board's names; a call into one comes
// back here as an SVC and goes to its host function.
//
// Threads share the one emulated CPU in quanta, as on Spike 1; when every thread is blocked, time
// skips ahead to the next wake-up. Time is emulated time: CPU cycles at the configured clock.
//
// Bring-up stage: a system call that is not implemented yet stops the process with a message.

#pragma once

#include "spike2_cpu.h"
#include "spike2_devices.h"
#include "spike2_hle.h"
#include "spike2_memory.h"
#include "../spike1/spike1_vfs.h"

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <memory>
#include <string>
#include <vector>

class spike2_linux
{
public:
	// with `resolve`, `data` only leads to the bytes, found when the game opens the file
	struct memory_file { std::string path; const uint8_t *data = nullptr; size_t size = 0; const uint8_t *(*resolve)(const uint8_t *) = nullptr; };
	struct config
	{
		// The machine's files, never written: a host directory holding the extracted root
		// filesystem with the title's folder under /games, and/or files in memory by guest path
		std::string root;
		std::vector<memory_file> files;
		std::string executable;  // guest path of the game program, e.g. /games/<name>/game
		// The game's program when `executable` is another one that runs before it - one that chooses the
		// code, which reads the flippers and START through the game's boards: the boards are this program's,
		// from its tables (guest path; empty: the executable's)
		std::string tables_program;
		std::vector<uint8_t> nvram;
		std::vector<std::string> environment;
		uint32_t clock_hz = 1000000000; // a Cortex-A9 at 1 GHz, one instruction a cycle
		bool trace = false;      // log every system call, not only the noteworthy ones
		bool trace_hle = false;  // log every call into a host-provided library
		std::string backtrace_device; // log the likely callers of each write to this device (bring-up)
		std::vector<uint32_t> hooks;  // functions to log each call of: r0-r3 and the likely callers (bring-up)
		// Tests only: called at each hooked call, before the function runs (it may change guest memory)
		std::function<void (uint32_t at, spike2_memory &mem)> on_hook;
		std::vector<std::pair<uint32_t, uint32_t>> pokes; // words of the program to change once it is loaded (bring-up)
		uint32_t balls = 0;            // balls in the trough at power-on (0: the model's default)
		unsigned video_ahead = 0;      // pictures of a clip decoded ahead (spike2_hle::config)
		bool optional_boards = false;  // the boards the title marks optional answer too
		bool lvds_panel = false;       // a second LCD on the LVDS port (James Bond 60th's): its backlight under /sys
		uint32_t fitted_boards = 0;    // the optional boards this model has (bit n: node n)
		std::string cabinet_model;     // the model a blank cabinet record names (spike2_devices::config)
		std::vector<std::pair<std::string, uint16_t>> coil_numbers; // the manual's coil numbers by name, for a program with none (spike2_devices::config)
		// Tests only: the guest's wall clock at power-on, ns since 1970 UTC (0: the host's). The RTC
		// and gettimeofday start from it. parse_utc() reads one.
		uint64_t wall_start_ns = 0;
		std::function<void (const std::string &)> log;
		spike2_hle::display_config display; // the LCD
	};

	enum class status { running, exited, stopped };

	spike2_linux(spike2_cpu &cpu, spike2_memory &mem);
	~spike2_linux();

	bool start(const config &cfg, std::string &error);
	// "YYYY-MM-DD", "YYYY-MM-DDTHH:MM" or "YYYY-MM-DDTHH:MM:SS", taken as UTC, to ns since 1970
	static bool parse_utc(const std::string &text, uint64_t &ns);
	status run(int cycles);

	status state() const { return m_status; }
	const std::string &stop_reason() const { return m_stop_reason; }
	uint64_t cycles() const { return m_cycles; }
	uint64_t idle_cycles() const { return m_idle_cycles; }
	uint64_t now_ns() const;
	uint64_t syscall_count() const { return m_syscalls; }
	uint64_t hle_count() const { return m_hle_calls; }
	size_t thread_count() const;
	size_t thread_total() const { return m_next_tid - 100; } // started, the main one and ended ones too
	std::string thread_summary() const;

	void fault(const std::string &what);
	// Return addresses into the program's code found on the running thread's stack, newest first: a
	// guess at the call chain for bring-up logs
	std::string guess_backtrace();
	// Words on a stack that look like return addresses into the program
	std::string guess_callers(uint32_t sp, uint32_t lr) const;

	std::vector<uint8_t> nvram() const;
	// The files the game has written (its written layer), for the harness: path and bytes
	std::vector<std::pair<std::string, std::vector<uint8_t>>> written_files() const;
	spike2_devices &devices() { return m_devices; }
	// Switches the machine off as the mains would: the power distribution board's power-fail input
	// goes up, the game sees it (SIGPWR) and commits what it keeps in memory to its NVRAM files. Runs
	// until it has synced them, for at most max_ns of emulated time; true when it did
	bool power_down(uint64_t max_ns, int slice_cycles);
	spike2_hle &hle() { return m_hle; }

private:
	struct file;
	struct sigaction_entry { uint32_t handler = 0, flags = 0, restorer = 0; uint64_t mask = 0; };

	struct thread
	{
		enum class state { runnable, blocked, done };
		uint32_t tid = 0;
		state st = state::runnable;
		spike2_cpu::context ctx{};
		uint32_t tls = 0;
		uint32_t clear_tid = 0;
		uint64_t sigmask = 0;
		uint64_t sig_pending = 0;
		std::vector<std::pair<spike2_cpu::context, uint64_t>> sig_frames;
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
		bool hle_wait = false;       // the wait is a host function's (spike2_hle::call::wait_until)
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

	spike2_cpu &m_cpu;
	spike2_memory &m_mem;
	spike2_devices m_devices;
	spike2_hle m_hle;
	std::unique_ptr<spike2_memory> m_tables_mem; // config::tables_program's segments, where its tables are read
	spike1_vfs m_vfs;
	// the files whose `data` only leads to their bytes (memory_file::resolve), by guest path
	std::map<std::string, const uint8_t *(*)(const uint8_t *)> m_resolve;
	config m_cfg;
	std::vector<std::vector<uint8_t>> m_generated; // files made at start (/proc, the host's libraries)

	status m_status = status::stopped;
	std::string m_stop_reason;
	uint64_t m_cycles = 0;
	uint64_t m_idle_cycles = 0;
	uint64_t m_wall_base_ns = 0;
	uint64_t m_syscalls = 0;
	uint64_t m_hle_calls = 0;
	uint32_t m_syncs = 0;
	uint64_t m_nv_written_ns = 0; // the last write, rename, removal or truncation under /data (the game's NVRAM)
	void nv_activity(const std::string &guest) { if (guest.rfind("/data/", 0) == 0) m_nv_written_ns = now_ns(); }
	size_t m_power_fail = SIZE_MAX; // the generated in_power_input, in m_generated
	uint32_t m_text_lo = 0, m_text_hi = 0; // the program's executable segment
	uint32_t m_data_lo = 0, m_data_hi = 0; // its writable one

	std::vector<std::unique_ptr<thread>> m_threads;
	thread *m_current = nullptr;
	uint32_t m_next_tid = 101;
	block_kind m_block = block_kind::none;
	bool m_sigreturned = false;

	std::map<int, std::shared_ptr<file>> m_fds;
	std::set<std::string> m_opened_devices; // devices opened so far, to log each once
	std::map<int32_t, posix_timer> m_timers;
	// POSIX shared memory: where each file under /dev/shm was first mapped, so a later mapping is that memory
	std::map<std::shared_ptr<std::vector<uint8_t>>, uint32_t> m_shm_views;
	int32_t m_next_timer = 0;
	std::string m_cwd = "/";
	sigaction_entry m_sigactions[65];

	void stop(const std::string &reason);
	void log(const std::string &line) const;
	// The end of what the program wrote on its console, and when: the dynamic linker and the C library say there why
	// they end a program, so a stop logs it (last_words) whether the whole log is on or not
	std::string m_console_tail;
	uint64_t m_console_ns = 0;
	void last_words() const;
	void on_swi(uint32_t comment);
	void on_hle(uint32_t comment);
	// --hook: a function's first instruction becomes a branch to a trampoline (svc, the instruction, back)
	static constexpr uint32_t HOOK_PAGE = 0x1000, HOOK_SVC = 0x8ffe00; // below the program (at 0x8000)
	std::vector<uint32_t> m_hooks;
	void plant_hooks();
	bool plant_hook(uint32_t at);
	int32_t syscall(uint32_t nr, const uint32_t a[7], bool &handled, std::string &note);

	thread *pick_next();
	void switch_to(thread &t);
	void deliver_signal();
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
	int32_t sys_sigtimedwait(const uint32_t a[7], std::string &note);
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
	bool open_file(const std::string &guest, spike1_vfs::source &src) const;
	bool set_nvram(const std::vector<uint8_t> &block);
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
	int32_t sys_futex(const uint32_t a[7], std::string &note);
	int32_t sys_poll(uint32_t nr, const uint32_t a[7], std::string &note);
	int32_t write_stat64(uint32_t buf, uint32_t mode, uint64_t size, uint64_t inode);
};
