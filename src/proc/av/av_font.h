// license:BSD-3-Clause
//
// VPMU's P-ROC subsystem, the display of an American Pinball game: text in a TrueType font, its lines measured, broken and
// drawn as the maker's display program's text library has them (SDL_ttf over FreeType, light hinting). For our own display
// (av_draw.cpp) and for the maker's, run here (src/proc/elf/elf_av_sdl.cpp).

#ifndef VPMU_PROC_AV_FONT_H
#define VPMU_PROC_AV_FONT_H

#include "av_files.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4244 4245 4456 4457 4701 4702 4100 4505 4127 4996)
#endif
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "../../../ext/imgui/imstb_truetype.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace vpmu_proc {

// UTF-8 -> code points (a stray byte stands for itself)
inline std::vector<uint32_t> code_points(const std::string &s)
{
	std::vector<uint32_t> out;
	for (size_t i = 0; i < s.size();) {
		const unsigned char c = static_cast<unsigned char>(s[i]);
		uint32_t cp = c;
		size_t n = 1;
		if (c >= 0xF0 && i + 3 < s.size()) { cp = ((c & 7u) << 18) | ((s[i + 1] & 0x3Fu) << 12) | ((s[i + 2] & 0x3Fu) << 6) | (s[i + 3] & 0x3Fu); n = 4; }
		else if (c >= 0xE0 && i + 2 < s.size()) { cp = ((c & 15u) << 12) | ((s[i + 1] & 0x3Fu) << 6) | (s[i + 2] & 0x3Fu); n = 3; }
		else if (c >= 0xC0 && i + 1 < s.size()) { cp = ((c & 31u) << 6) | (s[i + 1] & 0x3Fu); n = 2; }
		out.push_back(cp);
		i += n;
	}
	return out;
}

// a line of text as it is drawn: its characters, its width in pixels, and its left in the text's picture
struct text_line {
	std::vector<uint32_t> cps;
	int w = 0, x = 0;
};

// a text laid out in its box: its lines (with an outline, the fill's apart: they may break elsewhere), the size its
// picture has, and of that the part from x on that the lines take
struct layout_t {
	std::vector<text_line> lines, fill;
	int w = 0, h = 0, x = 0, part = 0;
};

struct glyph {
	std::vector<uint8_t> a;
	int w = 0, h = 0, xoff = 0, yoff = 0;
};

// what a Font's fontStyle asks for (from 1.6B on)
constexpr int k_italic = 1, k_underline = 2;
constexpr float k_slant = 0.207f;   // SDL_ttf's

struct font_t {
	av_blob data;
	stbtt_fontinfo info {};
	bool ok = false;
	std::unordered_map<uint64_t, glyph> glyphs;   // by index, size, slant and outline
	std::unordered_map<uint64_t, std::array<int, 4>> boxes;   // by index, size and slant
	std::unordered_map<std::string, std::shared_ptr<const layout_t>> layouts;
	std::unordered_map<int, std::vector<std::pair<float, float>>> levels;   // by size: heights, and where they are put
};

struct av_text {
	// The heights of a font's letters are put on whole pixels, as FreeType's light hinting does it (the display program's
	// text library asks for it): all is scaled so that the small letters' is one, then the baseline, the capitals' and
	// the long letters' tops and the tails' ends go to the nearest. Pairs of heights in pixels, from the lowest up:
	// as the font has it, as it is drawn
	const std::vector<std::pair<float, float>> &levels(font_t *f, int size)
	{
		auto it = f->levels.find(size);
		if (it != f->levels.end()) return it->second;
		std::vector<std::pair<float, float>> &out = f->levels[size];
		const float scale = stbtt_ScaleForMappingEmToPixels(&f->info, float(size));
		const auto side = [&](int c, bool top, float &y) {
			int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
			if (!stbtt_GetCodepointBox(&f->info, c, &x0, &y0, &x1, &y1)) return false;
			y = float(top ? y1 : y0) * scale;
			return true;
		};
		float k = 1, small = 0;
		if (side('o', true, small) && small > 0) {
			const float whole = std::floor(small + 40.0f / 64);
			if (whole > 0) k = whole / small;
		}
		// each level: a letter that is flat there, and a round one that goes a little beyond
		static const struct { char flat, round; bool top; } at[] = { { 'p', 'g', false }, { 'x', 'o', false }, { 'x', 'o', true }, { 'H', 'O', true }, { 'd', 'f', true } };
		for (const auto &a : at) {
			float flat = 0, round = 0;
			if (!side(a.flat, a.top, flat) || !side(a.round, a.top, round)) continue;
			const float apart = std::fabs(round - flat) * k;
			if (apart > 0.75f) continue;
			const float to = std::floor(flat * k + 0.5f);
			const float beyond = apart < 0.5f ? 0.0f : 0.5f + std::floor((apart - 0.5f + 0.25f) * 2) / 2;
			out.emplace_back(flat, to);
			if (std::fabs(round - flat) > 0.01f) out.emplace_back(round, round > flat ? to + beyond : to - beyond);
		}
		std::sort(out.begin(), out.end());
		for (size_t i = 1; i < out.size(); i++) out[i].second = std::max(out[i].second, out[i - 1].second);
		if (out.empty()) out.emplace_back(0.0f, 0.0f);
		// beyond the first and the last: scaled only
		out.insert(out.begin(), { out.front().first - 1000, out.front().second - 1000 * k });
		out.emplace_back(out.back().first + 1000, out.back().second + 1000 * k);
		return out;
	}

	static float level(const std::vector<std::pair<float, float>> &l, float y)
	{
		size_t i = 1;
		while (i + 1 < l.size() && y > l[i].first) i++;
		const auto &a = l[i - 1], &b = l[i];
		return b.first - a.first < 1e-4f ? b.second : a.second + (y - a.first) * (b.second - a.second) / (b.first - a.first);
	}

	// a glyph, slanted if style says so; r: its outline, r pixels to
	// both sides of its edge (round at the corners, as FreeType's stroker has it)
	const glyph &glyph_of(font_t *f, int index, int size, int style, int r)
	{
		const uint64_t key = uint64_t(uint32_t(index) & 0xffffu) | uint64_t(uint32_t(size) & 0xffffu) << 16 | uint64_t(style & k_italic) << 35
			| uint64_t(uint32_t(r) & 0xffu) << 36;
		auto it = f->glyphs.find(key);
		if (it != f->glyphs.end()) return it->second;
		glyph g;
		const float scale = stbtt_ScaleForMappingEmToPixels(&f->info, float(size));
		stbtt_vertex *shape = nullptr;
		const int n = stbtt_GetGlyphShape(&f->info, index, &shape);
		int *length = nullptr, contours = 0, points = 0;
		stbtt__point *p = n > 0 ? stbtt_FlattenCurves(shape, n, 0.2f / scale, &length, &contours, nullptr) : nullptr;
		if (p) for (int c = 0; c < contours; c++) points += length[c];
		if (points > 0) {
			// in pixels, downwards
			const std::vector<std::pair<float, float>> &to = levels(f, size);
			float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
			for (int i = 0; i < points; i++) {
				const float y = level(to, p[i].y * scale);
				p[i].x = p[i].x * scale + (style & k_italic ? k_slant * y : 0.0f);
				p[i].y = -y;
				x0 = std::min(x0, p[i].x);
				x1 = std::max(x1, p[i].x);
				y0 = std::min(y0, p[i].y);
				y1 = std::max(y1, p[i].y);
			}
			g.xoff = int(std::floor(x0)) - r;
			g.yoff = int(std::floor(y0)) - r;
			g.w = int(std::ceil(x1)) + r - g.xoff;
			g.h = int(std::ceil(y1)) + r - g.yoff;
			if (g.w > 0 && g.h > 0 && g.w <= 4096 && g.h <= 4096) {
				g.a.assign(size_t(g.w) * size_t(g.h), 0);
				stbtt__bitmap bm {};
				bm.w = g.w;
				bm.h = g.h;
				bm.stride = g.w;
				bm.pixels = g.a.data();
				if (!r) stbtt__rasterize(&bm, p, length, contours, 1, 1, 0, 0, g.xoff, g.yoff, 0, nullptr);
				const stbtt__point *q = p;
				for (int c = 0; r > 0 && c < contours; q += length[c], c++)
					for (int i = 0; i < length[c]; i++) stroke(g, q[i], q[i + 1 < length[c] ? i + 1 : 0], float(r));
			} else g.w = g.h = 0;
		}
		if (p) STBTT_free(p, nullptr);
		if (length) STBTT_free(length, nullptr);
		if (shape) stbtt_FreeShape(&f->info, shape);
		return f->glyphs.emplace(key, std::move(g)).first->second;
	}

	// what lies within r pixels of a line of a glyph's shape
	static void stroke(glyph &g, const stbtt__point &a, const stbtt__point &b, float r)
	{
		const float dx = b.x - a.x, dy = b.y - a.y, len2 = dx * dx + dy * dy;
		const int x0 = std::max(0, int(std::floor(std::min(a.x, b.x) - r - 0.5f)) - g.xoff), x1 = std::min(g.w, int(std::ceil(std::max(a.x, b.x) + r + 0.5f)) - g.xoff);
		const int y0 = std::max(0, int(std::floor(std::min(a.y, b.y) - r - 0.5f)) - g.yoff), y1 = std::min(g.h, int(std::ceil(std::max(a.y, b.y) + r + 0.5f)) - g.yoff);
		for (int y = y0; y < y1; y++) {
			uint8_t *row = &g.a[size_t(y) * size_t(g.w)];
			const float py = float(y + g.yoff) + 0.5f - a.y;
			for (int x = x0; x < x1; x++) {
				if (row[x] == 255) continue;
				const float px = float(x + g.xoff) + 0.5f - a.x;
				const float t = len2 > 0 ? std::max(0.0f, std::min(1.0f, (px * dx + py * dy) / len2)) : 0.0f;
				const float ex = px - t * dx, ey = py - t * dy, d2 = ex * ex + ey * ey;
				if (d2 >= (r + 0.5f) * (r + 0.5f)) continue;
				const int c = int(std::min(1.0f, r + 0.5f - std::sqrt(d2)) * 255 + 0.5f);
				if (c > row[x]) row[x] = uint8_t(c);
			}
		}
	}

	// how far a glyph reaches to the left and right of its place
	const std::array<int, 4> &glyph_box(font_t *f, int index, int size, int style)
	{
		const uint64_t key = uint64_t(uint32_t(index) & 0xffffu) | uint64_t(uint32_t(size) & 0xffffu) << 16 | uint64_t(style & k_italic) << 32;
		auto it = f->boxes.find(key);
		if (it != f->boxes.end()) return it->second;
		const glyph &g = glyph_of(f, index, size, style, 0);
		return f->boxes.emplace(key, std::array<int, 4> { g.xoff, g.xoff + g.w, 0, 0 }).first->second;
	}

	struct font_metrics {
		int ascent = 0, height = 0, skip = 0;   // of a line, and from one line to the next
		int bar = 0, thick = 0;                 // the underline's top row, and its height
	};

	font_metrics metrics(font_t *f, int size, int style)
	{
		const float scale = stbtt_ScaleForMappingEmToPixels(&f->info, float(size));
		int asc = 0, desc = 0, gap = 0;
		stbtt_GetFontVMetrics(&f->info, &asc, &desc, &gap);
		font_metrics fm;
		fm.ascent = int(std::ceil(asc * scale));
		fm.height = int(std::ceil((asc - desc) * scale));
		fm.skip = int(std::ceil((asc - desc + gap) * scale));
		if (style & k_underline) {
			const uint32_t post = stbtt__find_table(f->info.data, uint32_t(f->info.fontstart), "post");
			const int at = post ? ttSHORT(f->info.data + post + 8) : 0, thick = post ? ttSHORT(f->info.data + post + 10) : 0;
			fm.thick = std::max(1, int(std::floor(thick * scale)));
			fm.bar = fm.ascent - int(std::floor((at - thick / 2) * scale)) - 1;
			fm.height = std::max(fm.height, fm.bar + fm.thick);
		}
		return fm;
	}

	// a line's width in pixels: from its first glyph's left to its last one's right. fits: how many characters are no
	// wider than limit. put: each glyph's place, in 64ths of a pixel; start: where the first one's origin is
	struct placed {
		int index, x;
	};
	int measure(font_t *f, int size, int style, const uint32_t *cps, size_t n, int limit = 0, size_t *fits = nullptr, std::vector<placed> *put = nullptr, int *start = nullptr)
	{
		const float scale = stbtt_ScaleForMappingEmToPixels(&f->info, float(size)) * 64;
		int pen = 0, prev = 0, minx = 0, maxx = 0, w = 0;
		size_t i = 0;
		for (; i < n; i++) {
			const int index = stbtt_FindGlyphIndex(&f->info, int(cps[i]));
			if (prev) pen += int(std::lround(stbtt_GetGlyphKernAdvance(&f->info, prev, index) * scale));
			prev = index;
			const std::array<int, 4> &b = glyph_box(f, index, size, style);
			if (b[1] > b[0]) {
				minx = std::min(minx, (pen >> 6) + b[0]);
				maxx = std::max(maxx, (pen >> 6) + b[1]);
			}
			if (put) put->push_back(placed { index, pen });
			int adv = 0, lsb = 0;
			stbtt_GetGlyphHMetrics(&f->info, index, &adv, &lsb);
			pen += int(std::lround(adv * scale));
			const int now_w = std::max(maxx, pen >> 6) - minx;
			if (fits && now_w > limit) break;
			w = now_w;
		}
		if (fits) *fits = i;
		if (start) *start = -minx;
		return w;
	}

	// a text's lines in a width of limit pixels: each as many characters as fit, cut after the last space or tab in
	// them (which stays with it), or within a word when there is none; \n and \r end a line. limit 0: only these do
	std::vector<text_line> wrapped(font_t *f, int size, int style, const std::vector<uint32_t> &cps, int limit, int border)
	{
		std::vector<text_line> out;
		for (size_t at = 0; at < cps.size();) {
			size_t most = cps.size() - at;
			if (limit > 0) {
				size_t stop = at;
				while (stop < cps.size() && cps[stop] != '\n' && cps[stop] != '\r') stop++;
				measure(f, size, style, &cps[at], stop - at, limit - 2 * border, &most);
				if (stop == at || most == stop - at) most = stop - at + 1;   // up to the line's end, and that
				most = std::max<size_t>(1, most);
			}
			size_t cut = 0, end = at;
			bool ends = false;
			while (end < cps.size() && end - at < most) {
				const uint32_t c = cps[end++];
				ends = c == '\n' || c == '\r';
				if (ends || (limit > 0 && (c == ' ' || c == '\t'))) cut = end;
				if (ends) break;
			}
			if (cut && end < cps.size()) end = cut;
			text_line l;
			l.cps.assign(cps.begin() + std::ptrdiff_t(at), cps.begin() + std::ptrdiff_t(ends ? end - 1 : end));
			l.w = measure(f, size, style, l.cps.data(), l.cps.size());
			out.push_back(std::move(l));
			at = end;
		}
		return out;
	}

	// lines' coverage into a picture w x h, whose left is at x in the layout; r: their outline's
	void put_lines(std::vector<uint8_t> &mask, int w, int h, font_t *f, int size, int style, const std::vector<text_line> &lines, int x, int border, int r)
	{
		const font_metrics fm = metrics(f, size, style);
		std::vector<placed> at;
		int top = border;
		for (const text_line &l : lines) {
			at.clear();
			int start = 0;
			measure(f, size, style, l.cps.data(), l.cps.size(), 0, nullptr, &at, &start);
			for (const placed &p : at) {
				const glyph &g = glyph_of(f, p.index, size, style, r);
				const int gx = l.x - x + start + (p.x >> 6) + g.xoff,   // on a whole pixel, the one it is in
					gy = top + fm.ascent + g.yoff;
				for (int j = std::max(0, -gy); j < g.h && gy + j < h; j++) {
					uint8_t *row = &mask[size_t(gy + j) * size_t(w)];
					const uint8_t *from = &g.a[size_t(j) * size_t(g.w)];
					for (int i = std::max(0, -gx); i < g.w && gx + i < w; i++) row[gx + i] |= from[i];
				}
			}
			if (style & k_underline)
				for (int j = std::max(0, top + fm.bar - r); j < std::min(h, top + fm.bar + fm.thick + r); j++)
					for (int i = std::max(0, l.x - x - r); i < std::min(w, l.x - x + l.w + r); i++) mask[size_t(j) * size_t(w) + size_t(i)] = 255;
			top += fm.skip;
		}
	}
};

} // namespace vpmu_proc

#endif
