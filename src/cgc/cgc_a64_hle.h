// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - the libraries the host provides to a 64-bit game
//
// The game and its plain libraries (glibc, libm, libdrm, ...) are the machine's and run on the
// emulated CPU, but some stand for something outside the program - SDL for the sound server, the
// Scorbit SDK for an online service - and the host provides those. For each it builds a small
// AArch64 shared library at start-up that exports the functions the game imports from it, under the
// library's name. Each function is a stub that traps to its host function, which may call back into
// the game (SDL's audio callback):
//
//     stp  x29, x30, [sp, #-16]!
//     mov  x29, sp
//     svc  #(HLE_BASE + function)   the host function: done (x16 = 0, result in x0 / v0), or a call
//   loop:                           to make (x16 = the guest function, x0-x7 its arguments)
//     cbz  x16, done
//     blr  x16
//     svc  #HLE_CONT                the call returned (x0): the host continues where it was
//     b    loop
//   done:
//     ldp  x29, x30, [sp], #16
//     ret
//
// x16 is the procedure-call scratch register, free to use between a call and its callee. The host
// keeps a stack of continuations per guest thread, so the calls nest.
//
// A host function reads its arguments as AAPCS64 passes them: integers and pointers in x0-x7,
// floats in v0-v7 (each kind counted on its own), the rest on the stack in 8-byte slots above the
// stub's 16-byte frame. cgc_hle is the same for the 32-bit games.
//
// A function listed with no host function returns 0 and is logged once.

#pragma once

#include "cgc_a64_cpu.h"
#include "cgc_a64_memory.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

class cgc_a64_hle
{
public:
	static constexpr uint32_t HLE_BASE = 0x1000;     // SVC immediates from here are library calls
	static constexpr uint32_t HLE_CONT = 0xfff0;     // a guest function the host called has returned
	static constexpr uint32_t HLE_LIMIT = 0xfff0;
	static constexpr uint64_t STUB_FRAME = 16;       // what a stub pushes before it traps
	static bool is_hle(uint32_t imm) { return imm >= HLE_BASE && imm <= HLE_CONT; }

	// A symbol a library exports: its name, version ("" when none), whether it is data (its size), and
	// its address in the library
	struct export_symbol { std::string name; std::string version; bool object = false; uint64_t size = 0; uint64_t value = 0; };
	// The exports of an ELF64 shared object, from its section headers
	static std::vector<export_symbol> exports_of(const std::vector<uint8_t> &elf);

	// One library the host provides: where the guest finds it, and its bytes
	struct library
	{
		std::string soname;
		std::string path;
		std::vector<uint8_t> image;
		uint64_t base = 0; // where the dynamic linker mapped it, once it has
	};

	class call;
	using continuation = std::function<void (call &)>;

	// What a host function sees of the call
	class call
	{
	public:
		call(cgc_a64_cpu &cpu, cgc_a64_memory &mem, cgc_a64_hle &hle, uint64_t now_ns, uint32_t tid)
			: m_cpu(cpu), m_mem(mem), m_hle(hle), m_now(now_ns), m_tid(tid) {}
		uint64_t x(int i) const;              // the i-th integer register argument x0-x7
		uint64_t stack(int slot) const;       // the i-th 8-byte stack argument slot
		float vf(int i) const;                // the i-th float register argument (low 32 bits of v i)
		uint64_t arg(int i) const { return i < 8 ? x(i) : stack(i - 8); } // an all-integer signature
		uint64_t lr() const { return m_cpu.reg(30); } // where the caller returns to
		void ret(uint64_t v) { m_cpu.set_reg(0, v); }
		void retf(float v);
		uint64_t result() const { return m_cpu.reg(0); } // in a continuation: what the guest function returned
		uint64_t now_ns() const { return m_now; }
		uint32_t tid() const { return m_tid; }
		cgc_a64_memory &mem() const { return m_mem; }
		cgc_a64_hle &hle() const { return m_hle; }
		std::string str(int i) const;         // the i-th integer argument as a guest string
		// A guest pointer as a host pointer (guest memory is one host block); null for 0
		void *ptr(uint64_t addr) const;
		// Calls a guest function with up to eight integer arguments; `then` runs when it returns
		void call_guest(uint64_t fn, const std::vector<uint64_t> &args, continuation then);
		bool calling() const { return m_calling; }
		// Makes the calling thread wait until `ns` of emulated time: with `retry` the function (or
		// the continuation) runs again then, otherwise the result it set now stands
		void wait_until(uint64_t ns, bool retry) { m_wait_ns = ns; m_retry = retry; }
		uint64_t wait_ns() const { return m_wait_ns; }
		bool retry() const { return m_retry; }
	private:
		cgc_a64_cpu &m_cpu;
		cgc_a64_memory &m_mem;
		cgc_a64_hle &m_hle;
		uint64_t m_now;
		uint32_t m_tid;
		uint64_t m_wait_ns = 0;
		bool m_retry = false;
		bool m_calling = false;
	};
	using handler = std::function<void (call &)>;

	// A library the host stands in for: its name, the guest path the dynamic linker finds it at, and the
	// functions it exports (an empty handler: returns 0)
	struct stand_in
	{
		std::string soname, path;
		std::vector<std::pair<std::string, handler>> functions;
	};

	struct config
	{
		bool trace = false;
		std::function<void (const std::string &)> log;
		std::vector<stand_in> stand_ins;
		// One of the machine's files, whole (guest_function() reads a library's symbols from it)
		std::function<bool (const std::string &path, std::vector<uint8_t> &out)> read_file;
	};

	cgc_a64_hle(cgc_a64_cpu &cpu, cgc_a64_memory &mem);

	void start(const config &cfg);
	std::vector<library> &libraries() { return m_libs; }
	// A file the dynamic linker (or anyone) mapped from its start
	void mapped(const std::string &guest_path, uint64_t base);
	bool dispatch(uint32_t imm, call &c, std::string &note);
	// Where a stand-in's function is, for the game to call (0 until its library is mapped)
	uint64_t address_of(const std::string &name) const;
	// A function of one of the machine's own libraries, by the library's guest path (0 until it is mapped)
	uint64_t guest_function(const std::string &path, const std::string &name);
	std::string name_of(uint32_t imm) const;

	// Guest memory for what the host functions hand the program: zeroed, never freed
	uint64_t alloc(uint64_t size, uint64_t align = 16);
	uint64_t alloc_string(const std::string &s);

	void log(const std::string &line) const { if (m_cfg.log) m_cfg.log(line); }
	const config &cfg() const { return m_cfg; }

private:
	struct function
	{
		std::string name;
		size_t library = 0;
		uint64_t offset = 0;
		handler fn;
		uint64_t calls = 0;
	};
	cgc_a64_cpu &m_cpu;
	cgc_a64_memory &m_mem;
	config m_cfg;
	std::vector<library> m_libs;
	std::vector<function> m_funcs;
	std::map<std::string, size_t> m_by_name;
	std::map<uint32_t, std::vector<continuation>> m_conts;
	uint64_t m_heap = 0, m_heap_left = 0;
	std::map<std::string, uint64_t> m_loaded;                          // guest path -> where it was mapped
	std::map<std::string, std::vector<export_symbol>> m_exports;       // guest path -> its functions

	static std::vector<uint8_t> build_library(const std::string &soname, const std::vector<export_symbol> &symbols,
		const std::vector<uint32_t> &imms, std::vector<uint64_t> &offsets);
	friend class call;
};
