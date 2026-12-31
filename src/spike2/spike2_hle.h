// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - the libraries the host provides in place of the board's own
//
// The game program is dynamically linked. Its C library, C++ runtime and the other plain
// libraries are the board's own and run on the emulated CPU, but the ones that drive hardware -
// EGL and OpenGL ES (the Vivante GPU), gstreamer (the VPU's video decoder), ALSA (the sound card)
// and the glib/gobject they sit on - are provided by the host instead. For each, the host builds
// a small ARM shared library at start-up: the functions the program imports from it (with their
// symbol versions, so the board's dynamic linker accepts it). Each function is a stub that traps
// to its host function and lets the host call back into the game, as gstreamer and glib must
// (a frame for a sink's handoff signal, a message for a bus watch):
//
//     push {r4-r6, lr}
//     svc  #(HLE_BASE + function index)  the host function: done (r12 = 0, result in r0), or a call
//   loop:                                 to make (r12 = the guest function, r0-r3 its arguments)
//     cmp  r12, #0
//     beq  done
//     blx  r12
//     svc  #HLE_CONT                      the call returned (r0): the host continues where it was
//     b    loop
//   done:
//     pop  {r4-r6, pc}
//
// The host keeps a stack of continuations per guest thread, so the calls nest. A thread the host
// needs for itself (gstreamer's streaming thread, the main loop) is the game's own pthread,
// started through the program's PLT so the C library sets it up, running a worker routine in the
// stub library that asks the host what to call next (HLE_WORKER).
//
// A host function reads its arguments as the ARM procedure call standard passes them: r0-r3, then
// the stack (above the stub's 16 bytes); floats and doubles in s0-s15 / d0-d7 (hard-float ABI).
//
// Bring-up stage: a function with no host implementation returns 0 and is logged once.

#pragma once

#include "spike2_cpu.h"
#include "spike2_memory.h"

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <span>
#include <string>
#include <vector>

class spike2_hle
{
public:
	static constexpr uint32_t HLE_BASE = 0x800000;    // SVC comments from here are library calls
	static constexpr uint32_t HLE_CONT = 0x8ffff0;    // a guest function the host called has returned
	static constexpr uint32_t HLE_WORKER = 0x8ffff1;  // a worker thread asks for its next call
	static constexpr uint32_t HLE_LIMIT = 0x900000;   // (the old system-call ABI starts at 0x900000)
	static constexpr uint32_t STUB_FRAME = 16;        // what a stub pushes before it traps
	static bool is_hle(uint32_t comment) { return comment >= HLE_BASE && comment < HLE_LIMIT; }

	// A symbol the program imports, with the version it asks for ("" when none)
	struct import { std::string name; std::string version; };
	// The program's undefined dynamic symbols, from its section headers
	static std::vector<import> imports_of(const std::vector<uint8_t> &elf);

	// One library the host provides: where the guest finds it, and its bytes
	struct library
	{
		std::string soname;
		std::vector<std::string> paths;  // guest paths it answers to
		std::vector<uint8_t> image;
		uint32_t base = 0;                // where the dynamic linker mapped it, once it has
		uint32_t worker_offset = 0;       // the worker routine in it
	};

	class call;
	// What a host function does once a guest function it called has returned (its result in r0)
	using continuation = std::function<void (call &)>;

	// What a host function sees of the call
	class call
	{
	public:
		call(spike2_cpu &cpu, spike2_memory &mem, spike2_hle &hle, uint64_t now_ns, uint32_t tid)
			: m_cpu(cpu), m_mem(mem), m_hle(hle), m_now(now_ns), m_tid(tid) {}
		uint32_t arg(int i) const;       // the i-th 32-bit argument word: r0-r3, then the stack
		uint32_t stack32(uint32_t offset) const;  // the stack arguments, by their byte offset
		uint64_t stack64(uint32_t offset) const;
		float farg(int i) const;         // the i-th float argument: s0-s15
		double darg(int i) const;        // the i-th double argument: d0-d7
		void ret(uint32_t v) { m_cpu.set_reg(0, v); }
		void ret64(uint64_t v) { m_cpu.set_reg(0, uint32_t(v)); m_cpu.set_reg(1, uint32_t(v >> 32)); }
		void retf(float v);
		uint32_t result() const { return m_cpu.reg(0); } // in a continuation: what the guest function returned
		uint64_t now_ns() const { return m_now; }
		uint32_t tid() const { return m_tid; }
		spike2_memory &mem() const { return m_mem; }
		spike2_hle &hle() const { return m_hle; }
		std::string str(int i) const;    // the i-th argument as a guest string

		// Calls a guest function with up to four word arguments; `then` runs when it returns
		void call_guest(uint32_t fn, const std::vector<uint32_t> &args, continuation then);
		// For a worker: the call to make next (the worker asks again once it returns)
		void worker_call(uint32_t fn, const std::vector<uint32_t> &args);
		bool calling() const { return m_calling; }

		// Makes the calling thread wait until `ns` of emulated time: with `retry` the function (or
		// the continuation, or the worker's question) runs again then, otherwise the result it set
		// now stands
		void wait_until(uint64_t ns, bool retry) { m_wait_ns = ns; m_retry = retry; }
		uint64_t wait_ns() const { return m_wait_ns; }
		bool retry() const { return m_retry; }

	private:
		spike2_cpu &m_cpu;
		spike2_memory &m_mem;
		spike2_hle &m_hle;
		uint64_t m_now;
		uint32_t m_tid;
		uint64_t m_wait_ns = 0;
		bool m_retry = false;
		bool m_calling = false;
		void set_call(uint32_t fn, const std::vector<uint32_t> &args);
	};
	using handler = std::function<void (call &)>;

	// The LCD: what the game draws, when the host draws it (spike2_hle_gl.cpp)
	struct display_config
	{
		std::string gl_dir;   // a directory with ANGLE's libEGL and libGLESv2; empty: nothing is drawn
		uint32_t width = 1360, height = 768; // the LCD (James Bond 60th's: 800x480)
		// Asked at each frame the game shows (its number, from 1): whether the host wants its pixels
		std::function<bool (uint64_t frame, uint64_t now_ns)> want_frame;
		// The frame: RGBA, top row first (b,g,r,x bytes with bgra: little endian 0x00RRGGBB words, the fourth byte unused)
		std::function<void (const uint8_t *rgba, uint32_t width, uint32_t height, uint64_t frame, uint64_t now_ns)> on_frame;
		// The board's other display (Vivante display index 2, /dev/fb2: Star Wars' playfield mini LCD),
		// which a title draws with its own window surface; its frames, every one the game shows
		uint32_t second_width = 480, second_height = 272;
		std::function<void (const uint8_t *rgba, uint32_t width, uint32_t height, uint64_t frame, uint64_t now_ns)> on_second_frame;
		// Optional primary LCD storage owned by the embedding machine. It must
		// remain writable and at a stable address until emulation stops.
		std::span<uint8_t> lcd_storage;
		// Frames as b,g,r,x bytes (what a 32-bit PinMAME screen holds) rather than r,g,b,a: read back so when
		// the host GL can (GL_EXT_read_format_bgra), else red and blue swapped while the rows are flipped
		bool bgra = false;
	};

	struct config
	{
		bool trace = false; // log every call, not only the first of each unimplemented one
		std::function<void (const std::string &)> log;
		uint32_t display_width = 1360, display_height = 768;
		display_config display;
		// A file of the machine's, by guest path (relative to the program's working directory): its bytes
		std::function<bool (const std::string &path, std::vector<uint8_t> &out)> read_file;
		// ... or where they lie, when they stay there while the machine runs (a set file, mapped, which
		// the operating system reads as it is touched); false for a file that is not so
		std::function<bool (const std::string &path, const uint8_t *&data, size_t &size)> map_file;
		// Pictures of a clip decoded ahead on a thread of its own (spike2_clip::set_ahead()); 0: none
		unsigned video_ahead = 0;
		// Ends the wait of a thread waiting in a host function (wait_until with retry), so it looks again now
		std::function<void (uint32_t tid)> wake;
	};

	spike2_hle(spike2_cpu &cpu, spike2_memory &mem);
	~spike2_hle();

	// Builds the libraries for the program's imports
	void start(const config &cfg, const std::vector<uint8_t> &program);
	std::vector<library> &libraries() { return m_libs; }
	// The dynamic linker mapped one of the libraries at `base`
	void mapped(const std::string &guest_path, uint32_t base);
	// Runs the host function behind an SVC from one of the libraries; returns false if there is none
	bool dispatch(uint32_t comment, call &c, std::string &note);
	// Guest address of a function the host provides (eglGetProcAddress), 0 when unknown or unmapped
	uint32_t address_of(const std::string &name) const;
	std::string name_of(uint32_t comment) const;
	// The program's PLT entry for a function it imports (pthread_create, say): calling it calls the
	// function, as the program itself does. 0 when it does not import it
	uint32_t plt(const std::string &name) const;

	// A worker: a guest thread that asks `next` what to call, again and again (see call::worker_call;
	// no call made and no wait: the thread ends). The id goes to the worker routine as its argument
	uint32_t add_worker(std::function<void (call &)> next);
	uint32_t worker_entry() const;

	// Guest memory for what the host functions hand the program (strings, objects): zeroed, never freed
	uint32_t alloc(uint32_t size, uint32_t align = 8);
	uint32_t alloc_string(const std::string &s);

	// Sound: what the game played on its two cards (the SGTL5000s, "main" and "center"), mixed to
	// 16-bit stereo at the main card's rate - up to `frames` frames into dst, interleaved left/right;
	// returns how many (spike2_hle_libs.cpp)
	size_t audio_take(int16_t *dst, size_t frames);
	uint32_t audio_rate() const;

	void log(const std::string &line) const { if (m_cfg.log) m_cfg.log(line); }
	void wake(uint32_t tid) const { if (m_cfg.wake) m_cfg.wake(tid); }
	const config &cfg() const { return m_cfg; }

private:
	struct function
	{
		std::string name;
		size_t library = 0;
		uint32_t offset = 0;   // of its stub in the library
		handler fn;
		uint64_t calls = 0;
	};

	spike2_cpu &m_cpu;
	spike2_memory &m_mem;
	config m_cfg;
	std::vector<library> m_libs;
	std::vector<function> m_funcs;
	std::map<std::string, size_t> m_by_name;
	std::map<std::string, handler> m_handlers;
	std::map<std::string, uint32_t> m_plt;
	std::map<uint32_t, std::vector<continuation>> m_conts;   // per guest thread
	std::vector<std::function<void (call &)>> m_workers;
	uint32_t m_heap = 0, m_heap_left = 0;

	void register_handlers();
	void add_handler(const std::string &name, handler fn) { m_handlers[name] = std::move(fn); }
	static std::string library_for(const std::string &symbol);
	static std::vector<uint8_t> build_library(const std::string &soname, const std::vector<std::pair<std::string, std::string>> &symbols,
		const std::vector<uint32_t> &comments, std::vector<uint32_t> &offsets, uint32_t &worker_offset);
	void read_plt(const std::vector<uint8_t> &elf);

	friend class call;
	friend void spike2_hle_register_egl(spike2_hle &);
	friend bool spike2_hle_register_gl(spike2_hle &);
	friend void spike2_hle_register_gst(spike2_hle &);
	friend void spike2_hle_register_alsa(spike2_hle &);
};

// What the clip pipelines hold on the host, for the log's heartbeat
std::string spike2_hle_gst_counters();
// The host's time the machine's thread has spent getting the clips' pictures, since the library was loaded
uint64_t spike2_hle_gst_picture_ns();

// Lets go of the clip pipelines `hle` registered (their clips and decoders), when it goes with the
// machine: a decoder must not outlive the game's stop - Windows' is gone with its threads at the
// library's unload, and releasing it then waits for them forever
void spike2_hle_release_gst(const spike2_hle &hle);
void spike2_hle_release_gl(const spike2_hle &hle);
