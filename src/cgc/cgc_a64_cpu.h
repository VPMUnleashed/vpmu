// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - the game CPU
//
// Tales of the Arabian Nights (Pedretti's remake) is an AArch64 Linux user-mode program on a Raspberry
// Pi (a Cortex-A72 or A76, ARMv8-A with NEON), which MAME's ARM cores do not cover. dynarmic's A64
// frontend (0BSD) translates it to host code. The guest's memory is cgc_a64_memory's page table; an
// SVC goes to the host (the system-call layer); TPIDR_EL0 (the thread pointer, which user mode writes
// itself) is a word the thread switch saves and restores.
//
// Nothing outside cgc_a64_cpu.cpp sees dynarmic, so the core could be swapped behind this class.

#pragma once

#include "cgc_a64_memory.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

class cgc_a64_cpu
{
public:
	// A guest thread's user-mode state, for switching threads on the one CPU
	struct context
	{
		uint64_t x[31];
		uint64_t sp, pc;
		uint32_t pstate;
		uint32_t fpcr, fpsr;
		std::array<uint64_t, 64> v; // q0-q31, low half first
		uint64_t tpidr;
	};

	explicit cgc_a64_cpu(cgc_a64_memory &mem);
	~cgc_a64_cpu();
	cgc_a64_cpu(const cgc_a64_cpu &) = delete;
	cgc_a64_cpu &operator=(const cgc_a64_cpu &) = delete;

	void save_context(context &ctx) const;
	void load_context(const context &ctx);

	uint64_t reg(int n) const;          // x0-x30
	void set_reg(int n, uint64_t value);
	uint64_t sp() const;
	void set_sp(uint64_t value);
	uint64_t pc() const;
	void set_pc(uint64_t value);
	uint64_t vlow(int n) const;          // the low 64 bits of v0-v31 (d n)
	void set_vlow(int n, uint64_t value); // ... with the high half zero, as a scalar write leaves it
	uint64_t tpidr() const { return m_tpidr; }
	void set_tpidr(uint64_t value) { m_tpidr = value; }

	// Runs up to `cycles` cycles (one instruction each) and returns how many were used
	int run(int cycles);
	// Ends the slice that is running at the next instruction boundary
	void end_slice();
	// Takes `cycles` from the slice that is running, e.g. for a system call that costs time
	void eat(int cycles);
	// The counter CNTVCT_EL0 reads (guest time), set by the scheduler before each slice
	void set_counter(std::function<uint64_t ()> f) { m_counter = std::move(f); }
	static constexpr uint32_t COUNTER_HZ = 54000000; // the BCM2711's generic timer

	// Compiled code from a range whose contents changed must go
	void invalidate(uint64_t addr, uint64_t len);

	// SVC: the immediate, with the PC already past the instruction
	void set_svc(std::function<void (uint32_t)> handler) { m_svc = std::move(handler); }
	// An access to unmapped memory, or an instruction the core cannot run: the machine stops
	void set_fault(std::function<void (const std::string &)> handler) { m_fault = std::move(handler); }
	// Something worth a line in the log that does not stop the machine
	void set_note(std::function<void (const std::string &)> handler) { m_note = std::move(handler); }

private:
	class callbacks;
	friend class callbacks;

	cgc_a64_memory &m_mem;
	std::unique_ptr<callbacks> m_cb;
	struct jit_holder;
	std::unique_ptr<jit_holder> m_jit;
	uint64_t m_tpidr = 0;
	uint64_t m_tpidrro = 0;
	int64_t m_ticks_budget = 0;   // this slice's cycles
	int64_t m_ticks_used = 0;     // of those, the ones run (or eaten) so far
	std::function<void (uint32_t)> m_svc;
	std::function<void (const std::string &)> m_fault;
	std::function<void (const std::string &)> m_note;
	std::function<uint64_t ()> m_counter;

	void fault(const std::string &what);
};
