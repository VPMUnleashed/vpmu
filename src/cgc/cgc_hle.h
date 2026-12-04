// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - functions the host provides to the game program
//
// A title can put host code where the program would call into one of its libraries: the host builds
// a small ARM shared library at start (an ET_DYN with a SysV hash table, its dynamic symbols and one
// stub a function), which the guest's dynamic linker loads like any other - FunHouse 2.0 preloads
// it (LD_PRELOAD), so its SDL2 renderer calls reach the host instead of SDL's OpenGL ES renderer
// (cgc_fh2_video.cpp). Each stub traps to its host function and returns its result:
//
//     svc  #(BASE + function index)
//     bx   lr
//
// so a host function reads its arguments as the ARM procedure call standard passes them (r0-r3,
// then the stack; floats and doubles in s0-s15 / d0-d7, hard-float) and sets r0. It cannot call
// back into the guest; the functions a title provides this way never need to. Pattern: Spike 2's
// src/spike2/spike2_hle.cpp, which also lets the host call the guest.

#pragma once

#include "cgc_cpu.h"
#include "cgc_memory.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

class cgc_hle
{
public:
	// SVC comments from here are host functions (cgc_linux's --hook trampolines start at 0x8ffe00, the
	// old system-call ABI at 0x900000)
	static constexpr uint32_t BASE = 0x800000, LIMIT = 0x8ffe00;

	// What a host function sees of the call
	class call
	{
	public:
		call(cgc_cpu &cpu, cgc_memory &mem) : m_cpu(cpu), m_mem(mem) {}
		uint32_t arg(int i) const;  // the i-th 32-bit argument word: r0-r3, then the stack
		double darg(int i) const;   // the i-th double argument: d0-d7
		std::string str(int i) const;
		void ret(uint32_t v) { m_cpu.set_reg(0, v); }
		cgc_memory &mem() const { return m_mem; }
	private:
		cgc_cpu &m_cpu;
		cgc_memory &m_mem;
	};
	using handler = std::function<void (call &)>;

	// A function of the library: its name and what the host does when the guest calls it
	void add(const std::string &name, handler h);
	// The library, built from the functions added: its bytes, which the guest maps as it would a file
	std::vector<uint8_t> build(const std::string &soname) const;
	// A trap from a stub: false when the comment is not one of this library's
	bool dispatch(uint32_t comment, cgc_cpu &cpu, cgc_memory &mem);
	// Calls so far, by function
	const std::vector<uint64_t> &counts() const { return m_counts; }
	const std::string &name(size_t i) const { return m_names[i]; }
	size_t size() const { return m_names.size(); }

private:
	std::vector<std::string> m_names;
	std::vector<handler> m_handlers;
	std::vector<uint64_t> m_counts;
};
