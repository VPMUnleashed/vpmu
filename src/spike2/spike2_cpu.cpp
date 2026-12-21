// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - the game CPU on dynarmic. See spike2_cpu.h

#include "spike2_cpu.h"

#include "dynarmic/interface/A32/a32.h"
#include "dynarmic/interface/A32/config.h"
#include "dynarmic/interface/A32/coprocessor.h"
#include "dynarmic/interface/exclusive_monitor.h"

#include <chrono>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <unordered_set>
#include <cstring>
#include <vector>

namespace {
std::string hex(uint32_t v) { char b[16]; std::snprintf(b, sizeof(b), "0x%08x", v); return b; }
}

// Memory, SVC, exceptions and time, as dynarmic asks for them
class spike2_cpu::callbacks final : public Dynarmic::A32::UserCallbacks
{
public:
	explicit callbacks(spike2_cpu &cpu) : m_cpu(cpu) {}

	template <typename T> T load(uint32_t vaddr)
	{
		T v{};
		if (!m_cpu.m_mem.read(vaddr, &v, sizeof(T))) m_cpu.fault("read from unmapped " + hex(vaddr) + " at pc " + hex(m_cpu.pc()));
		return v;
	}
	template <typename T> void store(uint32_t vaddr, T v)
	{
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
		case E::UndefinedInstruction: {
			uint32_t word = 0;
			m_cpu.m_mem.read(pc, &word, 4);
			m_cpu.fault("undefined instruction " + hex(word) + " at " + hex(pc));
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
	spike2_cpu &m_cpu;
};

// The coprocessors as user mode sees them. CP15: the thread ID registers and the old barrier
// operations. Anything else - on any coprocessor (OpenSSL's start-up probes, say) - reads 0 and
// writes nothing: dynarmic cannot raise the undefined-instruction exception a real core would, so
// the access is noted once instead
class spike2_cpu::cp15 final : public Dynarmic::A32::Coprocessor
{
public:
	using R = Dynarmic::A32::CoprocReg;

	cp15(spike2_cpu &cpu, unsigned number) : m_cpu(cpu), m_number(number) {}

	struct other { spike2_cpu *cpu; std::string what; bool noted = false; };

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
	spike2_cpu &m_cpu;
	unsigned m_number;
	std::uint32_t m_tpidrurw = 0;
	std::vector<std::unique_ptr<other>> m_other;
};

struct spike2_cpu::jit_holder
{
	Dynarmic::ExclusiveMonitor monitor{ 1 };
	std::unique_ptr<Dynarmic::A32::Jit> jit;

	// Translating ahead (see spike2_cpu.h): the blocks known from earlier runs and this one, the ones still to translate,
	// and where the passes over those stand
	struct warm_entry { uint64_t desc; uint32_t len; uint32_t sum; };
	bool warm_on = false;
	std::vector<warm_entry> warm_all;             // every block known: the list given at the start, then this run's new ones
	size_t warm_given = 0;                        // how many of them came with the list
	std::unordered_set<uint64_t> warm_known;      // their descriptors
	std::vector<warm_entry> warm_pending;         // from the list, not translated yet
	size_t warm_pos = 0, warm_kept = 0;
	int warm_pass = 0;
	uint64_t warm_next_ms = 0, warm_done = 0;
	bool warm_inside = false;
	uint64_t resident = 0, deferred = 0, capacity_stops = 0;
	using clock = std::chrono::steady_clock;
	struct sample { uint64_t us, desc, ns; size_t bytes, free; bool warm; };
	std::vector<sample> samples;
	std::string stats;
	clock::time_point epoch;
	uint64_t dropped = 0, slices = 0, overruns = 0, worst_us = 0;
	size_t cache_bytes = 0;
};

#if defined(_M_X64) || defined(__x86_64__)
#define SPIKE2_JITWARM 1
#endif

namespace {
// A block's checksum: its descriptor (where it starts and the mode bits it was translated for) and its guest code, so
// an entry changed in any way (a damaged file) matches nothing and is never translated
uint32_t warm_sum(uint64_t desc, const uint8_t *p, size_t n)
{
	uint32_t h = 2166136261u;
	for (int i = 0; i < 8; i++, desc >>= 8) h = (h ^ uint8_t(desc)) * 16777619u;
	while (n--) h = (h ^ *p++) * 16777619u;
	return h;
}
// The list as it is kept between runs: this header, then count entries (jit_holder::warm_entry, 16 bytes each). format
// is dynarmic's number for its descriptors' layout: a list from a build with another layout is not used
struct warm_header { char magic[8]; uint32_t version; uint32_t count; uint64_t format; };
constexpr char WARM_MAGIC[8] = { 'S', '2', 'B', 'L', 'O', 'C', 'K', 'S' };
constexpr uint32_t WARM_VERSION = 2;
constexpr size_t WARM_MAX = 4000000;      // blocks kept at most (64 MB)
constexpr uint32_t WARM_MAX_LEN = 4096;   // a block's guest code, in bytes, at most
constexpr int WARM_PASSES = 40;           // passes over the list before what still matches nothing is left alone
}

spike2_cpu::spike2_cpu(spike2_memory &mem)
	: m_mem(mem)
	, m_cb(std::make_unique<callbacks>(*this))
	, m_cp15(std::make_shared<cp15>(*this, 15))
	, m_jit(std::make_unique<jit_holder>())
{
	Dynarmic::A32::UserConfig conf;
	conf.callbacks = m_cb.get();
	conf.processor_id = 0;
	conf.global_monitor = &m_jit->monitor;
	conf.arch_version = Dynarmic::A32::ArchVersion::v7;
	conf.page_table = &mem.pages();
	conf.coprocessors[15] = m_cp15;
	for (unsigned n = 0; n < 15; n++) conf.coprocessors[n] = std::make_shared<cp15>(*this, n);
	conf.enable_cycle_counting = true;
	m_jit->jit = std::make_unique<Dynarmic::A32::Jit>(conf);
#ifdef SPIKE2_JITWARM
	{
		// On by default on Windows, where it has been tried: VPMU_JITWARM=0 in the environment turns it off there, and
		// VPMU_JITWARM=1 on elsewhere (when it is off nothing is recorded either)
		const char *env = std::getenv("VPMU_JITWARM");
		jit_holder &h = *m_jit;
#ifdef _WIN32
		h.warm_on = !(env && env[0] == '0');
#else
		h.warm_on = env && env[0] == '1';
#endif
		const char *stats = std::getenv("VPMU_JIT_STATS");
		if (stats && *stats) {
			h.stats = stats;
			h.cache_bytes = conf.code_cache_size;
			h.samples.reserve(262144);
			h.epoch = jit_holder::clock::now();
			h.jit->ObserveTranslations([&h](uint64_t desc, uint64_t ns, size_t before, size_t after) {
				if (h.samples.size() >= h.samples.capacity()) { ++h.dropped; return; }
				const auto us = std::chrono::duration_cast<std::chrono::microseconds>(jit_holder::clock::now() - h.epoch);
				h.samples.push_back({uint64_t(us.count()), desc, ns, before > after ? before - after : 0, after, h.warm_inside});
			});
		}
		if (h.warm_on) h.jit->SetCompileHook([this](std::uint64_t desc, std::uint32_t pc, std::uint32_t end_pc) {
			jit_holder &h = *m_jit;
			if (h.warm_inside) return;
			if (h.warm_all.size() >= WARM_MAX || h.warm_known.count(desc)) return;
			uint8_t code[WARM_MAX_LEN];
			const uint32_t len = end_pc - pc;
			if (!len || len > sizeof(code) || !m_mem.read(pc, code, len)) return;
			h.warm_known.insert(desc);
			h.warm_all.push_back({ desc, len, warm_sum(desc, code, len) });
		});
	}
#endif
}

size_t spike2_cpu::set_blocks(const uint8_t *data, size_t size)
{
#ifdef SPIKE2_JITWARM
	jit_holder &h = *m_jit;
	warm_header head;
	if (!h.warm_on || !data || size < sizeof(head)) return 0;
	std::memcpy(&head, data, sizeof(head));
	if (std::memcmp(head.magic, WARM_MAGIC, sizeof(head.magic)) || head.version != WARM_VERSION ||
	    head.format != Dynarmic::A32::Jit::DescriptorFormat()) {
		if (m_note) m_note("cpu: the list of blocks from earlier runs is not for this build; a new one is made");
		return 0;
	}
	const size_t count = std::min<size_t>({ head.count, (size - sizeof(head)) / sizeof(jit_holder::warm_entry), WARM_MAX });
	for (size_t i = 0; i < count; i++) {
		jit_holder::warm_entry e;
		std::memcpy(&e, data + sizeof(head) + i * sizeof(e), sizeof(e));
		if (e.len && e.len <= WARM_MAX_LEN && h.warm_known.insert(e.desc).second) h.warm_all.push_back(e);
	}
	h.warm_given = h.warm_all.size();
	h.warm_pending = h.warm_all;
	if (m_note) m_note("cpu: " + std::to_string(h.warm_given) + " blocks known from earlier runs will be translated ahead");
	return h.warm_given;
#else
	(void)data; (void)size;
	return 0;
#endif
}

bool spike2_cpu::warm_settled() const
{
#ifdef SPIKE2_JITWARM
	const jit_holder &h = *m_jit;
	// three passes over the list (what still matches nothing then is dropped), or the first one translated all of it
	return h.warm_pass >= 3 || (h.warm_pass >= 1 && h.warm_pending.empty());
#else
	return true;
#endif
}

std::vector<uint8_t> spike2_cpu::blocks() const
{
	std::vector<uint8_t> out;
#ifdef SPIKE2_JITWARM
	const jit_holder &h = *m_jit;
	// A block of the list that matched no code in three whole passes or more is dropped: the program is not what it was
	// (another build of the machine, say). One that is only loaded later in a game comes back the next time it runs
	std::unordered_set<uint64_t> stale;
	if (h.warm_pass >= 3) for (size_t i = 0; i < h.warm_pending.size(); i++)
		if (i < h.warm_kept || i >= h.warm_pos) stale.insert(h.warm_pending[i].desc); // between the two: this pass's, already looked at
	if (h.warm_all.size() == stale.size()) return out;
	warm_header head;
	std::memcpy(head.magic, WARM_MAGIC, sizeof(head.magic));
	head.version = WARM_VERSION;
	head.count = uint32_t(h.warm_all.size() - stale.size());
	head.format = Dynarmic::A32::Jit::DescriptorFormat();
	out.resize(sizeof(head) + size_t(head.count) * sizeof(jit_holder::warm_entry));
	std::memcpy(out.data(), &head, sizeof(head));
	size_t at = sizeof(head);
	for (const auto &e : h.warm_all) {
		if (stale.count(e.desc)) continue;
		std::memcpy(out.data() + at, &e, sizeof(e));
		at += sizeof(e);
	}
#endif
	return out;
}

int spike2_cpu::warm(int budget_us, uint64_t guest_ms)
{
#ifdef SPIKE2_JITWARM
	jit_holder &h = *m_jit;
	if (budget_us <= 0 || h.warm_pass >= WARM_PASSES || h.warm_pos >= h.warm_pending.size() || guest_ms < h.warm_next_ms) return 0;
	const auto start = std::chrono::steady_clock::now();
	const auto deadline = start + std::chrono::microseconds(budget_us);
	int made = 0;
	uint8_t code[WARM_MAX_LEN];
	h.warm_inside = true;
	while (h.warm_pos < h.warm_pending.size()) {
		if (jit_holder::clock::now() >= deadline) break;
		// Reserve the same headroom as Dynarmic Precompile. Keep the cursor
		// intact until a cache clear permits warmup again.
		if (h.jit->TranslationSpace() < 16 * 1024 * 1024) {
			++h.capacity_stops;
			h.warm_next_ms = guest_ms + 1000;
			break;
		}
		const jit_holder::warm_entry e = h.warm_pending[h.warm_pos++];
		const uint32_t pc = uint32_t(e.desc);
		// only code that is there now and is what ran last time; the rest waits for a later pass
		if (!m_mem.read(pc, code, e.len) || warm_sum(e.desc, code, e.len) != e.sum) { ++h.deferred; h.warm_pending[h.warm_kept++] = e; continue; }
		if (h.jit->Precompile(e.desc)) made++;
		else ++h.resident;
	}
	h.warm_inside = false;
	if (!h.stats.empty()) {
		++h.slices;
		const auto late = std::chrono::duration_cast<std::chrono::microseconds>(jit_holder::clock::now() - deadline).count();
		if (late > 0) { ++h.overruns; h.worst_us = std::max(h.worst_us, uint64_t(late)); }
	}
	h.warm_done += uint64_t(made);
	if (h.warm_pos >= h.warm_pending.size()) {
		// end of a pass: what did not match stays for the next one, a few seconds on (a library not loaded yet)
		h.warm_pending.resize(h.warm_kept);
		h.warm_pos = h.warm_kept = 0;
		h.warm_pass++;
		h.warm_next_ms = guest_ms + 3000;
		if (h.warm_pass == 1 && m_note) m_note("cpu: " + std::to_string(h.warm_done) + " blocks translated ahead; " + std::to_string(h.warm_pending.size()) + " of the list match no code yet");
	}
	return made;
#else
	(void)budget_us; (void)guest_ms;
	return 0;
#endif
}

spike2_cpu::~spike2_cpu()
{
#ifdef SPIKE2_JITWARM
	const auto &h = *m_jit;
	if (h.stats.empty()) return;
	// The emulation thread collects bounded samples only. Write once at shutdown.
	FILE *out = std::fopen(h.stats.c_str(), "w");
	if (!out) { std::fputs("Spike 2 JIT stats open failed\n", stderr); return; }
	std::fputs("time_us,desc,kind,ns,bytes,free_bytes\n", out);
	for (const auto &s : h.samples)
		std::fprintf(out, "%llu,%llu,%s,%llu,%zu,%zu\n", (unsigned long long)s.us,
			(unsigned long long)s.desc, s.warm ? "warm" : "demand", (unsigned long long)s.ns, s.bytes, s.free);
	std::fprintf(out, "# cache=%zu clears=%llu ranges=%llu dropped=%llu resident=%llu deferred=%llu capacity_stops=%llu slices=%llu overruns=%llu worst_us=%llu epoch_us=%lld\n",
		h.cache_bytes, (unsigned long long)h.jit->WholeCacheClears(), (unsigned long long)h.jit->RangeInvalidations(),
		(unsigned long long)h.dropped, (unsigned long long)h.resident, (unsigned long long)h.deferred,
		(unsigned long long)h.capacity_stops, (unsigned long long)h.slices, (unsigned long long)h.overruns, (unsigned long long)h.worst_us,
		(long long)std::chrono::duration_cast<std::chrono::microseconds>(h.epoch.time_since_epoch()).count());
	const int failed = std::ferror(out);
	if (std::fclose(out) || failed) std::fputs("Spike 2 JIT stats write failed\n", stderr);
#endif
}

void spike2_cpu::fault(const std::string &what)
{
	end_slice();
	if (m_fault) m_fault(what);
}

void spike2_cpu::save_context(context &ctx) const
{
	const auto &j = *m_jit->jit;
	std::memcpy(ctx.r, j.Regs().data(), sizeof(ctx.r));
	std::memcpy(ctx.ext, j.ExtRegs().data(), sizeof(ctx.ext));
	ctx.cpsr = j.Cpsr();
	ctx.fpscr = j.Fpscr();
}

void spike2_cpu::load_context(const context &ctx)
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

uint32_t spike2_cpu::reg(int n) const { return m_jit->jit->Regs()[size_t(n)]; }
void spike2_cpu::set_reg(int n, uint32_t value) { m_jit->jit->Regs()[size_t(n)] = value; }
uint32_t spike2_cpu::ext(int n) const { return m_jit->jit->ExtRegs()[size_t(n)]; }
void spike2_cpu::set_ext(int n, uint32_t value) { m_jit->jit->ExtRegs()[size_t(n)] = value; }
bool spike2_cpu::thumb() const { return (m_jit->jit->Cpsr() & 0x20) != 0; }

// Time is what the thread actually ran: a slice that ends early (a system call that blocks, a
// yield) counts only the instructions before it, so emulated time is not padded to the slice
int spike2_cpu::run(int cycles)
{
	m_ticks_budget = cycles;
	m_ticks_used = 0;
	m_jit->jit->ClearHalt();
	m_jit->jit->Run();
	return int(m_ticks_used < 1 ? 1 : m_ticks_used);
}

void spike2_cpu::end_slice()
{
	m_ticks_budget = 0;
	m_jit->jit->HaltExecution();
}

void spike2_cpu::eat(int cycles)
{
	m_ticks_used += cycles;
}

void spike2_cpu::invalidate(uint32_t addr, uint32_t len)
{
	m_jit->jit->InvalidateCacheRange(addr, len);
}
