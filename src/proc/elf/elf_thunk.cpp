// license:BSD-3-Clause

// VPMU's ELF host - thunks: System V calls of the program's into functions of ours (Windows x64), made at run time
// from each function's signature, and our calls into the program's code.
//
// A thunk keeps every argument register of the call (rdi, rsi, rdx, rcx, r8, r9, xmm0-7) in its frame, then
// loads each argument where Windows wants it: by position, the first four in rcx, rdx, r8, r9 or xmm0-3, the rest
// on the stack above a 32-byte home area. A variadic function gets the call's own va_list as System V lays it out
// (the registers as kept, then the caller's stack), as one more argument. Registers System V wants kept (rbx, rbp,
// r12-r15) Windows keeps too, and the thunk restores rsp, so the program sees an ordinary function.
//
// A call whose stack is 8 off System V's alignment (code added to a program by hand: Heighway Pinball's Alien 1.8)
// has a thunk's body of its own, its frame 8 bytes longer: Linux's libraries mostly do not mind, ours would crash.
//
// VPMU_ELF_TRACE_CALLS=1 logs the program's calls into ours (name and first three arguments, 4000 a thread) on
// the threads that asked for it with trace_this_thread (the P-ROC link's, from its open); =all on every thread.

#include "elf_host.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cmath>
#include <cstring>
#include <mutex>

extern "C" uint64_t elf_call(const void *fn, const uint64_t *args, uint64_t nargs, const double *fargs, uint64_t nfargs);

namespace elf_host {

namespace {

enum reg { RAX = 0, RCX = 1, RDX = 2, RSP = 4, RSI = 6, RDI = 7, R8 = 8, R9 = 9 };
const int sysv_gp[6] = { RDI, RSI, RDX, RCX, R8, R9 };
const int ms_gp[4] = { RCX, RDX, R8, R9 };

struct emitter {
	uint8_t b[1536];
	size_t n = 0;
	void u8(uint8_t v) { b[n++] = v; }
	void u32(uint32_t v) { memcpy(b + n, &v, 4); n += 4; }
	void u64(uint64_t v) { memcpy(b + n, &v, 8); n += 8; }
	// op r64 <-> [rsp+disp32]
	void rsp_op(uint8_t opcode, int r) { u8(0x48 | (r >= 8 ? 4 : 0)); u8(opcode); u8(0x84 | ((r & 7) << 3)); u8(0x24); }
	void store(int disp, int r) { rsp_op(0x89, r); u32(disp); }        // mov [rsp+disp], r
	void load(int r, int disp) { rsp_op(0x8B, r); u32(disp); }         // mov r, [rsp+disp]
	void lea(int r, int disp) { rsp_op(0x8D, r); u32(disp); }          // lea r, [rsp+disp]
	void xmm_op(uint8_t op, int x, int disp) {
		u8(0xF2);
		if (x >= 8) u8(0x44);
		u8(0x0F); u8(op); u8(0x84 | ((x & 7) << 3)); u8(0x24); u32(disp);
	}
	void xstore(int disp, int x) { xmm_op(0x11, x, disp); }            // movsd [rsp+disp], xmm
	void xload(int x, int disp) { xmm_op(0x10, x, disp); }             // movsd xmm, [rsp+disp]
	void store_imm32(int disp, uint32_t v) { u8(0xC7); u8(0x84); u8(0x24); u32(disp); u32(v); }
	void sub_rsp(int v) { u8(0x48); u8(0x81); u8(0xEC); u32(v); }
	void add_rsp(int v) { u8(0x48); u8(0x81); u8(0xC4); u32(v); }
	void fld80(int disp) { u8(0xDB); u8(0xAC); u8(0x24); u32(disp); }  // fld tbyte [rsp+disp]
	void fstp64(int disp) { u8(0xDD); u8(0x9C); u8(0x24); u32(disp); } // fstp qword [rsp+disp]
	void fld64(int disp) { u8(0xDD); u8(0x84); u8(0x24); u32(disp); }  // fld qword [rsp+disp]
	void call_abs(const void *f) { u8(0x48); u8(0xB8); u64(uint64_t(f)); u8(0xFF); u8(0xD0); }
	void ret() { u8(0xC3); }
};

std::mutex g_lock;
uint8_t *g_code = nullptr;
size_t g_used = 0, g_size = 0;

void *place(const emitter &e)
{
	std::lock_guard<std::mutex> l(g_lock);
	if (!g_code || g_used + e.n + 16 > g_size) {
		g_size = 1 << 20;
		g_code = static_cast<uint8_t *>(VirtualAlloc(nullptr, g_size, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
		if (!g_code) fatal("no memory for thunks");
		g_used = 0;
	}
	uint8_t *p = g_code + g_used;
	memcpy(p, e.b, e.n);
	g_used = (g_used + e.n + 15) & ~size_t(15);
	FlushInstructionCache(GetCurrentProcess(), p, e.n);
	return p;
}

bool trace_all()
{
	static const bool all = getenv("VPMU_ELF_TRACE_CALLS") && !strcmp(getenv("VPMU_ELF_TRACE_CALLS"), "all");
	return all;
}
thread_local bool t_traced = trace_all();
thread_local int t_traced_n = 0;
// every call of a traced thunk, before ours runs: its name and the first three integer arguments as passed
void traced_call(const char *name, const uint64_t *saved)
{
	if (!t_traced || t_traced_n >= 4000) return;
	t_traced_n++;
	log("[call] t%lu %s(%llx, %llx, %llx)", GetCurrentThreadId(), name, (unsigned long long)saved[0], (unsigned long long)saved[1],
		(unsigned long long)saved[2]);
}

} // namespace

void trace_this_thread(bool on) { t_traced = on; }

void *thunk(void *impl, const char *sig, const char *traced_name)
{
	const char ret = sig[0];
	if (!sig[0] || sig[1] != ':') fatal("a thunk's signature is not R:ARGS: %s", sig);
	const char *args = sig + 2;
	size_t nargs = strlen(args);
	const bool variadic = nargs && args[nargs - 1] == '.';
	if (variadic) nargs--;
	const size_t ms_positions = nargs + (variadic ? 1 : 0);
	const int ms_stack = ms_positions > 4 ? int(ms_positions - 4) : 0;
	// the frame: home area, Windows stack arguments, the kept registers (System V's register save area: 6 x 8,
	// then 8 x 16), the va_list, a scratch slot
	const int at_args = 32, at_save = (at_args + 8 * ms_stack + 15) & ~15, at_va = at_save + 176, at_tmp = at_va + 24;
	int frame = at_tmp + 8;
	if (frame % 16 != 8) frame += 8;

	emitter e;
	e.u8(0x40); e.u8(0xF6); e.u8(0xC4); e.u8(8);   // test spl, 8 (rsp is 8 off a multiple of 16 in an aligned call)
	e.u8(0x0F); e.u8(0x84);                        // jz the second body
	const size_t jump = e.n;
	e.u32(0);
	for (const bool aligned : { true, false }) {
		if (!aligned) { const uint32_t to = uint32_t(e.n - jump - 4); memcpy(e.b + jump, &to, 4); frame += 8; }
		const int above = frame + 8; // the caller's stack arguments, from rsp after the sub
		e.sub_rsp(frame);
		for (int i = 0; i < 6; i++) e.store(at_save + 8 * i, sysv_gp[i]);
		for (int i = 0; i < 8; i++) e.xstore(at_save + 48 + 16 * i, i);
		if (traced_name) {
			// every argument register is kept in the frame above, and each is loaded from there below
			e.u8(0x48); e.u8(0xB9); e.u64(uint64_t(traced_name)); // mov rcx, name
			e.lea(RDX, at_save);
			e.call_abs(reinterpret_cast<const void *>(&traced_call));
		}
		int gp = 0, fp = 0, stack = 0;
		for (size_t p = 0; p < nargs; p++) {
			const char c = args[p];
			const bool is_float = c == 'd' || c == 'f' || c == 'L';
			int src;
			if (c == 'L') {
				stack = (stack + 15) & ~15;
				e.fld80(above + stack);
				e.fstp64(at_tmp);
				src = at_tmp;
				stack += 16;
			} else if (is_float) {
				src = fp < 8 ? at_save + 48 + 16 * fp++ : above + (stack += 8) - 8;
			} else if (c == 'i' || c == 'p') {
				src = gp < 6 ? at_save + 8 * gp++ : above + (stack += 8) - 8;
			} else {
				fatal("a thunk's signature has an argument of kind '%c': %s", c, sig);
			}
			if (p < 4) {
				if (is_float) e.xload(int(p), src);
				else e.load(ms_gp[p], src);
			} else {
				if (is_float) { e.xload(8, src); e.xstore(at_args + 8 * int(p - 4), 8); }
				else { e.load(RAX, src); e.store(at_args + 8 * int(p - 4), RAX); }
			}
		}
		if (variadic) {
			e.store_imm32(at_va, uint32_t(8 * gp));
			e.store_imm32(at_va + 4, uint32_t(48 + 16 * fp));
			e.lea(RAX, above + stack);
			e.store(at_va + 8, RAX);
			e.lea(RAX, at_save);
			e.store(at_va + 16, RAX);
			if (nargs < 4) e.lea(ms_gp[nargs], at_va);
			else { e.lea(RAX, at_va); e.store(at_args + 8 * int(nargs - 4), RAX); }
		}
		e.call_abs(impl);
		if (ret == 'L') { e.xstore(at_tmp, 0); e.fld64(at_tmp); }
		else if (ret != 'v' && ret != 'i' && ret != 'p' && ret != 'd' && ret != 'f') fatal("a thunk's return kind '%c': %s", ret, sig);
		e.add_rsp(frame);
		e.ret();
	}
	return place(e);
}

void *thunk_closure(void *impl, const void *arg)
{
	emitter e;
	e.u8(0x55); e.u8(0x48); e.u8(0x89); e.u8(0xE5);                    // push rbp; mov rbp, rsp
	e.u8(0x48); e.u8(0x83); e.u8(0xE4); e.u8(0xF0); e.sub_rsp(32);     // and rsp, -16
	e.u8(0x48); e.u8(0xB9); e.u64(uint64_t(arg)); // mov rcx, arg
	e.call_abs(impl);
	e.u8(0xC9);                                   // leave
	e.ret();
	return place(e);
}

uint64_t va_u64(sysv_va *v)
{
	uint64_t r;
	if (v->gp_offset < 48) { memcpy(&r, v->reg_save + v->gp_offset, 8); v->gp_offset += 8; }
	else { memcpy(&r, v->overflow, 8); v->overflow += 8; }
	return r;
}

double va_f64(sysv_va *v)
{
	double r;
	if (v->fp_offset < 176) { memcpy(&r, v->reg_save + v->fp_offset, 8); v->fp_offset += 16; }
	else { memcpy(&r, v->overflow, 8); v->overflow += 8; }
	return r;
}

double f80_to_double(const uint8_t *p)
{
	uint64_t mant;
	uint16_t se;
	memcpy(&mant, p, 8);
	memcpy(&se, p + 8, 2);
	const bool neg = se & 0x8000;
	const int ex = se & 0x7fff;
	double r;
	if (ex == 0 && mant == 0) r = 0.0;
	else if (ex == 0x7fff) r = (mant << 1) ? NAN : INFINITY;
	else r = ldexp(double(mant), ex - 16383 - 63);
	return neg ? -r : r;
}

double va_f80(sysv_va *v)
{
	v->overflow = reinterpret_cast<uint8_t *>((uintptr_t(v->overflow) + 15) & ~uintptr_t(15));
	const double r = f80_to_double(v->overflow);
	v->overflow += 16;
	return r;
}

uint64_t call_v(const void *fn, const uint64_t *args, size_t n, const double *fargs, size_t nf)
{
	uint64_t a[16] = {};
	if (n > 16) fatal("a call into the program with %zu arguments", n);
	for (size_t i = 0; i < n; i++) a[i] = args[i];
	double f[8] = {};
	for (size_t i = 0; i < nf && i < 8; i++) f[i] = fargs[i];
	return elf_call(fn, a, n < 6 ? 6 : n, nf ? f : nullptr, nf);
}

uint64_t call(const void *fn, std::initializer_list<uint64_t> args)
{
	return call_v(fn, args.begin(), args.size());
}

} // namespace elf_host
