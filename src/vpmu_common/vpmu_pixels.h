// license:BSD-3-Clause
//
// VPMU's pixel helpers, for the subsystems that draw a game's screen themselves: P-ROC's American Pinball display
// (src/proc/av), Chicago Gaming's FunHouse 2.0 panels (src/cgc) and Spike 2's video textures (src/spike2). Pictures
// are 0xAARRGGBB in a uint32_t (B, G, R, A in memory), top row first; "premultiplied" ones have their colours scaled
// by their alpha. SSE2 where the build has it (every x64 build), SSE4.1 where it has that too (not VPMU's builds),
// NEON on ARM through sse2neon (its SSE2 paths, as core_rgb.h has it); the plain code gives the same results elsewhere.
// Header only, C++17; decoding a picture file is vpmu_image.h's.

#ifndef VPMU_COMMON_PIXELS_H
#define VPMU_COMMON_PIXELS_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#define VPMU_PIXELS_SSE2 1
#elif (defined(_M_ARM64) || defined(__aarch64__) || defined(__arm64__) || defined(_M_ARM) || defined(__arm__)) && (!defined(__ARM_ARCH) || __ARM_ARCH >= 7)
#include "../../ext/sse2neon.h"   // the SSE2 paths, each instruction as NEON's (the same results)
#define VPMU_PIXELS_SSE2 1
#endif
#if defined(__SSE4_1__)   // only where the compiler sets it (GCC, Clang: -msse4.1, x86-64-v2 and up); VPMU's builds ask
                          // for SSE2 only, and MSVC sets none of these macros: the SSE2 code is what runs
#include <smmintrin.h>
#endif

namespace vpmu_pixels {

// ------------------------------------------------------------------------------------------- dividing by 255
// n / 255 exactly, as (n + 1 + (n >> 8)) >> 8, for any n below 65535: every product of two bytes, with 127 added
inline uint32_t div255(uint32_t n) { return (n + 1 + (n >> 8)) >> 8; }

#ifdef VPMU_PIXELS_SSE2
// the same in each 16-bit lane
inline __m128i div255_epu16(__m128i n)
{
	return _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(n, _mm_set1_epi16(1)), _mm_srli_epi16(n, 8)), 8);
}

// the low eight bytes of v as 16-bit lanes
inline __m128i widen_lo(__m128i v)
{
#ifdef __SSE4_1__
	return _mm_cvtepu8_epi16(v);
#else
	return _mm_unpacklo_epi8(v, _mm_setzero_si128());
#endif
}
#endif

// ------------------------------------------------------------------------------------------- premultiplying
// one pixel: each colour * alpha / 255, rounded to nearest
inline uint32_t premul(uint32_t r, uint32_t g, uint32_t b, uint32_t a)
{
	return (a << 24) | (div255(r * a + 127) << 16) | (div255(g * a + 127) << 8) | div255(b * a + 127);
}

// n pixels' colours scaled by the alpha given for each (alpha: a byte a pixel; the pixels' own alpha is replaced).
// True when every alpha is 255 (the pixels left as they were, but for their alpha byte)
inline bool premultiply_by(uint32_t *px, const uint8_t *alpha, size_t n)
{
	bool opaque = true;
	size_t i = 0;
#ifdef VPMU_PIXELS_SSE2
	const __m128i zero = _mm_setzero_si128(), n127 = _mm_set1_epi16(127), rgb = _mm_set1_epi32(0x00FFFFFF);
	for (; i + 4 <= n; i += 4) {
		int four;
		memcpy(&four, alpha + i, 4);
		if (four == -1) {   // all four opaque
			_mm_storeu_si128(reinterpret_cast<__m128i *>(px + i), _mm_or_si128(_mm_loadu_si128(reinterpret_cast<const __m128i *>(px + i)), _mm_set1_epi32(int(0xFF000000u))));
			continue;
		}
		opaque = false;
		const __m128i a16 = _mm_unpacklo_epi8(_mm_cvtsi32_si128(four), zero), aa = _mm_unpacklo_epi16(a16, a16);
		const __m128i c = _mm_loadu_si128(reinterpret_cast<const __m128i *>(px + i));
		const __m128i lo = div255_epu16(_mm_add_epi16(_mm_mullo_epi16(widen_lo(c), _mm_unpacklo_epi32(aa, aa)), n127));
		const __m128i hi = div255_epu16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(c, zero), _mm_unpackhi_epi32(aa, aa)), n127));
		const __m128i out = _mm_or_si128(_mm_and_si128(_mm_packus_epi16(lo, hi), rgb), _mm_slli_epi32(_mm_unpacklo_epi16(a16, zero), 24));
		_mm_storeu_si128(reinterpret_cast<__m128i *>(px + i), out);
	}
#endif
	for (; i < n; i++) {
		const uint32_t a = alpha[i], c = px[i];
		if (a != 255) opaque = false;
		px[i] = premul((c >> 16) & 255, (c >> 8) & 255, c & 255, a);
	}
	return opaque;
}

// n pixels premultiplied in place by their own alpha; true when every alpha is 255
inline bool premultiply(uint32_t *px, size_t n)
{
	bool opaque = true;
	size_t i = 0;
#ifdef VPMU_PIXELS_SSE2
	const __m128i zero = _mm_setzero_si128(), n127 = _mm_set1_epi16(127), rgb = _mm_set1_epi32(0x00FFFFFF), ones = _mm_set1_epi32(-1);
	const __m128i amask = _mm_set1_epi32(int(0xFF000000u));
	for (; i + 4 <= n; i += 4) {
		const __m128i c = _mm_loadu_si128(reinterpret_cast<const __m128i *>(px + i));
		if (_mm_movemask_epi8(_mm_cmpeq_epi32(_mm_or_si128(c, rgb), ones)) == 0xFFFF) continue;   // all four opaque
		opaque = false;
		// each pixel's alpha in its four 16-bit lanes
		const __m128i lo = widen_lo(c), hi = _mm_unpackhi_epi8(c, zero);
		const __m128i alo = _mm_shufflehi_epi16(_mm_shufflelo_epi16(lo, 0xff), 0xff), ahi = _mm_shufflehi_epi16(_mm_shufflelo_epi16(hi, 0xff), 0xff);
		const __m128i plo = div255_epu16(_mm_add_epi16(_mm_mullo_epi16(lo, alo), n127));
		const __m128i phi = div255_epu16(_mm_add_epi16(_mm_mullo_epi16(hi, ahi), n127));
		_mm_storeu_si128(reinterpret_cast<__m128i *>(px + i), _mm_or_si128(_mm_and_si128(_mm_packus_epi16(plo, phi), rgb), _mm_and_si128(c, amask)));
	}
#endif
	for (; i < n; i++) {
		const uint32_t c = px[i], a = c >> 24;
		if (a == 255) continue;
		opaque = false;
		px[i] = premul((c >> 16) & 255, (c >> 8) & 255, c & 255, a);
	}
	return opaque;
}

// ------------------------------------------------------------------------------------------- blending
// a premultiplied source over an opaque target, the source weighed k/255; set_alpha: the alpha the target's pixels
// are given (0, or 0xFF000000 for a target that keeps its pixels opaque)
inline uint32_t over(uint32_t d, uint32_t s, uint32_t k, uint32_t set_alpha = 0)
{
	if (k != 255) {
		const uint32_t rb = (((s & 0x00FF00FFu) * k + 0x00800080u) >> 8) & 0x00FF00FFu;
		const uint32_t ag = (((s >> 8) & 0x00FF00FFu) * k + 0x00800080u) & 0xFF00FF00u;
		s = rb | ag;
	}
	const uint32_t sa = s >> 24;
	if (sa == 0) return d;
	if (sa == 255) return (s & 0x00FFFFFFu) | set_alpha;
	const uint32_t inv = 255 - sa;
	const uint32_t rb = ((((d & 0x00FF00FFu) * inv + 0x00800080u) >> 8) & 0x00FF00FFu) + (s & 0x00FF00FFu);
	const uint32_t g = ((((d & 0x0000FF00u) * inv + 0x00008000u) >> 8) & 0x0000FF00u) + (s & 0x0000FF00u);
	return (rb & 0x00FF00FFu) | (g & 0x0000FF00u) | set_alpha;
}

// two premultiplied pixels mixed, t/256 of b
inline uint32_t mix(uint32_t a, uint32_t b, uint32_t t)
{
	const uint32_t rb = ((a & 0x00FF00FFu) * (256 - t) + (b & 0x00FF00FFu) * t) >> 8;
	const uint32_t ag = ((a >> 8) & 0x00FF00FFu) * (256 - t) + ((b >> 8) & 0x00FF00FFu) * t;
	return (rb & 0x00FF00FFu) | (ag & 0xFF00FF00u);
}

#ifdef VPMU_PIXELS_SSE2
// over() four pixels at a time, its results exactly
inline __m128i over4(__m128i d, __m128i s, __m128i k, bool weigh, __m128i set_alpha)
{
	const __m128i zero = _mm_setzero_si128(), half = _mm_set1_epi16(128), rgb = _mm_set1_epi32(0x00FFFFFF);
	if (weigh) {
		const __m128i lo = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(widen_lo(s), k), half), 8);
		const __m128i hi = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(s, zero), k), half), 8);
		s = _mm_packus_epi16(lo, hi);
	}
	const __m128i none = _mm_cmpeq_epi32(_mm_srli_epi32(s, 24), zero);   // clear: the target stays
#ifdef __SSE4_1__
	// each pixel's 255 - alpha in its four 16-bit lanes (SSSE3's byte shuffle), the target widened (SSE4.1), the clear
	// ones' target kept by a byte blend
	const __m128i a_lo = _mm_shuffle_epi8(s, _mm_setr_epi8(3, -1, 3, -1, 3, -1, 3, -1, 7, -1, 7, -1, 7, -1, 7, -1));
	const __m128i a_hi = _mm_shuffle_epi8(s, _mm_setr_epi8(11, -1, 11, -1, 11, -1, 11, -1, 15, -1, 15, -1, 15, -1, 15, -1));
	const __m128i c255 = _mm_set1_epi16(255);
	const __m128i dl = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_cvtepu8_epi16(d), _mm_sub_epi16(c255, a_lo)), half), 8);
	const __m128i dh = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(d, zero), _mm_sub_epi16(c255, a_hi)), half), 8);
	const __m128i r = _mm_or_si128(_mm_and_si128(_mm_add_epi8(_mm_packus_epi16(dl, dh), s), rgb), set_alpha);
	return _mm_blendv_epi8(r, d, none);
#else
	__m128i inv = _mm_sub_epi32(_mm_set1_epi32(255), _mm_srli_epi32(s, 24));
	inv = _mm_or_si128(inv, _mm_slli_epi32(inv, 16));
	const __m128i dl = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(d, zero), _mm_unpacklo_epi32(inv, inv)), half), 8);
	const __m128i dh = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(d, zero), _mm_unpackhi_epi32(inv, inv)), half), 8);
	const __m128i r = _mm_or_si128(_mm_and_si128(_mm_add_epi8(_mm_packus_epi16(dl, dh), s), rgb), set_alpha);
	return _mm_or_si128(_mm_and_si128(none, d), _mm_andnot_si128(none, r));
#endif
}
#endif

// n premultiplied pixels over the target's, weighed k/255 (four at a time: all clear ones skipped, all opaque ones
// copied); set_alpha as over()'s
inline void over_row(uint32_t *d, const uint32_t *s, int n, uint32_t k, uint32_t set_alpha = 0)
{
	int x = 0;
#ifdef VPMU_PIXELS_SSE2
	const __m128i kk = _mm_set1_epi16(short(k)), zero = _mm_setzero_si128(), ones = _mm_set1_epi32(-1), rgb = _mm_set1_epi32(0x00FFFFFF);
	const __m128i sa = _mm_set1_epi32(int(set_alpha));
	for (; x + 4 <= n; x += 4) {
		const __m128i p = _mm_loadu_si128(reinterpret_cast<const __m128i *>(s + x));
		if (_mm_movemask_epi8(_mm_cmpeq_epi32(p, zero)) == 0xFFFF) continue;   // all four clear: the target stays
		__m128i *to = reinterpret_cast<__m128i *>(d + x);
		if (k == 255 && _mm_movemask_epi8(_mm_cmpeq_epi32(_mm_or_si128(p, rgb), ones)) == 0xFFFF)   // all opaque
			_mm_storeu_si128(to, _mm_or_si128(_mm_and_si128(p, rgb), sa));
		else
			_mm_storeu_si128(to, over4(_mm_loadu_si128(to), p, kk, k != 255, sa));
	}
#endif
	for (; x < n; x++) d[x] = over(d[x], s[x], k, set_alpha);
}

// a straight-alpha source over an opaque target as SDL's blend mode sums it: each colour (s * a + d * (255 - a)) / 255
// rounded to nearest, a the source's alpha weighed k/255 (rounded); a clear one leaves the target as it was. set_alpha as
// over()'s. (FunHouse 2.0's panels: SDL's own sums, which the premultiplied over() comes within a level or two of)
inline uint32_t blend_straight(uint32_t d, uint32_t s, uint32_t k, uint32_t set_alpha = 0)
{
	uint32_t a = s >> 24;
	if (k != 255) a = div255(a * k + 127);
	if (a == 0) return d;
	if (a == 255) return (s & 0x00FFFFFFu) | set_alpha;
	const uint32_t inv = 255 - a;
	const auto ch = [&](int at) { return div255(((s >> at) & 255) * a + ((d >> at) & 255) * inv + 127) << at; };
	return ch(16) | ch(8) | ch(0) | set_alpha;
}

#ifdef VPMU_PIXELS_SSE2
// blend_straight() four pixels at a time, its results exactly (each sum below 65535: div255's range)
inline __m128i blend_straight4(__m128i d, __m128i s, __m128i k, bool weigh, __m128i set_alpha)
{
	const __m128i zero = _mm_setzero_si128(), c255 = _mm_set1_epi16(255), n127 = _mm_set1_epi16(127), rgb = _mm_set1_epi32(0x00FFFFFF);
	const __m128i slo = widen_lo(s), shi = _mm_unpackhi_epi8(s, zero), dlo = widen_lo(d), dhi = _mm_unpackhi_epi8(d, zero);
	// each pixel's alpha in its four 16-bit lanes, weighed
	__m128i alo = _mm_shufflehi_epi16(_mm_shufflelo_epi16(slo, 0xff), 0xff), ahi = _mm_shufflehi_epi16(_mm_shufflelo_epi16(shi, 0xff), 0xff);
	if (weigh) {
		alo = div255_epu16(_mm_add_epi16(_mm_mullo_epi16(alo, k), n127));
		ahi = div255_epu16(_mm_add_epi16(_mm_mullo_epi16(ahi, k), n127));
	}
	const __m128i lo = div255_epu16(_mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(slo, alo), _mm_mullo_epi16(dlo, _mm_sub_epi16(c255, alo))), n127));
	const __m128i hi = div255_epu16(_mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(shi, ahi), _mm_mullo_epi16(dhi, _mm_sub_epi16(c255, ahi))), n127));
	const __m128i r = _mm_or_si128(_mm_and_si128(_mm_packus_epi16(lo, hi), rgb), set_alpha);
	const __m128i none = _mm_cmpeq_epi32(_mm_packus_epi16(alo, ahi), zero);   // clear after weighing: the target stays
	return _mm_or_si128(_mm_and_si128(none, d), _mm_andnot_si128(none, r));
}
#endif

// n straight-alpha pixels over the target's as blend_straight() (four at a time: all clear ones skipped, all opaque ones
// copied)
inline void blend_straight_row(uint32_t *d, const uint32_t *s, int n, uint32_t k, uint32_t set_alpha = 0)
{
	int x = 0;
#ifdef VPMU_PIXELS_SSE2
	const __m128i kk = _mm_set1_epi16(short(k)), zero = _mm_setzero_si128(), amask = _mm_set1_epi32(int(0xFF000000u)), rgb = _mm_set1_epi32(0x00FFFFFF);
	const __m128i sa = _mm_set1_epi32(int(set_alpha));
	for (; x + 4 <= n; x += 4) {
		const __m128i p = _mm_loadu_si128(reinterpret_cast<const __m128i *>(s + x)), a = _mm_and_si128(p, amask);
		if (_mm_movemask_epi8(_mm_cmpeq_epi32(a, zero)) == 0xFFFF) continue;   // all four clear: the target stays
		__m128i *to = reinterpret_cast<__m128i *>(d + x);
		if (k == 255 && _mm_movemask_epi8(_mm_cmpeq_epi32(a, amask)) == 0xFFFF)   // all opaque
			_mm_storeu_si128(to, _mm_or_si128(_mm_and_si128(p, rgb), sa));
		else
			_mm_storeu_si128(to, blend_straight4(_mm_loadu_si128(to), p, kk, k != 255, sa));
	}
#endif
	for (; x < n; x++) d[x] = blend_straight(d[x], s[x], k, set_alpha);
}

// ------------------------------------------------------------------------------------------- sampling
// a picture's pixel between its four nearest: a[0], a[1] above, b[0], b[1] below, weights wu (across) and wv of 256
inline uint32_t bilerp(const uint32_t *a, const uint32_t *b, uint32_t wu, uint32_t wv)
{
#ifdef VPMU_PIXELS_SSE2
	const __m128i zero = _mm_setzero_si128();
	const __m128i tb = _mm_unpacklo_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(a)), _mm_loadl_epi64(reinterpret_cast<const __m128i *>(b)));
	const __m128i l = widen_lo(tb), r = _mm_unpackhi_epi8(tb, zero);
	const __m128i h = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(l, _mm_set1_epi16(short(256 - wu))), _mm_mullo_epi16(r, _mm_set1_epi16(short(wu)))), 8);
	const __m128i p = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(h, _mm_set1_epi16(short(256 - wv))), _mm_mullo_epi16(_mm_unpackhi_epi64(h, h), _mm_set1_epi16(short(wv)))), 8);
	return uint32_t(_mm_cvtsi128_si32(_mm_packus_epi16(p, zero)));
#else
	return mix(mix(a[0], a[1], wu), mix(b[0], b[1], wu), wv);
#endif
}

// n pixels between two rows of a picture, each at its column u[x] (and the next), weights wu[x] and wv of 256
inline void mix_row(uint32_t *out, const uint32_t *top, const uint32_t *bottom, const int *u, const uint32_t *wu, uint32_t wv, int n)
{
	for (int x = 0; x < n; x++) out[x] = bilerp(top + u[x], bottom + u[x], wu[x], wv);
}

// ------------------------------------------------------------------------------------------- turning
// A w x h rectangle turned `angle` degrees clockwise about (cx, cy), in its own terms (its top-left 0, 0), as a
// picture drawn turned is: the box of whole pixels it can reach (x0..x1, y0..y1, in the same terms: the rectangle
// placed at whole pixels, the box moves with it), and for each row of the box the part it covers and where in the
// rectangle each pixel's centre lies. Along a row that place moves by (cs, -sn) a pixel.
struct turn {
	double w, h, cx, cy, cs, sn;
	int x0, y0, x1, y1;

	turn(double w_, double h_, double angle, double cx_, double cy_) : w(w_), h(h_), cx(cx_), cy(cy_)
	{
		const double rad = angle * 3.14159265358979323846 / 180.0;
		cs = std::cos(rad);
		sn = std::sin(rad);
		double minx = 1e300, miny = 1e300, maxx = -1e300, maxy = -1e300;
		for (int k = 0; k < 4; k++) {
			const double ux = ((k & 1) ? w : 0.0) - cx, uy = ((k & 2) ? h : 0.0) - cy;
			const double X = cx + ux * cs - uy * sn, Y = cy + ux * sn + uy * cs;
			minx = std::min(minx, X);
			maxx = std::max(maxx, X);
			miny = std::min(miny, Y);
			maxy = std::max(maxy, Y);
		}
		x0 = int(std::floor(minx));
		x1 = int(std::ceil(maxx));
		y0 = int(std::floor(miny));
		y1 = int(std::ceil(maxy));
	}

	// row y, the n columns from x: the columns [a, b) (counted from x) the rectangle can cover, a pixel wider each side
	// (the caller tests each one's place: 0 <= u < w, 0 <= v < h), and the place (u, v) of column a's centre
	void row(int y, int x, int n, int &a, int &b, double &u, double &v) const
	{
		const double lx = x + 0.5 - cx, ly = y + 0.5 - cy;
		const double u0 = lx * cs + ly * sn + cx, v0 = -lx * sn + ly * cs + cy;
		a = 0;
		b = n;
		span(u0, cs, w, a, b);
		span(v0, -sn, h, a, b);
		u = u0 + cs * a;
		v = v0 - sn * a;
	}

private:
	// the indices i in [a, b) where f0 + d * i stays in [0, len): narrowed to them, a pixel wider each side
	static void span(double f0, double d, double len, int &a, int &b)
	{
		if (std::fabs(d) < 1e-12) {
			if (f0 < 0 || f0 >= len) b = a;
			return;
		}
		double lo = -f0 / d, hi = (len - f0) / d;
		if (lo > hi) std::swap(lo, hi);
		if (lo > double(b) || hi < double(a)) {
			b = a;
			return;
		}
		a = std::max(a, int(std::floor(lo)) - 1);
		b = std::min(b, int(std::ceil(hi)) + 1);
		if (b < a) b = a;
	}
};

// 32.32 fixed point, for stepping along a turned row
inline int64_t fixed32(double d) { return int64_t(std::llround(d * 4294967296.0)); }

// ------------------------------------------------------------------------------------------- YUV
// YUV to RGB in 16-bit steps, 8 pixels to an SSE2 instruction, the plain code taking the same steps (the same result on
// every system, the row's last pixels too). With Y' = (Y - black) << 7, U' = (U - 128) << 7, V' = (V - 128) << 7 and
// hi(a, b) = a * b >> 16: L = hi(Y', y) + 8, then R = (L + hi(V', rv)) >> 4, G = (L - hi(U', gu) - hi(V', gv)) >> 4,
// B = (L + hi(U', bu)) >> 4, each held to 0-255. The coefficients are the matrix's times 8192; each step drops what
// lies below its last bit, so a colour may come out a step from the exactly rounded one (4-8% of them, by matrix; never
// more than one step), for 1.7 times the speed of 32-bit sums
struct yuv_matrix {
	int16_t y, rv, gu, gv, bu;   // x8192: luma; red's V; green's U and V (subtracted); blue's U
	int16_t black;               // the luma of black: 16 (studio range) or 0 (full range)
};
// BT.601 and BT.709, studio and full range (Windows video, av_video.cpp)
constexpr yuv_matrix k_bt601 { 9539, 13075, 3209, 6660, 16525, 16 };
constexpr yuv_matrix k_bt601_full { 8192, 11485, 2819, 5850, 14516, 0 };
constexpr yuv_matrix k_bt709 { 9539, 14686, 1747, 4366, 17305, 16 };
constexpr yuv_matrix k_bt709_full { 8192, 12901, 1535, 3835, 15201, 0 };
// Spike 2's (spike2_hle_gl.cpp: 298, 409, 100, 208, 516 of 256), and SDL's (FunHouse 2.0: 1192, 1634, 401, 832, 2066
// and 1192, 1836, 218, 546, 2163 of 1024: BT.601 up to 576 lines, BT.709 above), studio range
constexpr yuv_matrix k_spike2 { 9536, 13088, 3200, 6656, 16512, 16 };
constexpr yuv_matrix k_sdl_bt601 { 9536, 13072, 3208, 6656, 16528, 16 };
constexpr yuv_matrix k_sdl_bt709 { 9536, 14688, 1744, 4368, 17304, 16 };

inline uint8_t clamp8(int v) { return uint8_t(v < 0 ? 0 : v > 255 ? 255 : v); }

// one pixel to its R, G, B
inline void yuv_pixel(const yuv_matrix &m, int Y, int U, int V, uint8_t &r, uint8_t &g, uint8_t &b)
{
	const auto hi = [](int a, int k) { return (a * k) >> 16; };
	const int l = hi((Y - m.black) * 128, m.y) + 8, u = (U - 128) * 128, v = (V - 128) * 128;
	r = clamp8((l + hi(v, m.rv)) >> 4);
	g = clamp8((l - hi(u, m.gu) - hi(v, m.gv)) >> 4);
	b = clamp8((l + hi(u, m.bu)) >> 4);
}

namespace detail {
#ifdef VPMU_PIXELS_SSE2
// a matrix's coefficients in every lane, made once a row (the bytes written could be the matrix, for all the compiler
// knows: read from it in the loop, they would be read again for every eight pixels)
struct yuv_lanes {
	__m128i y, rv, gu, gv, bu, black;
	explicit yuv_lanes(const yuv_matrix &m)
		: y(_mm_set1_epi16(m.y)), rv(_mm_set1_epi16(m.rv)), gu(_mm_set1_epi16(m.gu)), gv(_mm_set1_epi16(m.gv)), bu(_mm_set1_epi16(m.bu)),
		  black(_mm_set1_epi16(m.black)) {}
};

// eight pixels: their Y bytes, and U and V as 16-bit lanes, each pixel's own (minus 128 already), to four bytes each
template <bool bgra> inline void yuv8(const uint8_t *Y, __m128i u, __m128i v, const yuv_lanes &k, uint8_t *out)
{
	const __m128i zero = _mm_setzero_si128();
	u = _mm_slli_epi16(u, 7);
	v = _mm_slli_epi16(v, 7);
	__m128i l = _mm_sub_epi16(_mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(Y)), zero), k.black);
	l = _mm_add_epi16(_mm_mulhi_epi16(_mm_slli_epi16(l, 7), k.y), _mm_set1_epi16(8));
	const __m128i r = _mm_srai_epi16(_mm_add_epi16(l, _mm_mulhi_epi16(v, k.rv)), 4);
	const __m128i g = _mm_srai_epi16(_mm_sub_epi16(_mm_sub_epi16(l, _mm_mulhi_epi16(u, k.gu)), _mm_mulhi_epi16(v, k.gv)), 4);
	const __m128i b = _mm_srai_epi16(_mm_add_epi16(l, _mm_mulhi_epi16(u, k.bu)), 4);
	const __m128i c0 = bgra ? b : r, c2 = bgra ? r : b;
	const __m128i lo = _mm_unpacklo_epi8(_mm_packus_epi16(c0, c0), _mm_packus_epi16(g, g));
	const __m128i hi = _mm_unpacklo_epi8(_mm_packus_epi16(c2, c2), _mm_set1_epi8(-1));
	_mm_storeu_si128(reinterpret_cast<__m128i *>(out), _mm_unpacklo_epi16(lo, hi));
	_mm_storeu_si128(reinterpret_cast<__m128i *>(out + 16), _mm_unpackhi_epi16(lo, hi));
}
#endif

template <bool bgra> inline void put(const yuv_matrix &m, int Y, int U, int V, uint8_t *o)
{
	uint8_t r, g, b;
	yuv_pixel(m, Y, U, V, r, g, b);
	o[0] = bgra ? b : r;
	o[1] = g;
	o[2] = bgra ? r : b;
	o[3] = 255;
}
} // namespace detail

// A row of n pixels to four bytes each, alpha 255: R, G, B, A (RGBA bytes, as OpenGL takes them) or, bgra, B, G, R, A
// (0xAARRGGBB in a uint32_t). yuv_row: from planes, U and V at half the width (U[x / 2]); nv12_row: from NV12's, U and V
// a byte each in turn at half the width (UV[x & ~1], UV[(x & ~1) + 1])
template <bool bgra> void yuv_row(const uint8_t *Y, const uint8_t *U, const uint8_t *V, int n, const yuv_matrix &m, uint8_t *out)
{
	int x = 0;
#ifdef VPMU_PIXELS_SSE2
	const __m128i zero = _mm_setzero_si128(), mid = _mm_set1_epi16(128);
	const detail::yuv_lanes k(m);
	for (; x + 8 <= n; x += 8) {
		int wu, wv;
		memcpy(&wu, U + x / 2, 4);
		memcpy(&wv, V + x / 2, 4);
		const __m128i u = _mm_sub_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128(wu), zero), mid), v = _mm_sub_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128(wv), zero), mid);
		detail::yuv8<bgra>(Y + x, _mm_unpacklo_epi16(u, u), _mm_unpacklo_epi16(v, v), k, out + size_t(x) * 4);
	}
#endif
	for (; x < n; x++) detail::put<bgra>(m, Y[x], U[x / 2], V[x / 2], out + size_t(x) * 4);
}

template <bool bgra> void nv12_row(const uint8_t *Y, const uint8_t *UV, int n, const yuv_matrix &m, uint8_t *out)
{
	int x = 0;
#ifdef VPMU_PIXELS_SSE2
	const __m128i low = _mm_set1_epi16(255), mid = _mm_set1_epi16(128);
	const detail::yuv_lanes k(m);
	for (; x + 8 <= n; x += 8) {
		const __m128i c = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(UV + x));   // U, V four times
		const __m128i u = _mm_sub_epi16(_mm_and_si128(c, low), mid), v = _mm_sub_epi16(_mm_srli_epi16(c, 8), mid);
		detail::yuv8<bgra>(Y + x, _mm_unpacklo_epi16(u, u), _mm_unpacklo_epi16(v, v), k, out + size_t(x) * 4);
	}
#endif
	for (; x < n; x++) detail::put<bgra>(m, Y[x], UV[x & ~1], UV[(x & ~1) + 1], out + size_t(x) * 4);
}

} // namespace vpmu_pixels

#endif
