// license:BSD-3-Clause
//
// VPMU's P-ROC subsystem, the display of an American Pinball game: a rectangle or a picture into a frame, scaled, turned,
// flipped, blended. For our own display (av_draw.cpp) and for the maker's, run here (src/proc/elf/elf_av_sdl.cpp).

#ifndef VPMU_PROC_AV_PAINT_H
#define VPMU_PROC_AV_PAINT_H

#include "av_draw.h"

#include "../../vpmu_common/vpmu_pixels.h"   // blending, sampling, turning

#include <algorithm>
#include <cmath>

namespace vpmu_proc {

using namespace vpmu_pixels;

struct rgba {
	int r = 0, g = 0, b = 0, a = 255;
};

// a picture scaled for the screen, kept while it is shown there at the same size
struct scaled_t {
	std::shared_ptr<const av_bitmap> src;
	int sx = 0, sy = 0, sw = 0, sh = 0, dw = 0, dh = 0, flip = 0;
	double angle = 0;           // the angle it is kept turned at (0: only scaled), and the point it turns about
	int turn_x = 0, turn_y = 0;
	std::vector<uint32_t> px;   // empty: this size was drawn once, and is kept when it comes again
};

// a thing to draw: a rectangle in a colour (no bm), or a picture
struct op_t {
	std::shared_ptr<const av_bitmap> bm;
	int X = 0, Y = 0, w = 0, h = 0, alpha = 0;
	double angle = 0;
	int px = 0, py = 0;   // what it turns about, from its top-left
	rgba c {};
	int flip = 0, sx = 0, sy = 0, sw = 0, sh = 0;
	std::shared_ptr<scaled_t> kept;

	bool same(const op_t &o) const
	{
		return bm == o.bm && X == o.X && Y == o.Y && w == o.w && h == o.h && alpha == o.alpha && angle == o.angle && px == o.px && py == o.py && c.r == o.c.r && c.g == o.c.g
			&& c.b == o.c.b && c.a == o.c.a && flip == o.flip && sx == o.sx && sy == o.sy && sw == o.sw && sh == o.sh;
	}
};

// n premultiplied pixels made brighter or darker (by: -1 to 1) as the maker's program has GStreamer's videobalance do it:
// the luma raised or lowered, cut at white and black; the colour's own part stays
inline void brighten(uint32_t *px, size_t n, double by)
{
	const int up = int(std::lround(std::max(-1.0, std::min(1.0, by)) * 255));
	for (size_t i = 0; i < n; i++) {
		const uint32_t p = px[i];
		const int a = int(p >> 24), r = int((p >> 16) & 255), g = int((p >> 8) & 255), b = int(p & 255);
		const int y = (66 * r + 129 * g + 25 * b + 128) >> 8;   // over black's 16, weighed with the alpha as the colours are
		const int d = std::max(-(16 * a) / 255 - y, std::min((239 * a) / 255 - y, up * a / 255)) * 298 / 256;
		const auto out = [&](int c) { return uint32_t(std::max(0, std::min(a, c + d))); };
		px[i] = (p & 0xFF000000u) | out(r) << 16 | out(g) << 8 | out(b);
	}
}

// what it draws into: W x H pixels, top row first
struct av_painter {
	uint32_t *dst = nullptr;
	int W = 0, H = 0;
	uint32_t solid = 0;   // an opaque pixel's alpha there: 0 (a screen), or 0xFF000000 (a picture that keeps its own)

	// n premultiplied pixels, weighed k/255, over those there
	void blend_row(uint32_t *d, const uint32_t *s, int n, uint32_t k) const
	{
		if (!solid) return over_row(d, s, n, k);
		for (int x = 0; x < n; x++) {   // a target with transparency of its own: its alpha is summed as its colours are
			uint32_t p = s[x];
			if (k != 255) p = mix(0, p, (k * 256 + 127) / 255);
			d[x] = p + mix(d[x], 0, ((p >> 24) * 256 + 127) / 255);
		}
	}

	static bool turned(double angle) { return std::fmod(std::fabs(angle), 360.0) > 1e-6; }

	// it hides all below it: opaque, over the whole screen
	bool hides(const op_t &o) const
	{
		if (o.alpha < 255 || (o.bm ? !o.bm->opaque || turned(o.angle) : o.c.a < 255)) return false;
		return o.X <= 0 && o.Y <= 0 && o.X + o.w >= W && o.Y + o.h >= H;
	}

	void draw_rect(int X, int Y, int w, int h, const rgba &c, int alpha)
	{
		const int a = c.a * alpha / 255;
		if (a <= 0) return;
		const int x0 = std::max(X, 0), y0 = std::max(Y, 0), x1 = std::min(X + w, W), y1 = std::min(Y + h, H);
		if (x0 >= x1 || y0 >= y1) return;
		const uint32_t s = premul(uint32_t(c.r), uint32_t(c.g), uint32_t(c.b), uint32_t(std::min(a, 255)));
		std::vector<uint32_t> line((s >> 24) == 255 ? 0 : size_t(x1 - x0), s);
		for (int y = y0; y < y1; y++) {
			uint32_t *row = dst + size_t(y) * size_t(W);
			if ((s >> 24) == 255) std::fill(row + x0, row + x1, (s & 0x00FFFFFFu) | solid);
			else blend_row(row + x0, line.data(), x1 - x0, 255);
		}
	}

	void put_row(uint32_t *row, const uint32_t *px, int n, bool copy, uint32_t k) const
	{
		if (copy) for (int x = 0; x < n; x++) row[x] = (px[x] & 0x00FFFFFFu) | solid;
		else blend_row(row, px, n, k);
	}

	// a picture (its part sx,sy,sw,sh) into its rectangle: scaled (bilinear), turned angle degrees clockwise about
	// px, py in the rectangle, flipped (1 across, 2 up and down)
	void draw_picture(const av_bitmap &bm, const op_t &op)
	{
		const uint32_t kk = uint32_t(std::min(op.alpha, 255));
		const int sx = std::max(0, std::min(op.sx, bm.w - 1)), sy = std::max(0, std::min(op.sy, bm.h - 1));
		const int sw = std::max(1, std::min(op.sw, bm.w - sx)), sh = std::max(1, std::min(op.sh, bm.h - sy));
		const int dx = op.X, dy = op.Y, dw = op.w, dh = op.h, flip = op.flip;
		const bool turned = av_painter::turned(op.angle);
		const bool copy = bm.opaque && kk == 255;
		if (!turned && !flip && dw == sw && dh == sh) {
			const int x0 = std::max(dx, 0), x1 = std::min(dx + dw, W);
			const int y0 = std::max(dy, 0), y1 = std::min(dy + dh, H);
			for (int y = y0; y < y1; y++) {
				const uint32_t *src = &bm.px[size_t(sy + y - dy) * size_t(bm.w) + size_t(sx + x0 - dx)];
				uint32_t *row = dst + size_t(y) * size_t(W);
				if (copy) for (int x = x0; x < x1; x++) row[x] = (src[x - x0] & 0x00FFFFFFu) | solid;
				else blend_row(row + x0, src, x1 - x0, kk);
			}
			return;
		}
		auto at = [&](int x, int y) -> uint32_t {
			x = x < 0 ? 0 : (x >= sw ? sw - 1 : x);
			y = y < 0 ? 0 : (y >= sh ? sh - 1 : y);
			return bm.px[size_t(sy + y) * size_t(bm.w) + size_t(sx + x)];
		};
		const double kx = double(sw) / dw, ky = double(sh) / dh;
		if (!turned) {
			// scaled and flipped: each column's and row's source worked out once. A size that comes again is kept
			// scaled: a video's picture is shown for two frames or more, others for as long as they stay
			const int x0 = std::max(dx, 0), x1 = std::min(dx + dw, W);
			const int y0 = std::max(dy, 0), y1 = std::min(dy + dh, H);
			if (x0 >= x1 || y0 >= y1) return;
			scaled_t &kept = *op.kept;
			const bool again = kept.sx == sx && kept.sy == sy && kept.sw == sw && kept.sh == sh && kept.dw == dw && kept.dh == dh && kept.flip == flip
				&& kept.angle == 0;
			const bool whole = x1 - x0 == dw && y1 - y0 == dh;   // the part on the screen is all of it
			const bool keep = again && whole;
			if (keep && kept.src == op.bm && !kept.px.empty()) {
				for (int y = y0; y < y1; y++) put_row(dst + size_t(y) * size_t(W) + size_t(x0), &kept.px[size_t(y - y0) * size_t(dw)], dw, copy, kk);
				return;
			}
			kept.src = keep ? op.bm : nullptr;
			kept.sx = sx;
			kept.sy = sy;
			kept.sw = sw;
			kept.sh = sh;
			kept.dw = dw;
			kept.dh = dh;
			kept.flip = flip;
			kept.angle = 0;
			if (keep) kept.px.resize(size_t(dw) * size_t(dh));
			else std::vector<uint32_t>().swap(kept.px);
			const int n = x1 - x0;
			std::vector<int> cu(static_cast<size_t>(n));
			std::vector<uint32_t> cw(static_cast<size_t>(n)), line(keep ? size_t(0) : size_t(n));
			for (int x = x0; x < x1; x++) {
				double u = x + 0.5 - dx;
				if (flip & 1) u = dw - u;
				const double fu = u * kx - 0.5;
				const int iu = int(std::floor(fu));
				cu[size_t(x - x0)] = iu;
				cw[size_t(x - x0)] = uint32_t((fu - iu) * 256);
			}
			// the columns with both neighbours in the picture, together; those at its edges, one by one
			const auto inside = [&](int i) { return cu[size_t(i)] >= 0 && cu[size_t(i)] + 1 < sw; };
			int i0 = 0, i1 = n;
			while (i0 < n && !inside(i0)) i0++;
			while (i1 > i0 && !inside(i1 - 1)) i1--;
			for (int y = y0; y < y1; y++) {
				double v = y + 0.5 - dy;
				if (flip & 2) v = dh - v;
				const double fv = v * ky - 0.5;
				const int iv = int(std::floor(fv));
				const uint32_t wv = uint32_t((fv - iv) * 256);
				const auto edge = [&](int i) {
					const int iu = cu[size_t(i)];
					return mix(mix(at(iu, iv), at(iu + 1, iv), cw[size_t(i)]), mix(at(iu, iv + 1), at(iu + 1, iv + 1), cw[size_t(i)]), wv);
				};
				uint32_t *out = keep ? &kept.px[size_t(y - y0) * size_t(dw)] : line.data();
				for (int i = 0; i < i0; i++) out[i] = edge(i);
				for (int i = i1; i < n; i++) out[i] = edge(i);
				const uint32_t *top = &bm.px[size_t(sy + std::max(0, std::min(iv, sh - 1))) * size_t(bm.w) + size_t(sx)];
				const uint32_t *bottom = &bm.px[size_t(sy + std::max(0, std::min(iv + 1, sh - 1))) * size_t(bm.w) + size_t(sx)];
				mix_row(out + i0, top, bottom, cu.data() + i0, cw.data() + i0, wv, i1 - i0);
				put_row(dst + size_t(y) * size_t(W) + size_t(x0), out, n, copy, kk);
			}
			return;
		}
		// turned about (op.px, op.py) in its rectangle: each pixel the turned rectangle can reach, mapped back into the
		// picture, stepped along a row in 32.32 fixed point. What it draws is the same wherever it is placed (at whole
		// pixels), so a picture that keeps its angle, the point it turns about and its size is kept turned, as a scaled
		// one is
		const turn t(dw, dh, op.angle, op.px, op.py);
		const double cs = t.cs, sn = t.sn;
		const int rx0 = t.x0, rx1 = t.x1, ry0 = t.y0, ry1 = t.y1;
		const int x0 = std::max(0, dx + rx0), x1 = std::min(W, dx + rx1), y0 = std::max(0, dy + ry0), y1 = std::min(H, dy + ry1);
		if (x0 >= x1 || y0 >= y1) return;
		const int n = x1 - x0;
		scaled_t &kept = *op.kept;
		const bool again = kept.sx == sx && kept.sy == sy && kept.sw == sw && kept.sh == sh && kept.dw == dw && kept.dh == dh && kept.flip == flip
			&& kept.angle == op.angle && kept.turn_x == op.px && kept.turn_y == op.py;
		const bool keep = again && x0 == dx + rx0 && x1 == dx + rx1 && y0 == dy + ry0 && y1 == dy + ry1;   // all of it on the screen
		if (keep && kept.src == op.bm && !kept.px.empty()) {
			for (int y = y0; y < y1; y++) blend_row(dst + size_t(y) * size_t(W) + size_t(x0), &kept.px[size_t(y - y0) * size_t(n)], n, kk);
			return;
		}
		kept.src = keep ? op.bm : nullptr;
		kept.sx = sx;
		kept.sy = sy;
		kept.sw = sw;
		kept.sh = sh;
		kept.dw = dw;
		kept.dh = dh;
		kept.flip = flip;
		kept.angle = op.angle;
		kept.turn_x = op.px;
		kept.turn_y = op.py;
		if (keep) kept.px.resize(size_t(n) * size_t(y1 - y0));
		else std::vector<uint32_t>().swap(kept.px);
		std::vector<uint32_t> line(keep ? size_t(0) : size_t(n));
		const double su = (flip & 1) ? -kx : kx, sv = (flip & 2) ? -ky : ky;   // a step of u, v in the picture
		const int64_t du = fixed32(cs), dv = fixed32(-sn), dfu = fixed32(cs * su), dfv = fixed32(-sn * sv);
		const int64_t uw = int64_t(dw) << 32, vh = int64_t(dh) << 32;
		for (int y = y0; y < y1; y++) {
			uint32_t *out = keep ? &kept.px[size_t(y - y0) * size_t(n)] : line.data();
			int a, b;   // the part of the row the rectangle covers, and its place there
			double ua, va;
			t.row(y - dy, x0 - dx, n, a, b, ua, va);
			std::fill(out, out + a, 0u);
			std::fill(out + b, out + n, 0u);
			int64_t u = fixed32(ua), v = fixed32(va);
			int64_t fu = fixed32(((flip & 1) ? dw - ua : ua) * kx - 0.5), fv = fixed32(((flip & 2) ? dh - va : va) * ky - 0.5);
			for (int i = a; i < b; i++, u += du, v += dv, fu += dfu, fv += dfv) {
				if (u < 0 || v < 0 || u >= uw || v >= vh) {
					out[i] = 0;
					continue;
				}
				const int iu = int(fu >> 32), iv = int(fv >> 32);
				const uint32_t wu = uint32_t(fu >> 24) & 255u, wv = uint32_t(fv >> 24) & 255u;
				if (iu >= 0 && iv >= 0 && iu + 1 < sw && iv + 1 < sh) {   // all four in the picture
					const uint32_t *p = &bm.px[size_t(sy + iv) * size_t(bm.w) + size_t(sx + iu)];
					out[i] = bilerp(p, p + bm.w, wu, wv);
				} else out[i] = mix(mix(at(iu, iv), at(iu + 1, iv), wu), mix(at(iu, iv + 1), at(iu + 1, iv + 1), wu), wv);
			}
			blend_row(dst + size_t(y) * size_t(W) + size_t(x0), out, n, kk);
		}
	}

};

} // namespace vpmu_proc

#endif
