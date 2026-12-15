// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - the game CPU on dynarmic's A64 frontend. See cgc_a64_cpu.h

#include "cgc_a64_cpu.h"

#include "dynarmic/interface/A64/a64.h"
#include "dynarmic/interface/A64/config.h"
#include "dynarmic/interface/exclusive_monitor.h"

#include <cstdio>
#include <cstring>

namespace {
std::string hex(uint64_t v) { char b[24]; std::snprintf(b, sizeof(b), "0x%09llx", (unsigned long long)v); return b; }
}

// Memory, SVC, exceptions and time, as dynarmic asks for them. The page table serves every access
// to a committed page; these are the rest: lazy pages not touched yet, accesses across pages, and
// faults
class cgc_a64_cpu::callbacks final : public Dynarmic::A64::UserCallbacks
{
public:
	explicit callbacks(cgc_a64_cpu &cpu) : m_cpu(cpu) {}

	template <typename T> T load(uint64_t vaddr)
	{
		T v{};
		if (!m_cpu.m_mem.read(vaddr, &v, sizeof(T))) m_cpu.fault("read from unmapped " + hex(vaddr) + " at pc " + hex(m_cpu.pc()));
		return v;
	}
	template <typename T> void store(uint64_t vaddr, T v)
	{
		if (!m_cpu.m_mem.write(vaddr, &v, sizeof(T))) m_cpu.fault("write to unmapped " + hex(vaddr) + " at pc " + hex(m_cpu.pc()));
	}
	template <typename T> bool store_exclusive(uint64_t vaddr, T v, T expected)
	{
		uint8_t *p = m_cpu.m_mem.host(vaddr, sizeof(T));
		if (!p) { m_cpu.fault("exclusive write to unmapped " + hex(vaddr)); return false; }
		T cur;
		std::memcpy(&cur, p, sizeof(T));
		if (std::memcmp(&cur, &expected, sizeof(T)) != 0) return false;
		std::memcpy(p, &v, sizeof(T));
		return true;
	}

	std::optional<std::uint32_t> MemoryReadCode(Dynarmic::A64::VAddr vaddr) override
	{
		uint32_t v;
		if (!m_cpu.m_mem.read(vaddr, &v, 4)) return std::nullopt;
		return v;
	}
	std::uint8_t MemoryRead8(Dynarmic::A64::VAddr a) override { return load<uint8_t>(a); }
	std::uint16_t MemoryRead16(Dynarmic::A64::VAddr a) override { return load<uint16_t>(a); }
	std::uint32_t MemoryRead32(Dynarmic::A64::VAddr a) override { return load<uint32_t>(a); }
	std::uint64_t MemoryRead64(Dynarmic::A64::VAddr a) override { return load<uint64_t>(a); }
	Dynarmic::A64::Vector MemoryRead128(Dynarmic::A64::VAddr a) override { return load<Dynarmic::A64::Vector>(a); }
	void MemoryWrite8(Dynarmic::A64::VAddr a, std::uint8_t v) override { store(a, v); }
	void MemoryWrite16(Dynarmic::A64::VAddr a, std::uint16_t v) override { store(a, v); }
	void MemoryWrite32(Dynarmic::A64::VAddr a, std::uint32_t v) override { store(a, v); }
	void MemoryWrite64(Dynarmic::A64::VAddr a, std::uint64_t v) override { store(a, v); }
	void MemoryWrite128(Dynarmic::A64::VAddr a, Dynarmic::A64::Vector v) override { store(a, v); }
	bool MemoryWriteExclusive8(Dynarmic::A64::VAddr a, std::uint8_t v, std::uint8_t e) override { return store_exclusive(a, v, e); }
	bool MemoryWriteExclusive16(Dynarmic::A64::VAddr a, std::uint16_t v, std::uint16_t e) override { return store_exclusive(a, v, e); }
	bool MemoryWriteExclusive32(Dynarmic::A64::VAddr a, std::uint32_t v, std::uint32_t e) override { return store_exclusive(a, v, e); }
	bool MemoryWriteExclusive64(Dynarmic::A64::VAddr a, std::uint64_t v, std::uint64_t e) override { return store_exclusive(a, v, e); }
	bool MemoryWriteExclusive128(Dynarmic::A64::VAddr a, Dynarmic::A64::Vector v, Dynarmic::A64::Vector e) override { return store_exclusive(a, v, e); }

	void InterpreterFallback(Dynarmic::A64::VAddr pc, size_t n) override
	{
		uint32_t word = 0;
		m_cpu.m_mem.read(pc, &word, 4);
		m_cpu.fault("no translation for " + std::to_string(n) + " instruction(s) at " + hex(pc) + " (first word " + hex(word) + ")");
	}

	void CallSVC(std::uint32_t swi) override
	{
		if (m_cpu.m_svc) m_cpu.m_svc(swi);
	}

	void ExceptionRaised(Dynarmic::A64::VAddr pc, Dynarmic::A64::Exception e) override
	{
		using E = Dynarmic::A64::Exception;
		switch (e) {
		case E::SendEvent: case E::SendEventLocal:
			return;
		// a spinning thread: give the CPU to the next one
		case E::Yield: case E::WaitForEvent: case E::WaitForInterrupt:
			m_cpu.end_slice();
			return;
		case E::UnallocatedEncoding: case E::ReservedValue: case E::UnpredictableInstruction: {
			uint32_t word = 0;
			m_cpu.m_mem.read(pc, &word, 4);
			m_cpu.fault("undefined instruction " + hex(word) + " at " + hex(pc));
			return;
		}
		case E::Breakpoint: m_cpu.fault("breakpoint (brk) at " + hex(pc)); return;
		default: m_cpu.fault("CPU exception " + std::to_string(int(e)) + " at " + hex(pc)); return;
		}
	}

	void AddTicks(std::uint64_t ticks) override { m_cpu.m_ticks_used += int64_t(ticks); }
	std::uint64_t GetTicksRemaining() override
	{
		const int64_t left = m_cpu.m_ticks_budget - m_cpu.m_ticks_used;
		return left > 0 ? uint64_t(left) : 0;
	}
	std::uint64_t GetCNTPCT() override { return m_cpu.m_counter ? m_cpu.m_counter() : 0; }

private:
	cgc_a64_cpu &m_cpu;
};

struct cgc_a64_cpu::jit_holder
{
	Dynarmic::ExclusiveMonitor monitor{ 1 };
	std::unique_ptr<Dynarmic::A64::Jit> jit;
};

cgc_a64_cpu::cgc_a64_cpu(cgc_a64_memory &mem)
	: m_mem(mem)
	, m_cb(std::make_unique<callbacks>(*this))
	, m_jit(std::make_unique<jit_holder>())
{
	Dynarmic::A64::UserConfig conf;
	conf.callbacks = m_cb.get();
	conf.processor_id = 0;
	conf.global_monitor = &m_jit->monitor;
	conf.tpidr_el0 = &m_tpidr;
	conf.tpidrro_el0 = &m_tpidrro;
	conf.cntfrq_el0 = COUNTER_HZ;
	// Cortex-A72: 64-byte cache lines (CTR_EL0 as the kernel shows it to user mode), DC ZVA on 64 bytes
	conf.ctr_el0 = 0x8444c004;
	conf.dczid_el0 = 4;
	conf.page_table = mem.page_table();
	conf.page_table_address_space_bits = cgc_a64_memory::SPACE_BITS;
	conf.silently_mirror_page_table = false;
	conf.enable_cycle_counting = true;
	m_jit->jit = std::make_unique<Dynarmic::A64::Jit>(conf);
	cgc_a64_memory::install_host_fault_handler(); // POSIX: ahead of dynarmic's, which the JIT has installed now
}

cgc_a64_cpu::~cgc_a64_cpu() = default;

void cgc_a64_cpu::fault(const std::string &what)
{
	end_slice();
	if (m_fault) m_fault(what);
}

void cgc_a64_cpu::save_context(context &ctx) const
{
	const auto &j = *m_jit->jit;
	const auto r = j.GetRegisters();
	std::memcpy(ctx.x, r.data(), sizeof(ctx.x));
	ctx.sp = j.GetSP();
	ctx.pc = j.GetPC();
	ctx.pstate = j.GetPstate();
	ctx.fpcr = j.GetFpcr();
	ctx.fpsr = j.GetFpsr();
	const auto v = j.GetVectors();
	std::memcpy(ctx.v.data(), v.data(), sizeof(ctx.v));
	ctx.tpidr = m_tpidr;
}

void cgc_a64_cpu::load_context(const context &ctx)
{
	auto &j = *m_jit->jit;
	std::array<std::uint64_t, 31> r;
	std::memcpy(r.data(), ctx.x, sizeof(ctx.x));
	j.SetRegisters(r);
	j.SetSP(ctx.sp);
	j.SetPC(ctx.pc);
	j.SetPstate(ctx.pstate);
	j.SetFpcr(ctx.fpcr);
	j.SetFpsr(ctx.fpsr);
	std::array<Dynarmic::A64::Vector, 32> v;
	std::memcpy(v.data(), ctx.v.data(), sizeof(ctx.v));
	j.SetVectors(v);
	m_tpidr = ctx.tpidr;
	// a thread that lost the CPU between LDXR and STXR must see its STXR fail
	j.ClearExclusiveState();
	m_jit->monitor.Clear();
}

uint64_t cgc_a64_cpu::reg(int n) const { return m_jit->jit->GetRegister(size_t(n)); }
void cgc_a64_cpu::set_reg(int n, uint64_t value) { m_jit->jit->SetRegister(size_t(n), value); }
uint64_t cgc_a64_cpu::vlow(int n) const { return m_jit->jit->GetVector(size_t(n))[0]; }
void cgc_a64_cpu::set_vlow(int n, uint64_t value) { m_jit->jit->SetVector(size_t(n), Dynarmic::A64::Vector{ value, 0 }); }
uint64_t cgc_a64_cpu::sp() const { return m_jit->jit->GetSP(); }
void cgc_a64_cpu::set_sp(uint64_t value) { m_jit->jit->SetSP(value); }
uint64_t cgc_a64_cpu::pc() const { return m_jit->jit->GetPC(); }
void cgc_a64_cpu::set_pc(uint64_t value) { m_jit->jit->SetPC(value); }

// Time is what the thread actually ran: a slice that ends early (a system call that blocks, a
// yield) counts only the instructions before it
int cgc_a64_cpu::run(int cycles)
{
	m_ticks_budget = cycles;
	m_ticks_used = 0;
	m_jit->jit->ClearHalt();
	m_jit->jit->Run();
	return int(m_ticks_used < 1 ? 1 : m_ticks_used);
}

void cgc_a64_cpu::end_slice()
{
	m_ticks_budget = 0;
	m_jit->jit->HaltExecution();
}

void cgc_a64_cpu::eat(int cycles)
{
	m_ticks_used += cycles;
}

void cgc_a64_cpu::invalidate(uint64_t addr, uint64_t len)
{
	m_jit->jit->InvalidateCacheRange(addr, size_t(len));
}
