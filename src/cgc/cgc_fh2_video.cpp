// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - FunHouse 2.0's LCD panels. See cgc_fh2_video.h

#include "cgc_fh2_video.h"

#include "../vpmu_common/vpmu_image.h"
#include "../vpmu_common/vpmu_pixels.h"

#include <algorithm>
#include <cstring>

namespace {

// SDL2 (2.0.22) values the program passes
constexpr uint32_t FMT_IYUV = 0x56555949, FMT_YV12 = 0x32315659, FMT_ARGB8888 = 0x16362004, FMT_ABGR8888 = 0x16762004,
	FMT_RGB888 = 0x16161804, FMT_RGBA8888 = 0x16462004, FMT_BGRA8888 = 0x16862004;
enum { BLEND_NONE = 0, BLEND_BLEND = 1, BLEND_ADD = 2, BLEND_MOD = 4, BLEND_MUL = 8 };
enum { FLIP_H = 1, FLIP_V = 2 };
// The handles the program holds: addresses in the kernel's half, which it never dereferences
constexpr uint32_t HANDLE_WINDOWS = 0xc0400000u, HANDLE_TARGETS = 0xc0800000u, HANDLE_TEXTURES = 0xc1000000u;

// one source pixel onto one target pixel, as SDL's blend mode says; a = the source's alpha, alpha mod applied
inline uint32_t blend(uint32_t dst, uint32_t src, unsigned a, int mode)
{
	const unsigned sr = (src >> 16) & 255, sg = (src >> 8) & 255, sb = src & 255;
	const unsigned dr = (dst >> 16) & 255, dg = (dst >> 8) & 255, db = dst & 255;
	unsigned r, g, b;
	switch (mode) {
	case BLEND_NONE: return 0xff000000u | (src & 0xffffff);
	case BLEND_BLEND:
		if (a == 255) return 0xff000000u | (src & 0xffffff);
		if (a == 0) return dst;
		r = (sr * a + dr * (255 - a) + 127) / 255; g = (sg * a + dg * (255 - a) + 127) / 255; b = (sb * a + db * (255 - a) + 127) / 255;
		break;
	case BLEND_ADD:
		r = std::min(255u, dr + (sr * a + 127) / 255); g = std::min(255u, dg + (sg * a + 127) / 255); b = std::min(255u, db + (sb * a + 127) / 255);
		break;
	case BLEND_MOD:
		r = (sr * dr + 127) / 255; g = (sg * dg + 127) / 255; b = (sb * db + 127) / 255;
		break;
	default: // BLEND_MUL
		r = std::min(255u, (sr * dr + dr * (255 - a) + 127) / 255); g = std::min(255u, (sg * dg + dg * (255 - a) + 127) / 255);
		b = std::min(255u, (sb * db + db * (255 - a) + 127) / 255);
		break;
	}
	return 0xff000000u | r << 16 | g << 8 | b;
}

} // anonymous namespace

cgc_fh2_video::texture *cgc_fh2_video::tex(uint32_t handle)
{
	auto it = m_textures.find(handle);
	return it == m_textures.end() ? nullptr : &it->second;
}

cgc_fh2_video::target *cgc_fh2_video::tgt(uint32_t handle)
{
	auto it = m_targets.find(handle);
	return it == m_targets.end() ? nullptr : &it->second;
}

bool cgc_fh2_video::read_rect(uint32_t addr, rect &r)
{
	int32_t v[4];
	if (!addr || !m_mem.read(addr, v, 16)) return false;
	r.x = v[0]; r.y = v[1]; r.w = v[2]; r.h = v[3];
	return true;
}

uint32_t cgc_fh2_video::new_texture(texture t)
{
	const uint32_t h = HANDLE_TEXTURES + 16 * m_next_texture++;
	m_textures[h] = std::move(t);
	return h;
}

const uint32_t *cgc_fh2_video::shown(int d, uint32_t &width, uint32_t &height, uint64_t &frames) const
{
	for (const auto &t : m_targets)
		if (t.second.window == d) {
			width = uint32_t(t.second.w); height = uint32_t(t.second.h); frames = t.second.frames;
			return t.second.frames ? t.second.shown.data() : nullptr;
		}
	width = height = 0; frames = 0;
	return nullptr;
}

std::string cgc_fh2_video::summary() const
{
	std::string s = "fh2 video: " + std::to_string(m_textures.size()) + " textures, " + std::to_string(m_images) + " images (" +
		std::to_string(m_image_failures) + " failed), " + std::to_string(m_surfaces) + " surfaces, " + std::to_string(m_yuv) + " video frames (" + std::to_string(m_yuv_refused) + " refused)";
	for (const auto &t : m_targets)
		s += "; display " + std::to_string(t.second.window) + " " + std::to_string(t.second.w) + "x" + std::to_string(t.second.h) + ": " +
			std::to_string(t.second.frames) + " frames, " + std::to_string(t.second.copies) + " copies";
	return s;
}

// ---------------------------------------------------------------- drawing

void cgc_fh2_video::fill(target &t, const rect *r, bool blend_it)
{
	rect d = r ? *r : rect{ 0, 0, t.w, t.h };
	const int x0 = std::max(0, d.x), y0 = std::max(0, d.y), x1 = std::min(t.w, d.x + d.w), y1 = std::min(t.h, d.y + d.h);
	if (x0 >= x1 || y0 >= y1) return;
	const uint32_t c = uint32_t(t.r) << 16 | uint32_t(t.g) << 8 | t.b;
	thread_local std::vector<uint32_t> line;
	if (blend_it) line.assign(size_t(x1 - x0), uint32_t(t.a) << 24 | c);
	for (int y = y0; y < y1; y++) {
		uint32_t *row = &t.fb[size_t(y) * t.w];
		if (blend_it) vpmu_pixels::blend_straight_row(row + x0, line.data(), x1 - x0, 255, 0xff000000u);
		else std::fill(row + x0, row + x1, 0xff000000u | c);
	}
}

void cgc_fh2_video::copy(target &t, const texture &s, const rect *src, const rect *dst, double angle, bool has_center, double cx, double cy, int flip)
{
	rect sr = src ? *src : rect{ 0, 0, s.w, s.h };
	// the source rectangle stays inside the texture
	if (sr.x < 0) { sr.w += sr.x; sr.x = 0; }
	if (sr.y < 0) { sr.h += sr.y; sr.y = 0; }
	sr.w = std::min(sr.w, s.w - sr.x);
	sr.h = std::min(sr.h, s.h - sr.y);
	const rect dr = dst ? *dst : rect{ 0, 0, t.w, t.h };
	if (sr.w <= 0 || sr.h <= 0 || dr.w <= 0 || dr.h <= 0 || s.px.empty()) return;
	t.copies++;
	const int mode = s.blend;
	const unsigned mod = s.alpha;
	// the blend mode, the usual one, four pixels at a time (SDL's sums, as blend() has them); the rarer ones one by one
	const bool over = mode == BLEND_BLEND;
	const uint32_t *px = s.px.data();
	const auto one = [&](uint32_t &out, uint32_t p) {
		out = mode == BLEND_NONE ? 0xff000000u | p : blend(out, p, ((p >> 24) * mod + 127) / 255, mode);
	};
	// each destination pixel (u, v in the rectangle) shows the source pixel nearest its centre, flipped as asked
	const auto src_col = [&](int u) { return sr.x + int((int64_t((flip & FLIP_H) ? dr.w - 1 - u : u) * 2 + 1) * sr.w / (int64_t(dr.w) * 2)); };
	const auto src_row = [&](int v) { return sr.y + int((int64_t((flip & FLIP_V) ? dr.h - 1 - v : v) * 2 + 1) * sr.h / (int64_t(dr.h) * 2)); };
	thread_local std::vector<int> cols, rows;
	thread_local std::vector<uint32_t> line;
	if (angle == 0.0) {   // the usual case: the visible columns' sources once, each row's as it comes
		const int x0 = std::max(0, dr.x), y0 = std::max(0, dr.y), x1 = std::min(t.w, dr.x + dr.w), y1 = std::min(t.h, dr.y + dr.h);
		if (x0 >= x1 || y0 >= y1) return;
		const int n = x1 - x0;
		cols.resize(size_t(n));
		for (int x = x0; x < x1; x++) cols[size_t(x - x0)] = src_col(x - dr.x);
		const int *col = cols.data();
		line.resize(size_t(n));
		for (int y = y0; y < y1; y++) {
			const uint32_t *in = &px[size_t(src_row(y - dr.y)) * s.w];
			uint32_t *out = &t.fb[size_t(y) * t.w + x0];
			if (over) {
				for (int i = 0; i < n; i++) line[size_t(i)] = in[col[i]];
				vpmu_pixels::blend_straight_row(out, line.data(), n, mod, 0xff000000u);
			} else
				for (int i = 0; i < n; i++) one(out[i], in[col[i]]);
		}
		return;
	}
	// turned clockwise by `angle` degrees about the centre (in the destination rectangle's terms): row by row, the
	// pixels it can reach, each one's place in the rectangle (stepped in 32.32 fixed point) and so its source pixel.
	// The rectangle's columns' and rows' sources in tables, but for a rectangle too large for that (each worked out)
	if (!has_center) { cx = dr.w / 2.0; cy = dr.h / 2.0; }
	const bool tables = dr.w <= 16384 && dr.h <= 16384;
	if (tables) {
		cols.resize(size_t(dr.w));
		rows.resize(size_t(dr.h));
		for (int u = 0; u < dr.w; u++) cols[size_t(u)] = src_col(u);
		for (int v = 0; v < dr.h; v++) rows[size_t(v)] = src_row(v);
	}
	const vpmu_pixels::turn tr(dr.w, dr.h, angle, cx, cy);
	const int x0 = std::max(0, dr.x + tr.x0), x1 = std::min(t.w, dr.x + tr.x1);
	const int y0 = std::max(0, dr.y + tr.y0), y1 = std::min(t.h, dr.y + tr.y1);
	if (x0 >= x1 || y0 >= y1) return;
	const int n = x1 - x0;
	line.resize(size_t(n));
	const int64_t du = vpmu_pixels::fixed32(tr.cs), dv = vpmu_pixels::fixed32(-tr.sn);
	const int64_t uw = int64_t(dr.w) << 32, vh = int64_t(dr.h) << 32;
	for (int y = y0; y < y1; y++) {
		int a, b;
		double ua, va;
		tr.row(y - dr.y, x0 - dr.x, n, a, b, ua, va);
		uint32_t *out = &t.fb[size_t(y) * t.w + x0];
		if (over) {
			std::fill(line.begin(), line.begin() + a, 0u);
			std::fill(line.begin() + b, line.end(), 0u);
		}
		int64_t u = vpmu_pixels::fixed32(ua), v = vpmu_pixels::fixed32(va);
		for (int i = a; i < b; i++, u += du, v += dv) {
			const bool inside = u >= 0 && v >= 0 && u < uw && v < vh;
			const int iu = int(u >> 32), iv = int(v >> 32);
			const uint32_t p = !inside ? 0 : px[size_t(tables ? rows[size_t(iv)] : src_row(iv)) * s.w + size_t(tables ? cols[size_t(iu)] : src_col(iu))];
			if (over) line[size_t(i)] = p;
			else if (inside) one(out[i], p);
		}
		if (over) vpmu_pixels::blend_straight_row(out, line.data(), n, mod, 0xff000000u);
	}
}

// ---------------------------------------------------------------- pixels in

void cgc_fh2_video::yuv_to_argb(texture &t, const rect &r, const uint8_t *yp_, int ypitch, const uint8_t *up_, int upitch, const uint8_t *vp_, int vpitch)
{
	// SDL's automatic conversion: BT.601 up to 576 lines, BT.709 above, studio range
	const vpmu_pixels::yuv_matrix &m = t.h > 576 ? vpmu_pixels::k_sdl_bt709 : vpmu_pixels::k_sdl_bt601;
	const bool whole = r.x >= 0 && r.y >= 0 && r.x + r.w <= t.w && r.y + r.h <= t.h;
	for (int y = 0; y < r.h; y++) {
		const int ty = r.y + y;
		if (ty < 0 || ty >= t.h) continue;
		const uint8_t *Y = yp_ + size_t(y) * ypitch, *U = up_ + size_t(y / 2) * upitch, *V = vp_ + size_t(y / 2) * vpitch;
		uint32_t *out = &t.px[size_t(ty) * t.w];
		if (whole) {   // all of the row inside the texture: eight pixels at a time
			vpmu_pixels::yuv_row<true>(Y, U, V, r.w, m, reinterpret_cast<uint8_t *>(out + r.x));
			continue;
		}
		for (int x = 0; x < r.w; x++) {
			const int tx = r.x + x;
			if (tx < 0 || tx >= t.w) continue;
			uint8_t R, G, B;
			vpmu_pixels::yuv_pixel(m, Y[x], U[x / 2], V[x / 2], R, G, B);
			out[tx] = 0xff000000u | uint32_t(R) << 16 | uint32_t(G) << 8 | B;
		}
	}
}

// An SDL_Surface in guest memory (SDL 2.0.22): flags, format, w, h, pitch, pixels at 0, 4, 8, 12, 16, 20;
// its SDL_PixelFormat: format, palette, BitsPerPixel, BytesPerPixel at 0, 4, 8, 9, the masks at 12-27,
// the losses at 28-31 and the shifts at 32-35
bool cgc_fh2_video::from_surface(uint32_t surface, texture &t)
{
	uint32_t sf[6];
	if (!surface || !m_mem.read(surface, sf, sizeof(sf))) return false;
	const int w = int(sf[2]), h = int(sf[3]), pitch = int(sf[4]);
	uint8_t pf[36];
	if (w <= 0 || h <= 0 || w > 8192 || h > 8192 || !sf[5] || !m_mem.read(sf[1], pf, sizeof(pf))) return false;
	const int bpp = pf[9];
	uint32_t mask[4], palette = 0;
	std::memcpy(mask, pf + 12, 16);
	std::memcpy(&palette, pf + 4, 4);
	std::vector<uint8_t> colors;
	if (bpp == 1 && palette) {
		uint32_t pal[2];
		if (m_mem.read(palette, pal, 8) && pal[0] <= 256) { colors.resize(size_t(pal[0]) * 4); m_mem.read(pal[1], colors.data(), uint32_t(colors.size())); }
	}
	t.w = w; t.h = h; t.format = FMT_ARGB8888;
	t.px.assign(size_t(w) * h, 0);
	t.blend = (bpp == 4 && mask[3]) || (bpp == 1 && !colors.empty()) ? BLEND_BLEND : BLEND_NONE;
	std::vector<uint8_t> row(size_t(std::max(pitch, w * bpp)));
	for (int y = 0; y < h; y++) {
		if (!m_mem.read(sf[5] + uint32_t(y) * uint32_t(pitch), row.data(), uint32_t(w * bpp))) return false;
		uint32_t *out = &t.px[size_t(y) * w];
		for (int x = 0; x < w; x++) {
			if (bpp == 1) {
				const size_t i = size_t(row[x]) * 4;
				out[x] = i + 3 < colors.size() ? uint32_t(colors[i + 3]) << 24 | uint32_t(colors[i]) << 16 | uint32_t(colors[i + 1]) << 8 | colors[i + 2] : 0;
				continue;
			}
			uint32_t p = 0;
			std::memcpy(&p, &row[size_t(x) * bpp], std::min(bpp, 4));
			auto comp = [&](int k) { return mask[k] ? uint32_t(((p & mask[k]) >> pf[32 + k]) << pf[28 + k]) & 255 : (k == 3 ? 255u : 0u); };
			out[x] = comp(3) << 24 | comp(0) << 16 | comp(1) << 8 | comp(2);
		}
	}
	return true;
}

// A picture file, decoded (PNG, JPEG, BMP, TGA: src/vpmu_common/vpmu_image.h)
bool cgc_fh2_video::load_image(const std::vector<uint8_t> &f, texture &t, std::string &why)
{
	vpmu_image::picture pic;
	if (!vpmu_image::decode(f.data(), f.size(), pic, why)) return false;
	if (pic.w > 8192 || pic.h > 8192) { why = "larger than 8192 pixels"; return false; }
	t.w = pic.w; t.h = pic.h; t.format = FMT_ARGB8888;
	t.px = std::move(pic.px);
	t.blend = pic.alpha ? BLEND_BLEND : BLEND_NONE;   // as SDL_CreateTextureFromSurface sets it for a surface with alpha
	return true;
}

// ---------------------------------------------------------------- the functions

void cgc_fh2_video::add_functions(cgc_hle &hle)
{
	using call = cgc_hle::call;
	hle.add("SDL_CreateWindow", [this](call &c) { // (title, x, y, w, h, flags)
		m_windows.push_back({ 0, 0, int(c.arg(3)), int(c.arg(4)) });
		note("window " + std::to_string(m_windows.size() - 1) + ": " + std::to_string(c.arg(3)) + "x" + std::to_string(c.arg(4)) + " \"" + c.str(0) + "\"");
		c.ret(HANDLE_WINDOWS + 16 * uint32_t(m_windows.size() - 1));
	});
	hle.add("SDL_SetWindowPosition", [](call &) {});
	hle.add("SDL_DestroyWindow", [](call &) {});
	hle.add("SDL_CreateRenderer", [this](call &c) { // (window, index, flags)
		const uint32_t wi = (c.arg(0) - HANDLE_WINDOWS) / 16;
		if (c.arg(0) < HANDLE_WINDOWS || wi >= m_windows.size()) { c.ret(0); return; }
		target t;
		t.window = int(wi); t.w = m_windows[wi].w; t.h = m_windows[wi].h;
		t.fb.assign(size_t(t.w) * t.h, 0xff000000u);
		t.shown = t.fb;
		const uint32_t h = HANDLE_TARGETS + 16 * m_next_target++;
		m_targets[h] = std::move(t);
		c.ret(h);
	});
	hle.add("SDL_DestroyRenderer", [this](call &c) { m_targets.erase(c.arg(0)); });
	hle.add("SDL_CreateTexture", [this](call &c) { // (renderer, format, access, w, h)
		texture t;
		t.format = c.arg(1); t.access = int(c.arg(2)); t.w = int(c.arg(3)); t.h = int(c.arg(4));
		if (t.w <= 0 || t.h <= 0 || t.w > 8192 || t.h > 8192) { c.ret(0); return; }
		t.px.assign(size_t(t.w) * t.h, 0xff000000u);
		c.ret(new_texture(std::move(t)));
	});
	hle.add("SDL_CreateTextureFromSurface", [this](call &c) { // (renderer, surface)
		texture t;
		if (!from_surface(c.arg(1), t)) { c.ret(0); return; }
		m_surfaces++;
		c.ret(new_texture(std::move(t)));
	});
	hle.add("IMG_LoadTexture", [this](call &c) { // (renderer, file)
		const std::string file = c.str(1);
		std::vector<uint8_t> bytes;
		texture t;
		std::string why = "not found";
		if (m_read(file, bytes) && load_image(bytes, t, why)) { m_images++; c.ret(new_texture(std::move(t))); return; }
		if (m_image_failures++ < 20) note("image " + file + ": " + why);
		c.ret(0);
	});
	hle.add("SDL_DestroyTexture", [this](call &c) { m_textures.erase(c.arg(0)); });
	hle.add("SDL_QueryTexture", [this](call &c) { // (texture, *format, *access, *w, *h)
		texture *t = tex(c.arg(0));
		if (!t) { c.ret(uint32_t(-1)); return; }
		if (c.arg(1)) c.mem().write32(c.arg(1), t->format);
		if (c.arg(2)) c.mem().write32(c.arg(2), uint32_t(t->access));
		if (c.arg(3)) c.mem().write32(c.arg(3), uint32_t(t->w));
		if (c.arg(4)) c.mem().write32(c.arg(4), uint32_t(t->h));
		c.ret(0);
	});
	hle.add("SDL_UpdateTexture", [this](call &c) { // (texture, rect, pixels, pitch)
		texture *t = tex(c.arg(0));
		rect r{ 0, 0, t ? t->w : 0, t ? t->h : 0 };
		if (!t || !c.arg(2) || (c.arg(1) && !read_rect(c.arg(1), r))) { c.ret(uint32_t(-1)); return; }
		const int pitch = int(c.arg(3));
		if (t->format == FMT_IYUV || t->format == FMT_YV12) { // the planes one after another
			const uint32_t ysz = uint32_t(pitch) * uint32_t(r.h), csz = uint32_t(pitch / 2) * uint32_t((r.h + 1) / 2);
			const uint8_t *y = c.mem().host(c.arg(2), ysz + 2 * csz, false);
			if (!y) { c.ret(uint32_t(-1)); return; }
			const uint8_t *p1 = y + ysz, *p2 = p1 + csz;
			yuv_to_argb(*t, r, y, pitch, t->format == FMT_IYUV ? p1 : p2, pitch / 2, t->format == FMT_IYUV ? p2 : p1, pitch / 2);
			m_yuv++;
			c.ret(0);
			return;
		}
		std::vector<uint32_t> row(size_t(std::max(r.w, 0)));
		for (int y = 0; y < r.h; y++) {
			if (r.y + y < 0 || r.y + y >= t->h || !c.mem().read(c.arg(2) + uint32_t(y * pitch), row.data(), uint32_t(r.w * 4))) continue;
			for (int x = 0; x < r.w; x++) {
				if (r.x + x < 0 || r.x + x >= t->w) continue;
				uint32_t p = row[x];
				switch (t->format) {
				case FMT_ABGR8888: p = (p & 0xff00ff00u) | (p & 0xff) << 16 | (p >> 16 & 0xff); break;
				case FMT_RGBA8888: p = p >> 8 | p << 24; break;
				case FMT_BGRA8888: p = (p & 0xff) << 24 | (p >> 8 & 0xff) << 16 | (p >> 16 & 0xff) << 8 | p >> 24; break;
				case FMT_RGB888: p |= 0xff000000u; break;
				}
				t->px[size_t(r.y + y) * t->w + r.x + x] = p;
			}
		}
		c.ret(0);
	});
	hle.add("SDL_UpdateYUVTexture", [this](call &c) { // (texture, rect, Y, Ypitch, U, Upitch, V, Vpitch)
		texture *t = tex(c.arg(0));
		rect r{ 0, 0, t ? t->w : 0, t ? t->h : 0 };
		if (!t || (c.arg(1) && !read_rect(c.arg(1), r))) { c.ret(uint32_t(-1)); return; }
		const int yp = int(c.arg(3)), up = int(c.arg(5)), vp = int(c.arg(7));
		// as SDL: every plane and pitch given, or nothing changes (the game passes a frame it did not
		// decode, all zeros, and draws the texture as it was)
		if (!c.arg(2) || !c.arg(4) || !c.arg(6) || yp <= 0 || up <= 0 || vp <= 0) { m_yuv_refused++; c.ret(uint32_t(-1)); return; }
		const uint8_t *Y = c.mem().host(c.arg(2), uint32_t(yp) * uint32_t(r.h), false);
		const uint8_t *U = c.mem().host(c.arg(4), uint32_t(up) * uint32_t((r.h + 1) / 2), false);
		const uint8_t *V = c.mem().host(c.arg(6), uint32_t(vp) * uint32_t((r.h + 1) / 2), false);
		if (!Y || !U || !V) { c.ret(uint32_t(-1)); return; }
		yuv_to_argb(*t, r, Y, yp, U, up, V, vp);
		m_yuv++;
		c.ret(0);
	});
	hle.add("SDL_SetTextureAlphaMod", [this](call &c) { texture *t = tex(c.arg(0)); if (t) t->alpha = uint8_t(c.arg(1)); c.ret(t ? 0 : uint32_t(-1)); });
	hle.add("SDL_SetTextureBlendMode", [this](call &c) { texture *t = tex(c.arg(0)); if (t) t->blend = int(c.arg(1)); c.ret(t ? 0 : uint32_t(-1)); });
	hle.add("SDL_SetRenderDrawColor", [this](call &c) { // (renderer, r, g, b, a)
		target *t = tgt(c.arg(0));
		if (t) { t->r = uint8_t(c.arg(1)); t->g = uint8_t(c.arg(2)); t->b = uint8_t(c.arg(3)); t->a = uint8_t(c.arg(4)); }
		c.ret(t ? 0 : uint32_t(-1));
	});
	hle.add("SDL_RenderClear", [this](call &c) { target *t = tgt(c.arg(0)); if (t) fill(*t, nullptr, false); c.ret(t ? 0 : uint32_t(-1)); });
	hle.add("SDL_RenderFillRect", [this](call &c) { // (renderer, rect): the draw blend mode is SDL's default, none
		target *t = tgt(c.arg(0));
		rect r;
		if (t) fill(*t, c.arg(1) && read_rect(c.arg(1), r) ? &r : nullptr, false);
		c.ret(t ? 0 : uint32_t(-1));
	});
	hle.add("SDL_RenderCopy", [this](call &c) { // (renderer, texture, src, dst)
		target *t = tgt(c.arg(0));
		texture *s = tex(c.arg(1));
		rect sr, dr;
		if (!t || !s) { c.ret(uint32_t(-1)); return; }
		copy(*t, *s, c.arg(2) && read_rect(c.arg(2), sr) ? &sr : nullptr, c.arg(3) && read_rect(c.arg(3), dr) ? &dr : nullptr, 0.0, false, 0, 0, 0);
		c.ret(0);
	});
	hle.add("SDL_RenderCopyEx", [this](call &c) { // (renderer, texture, src, dst, double angle, center, flip)
		target *t = tgt(c.arg(0));
		texture *s = tex(c.arg(1));
		rect sr, dr;
		if (!t || !s) { c.ret(uint32_t(-1)); return; }
		int32_t centre[2] = { 0, 0 };
		const bool has_centre = c.arg(4) && c.mem().read(c.arg(4), centre, 8);
		copy(*t, *s, c.arg(2) && read_rect(c.arg(2), sr) ? &sr : nullptr, c.arg(3) && read_rect(c.arg(3), dr) ? &dr : nullptr, c.darg(0),
			has_centre, centre[0], centre[1], int(c.arg(5)));
		c.ret(0);
	});
	hle.add("SDL_RenderPresent", [this](call &c) {
		target *t = tgt(c.arg(0));
		if (!t) return;
		t->shown = t->fb;
		if (!t->frames++) note("display " + std::to_string(t->window) + ": the game's first frame");
		if (presented) presented();
	});
}
