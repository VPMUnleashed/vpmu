// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - the game CPU
//
// The game is an ARMv7-A Linux user-mode program (a BeagleBone Black's Cortex-A8: Thumb-2,
// VFPv3, NEON, the hard-float ABI), which MAME's ARM cores do not cover. dynarmic (ext/dynarmic, 0BSD)
// translates it to host code. The guest's memory is cgc_memory's page table; an SVC goes to
// the host's system-call layer (cgc_linux.h); a page registered as memory-mapped I/O (the
// BeagleBone's GPIO banks) goes to a handler instead of memory;
// the TLS register (CP15 c13 TPIDRURO) is a word the thread switch keeps current.
//
// Nothing outside cgc_cpu.cpp sees dynarmic, so the core could be swapped behind this class.

#pragma once

#include "cgc_memory.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class cgc_cpu
{
public:
	// A guest thread's user-mode state, for switching threads on the one CPU
	struct context
	{
		uint32_t r[16];
		uint32_t cpsr;
		uint32_t ext[64];   // VFP/NEON: s0-s63 (d0-d31)
		uint32_t fpscr;
	};

	// armv8: the ARMv8-A AArch32 instruction set (a Pi 4's Cortex-A72), else ARMv7-A (the BeagleBone's)
	explicit cgc_cpu(cgc_memory &mem, bool armv8 = false);
	~cgc_cpu();
	cgc_cpu(const cgc_cpu &) = delete;
	cgc_cpu &operator=(const cgc_cpu &) = delete;

	void save_context(context &ctx) const;
	void load_context(const context &ctx);

	uint32_t reg(int n) const;
	void set_reg(int n, uint32_t value);
	uint32_t ext(int n) const;            // s0-s63
	void set_ext(int n, uint32_t value);
	uint32_t pc() const { return reg(15); }
	bool thumb() const;

	// Runs up to `cycles` cycles (one instruction each) and returns how many were used
	int run(int cycles);
	// Ends the slice that is running at the next instruction boundary
	void end_slice();
	// Takes `cycles` from the slice that is running, e.g. for a system call that costs time
	void eat(int cycles);

	// The value TPIDRURO reads (the thread pointer), switched with the thread
	void set_tls(uint32_t value) { m_tls = value; }
	uint32_t tls() const { return m_tls; }

	// Compiled code from a range whose contents changed must go
	void invalidate(uint32_t addr, uint32_t len);

	// SVC: the comment field, with the PC already past the instruction
	void set_swi(std::function<void (uint32_t)> handler) { m_swi = std::move(handler); }
	// An access to unmapped memory, or an instruction the core cannot run: the machine stops
	void set_fault(std::function<void (const std::string &)> handler) { m_fault = std::move(handler); }
	// An undefined instruction (pc, its word), first: true when the handler took it - as a signal the
	// program catches, its registers set for that - else it is a fault
	void set_undefined(std::function<bool (uint32_t, uint32_t)> handler) { m_undefined = std::move(handler); }
	// Something worth a line in the log that does not stop the machine
	void set_note(std::function<void (const std::string &)> handler) { m_note = std::move(handler); }

	// PF: memory-mapped I/O. A page added here leaves the page table, so every access to it comes
	// to the handler (addr, size, write, value); the handler returns false to fall back to memory
	using mmio_handler = std::function<bool (uint32_t, uint32_t, bool, uint32_t &)>;
	void set_mmio(mmio_handler handler) { m_mmio = std::move(handler); }
	void add_mmio_page(uint32_t addr);

private:
	mmio_handler m_mmio;
	std::vector<bool> m_mmio_pages; // by page number (empty until the first)
	bool mmio_page(uint32_t addr) const { return !m_mmio_pages.empty() && m_mmio_pages[addr >> cgc_memory::PAGE_BITS]; }
	class callbacks;
	class cp15;
	friend class callbacks;
	friend class cp15;

	cgc_memory &m_mem;
	std::unique_ptr<callbacks> m_cb;
	std::shared_ptr<cp15> m_cp15;
	struct jit_holder;
	std::unique_ptr<jit_holder> m_jit;
	uint32_t m_tls = 0;
	int64_t m_ticks_budget = 0;   // this slice's cycles
	int64_t m_ticks_used = 0;     // of those, the ones run (or eaten) so far
	std::function<void (uint32_t)> m_swi;
	std::function<void (const std::string &)> m_fault;
	std::function<bool (uint32_t, uint32_t)> m_undefined;
	std::function<void (const std::string &)> m_note;

	void fault(const std::string &what);
};
