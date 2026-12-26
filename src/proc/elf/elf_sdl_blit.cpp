// license:BSD-3-Clause

// VPMU's ELF host - faster stand-ins for two of SDL2's own blitters. SDL's software renderer copies a texture drawn
// at another size than its own, with blending, through SDL_Blit_<ARGB|ABGR>8888_ARGB8888_Blend_Scale (SDL_blit_auto.c,
// generated C: each channel of each pixel on its own). The cabinet's GPU does that for nothing; here it is most of
// a game's drawing (Pinball Brothers' vidprog lays a 1280x800 video with alpha over its 1366x768 screen 30 times a
// second: a fifth of a core). The entries for them in SDL's table of blitters (SDL_GeneratedBlitFuncTable: source and
// target format, the flags it serves, the CPU it needs, the function) are pointed at ours instead: the same
// nearest-pixel sampling, the same arithmetic (x / 255 exactly, as (x + 1 + (x >> 8)) >> 8 is for every product of
// two bytes), two pixels at a time in SSE2. The library's file is untouched; its table, in memory, has a pointer
// changed for each - and only after SDL's and ours have blitted the same random pictures to the same bytes, at
// several sizes, in every mode (blend, add, mod). Otherwise SDL's own stays, and the log says why.
// VPMU_ELF_SDL_BLIT=0: SDL's own regardless.

#include "elf_host.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <emmintrin.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace elf_host {

namespace {

// SDL_BlitInfo (SDL_blit.h, 2.0.x)
struct blit_info {
	uint8_t *src; int src_w, src_h, src_pitch, src_skip;
	uint8_t *dst; int dst_w, dst_h, dst_pitch, dst_skip;
	void *src_fmt, *dst_fmt;
	uint8_t *table;
	int flags;
	uint32_t colorkey;
	uint8_t r, g, b, a;
};
// SDL_BlitFuncEntry (SDL_blit.h)
struct blit_entry { uint32_t src_format, dst_format; int flags, cpu; void *func; };

constexpr uint32_t k_argb8888 = 0x16362004, k_abgr8888 = 0x16762004;
constexpr int k_blend = 0x10, k_add = 0x20, k_mod = 0x40, k_nearest = 0x200;

// x / 255 for x up to 255 * 255, in each 16-bit lane
inline __m128i div255(__m128i x) { return _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(x, _mm_set1_epi16(1)), _mm_srli_epi16(x, 8)), 8); }

// the columns and rows SDL's loop samples: its 16.16 steps, the first at 1.0
void samples(int src, int dst, std::vector<int> &at)
{
	at.resize(size_t(dst));
	const int inc = (src << 16) / dst;
	int pos = 0x10000, idx = -1;
	for (int i = 0; i < dst; i++) {
		while (pos >= 0x10000) { idx++; pos -= 0x10000; }
		at[size_t(i)] = idx;
		pos += inc;
	}
}

// Swap: the source is ABGR8888 (red in its low byte), the target ARGB8888
template <bool Swap> void blend_scale(blit_info *info)
{
	const int flags = info->flags, mode = flags & (k_blend | k_add | k_mod);
	const bool premul = (flags & (k_blend | k_add)) != 0;
	thread_local std::vector<int> xs, ys;
	samples(info->src_w, info->dst_w, xs);
	samples(info->src_h, info->dst_h, ys);
	const __m128i zero = _mm_setzero_si128(), ff = _mm_set1_epi16(255);
	// per pixel: B G R A in bytes, so lanes 0-3 and 4-7 of 16 bits after unpacking two pixels
	const __m128i alpha_lanes = _mm_set_epi16(-1, 0, 0, 0, -1, 0, 0, 0);
	for (int y = 0; y < info->dst_h; y++) {
		const uint32_t *srow = reinterpret_cast<const uint32_t *>(info->src + size_t(ys[size_t(y)]) * size_t(info->src_pitch));
		uint32_t *drow = reinterpret_cast<uint32_t *>(info->dst + size_t(y) * size_t(info->dst_pitch));
		int x = 0;
		for (; x + 2 <= info->dst_w; x += 2) {
			const __m128i s8 = _mm_set_epi32(0, 0, int(srow[xs[size_t(x + 1)]]), int(srow[xs[size_t(x)]]));
			const __m128i d8 = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(drow + x));
			__m128i s = _mm_unpacklo_epi8(s8, zero), d = _mm_unpacklo_epi8(d8, zero);
			if (Swap) s = _mm_shufflehi_epi16(_mm_shufflelo_epi16(s, _MM_SHUFFLE(3, 0, 1, 2)), _MM_SHUFFLE(3, 0, 1, 2));
			// each pixel's alpha in its four lanes
			const __m128i sa = _mm_shufflehi_epi16(_mm_shufflelo_epi16(s, 0xff), 0xff);
			if (premul) {
				// colour * alpha / 255 where alpha < 255 (alpha itself kept); at 255 it is the colour exactly anyway
				const __m128i pm = div255(_mm_mullo_epi16(s, sa));
				s = _mm_or_si128(_mm_and_si128(s, alpha_lanes), _mm_andnot_si128(alpha_lanes, pm));
			}
			__m128i out;
			if (mode == k_blend) {
				// colour: s + (255 - sa) * d / 255; alpha: sa + (255 - sa) * da / 255
				out = _mm_add_epi16(s, div255(_mm_mullo_epi16(_mm_sub_epi16(ff, sa), d)));
			} else if (mode == k_add) {
				const __m128i sum = _mm_min_epi16(_mm_add_epi16(s, d), ff);
				out = _mm_or_si128(_mm_and_si128(d, alpha_lanes), _mm_andnot_si128(alpha_lanes, sum));
			} else if (mode == k_mod) {
				const __m128i prod = div255(_mm_mullo_epi16(s, d));
				out = _mm_or_si128(_mm_and_si128(d, alpha_lanes), _mm_andnot_si128(alpha_lanes, prod));
			} else {
				out = d;
			}
			_mm_storel_epi64(reinterpret_cast<__m128i *>(drow + x), _mm_packus_epi16(out, zero));
		}
		for (; x < info->dst_w; x++) {
			const uint32_t sp = srow[xs[size_t(x)]], dp = drow[x];
			uint32_t sb = sp & 0xff, sg = (sp >> 8) & 0xff, sr = (sp >> 16) & 0xff, sa = sp >> 24;
			uint32_t db = dp & 0xff, dg = (dp >> 8) & 0xff, dr = (dp >> 16) & 0xff, da = dp >> 24;
			if (Swap) std::swap(sr, sb);
			if (premul && sa != 255) { sr = sr * sa / 255; sg = sg * sa / 255; sb = sb * sa / 255; }
			if (mode == k_blend) {
				dr = sr + (255 - sa) * dr / 255; dg = sg + (255 - sa) * dg / 255; db = sb + (255 - sa) * db / 255;
				da = sa + (255 - sa) * da / 255;
			} else if (mode == k_add) {
				dr = std::min(sr + dr, 255u); dg = std::min(sg + dg, 255u); db = std::min(sb + db, 255u);
			} else if (mode == k_mod) {
				dr = sr * dr / 255; dg = sg * dg / 255; db = sb * db / 255;
			}
			drow[x] = (da << 24) | (dr << 16) | (dg << 8) | db;
		}
	}
	// as SDL's loop leaves them
	info->dst += size_t(info->dst_h) * size_t(info->dst_pitch);
	info->dst_h = -1;
}

// SDL's and ours on the same pictures: the same bytes?
bool same_as(void *sdl_fn, void (*ours)(blit_info *), std::string &why)
{
	std::mt19937 rng(12345);
	struct size { int sw, sh, dw, dh; };
	const size sizes[] = { { 1280, 800, 1366, 768 }, { 56, 94, 56, 92 }, { 70, 41, 60, 40 }, { 5, 44, 5, 40 }, { 33, 17, 97, 51 }, { 640, 400, 1366, 768 } };
	for (const size &z : sizes)
		for (int mode : { k_blend, k_add, k_mod }) {
			std::vector<uint32_t> src(size_t(z.sw) * z.sh), a(size_t(z.dw) * z.dh), b;
			for (auto &p : src) {
				p = rng();
				const uint32_t r = rng() % 4;   // alpha of 0 and 255 often, as pictures have
				if (r == 0) p |= 0xff000000u; else if (r == 1) p &= 0x00ffffffu;
			}
			for (auto &p : a) p = rng();
			b = a;
			for (int which = 0; which < 2; which++) {
				blit_info info {};
				info.src = reinterpret_cast<uint8_t *>(src.data());
				info.src_w = z.sw; info.src_h = z.sh; info.src_pitch = z.sw * 4;
				info.dst = reinterpret_cast<uint8_t *>((which ? b : a).data());
				info.dst_w = z.dw; info.dst_h = z.dh; info.dst_pitch = z.dw * 4;
				info.flags = mode | k_nearest;
				info.r = info.g = info.b = info.a = 255;
				if (which) ours(&info);
				else call(sdl_fn, { uint64_t(&info) });
			}
			if (a != b) {
				size_t i = 0;
				while (a[i] == b[i]) i++;
				char m[160];
				snprintf(m, sizeof m, "%dx%d -> %dx%d, mode 0x%x: pixel %zu is %08x by SDL, %08x by ours", z.sw, z.sh, z.dw, z.dh, mode, i, a[i], b[i]);
				why = m;
				return false;
			}
		}
	return true;
}

} // namespace

// SDL's table, in the library's memory: the entries for blend/add/mod with scaling, to ARGB8888 (a window's)
void faster_sdl_blits(module *sdl)
{
	if (const char *v = getenv("VPMU_ELF_SDL_BLIT"); v && !strcmp(v, "0")) { log("[elf] SDL's blitters: its own (VPMU_ELF_SDL_BLIT=0)"); return; }
	uint8_t *mem = nullptr;
	size_t span = 0;
	if (!sdl || !module_span(sdl, &mem, &span)) return;
	struct kind { uint32_t src; const char *name; void (*ours)(blit_info *); blit_entry *found; int seen; };
	kind kinds[] = { { k_argb8888, "ARGB8888", &blend_scale<false>, nullptr, 0 }, { k_abgr8888, "ABGR8888", &blend_scale<true>, nullptr, 0 } };
	size_t readable_to = 0;   // the library's span can hold gaps between its segments: read only what is mapped
	for (size_t at = 0; at + sizeof(blit_entry) <= span; at += 8) {
		if (at + sizeof(blit_entry) > readable_to) {
			MEMORY_BASIC_INFORMATION mi {};
			if (!VirtualQuery(mem + at, &mi, sizeof mi)) break;
			const size_t region_end = size_t(static_cast<uint8_t *>(mi.BaseAddress) + mi.RegionSize - mem);
			const DWORD ok = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE;
			if (mi.State != MEM_COMMIT || !(mi.Protect & ok) || (mi.Protect & PAGE_GUARD)) { at = ((region_end + 7) & ~size_t(7)) - 8; continue; }
			readable_to = region_end;
			if (at + sizeof(blit_entry) > readable_to) continue;   // an entry across two regions: none of SDL's
		}
		blit_entry *e = reinterpret_cast<blit_entry *>(mem + at);
		if (e->dst_format != k_argb8888 || e->flags != (k_blend | k_add | k_mod | k_nearest) || e->cpu != 0) continue;
		const uint8_t *f = static_cast<const uint8_t *>(e->func);
		if (f < mem || f >= mem + span) continue;
		for (kind &k : kinds)
			if (e->src_format == k.src) { k.found = e; k.seen++; }
	}
	for (kind &k : kinds) {
		if (k.seen != 1) { log("[elf] SDL's blitters: %d entries look like %s -> ARGB8888 Blend_Scale; its own stays", k.seen, k.name); continue; }
		std::string why;
		if (!same_as(k.found->func, k.ours, why)) { log("[elf] SDL's blitters: ours differs from its %s Blend_Scale (%s); its own stays", k.name, why.c_str()); continue; }
		void *ours = thunk(reinterpret_cast<void *>(k.ours), "v:p");
		DWORD old = 0;
		if (!VirtualProtect(&k.found->func, sizeof k.found->func, PAGE_READWRITE, &old)) { log("[elf] SDL's blitters: its table cannot be written"); return; }
		k.found->func = ours;
		VirtualProtect(&k.found->func, sizeof k.found->func, old, &old);
		log("[elf] SDL's blitters: %s -> ARGB8888 Blend_Scale is ours (SSE2), the same bytes as SDL's on the test pictures", k.name);
	}
}

} // namespace elf_host
