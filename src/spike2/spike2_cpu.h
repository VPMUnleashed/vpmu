// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - the game CPU
//
// Spike 2 runs its game as an ARMv7-A Linux user-mode program (Cortex-A9 class: Thumb-2, VFPv3,
// NEON, the hard-float ABI), which MAME's ARM cores do not cover. dynarmic (ext/dynarmic, 0BSD)
// translates it to host code. The guest's memory is spike2_memory's page table; an SVC goes to
// the host (the system-call layer, or a library function the host provides - see spike2_hle.h);
// the TLS register (CP15 c13 TPIDRURO) is a word the thread switch keeps current.
//
// Nothing outside spike2_cpu.cpp sees dynarmic, so the core could be swapped behind this class.

#pragma once

#include "spike2_memory.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class spike2_cpu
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

	explicit spike2_cpu(spike2_memory &mem);
	~spike2_cpu();
	spike2_cpu(const spike2_cpu &) = delete;
	spike2_cpu &operator=(const spike2_cpu &) = delete;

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

	// Translating ahead. A game runs code for the first time all through play - at Start, at each new mode - and
	// translating it then stalls the machine (D&D: about a second at Start). So the blocks translated are remembered
	// from run to run: where each starts, with the processor mode bits the translation depends on, its length and a
	// checksum of both and its code - no code. set_blocks() gives the list kept from earlier runs, before the machine
	// starts, and returns how many blocks it took (none from a list for another build); warm() spends up to budget_us
	// translating listed blocks whose code is in memory and still has that checksum (guest_ms, the machine's clock,
	// spaces the passes over the list) and returns how many it translated; warm_settled() says the passes that can
	// translate most of the list are over; blocks() is the list to keep for the next run (empty: none). x64 hosts
	// only; on by default on Windows, VPMU_JITWARM=0 turns it off there and VPMU_JITWARM=1 on elsewhere.
	size_t set_blocks(const uint8_t *data, size_t size);
	bool warm_settled() const;
	std::vector<uint8_t> blocks() const;
	int warm(int budget_us, uint64_t guest_ms);

	// SVC: the comment field, with the PC already past the instruction
	void set_swi(std::function<void (uint32_t)> handler) { m_swi = std::move(handler); }
	// An access to unmapped memory, or an instruction the core cannot run: the machine stops
	void set_fault(std::function<void (const std::string &)> handler) { m_fault = std::move(handler); }
	// Something worth a line in the log that does not stop the machine
	void set_note(std::function<void (const std::string &)> handler) { m_note = std::move(handler); }

private:
	class callbacks;
	class cp15;
	friend class callbacks;
	friend class cp15;

	spike2_memory &m_mem;
	std::unique_ptr<callbacks> m_cb;
	std::shared_ptr<cp15> m_cp15;
	struct jit_holder;
	std::unique_ptr<jit_holder> m_jit;
	uint32_t m_tls = 0;
	int64_t m_ticks_budget = 0;   // this slice's cycles
	int64_t m_ticks_used = 0;     // of those, the ones run (or eaten) so far
	std::function<void (uint32_t)> m_swi;
	std::function<void (const std::string &)> m_fault;
	std::function<void (const std::string &)> m_note;

	void fault(const std::string &what);
};
