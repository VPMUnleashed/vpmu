// license:BSD-3-Clause

// VPMU's ELF host - libm: the C runtime's functions. Linux's long is 64-bit (lrint, lround), its long double is
// x87's 80 bits (frexpl: through a double, which the program's use of it allows), and its rounding modes are the
// x87 control word's bits. A program built with -ffinite-math-only against a glibc before 2.31 (Pinball Brothers':
// libvorbis, GStreamer's) calls __pow_finite and the like: the same functions.

#include "elf_host.h"

#include <cfenv>
#include <cmath>
#include <xmmintrin.h>

namespace elf_host {

namespace {

#define D1(n) double m_##n(double x) { return ::n(x); }
#define F1(n) float m_##n(float x) { return ::n(x); }
#define D2(n) double m_##n(double x, double y) { return ::n(x, y); }
#define F2(n) float m_##n(float x, float y) { return ::n(x, y); }
D1(acos) F1(acosf) D1(asin) F1(asinf) D1(atan) F1(atanf) D2(atan2) F2(atan2f) D1(cbrt) F1(cbrtf) D1(ceil) F1(ceilf)
D1(cos) F1(cosf) D1(cosh) D1(exp) D1(exp2) F1(exp2f) F1(expf) D1(fabs) D1(floor) F1(floorf) D2(fmod) F2(fmodf)
D2(hypot) F2(hypotf) D1(log) D1(log10) F1(log10f) D1(log2) F1(log2f) F1(logf) D2(pow) F2(powf) D1(rint) F1(rintf) D1(round) F1(roundf)
D1(sin) F1(sinf) D1(sinh) D1(sqrt) F1(sqrtf) D1(tan) F1(tanf) D1(tanh) D1(trunc) F1(truncf)
double m_exp10(double x) { return ::pow(10.0, x); }
float m_fminf(float x, float y) { return ::fminf(x, y); }
float m_fmaxf(float x, float y) { return ::fmaxf(x, y); }
double m_frexp(double x, int *e) { return frexp(x, e); }
double m_frexpl(double x, int *e) { return frexp(x, e); }
double m_ldexp(double x, int e) { return ldexp(x, e); }
float m_ldexpf(float x, int e) { return ldexpf(x, e); }
double m_scalbn(double x, int e) { return scalbn(x, e); }
float m_scalbnf(float x, int e) { return scalbnf(x, e); }
double m_modf(double x, double *i) { return modf(x, i); }
int64_t m_lrint(double x) { return llrint(x); }
int64_t m_llrint(double x) { return llrint(x); }
int64_t m_lrintf(float x) { return llrintf(x); }
int64_t m_lround(double x) { return llround(x); }
int64_t m_lroundf(float x) { return llroundf(x); }
void m_sincos(double x, double *s, double *c) { *s = sin(x); *c = cos(x); }
void m_sincosf(float x, float *s, float *c) { *s = sinf(x); *c = cosf(x); }
// FE_TONEAREST 0, FE_DOWNWARD 0x400, FE_UPWARD 0x800, FE_TOWARDZERO 0xc00: the x87 and SSE rounding bits
int m_fegetround() { return int((_mm_getcsr() >> 3) & 0xc00); }
int m_fesetround(int r)
{
	if (r & ~0xc00) return 1;
	_mm_setcsr((_mm_getcsr() & ~0x6000u) | (unsigned(r) << 3));
	unsigned cw;
	_controlfp_s(&cw, 0, 0);
	static const unsigned rc[] = { _RC_NEAR, _RC_DOWN, _RC_UP, _RC_CHOP };
	_controlfp_s(&cw, rc[r >> 10], _MCW_RC);
	return 0;
}

} // namespace

void register_math()
{
#define M(n, sig) { #n, reinterpret_cast<void *>(&m_##n), sig }
	static const fn_entry fns[] = {
		M(acos, "d:d"), M(acosf, "f:f"), M(asin, "d:d"), M(asinf, "f:f"), M(atan, "d:d"), M(atanf, "f:f"),
		M(atan2, "d:dd"), M(atan2f, "f:ff"), M(cbrt, "d:d"), M(cbrtf, "f:f"), M(ceil, "d:d"), M(ceilf, "f:f"),
		M(cos, "d:d"), M(cosf, "f:f"), M(cosh, "d:d"), M(exp, "d:d"), M(exp2, "d:d"), M(exp2f, "f:f"),
		M(expf, "f:f"), M(fabs, "d:d"), M(floor, "d:d"), M(floorf, "f:f"), M(fmod, "d:dd"), M(fmodf, "f:ff"),
		M(hypot, "d:dd"), M(log, "d:d"), M(log10, "d:d"), M(log10f, "f:f"), M(log2, "d:d"), M(log2f, "f:f"),
		M(logf, "f:f"), M(pow, "d:dd"), M(powf, "f:ff"), M(rint, "d:d"), M(rintf, "f:f"), M(round, "d:d"), M(roundf, "f:f"),
		M(sin, "d:d"), M(sinf, "f:f"), M(sinh, "d:d"), M(sqrt, "d:d"), M(sqrtf, "f:f"), M(tan, "d:d"),
		M(tanf, "f:f"), M(tanh, "d:d"), M(trunc, "d:d"), M(truncf, "f:f"), M(frexp, "d:dp"), M(frexpl, "L:Lp"),
		M(ldexp, "d:di"), M(ldexpf, "f:fi"), M(scalbn, "d:di"), M(scalbnf, "f:fi"), M(modf, "d:dp"),
		M(lrint, "i:d"), M(llrint, "i:d"), M(lrintf, "i:f"), M(hypotf, "f:ff"), M(fmaxf, "f:ff"), M(lround, "i:d"), M(lroundf, "i:f"), M(sincos, "v:dpp"), M(sincosf, "v:fpp"),
		M(fegetround, "i:"), M(fesetround, "i:i"), M(exp10, "d:d"), M(fminf, "f:ff"),
	};
#undef M
	provide("libm.so.6", fns, sizeof fns / sizeof fns[0]);
#define F(n, sig) { "__" #n "_finite", reinterpret_cast<void *>(&m_##n), sig }
	static const fn_entry finite[] = {
		F(acos, "d:d"), F(acosf, "f:f"), F(asin, "d:d"), F(asinf, "f:f"), F(atan2, "d:dd"), F(atan2f, "f:ff"),
		F(cosh, "d:d"), F(exp, "d:d"), F(expf, "f:f"), F(exp2, "d:d"), F(exp2f, "f:f"), F(fmod, "d:dd"),
		F(fmodf, "f:ff"), F(hypot, "d:dd"), F(log, "d:d"), F(logf, "f:f"), F(log10, "d:d"), F(log10f, "f:f"),
		F(log2, "d:d"), F(log2f, "f:f"), F(pow, "d:dd"), F(powf, "f:ff"), F(sinh, "d:d"), F(sqrt, "d:d"),
		F(sqrtf, "f:f"),
	};
#undef F
	provide("libm.so.6", finite, sizeof finite / sizeof finite[0]);
}

} // namespace elf_host
