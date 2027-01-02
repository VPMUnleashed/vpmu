// license:BSD-3-Clause

// VPMU's ELF host - C++ exceptions, for a program whose set has no libgcc_s: the unwinder a C++ runtime asks for
// (_Unwind_RaiseException and the rest, the Itanium C++ ABI's). It finds a frame's description in its module's
// .eh_frame_hdr (the sorted table every linker writes), runs its DWARF instructions and asks the frame's personality
// routine, first in search of a handler, then again to clean up on the way there. The registers of the caller are taken
// and set again in elf_abi.asm. An exception ends at the last frame of the program's own: none passes through ours.

#include "elf_host.h"

#include <cstring>

// elf_abi.asm: System V entries; each calls elf_unwind_enter with the caller's registers
extern "C" void elf_unwind_raise();
extern "C" void elf_unwind_resume();
extern "C" void elf_unwind_rethrow();
extern "C" [[noreturn]] void elf_unwind_install(const uint64_t *regs);

namespace elf_host {

namespace {

enum { R_RAX = 0, R_RDX = 1, R_RBX = 3, R_RBP = 6, R_RSP = 7, R_R12 = 12, R_RIP = 16, k_regs = 17 };
enum reason { no_reason = 0, foreign_caught = 1, fatal_2 = 2, fatal_1 = 3, end_of_stack = 5, handler_found = 6, install_context = 7, go_on = 8 };
enum { act_search = 1, act_cleanup = 2, act_handler = 4 };

// _Unwind_Exception
struct exception_head {
	uint64_t exception_class;
	void *cleanup;
	uint64_t private_1;   // a forced unwind's stop function (none here)
	uint64_t private_2;   // the handler's frame, found in the search
};

// _Unwind_Context as the personality routine sees it through the functions below
struct context {
	uint64_t r[k_regs] = {};
	uint64_t cfa = 0;
	bool signal = false;      // the frame was interrupted: its address is its own, not a call's return
	uint64_t lsda = 0, start = 0;
};

struct frame_info {
	uint64_t start = 0, end = 0, lsda = 0, personality = 0;
	const uint8_t *cie_from = nullptr, *cie_to = nullptr, *fde_from = nullptr, *fde_to = nullptr;
	uint64_t code_align = 1;
	int64_t data_align = 1;
	uint64_t ra = 16;
	uint8_t fde_enc = 0;
	bool signal = false;
};

template<class T> T get(const uint8_t *&p) { T v; memcpy(&v, p, sizeof v); p += sizeof v; return v; }
uint64_t uleb(const uint8_t *&p) { uint64_t v = 0; int s = 0; uint8_t b; do { b = *p++; if (s < 64) v |= uint64_t(b & 0x7f) << s; s += 7; } while (b & 0x80); return v; }
int64_t sleb(const uint8_t *&p)
{
	uint64_t v = 0;
	int s = 0;
	uint8_t b;
	do { b = *p++; if (s < 64) v |= uint64_t(b & 0x7f) << s; s += 7; } while (b & 0x80);
	if (s < 64 && (b & 0x40)) v |= ~uint64_t(0) << s;
	return int64_t(v);
}
// DW_EH_PE_*: how a pointer is written
uint64_t encoded(const uint8_t *&p, uint8_t enc, uint64_t data_base)
{
	if (enc == 0xff) return 0;
	const uint64_t here = uint64_t(p);
	uint64_t v;
	switch (enc & 0x0f) {
	case 0x00: v = get<uint64_t>(p); break;
	case 0x01: v = uleb(p); break;
	case 0x02: v = get<uint16_t>(p); break;
	case 0x03: v = get<uint32_t>(p); break;
	case 0x04: v = get<uint64_t>(p); break;
	case 0x09: v = uint64_t(sleb(p)); break;
	case 0x0a: v = uint64_t(int64_t(get<int16_t>(p))); break;
	case 0x0b: v = uint64_t(int64_t(get<int32_t>(p))); break;
	case 0x0c: v = get<uint64_t>(p); break;
	default: fatal("[elf] an exception's frame: pointer encoding 0x%x", enc);
	}
	if (!v) return 0;
	switch (enc & 0x70) {
	case 0x00: break;
	case 0x10: v += here; break;
	case 0x30: v += data_base; break;
	default: fatal("[elf] an exception's frame: pointer encoding 0x%x", enc);
	}
	if (enc & 0x80) memcpy(&v, reinterpret_cast<const void *>(v), 8);
	return v;
}

// the description of the code at pc; false: it has none
bool find_frame(uint64_t pc, frame_info &f)
{
	void *from, *to, *hdr, *lm;
	if (!module_eh(reinterpret_cast<const void *>(pc), &from, &to, &hdr, &lm) || !hdr) return false;
	const uint8_t *h = static_cast<const uint8_t *>(hdr), *p = h + 4;
	if (h[0] != 1 || h[3] != 0x3b) return false;   // the table: pairs of 32-bit offsets from the header
	(void)encoded(p, h[1], uint64_t(h));
	const uint64_t n = encoded(p, h[2], uint64_t(h));
	struct pair { int32_t start, fde; };
	const pair *t = reinterpret_cast<const pair *>(p);
	const int64_t at = int64_t(pc - uint64_t(h));
	size_t lo = 0, hi = size_t(n);
	while (lo < hi) { const size_t mid = (lo + hi) / 2; if (t[mid].start <= at) lo = mid + 1; else hi = mid; }
	if (!lo) return false;
	const uint8_t *fde = h + t[lo - 1].fde;
	p = fde;
	const uint32_t size = get<uint32_t>(p);
	if (!size || size == 0xffffffffu) return false;
	f.fde_to = p + size;
	const uint8_t *cie = p;
	cie -= get<int32_t>(p);
	// the common part
	const uint8_t *c = cie;
	const uint32_t csize = get<uint32_t>(c);
	f.cie_to = c + csize;
	c += 4;
	const uint8_t version = *c++;
	const char *aug = reinterpret_cast<const char *>(c);
	c += strlen(aug) + 1;
	f.code_align = uleb(c);
	f.data_align = sleb(c);
	f.ra = version == 1 ? *c++ : uleb(c);
	uint8_t lsda_enc = 0xff;
	if (*aug == 'z') {
		const uint64_t len = uleb(c);
		const uint8_t *end = c + len;
		for (const char *a = aug + 1; *a; a++) {
			if (*a == 'L') lsda_enc = *c++;
			else if (*a == 'R') f.fde_enc = *c++;
			else if (*a == 'P') { const uint8_t enc = *c++; f.personality = encoded(c, enc, 0); }
			else if (*a == 'S') f.signal = true;
			else if (*a != 'B') break;
		}
		c = end;
	}
	f.cie_from = c;
	f.start = encoded(p, f.fde_enc, 0);
	f.end = f.start + encoded(p, f.fde_enc & 0x0f, 0);
	if (pc < f.start || pc >= f.end) return false;
	if (*aug == 'z') {
		const uint64_t len = uleb(p);
		const uint8_t *end = p + len;
		f.lsda = encoded(p, lsda_enc, 0);
		p = end;
	}
	f.fde_from = p;
	return true;
}

struct rule { enum kind_t : uint8_t { same, offset, value_offset, reg, expression, value_expression } kind = same; int64_t v = 0; const uint8_t *e = nullptr; };
struct table {
	rule r[k_regs];
	uint64_t cfa_reg = R_RSP;
	int64_t cfa_off = 0;
	const uint8_t *cfa_e = nullptr;
};

// a DWARF expression over the frame's registers, first (the CFA, for a register's) on its stack
uint64_t evaluate(const uint8_t *p, const context &c, uint64_t first, bool has_first)
{
	const uint64_t len = uleb(p);
	const uint8_t *end = p + len;
	uint64_t s[64];
	int n = 0;
	if (has_first) s[n++] = first;
	const auto need = [&](int k) { if (n < k || n > 60) fatal("[elf] an exception's frame: a bad expression"); };
	while (p < end) {
		const uint8_t op = *p++;
		need(0);
		if (op >= 0x30 && op <= 0x4f) { s[n++] = op - 0x30; continue; }                                    // lit
		if (op >= 0x50 && op <= 0x6f) { if (op - 0x50 >= k_regs) need(99); s[n++] = c.r[op - 0x50]; continue; }   // reg
		if (op >= 0x70 && op <= 0x8f) { if (op - 0x70 >= k_regs) need(99); s[n++] = c.r[op - 0x70] + uint64_t(sleb(p)); continue; }   // breg
		switch (op) {
		case 0x03: s[n++] = get<uint64_t>(p); break;
		case 0x08: s[n++] = get<uint8_t>(p); break;
		case 0x09: s[n++] = uint64_t(int64_t(get<int8_t>(p))); break;
		case 0x0a: s[n++] = get<uint16_t>(p); break;
		case 0x0b: s[n++] = uint64_t(int64_t(get<int16_t>(p))); break;
		case 0x0c: s[n++] = get<uint32_t>(p); break;
		case 0x0d: s[n++] = uint64_t(int64_t(get<int32_t>(p))); break;
		case 0x0e: case 0x0f: s[n++] = get<uint64_t>(p); break;
		case 0x10: s[n++] = uleb(p); break;
		case 0x11: s[n++] = uint64_t(sleb(p)); break;
		case 0x06: need(1); memcpy(&s[n - 1], reinterpret_cast<const void *>(s[n - 1]), 8); break;
		case 0x12: need(1); s[n] = s[n - 1]; n++; break;
		case 0x13: need(1); n--; break;
		case 0x1a: need(2); n--; s[n - 1] &= s[n]; break;
		case 0x1c: need(2); n--; s[n - 1] -= s[n]; break;
		case 0x1e: need(2); n--; s[n - 1] *= s[n]; break;
		case 0x21: need(2); n--; s[n - 1] |= s[n]; break;
		case 0x22: need(2); n--; s[n - 1] += s[n]; break;
		case 0x23: need(1); s[n - 1] += uleb(p); break;
		case 0x24: need(2); n--; s[n - 1] <<= s[n]; break;
		case 0x25: need(2); n--; s[n - 1] >>= s[n]; break;
		case 0x29: need(2); n--; s[n - 1] = s[n - 1] == s[n]; break;
		case 0x2a: need(2); n--; s[n - 1] = int64_t(s[n - 1]) >= int64_t(s[n]); break;
		case 0x2b: need(2); n--; s[n - 1] = int64_t(s[n - 1]) > int64_t(s[n]); break;
		case 0x2c: need(2); n--; s[n - 1] = int64_t(s[n - 1]) <= int64_t(s[n]); break;
		case 0x2d: need(2); n--; s[n - 1] = int64_t(s[n - 1]) < int64_t(s[n]); break;
		case 0x2e: need(2); n--; s[n - 1] = s[n - 1] != s[n]; break;
		case 0x96: break;
		default: fatal("[elf] an exception's frame: expression 0x%x", op);
		}
	}
	need(1);
	return s[n - 1];
}

// a frame's instructions up to where pc is
void execute(const uint8_t *p, const uint8_t *end, const frame_info &f, uint64_t pc, table &t, const table *first)
{
	uint64_t loc = f.start;
	std::vector<table> kept;
	rule spare;
	const auto at = [&](uint64_t r) -> rule & { return r < k_regs ? t.r[r] : spare; };
	while (p < end && loc <= pc) {
		const uint8_t op = *p++, low = op & 0x3f;
		switch (op & 0xc0) {
		case 0x40: loc += low * f.code_align; continue;
		case 0x80: at(low) = { rule::offset, int64_t(uleb(p)) * f.data_align, nullptr }; continue;
		case 0xc0: at(low) = first && low < k_regs ? first->r[low] : rule(); continue;
		}
		uint64_t r;
		switch (op) {
		case 0x00: break;
		case 0x01: loc = encoded(p, f.fde_enc, 0); break;
		case 0x02: loc += get<uint8_t>(p) * f.code_align; break;
		case 0x03: loc += get<uint16_t>(p) * f.code_align; break;
		case 0x04: loc += get<uint32_t>(p) * f.code_align; break;
		case 0x05: r = uleb(p); at(r) = { rule::offset, int64_t(uleb(p)) * f.data_align, nullptr }; break;
		case 0x06: r = uleb(p); at(r) = first && r < k_regs ? first->r[r] : rule(); break;
		case 0x07: case 0x08: r = uleb(p); at(r) = rule(); break;
		case 0x09: r = uleb(p); at(r) = { rule::reg, int64_t(uleb(p)), nullptr }; break;
		case 0x0a: kept.push_back(t); break;
		case 0x0b: if (!kept.empty()) { t = kept.back(); kept.pop_back(); } break;
		case 0x0c: t.cfa_reg = uleb(p); t.cfa_off = int64_t(uleb(p)); t.cfa_e = nullptr; break;
		case 0x0d: t.cfa_reg = uleb(p); t.cfa_e = nullptr; break;
		case 0x0e: t.cfa_off = int64_t(uleb(p)); break;
		case 0x0f: t.cfa_e = p; p += uleb(p); break;
		case 0x10: r = uleb(p); at(r) = { rule::expression, 0, p }; p += uleb(p); break;
		case 0x11: r = uleb(p); at(r) = { rule::offset, sleb(p) * f.data_align, nullptr }; break;
		case 0x12: t.cfa_reg = uleb(p); t.cfa_off = sleb(p) * f.data_align; t.cfa_e = nullptr; break;
		case 0x13: t.cfa_off = sleb(p) * f.data_align; break;
		case 0x14: r = uleb(p); at(r) = { rule::value_offset, int64_t(uleb(p)) * f.data_align, nullptr }; break;
		case 0x15: r = uleb(p); at(r) = { rule::value_offset, sleb(p) * f.data_align, nullptr }; break;
		case 0x16: r = uleb(p); at(r) = { rule::value_expression, 0, p }; p += uleb(p); break;
		case 0x2e: uleb(p); break;   // GNU_args_size
		default: fatal("[elf] an exception's frame: instruction 0x%x", op);
		}
	}
}

// the frame c is in: its description, its CFA and its caller's registers; false: it has none, the stack ends here
bool step(context &c, frame_info &f, context &caller)
{
	const uint64_t pc = c.r[R_RIP] - (c.signal ? 0 : 1);
	if (!c.r[R_RIP] || !find_frame(pc, f)) return false;
	table t, first;
	execute(f.cie_from, f.cie_to, f, ~uint64_t(0), t, nullptr);
	first = t;
	execute(f.fde_from, f.fde_to, f, pc, t, &first);
	c.cfa = t.cfa_e ? evaluate(t.cfa_e, c, 0, false) : c.r[t.cfa_reg < k_regs ? t.cfa_reg : uint64_t(R_RSP)] + uint64_t(t.cfa_off);
	c.lsda = f.lsda;
	c.start = f.start;
	caller = c;
	caller.r[R_RSP] = c.cfa;
	for (int i = 0; i < k_regs; i++) {
		const rule &u = t.r[i];
		const uint64_t a = c.cfa + uint64_t(u.v);
		switch (u.kind) {
		case rule::same: break;
		case rule::offset: memcpy(&caller.r[i], reinterpret_cast<const void *>(a), 8); break;
		case rule::value_offset: caller.r[i] = a; break;
		case rule::reg: caller.r[i] = c.r[u.v < k_regs ? u.v : 0]; break;
		case rule::expression: { const uint64_t e = evaluate(u.e, c, c.cfa, true); memcpy(&caller.r[i], reinterpret_cast<const void *>(e), 8); break; }
		case rule::value_expression: caller.r[i] = evaluate(u.e, c, c.cfa, true); break;
		}
	}
	if (f.ra < k_regs && f.ra != R_RIP) caller.r[R_RIP] = caller.r[f.ra];
	else if (t.r[R_RIP].kind == rule::same) caller.r[R_RIP] = 0;   // (its return address is not known: the first frame)
	caller.signal = f.signal;
	return true;
}

int personality(const frame_info &f, int actions, exception_head *x, context &c)
{
	return int(call(reinterpret_cast<const void *>(f.personality), { 1, uint64_t(actions), x->exception_class, uint64_t(x), uint64_t(&c) }));
}

// to the handler's frame, each one's clean-up on the way; only back when it cannot
int phase_2(context c, exception_head *x)
{
	for (;;) {
		context caller;
		frame_info f;
		if (!step(c, f, caller)) return fatal_2;
		const bool there = c.cfa == x->private_2;
		if (f.personality) {
			const int r = personality(f, act_cleanup | (there ? act_handler : 0), x, c);
			if (r == install_context) {
				// its registers as they were where it called, but for those its personality set (rax, rdx and rip)
				elf_unwind_install(c.r);
			}
			if (r != go_on) return fatal_2;
		}
		if (there) fatal("[elf] an exception's handler is gone");
		c = caller;
	}
}

int raise(const context &at, exception_head *x)
{
	context c = at;
	for (;;) {
		context caller;
		frame_info f;
		if (!step(c, f, caller)) return end_of_stack;
		if (f.personality) {
			const int r = personality(f, act_search, x, c);
			if (r == handler_found) break;
			if (r != go_on) return fatal_1;
		}
		c = caller;
	}
	x->private_1 = 0;
	x->private_2 = c.cfa;
	return phase_2(at, x);
}

// ---- what the personality routine asks of a context

uint64_t get_lsda(const context *c) { return c->lsda; }
uint64_t get_start(const context *c) { return c->start; }
uint64_t get_ip(const context *c) { return c->r[R_RIP]; }
uint64_t get_ip_info(const context *c, int *before) { *before = c->signal; return c->r[R_RIP]; }
uint64_t get_cfa(const context *c) { return c->cfa; }
uint64_t get_gr(const context *c, int i) { return i >= 0 && i < k_regs ? c->r[i] : 0; }
void set_gr(context *c, int i, uint64_t v) { if (i >= 0 && i < k_regs) c->r[i] = v; }
void set_ip(context *c, uint64_t v) { c->r[R_RIP] = v; }
uint64_t no_base(const context *) { return 0; }
void delete_exception(exception_head *x)
{
	if (x->cleanup) call(x->cleanup, { foreign_caught, uint64_t(x) });
}

} // namespace

// regs: the program's registers at its call (elf_abi.asm); how: 0 raise, 1 resume, 2 resume or rethrow
extern "C" int elf_unwind_enter(const uint64_t *regs, void *exception, int how)
{
	exception_head *x = static_cast<exception_head *>(exception);
	context c;
	memcpy(c.r, regs, sizeof c.r);
	if (how == 0 || (how == 2 && !x->private_2)) return raise(c, x);
	if (how == 2) return raise(c, x);
	phase_2(c, x);
	fatal("[elf] an exception's clean-up did not go on");
}

void register_unwind()
{
#define S(n, f, sig) { n, reinterpret_cast<void *>(&f), sig }
	static const fn_entry fns[] = {
		{ "_Unwind_RaiseException", reinterpret_cast<void *>(&elf_unwind_raise), nullptr },
		{ "_Unwind_Resume", reinterpret_cast<void *>(&elf_unwind_resume), nullptr },
		{ "_Unwind_Resume_or_Rethrow", reinterpret_cast<void *>(&elf_unwind_rethrow), nullptr },
		S("_Unwind_DeleteException", delete_exception, "v:p"),
		S("_Unwind_GetLanguageSpecificData", get_lsda, "i:p"),
		S("_Unwind_GetRegionStart", get_start, "i:p"),
		S("_Unwind_GetIP", get_ip, "i:p"),
		S("_Unwind_GetIPInfo", get_ip_info, "i:pp"),
		S("_Unwind_GetCFA", get_cfa, "i:p"),
		S("_Unwind_GetGR", get_gr, "i:pi"),
		S("_Unwind_SetGR", set_gr, "v:pii"),
		S("_Unwind_SetIP", set_ip, "v:pi"),
		S("_Unwind_GetDataRelBase", no_base, "i:p"),
		S("_Unwind_GetTextRelBase", no_base, "i:p"),
	};
#undef S
	provide("libgcc_s.so.1", fns, sizeof fns / sizeof fns[0]);
}

} // namespace elf_host
