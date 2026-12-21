// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - the game CPU on dynarmic. See cgc_cpu.h

#include "cgc_cpu.h"

#include "dynarmic/interface/A32/a32.h"
#include "dynarmic/interface/A32/config.h"
#include "dynarmic/interface/A32/coprocessor.h"
#include "dynarmic/interface/exclusive_monitor.h"

#include <cstdio>
#include <cstring>
#include <vector>

namespace {
std::string hex(uint32_t v) { char b[16]; std::snprintf(b, sizeof(b), "0x%08x", v); return b; }
}

// Memory, SVC, exceptions and time, as dynarmic asks for them
class cgc_cpu::callbacks final : public Dynarmic::A32::UserCallbacks
{
public:
	explicit callbacks(cgc_cpu &cpu) : m_cpu(cpu) {}

	template <typename T> T load(uint32_t vaddr)
	{
		if (sizeof(T) <= 4 && m_cpu.mmio_page(vaddr) && m_cpu.m_mmio) { // PF: memory-mapped I/O
			uint32_t m = 0;
			if (m_cpu.m_mmio(vaddr, uint32_t(sizeof(T)), false, m)) return T(m);
		}
		T v{};
		if (!m_cpu.m_mem.read(vaddr, &v, sizeof(T))) m_cpu.fault("read from unmapped " + hex(vaddr) + " at pc " + hex(m_cpu.pc()));
		return v;
	}
	template <typename T> void store(uint32_t vaddr, T v)
	{
		if (sizeof(T) <= 4 && m_cpu.mmio_page(vaddr) && m_cpu.m_mmio) { // PF: memory-mapped I/O
			uint32_t m = uint32_t(v);
			if (m_cpu.m_mmio(vaddr, uint32_t(sizeof(T)), true, m)) return;
		}
		if (!m_cpu.m_mem.write(vaddr, &v, sizeof(T))) m_cpu.fault("write to unmapped " + hex(vaddr) + " at pc " + hex(m_cpu.pc()));
	}
	template <typename T> bool store_exclusive(uint32_t vaddr, T v, T expected)
	{
		uint8_t *p = m_cpu.m_mem.host(vaddr, sizeof(T));
		if (!p) { m_cpu.fault("exclusive write to unmapped " + hex(vaddr)); return false; }
		T cur;
		std::memcpy(&cur, p, sizeof(T));
		if (cur != expected) return false;
		std::memcpy(p, &v, sizeof(T));
		return true;
	}

	std::optional<std::uint32_t> MemoryReadCode(Dynarmic::A32::VAddr vaddr) override
	{
		uint32_t v;
		if (!m_cpu.m_mem.read(vaddr, &v, 4)) return std::nullopt;
		return v;
	}
	std::uint8_t MemoryRead8(Dynarmic::A32::VAddr a) override { return load<uint8_t>(a); }
	std::uint16_t MemoryRead16(Dynarmic::A32::VAddr a) override { return load<uint16_t>(a); }
	std::uint32_t MemoryRead32(Dynarmic::A32::VAddr a) override { return load<uint32_t>(a); }
	std::uint64_t MemoryRead64(Dynarmic::A32::VAddr a) override { return load<uint64_t>(a); }
	void MemoryWrite8(Dynarmic::A32::VAddr a, std::uint8_t v) override { store(a, v); }
	void MemoryWrite16(Dynarmic::A32::VAddr a, std::uint16_t v) override { store(a, v); }
	void MemoryWrite32(Dynarmic::A32::VAddr a, std::uint32_t v) override { store(a, v); }
	void MemoryWrite64(Dynarmic::A32::VAddr a, std::uint64_t v) override { store(a, v); }
	bool MemoryWriteExclusive8(Dynarmic::A32::VAddr a, std::uint8_t v, std::uint8_t e) override { return store_exclusive(a, v, e); }
	bool MemoryWriteExclusive16(Dynarmic::A32::VAddr a, std::uint16_t v, std::uint16_t e) override { return store_exclusive(a, v, e); }
	bool MemoryWriteExclusive32(Dynarmic::A32::VAddr a, std::uint32_t v, std::uint32_t e) override { return store_exclusive(a, v, e); }
	bool MemoryWriteExclusive64(Dynarmic::A32::VAddr a, std::uint64_t v, std::uint64_t e) override { return store_exclusive(a, v, e); }

	void InterpreterFallback(Dynarmic::A32::VAddr pc, size_t n) override
	{
		m_cpu.fault("no translation for " + std::to_string(n) + " instruction(s) at " + hex(pc));
	}

	void CallSVC(std::uint32_t swi) override
	{
		if (m_cpu.m_swi) m_cpu.m_swi(swi);
	}

	void ExceptionRaised(Dynarmic::A32::VAddr pc, Dynarmic::A32::Exception e) override
	{
		using E = Dynarmic::A32::Exception;
		switch (e) {
		// hints: carry on
		case E::PreloadData: case E::PreloadDataWithIntentToWrite: case E::PreloadInstruction:
		case E::SendEvent: case E::SendEventLocal:
			return;
		// a spinning thread: give the CPU to the next one
		case E::Yield: case E::WaitForEvent: case E::WaitForInterrupt:
			m_cpu.end_slice();
			return;
		// one the core does not have, or decodes as unpredictable (the ARMv8 SHA-1 instructions): on
		// the BeagleBone's Cortex-A8 either is undefined, so the program may catch it as SIGILL
		case E::UndefinedInstruction: case E::UnpredictableInstruction: {
			uint32_t word = 0;
			m_cpu.m_mem.read(pc, &word, 4);
			if (m_cpu.m_undefined && m_cpu.m_undefined(pc, word)) { m_cpu.end_slice(); return; }
			m_cpu.fault(std::string(e == E::UndefinedInstruction ? "undefined" : "unpredictable") + " instruction " + hex(word) + " at " + hex(pc));
			return;
		}
		case E::Breakpoint: m_cpu.fault("breakpoint at " + hex(pc)); return;
		default: m_cpu.fault("CPU exception " + std::to_string(int(e)) + " at " + hex(pc)); return;
		}
	}

	void AddTicks(std::uint64_t ticks) override { m_cpu.m_ticks_used += int64_t(ticks); }
	std::uint64_t GetTicksRemaining() override
	{
		const int64_t left = m_cpu.m_ticks_budget - m_cpu.m_ticks_used;
		return left > 0 ? uint64_t(left) : 0;
	}

private:
	cgc_cpu &m_cpu;
};

// The coprocessors as user mode sees them. CP15: the thread ID registers and the old barrier
// operations. Anything else - on any coprocessor (OpenSSL's start-up probes, say) - reads 0 and
// writes nothing: dynarmic cannot raise the undefined-instruction exception a real core would, so
// the access is noted once instead
class cgc_cpu::cp15 final : public Dynarmic::A32::Coprocessor
{
public:
	using R = Dynarmic::A32::CoprocReg;

	cp15(cgc_cpu &cpu, unsigned number) : m_cpu(cpu), m_number(number) {}

	struct other { cgc_cpu *cpu; std::string what; bool noted = false; };

	Callback other_access(const char *op, unsigned opc1, unsigned a, unsigned b, unsigned opc2)
	{
		char text[80];
		std::snprintf(text, sizeof(text), "%s p%u, %u, c%u, c%u, %u", op, m_number, opc1, a, b, opc2);
		m_other.push_back(std::make_unique<other>(other{ &m_cpu, text }));
		return Callback{ [](void *arg, std::uint32_t, std::uint32_t) -> std::uint64_t {
			auto *o = static_cast<other *>(arg);
			if (!o->noted && o->cpu->m_note) o->cpu->m_note("cpu: " + o->what + " is not modelled; reads 0");
			o->noted = true;
			return 0;
		}, m_other.back().get() };
	}

	std::optional<Callback> CompileInternalOperation(bool, unsigned opc1, R CRd, R CRn, R CRm, unsigned opc2) override
	{
		(void)CRd;
		return other_access("cdp", opc1, unsigned(CRn), unsigned(CRm), opc2);
	}
	CallbackOrAccessOneWord CompileSendOneWord(bool two, unsigned opc1, R CRn, R CRm, unsigned opc2) override
	{
		if (m_number == 15 && !two && opc1 == 0) {
			if (CRn == R::C7 && (CRm == R::C5 || CRm == R::C10)) // ISB, DSB, DMB
				return Callback{ [](void *, std::uint32_t, std::uint32_t) -> std::uint64_t { return 0; }, std::nullopt };
			if (CRn == R::C13 && CRm == R::C0 && opc2 == 2) return &m_tpidrurw; // TPIDRURW
		}
		return other_access("mcr", opc1, unsigned(CRn), unsigned(CRm), opc2);
	}
	CallbackOrAccessTwoWords CompileSendTwoWords(bool, unsigned opc, R CRm) override
	{
		return other_access("mcrr", opc, 0, unsigned(CRm), 0);
	}
	CallbackOrAccessOneWord CompileGetOneWord(bool two, unsigned opc1, R CRn, R CRm, unsigned opc2) override
	{
		if (m_number == 15 && !two && opc1 == 0 && CRn == R::C13 && CRm == R::C0) {
			if (opc2 == 3) return &m_cpu.m_tls;   // TPIDRURO
			if (opc2 == 2) return &m_tpidrurw;    // TPIDRURW
		}
		return other_access("mrc", opc1, unsigned(CRn), unsigned(CRm), opc2);
	}
	CallbackOrAccessTwoWords CompileGetTwoWords(bool, unsigned opc, R CRm) override
	{
		return other_access("mrrc", opc, 0, unsigned(CRm), 0);
	}
	std::optional<Callback> CompileLoadWords(bool, bool, R CRd, std::optional<std::uint8_t>) override
	{
		return other_access("ldc", 0, unsigned(CRd), 0, 0);
	}
	std::optional<Callback> CompileStoreWords(bool, bool, R CRd, std::optional<std::uint8_t>) override
	{
		return other_access("stc", 0, unsigned(CRd), 0, 0);
	}

private:
	cgc_cpu &m_cpu;
	unsigned m_number;
	std::uint32_t m_tpidrurw = 0;
	std::vector<std::unique_ptr<other>> m_other;
};

struct cgc_cpu::jit_holder
{
	Dynarmic::ExclusiveMonitor monitor{ 1 };
	std::unique_ptr<Dynarmic::A32::Jit> jit;
};

cgc_cpu::cgc_cpu(cgc_memory &mem, bool armv8)
	: m_mem(mem)
	, m_cb(std::make_unique<callbacks>(*this))
	, m_cp15(std::make_shared<cp15>(*this, 15))
	, m_jit(std::make_unique<jit_holder>())
{
	Dynarmic::A32::UserConfig conf;
	conf.callbacks = m_cb.get();
	conf.processor_id = 0;
	conf.global_monitor = &m_jit->monitor;
	conf.arch_version = armv8 ? Dynarmic::A32::ArchVersion::v8 : Dynarmic::A32::ArchVersion::v7;
	conf.page_table = &mem.pages();
	conf.coprocessors[15] = m_cp15;
	for (unsigned n = 0; n < 15; n++) conf.coprocessors[n] = std::make_shared<cp15>(*this, n);
	conf.enable_cycle_counting = true;
	m_jit->jit = std::make_unique<Dynarmic::A32::Jit>(conf);
}

cgc_cpu::~cgc_cpu() = default;

void cgc_cpu::fault(const std::string &what)
{
	end_slice();
	if (m_fault) m_fault(what);
}

void cgc_cpu::add_mmio_page(uint32_t addr)
{
	// PF: out of the page table, so the CPU's accesses come to the callbacks (and the handler)
	if (m_mmio_pages.empty()) m_mmio_pages.assign(cgc_memory::PAGES, false);
	m_mmio_pages[addr >> cgc_memory::PAGE_BITS] = true;
	m_mem.pages()[addr >> cgc_memory::PAGE_BITS] = nullptr;
}

void cgc_cpu::save_context(context &ctx) const
{
	const auto &j = *m_jit->jit;
	std::memcpy(ctx.r, j.Regs().data(), sizeof(ctx.r));
	std::memcpy(ctx.ext, j.ExtRegs().data(), sizeof(ctx.ext));
	ctx.cpsr = j.Cpsr();
	ctx.fpscr = j.Fpscr();
}

void cgc_cpu::load_context(const context &ctx)
{
	auto &j = *m_jit->jit;
	std::memcpy(j.Regs().data(), ctx.r, sizeof(ctx.r));
	std::memcpy(j.ExtRegs().data(), ctx.ext, sizeof(ctx.ext));
	j.SetCpsr(ctx.cpsr);
	j.SetFpscr(ctx.fpscr);
	// a thread that lost the CPU between LDREX and STREX must see its STREX fail
	j.ClearExclusiveState();
	m_jit->monitor.Clear();
}

uint32_t cgc_cpu::reg(int n) const { return m_jit->jit->Regs()[size_t(n)]; }
void cgc_cpu::set_reg(int n, uint32_t value) { m_jit->jit->Regs()[size_t(n)] = value; }
uint32_t cgc_cpu::ext(int n) const { return m_jit->jit->ExtRegs()[size_t(n)]; }
void cgc_cpu::set_ext(int n, uint32_t value) { m_jit->jit->ExtRegs()[size_t(n)] = value; }
bool cgc_cpu::thumb() const { return (m_jit->jit->Cpsr() & 0x20) != 0; }

// Time is what the thread actually ran: a slice that ends early (a system call that blocks, a
// yield) counts only the instructions before it, so emulated time is not padded to the slice
int cgc_cpu::run(int cycles)
{
	m_ticks_budget = cycles;
	m_ticks_used = 0;
	m_jit->jit->ClearHalt();
	m_jit->jit->Run();
	return int(m_ticks_used < 1 ? 1 : m_ticks_used);
}

void cgc_cpu::end_slice()
{
	m_ticks_budget = 0;
	m_jit->jit->HaltExecution();
}

void cgc_cpu::eat(int cycles)
{
	m_ticks_used += cycles;
}

void cgc_cpu::invalidate(uint32_t addr, uint32_t len)
{
	m_jit->jit->InvalidateCacheRange(addr, len);
}
