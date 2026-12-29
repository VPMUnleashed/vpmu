// license:BSD-3-Clause

// VPMU's ELF host - the game's windows. SDL2 is the image's own, but its only video driver is X11's, which this
// computer does not have, and the cabinet's screens are not here either: the game's windows are ours. SDL's video
// stays off; a window the game makes is a record of ours, and its renderer is SDL's own software renderer drawing
// into a picture of the window's size (SDL_CreateSoftwareRenderer), so the game's drawing - textures, its videos'
// frames, copies, lines - is the image's own code, as on the cabinet but for the GPU. At each SDL_RenderPresent the
// picture goes into the block of shared memory VPMU made for a window of its size (VPMU_PROC_FRAMES:
// "<block>=<w>x<h> ...", spooky_frames.h; B G R x, PinMAME's 32-bit colour). A renderer the game asked to wait for
// the screen's refresh presents at 60 frames a second, as the cabinet's screens refresh: the first such renderer
// keeps the time (a game presents its windows one after the other, and the cabinet's screens refresh together).
// A window's frame is the part of it its screen shows, as the cabinet's screen would (a window may sit
// rows down its screen: only the part the screen shows); VPMU's block for it is the one of that size.
// The calls here go first (a module of ours, searched before the image's libraries, as LD_PRELOAD would put it):
// SDL_Init and SDL_InitSubSystem (video off), SDL_WasInit, the windows, the renderers, the displays (the
// cabinet's, VPMU_ELF_SCREENS), SDL_ShowCursor, SDL_UpdateTexture (a video frame's pitch), IMG_LoadTexture and the
// draws of a texture (the game's pictures, packed while not drawn: elf_sdl_pictures.cpp); for a program that uses SDL2
// only (SDL 1.2 has SDL_Init too).
// VPMU_ELF_SDL_LOG=1 logs each window's first frames; =2 tallies what the game draws, every 10 s.

#include "elf_host.h"
#include "../../spooky/spooky_frames.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <iterator>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace elf_host {

namespace {

constexpr uint32_t k_init_video = 0x20, k_init_events = 0x4000;
constexpr uint32_t k_renderer_vsync = 0x4;
constexpr uint32_t k_argb8888 = 0x16362004;   // SDL_PIXELFORMAT_ARGB8888: B G R A in memory
constexpr uint32_t k_rgb888 = 0x16161804;     // SDL_PIXELFORMAT_RGB888: an X screen's
constexpr uint64_t k_frame_ns = 16666667;      // 60 Hz
constexpr uint32_t k_window_magic = 0x574d5056; // "VPMW"

// the cabinet's screens, side by side from the left as its xrandr puts them: VPMU_ELF_SCREENS "1366x768,800x480"
// (Alien's xinitrc), else one 1366x768 screen and a 480x480 one to its right
struct screen { int x, y, w, h; };
const std::vector<screen> &cabinet_screens()
{
	static const std::vector<screen> list = [] {
		std::vector<screen> l;
		const char *spec = getenv("VPMU_ELF_SCREENS");
		std::string all = spec && *spec ? spec : "1366x768 480x480";
		int x = 0;
		for (size_t at = 0; at < all.size();) {
			size_t end = all.find_first_of(" ,", at);
			if (end == std::string::npos) end = all.size();
			int w = 0, h = 0;
			if (sscanf(all.substr(at, end - at).c_str(), "%dx%d", &w, &h) == 2 && w > 0 && h > 0) { l.push_back({ x, 0, w, h }); x += w; }
			at = end + 1;
		}
		if (l.empty()) l = { { 0, 0, 1366, 768 }, { 1366, 0, 480, 480 } };
		return l;
	}();
	return list;
}

struct block {
	std::string name;
	uint32_t w = 0, h = 0;
	spooky_frames::Mapping map;
	bool open = false;
	bool taken = false;
	uint64_t frames = 0;
};
struct window {
	uint32_t magic = k_window_magic;
	std::string title;
	int x = 0, y = 0, w = 0, h = 0;
	uint32_t flags = 0;
	block *to = nullptr;
};
struct renderer {
	window *win = nullptr;
	void *surface = nullptr;
	bool vsync = false;
	uint64_t next_ns = 0, presents = 0;
};

std::mutex g_mu;
std::vector<std::unique_ptr<block>> g_blocks;
bool g_blocks_read = false;
std::unordered_map<void *, renderer> g_renderers;
bool g_video = false;   // the game started SDL's video (ours)
bool g_trace = false;

module *g_sdl = nullptr;
void *real(const char *name)
{
	if (!g_sdl) {
		std::string e;
		g_sdl = load_library("libSDL2-2.0.so.0", e);
		if (!g_sdl) fatal("[elf] SDL2 is not there: %s", e.c_str());
	}
	void *f = find_symbol(g_sdl, name);
	if (!f) fatal("[elf] SDL2 has no %s", name);
	return f;
}
const char *sdl_error() { return reinterpret_cast<const char *>(call(real("SDL_GetError"), {})); }
int set_error(const char *text) { call(real("SDL_SetError"), { uint64_t("%s"), uint64_t(text) }); return -1; }

// SDL's video: off; its events (which video brings) on
uint32_t without_video(uint32_t flags)
{
	if (flags & k_init_video) {
		flags = (flags & ~k_init_video) | k_init_events;
		std::lock_guard<std::mutex> l(g_mu);
		g_video = true;
	}
	return flags;
}
int init(uint32_t flags)
{
	const int r = int(call(real("SDL_Init"), { without_video(flags) }));
	if (r) log("[elf] SDL_Init(0x%x): %d, %s", flags, r, sdl_error());
	return r;
}
int init_sub(uint32_t flags)
{
	const int r = int(call(real("SDL_InitSubSystem"), { without_video(flags) }));
	if (r) log("[elf] SDL_InitSubSystem(0x%x): %d, %s", flags, r, sdl_error());
	return r;
}
uint32_t was_init(uint32_t flags)
{
	uint32_t r = uint32_t(call(real("SDL_WasInit"), { flags }));
	std::lock_guard<std::mutex> l(g_mu);
	if (g_video && (flags == 0 || (flags & k_init_video))) r |= k_init_video;
	return r;
}
const char *current_video_driver()
{
	std::lock_guard<std::mutex> l(g_mu);
	return g_video ? "x11" : nullptr;
}
int num_video_displays() { return int(cabinet_screens().size()); }
// SDL_DisplayMode: format, w, h, refresh_rate, driverdata
struct display_mode { uint32_t format; int w, h, refresh_rate; void *driverdata; };
int display_mode_of(int i, display_mode *m)
{
	if (i < 0 || i >= num_video_displays() || !m) return set_error("Invalid display index");
	const screen &sc = cabinet_screens()[i];
	*m = { k_rgb888, sc.w, sc.h, 60, nullptr };
	return 0;
}
// SDL_Rect: x, y, w, h
int display_bounds(int i, int *rect)
{
	if (i < 0 || i >= num_video_displays() || !rect) return set_error("Invalid display index");
	const screen &sc = cabinet_screens()[i];
	rect[0] = sc.x; rect[1] = sc.y; rect[2] = sc.w; rect[3] = sc.h;
	return 0;
}
int show_cursor(int) { return 0; }

// VPMU's blocks, once (under g_mu)
void read_blocks()
{
	if (g_blocks_read) return;
	g_blocks_read = true;
	g_trace = getenv("VPMU_ELF_SDL_LOG") && atoi(getenv("VPMU_ELF_SDL_LOG")) == 1;
	const char *spec = getenv("VPMU_PROC_FRAMES");
	std::string all = spec ? spec : "";
	for (size_t at = 0; at < all.size();) {
		size_t end = all.find(' ', at);
		if (end == std::string::npos) end = all.size();
		const std::string one = all.substr(at, end - at);
		at = end + 1;
		const size_t eq = one.find('=');
		unsigned w = 0, h = 0;
		if (eq == std::string::npos || sscanf(one.c_str() + eq + 1, "%ux%u", &w, &h) != 2) continue;
		auto b = std::make_unique<block>();
		b->name = one.substr(0, eq);
		b->w = w;
		b->h = h;
		b->open = b->map.open(b->name);
		log("[elf] VPMU's block for a %ux%u window: %s%s", w, h, b->name.c_str(), b->open ? "" : " (not opened)");
		g_blocks.push_back(std::move(b));
	}
	if (g_blocks.empty()) log("[elf] no blocks for the game's windows (VPMU_PROC_FRAMES): their pictures go nowhere");
}

// the part of a window its screen shows, in the window's own pixels: the screen it is most on (all of it when it is
// on none). SDL_WINDOWPOS_UNDEFINED / _CENTERED (0x1FFF0000 / 0x2FFF0000, the display in the low bits) put it on
// that display's top left or its middle
struct rect { int x, y, w, h; };
rect shown(const window &win)
{
	auto place = [](int v, int size, int at, int length) {
		const uint32_t u = uint32_t(v) & 0xFFFF0000u;
		if (u == 0x1FFF0000u) return at;
		if (u == 0x2FFF0000u) return at + (length - size) / 2;
		return v;
	};
	auto on_screen = [&](int which) {
		const int d = (uint32_t(win.x) & 0xFFFF0000u) == 0x1FFF0000u || (uint32_t(win.x) & 0xFFFF0000u) == 0x2FFF0000u ? int(win.x & 0xFFFF) : -1;
		const std::vector<screen> &all = cabinet_screens();
		const screen &sc = all[which];
		const screen &on = d >= 0 && d < int(all.size()) ? all[d] : sc;
		const int x = place(win.x, win.w, on.x, on.w), y = place(win.y, win.h, on.y, on.h);
		const int l = std::max(x, sc.x), t = std::max(y, sc.y);
		const int r = std::min(x + win.w, sc.x + sc.w), b = std::min(y + win.h, sc.y + sc.h);
		return r > l && b > t ? rect{ l - x, t - y, r - l, b - t } : rect{ 0, 0, 0, 0 };
	};
	rect best = { 0, 0, 0, 0 };
	for (int i = 0; i < num_video_displays(); i++) {
		const rect c = on_screen(i);
		if (int64_t(c.w) * c.h > int64_t(best.w) * best.h) best = c;
	}
	return best.w ? best : rect{ 0, 0, win.w, win.h };
}

window *as_window(void *p)
{
	window *w = static_cast<window *>(p);
	return w && w->magic == k_window_magic ? w : nullptr;
}

void *create_window(const char *title, int x, int y, int w, int h, uint32_t flags)
{
	if (w <= 0 || h <= 0 || w > 16384 || h > 16384) { set_error("Window is too large."); return nullptr; }
	auto *win = new window;
	win->title = title ? title : "";
	win->x = x; win->y = y; win->w = w; win->h = h;
	win->flags = flags;
	const rect v = shown(*win);
	std::lock_guard<std::mutex> l(g_mu);
	read_blocks();
	for (auto &b : g_blocks) if (!b->taken && b->open && b->w == uint32_t(v.w) && b->h == uint32_t(v.h)) { win->to = b.get(); break; }
	if (!win->to)
		for (auto &b : g_blocks)
			if (!b->taken && b->open && uint64_t(b->w) * b->h >= uint64_t(v.w) * v.h) { win->to = b.get(); break; }
	if (win->to) win->to->taken = true;
	char part[64] = "";
	if (v.w != w || v.h != h) snprintf(part, sizeof part, ", its screen shows %dx%d at %d,%d of it", v.w, v.h, v.x, v.y);
	log("[elf] the game's window \"%s\" %dx%d at %d,%d (flags 0x%x)%s: %s", win->title.c_str(), w, h, x, y, flags, part,
		win->to ? win->to->name.c_str() : "no block of its size");
	return win;
}

void destroy_window(void *p)
{
	window *win = as_window(p);
	if (!win) return;
	{
		std::lock_guard<std::mutex> l(g_mu);
		if (win->to) win->to->taken = false;
		for (auto &[r, rr] : g_renderers) if (rr.win == win) rr.win = nullptr;
	}
	win->magic = 0;
	delete win;
}

void set_window_position(void *p, int x, int y)
{
	if (window *win = as_window(p)) { win->x = x; win->y = y; }
}

void *create_renderer(void *p, int index, uint32_t flags)
{
	static bool blits = (real("SDL_CreateSoftwareRenderer"), faster_sdl_blits(g_sdl), true);
	(void)blits;
	window *win = as_window(p);
	if (!win) { set_error("Invalid window"); return nullptr; }
	// ARGB8888 by its masks: SDL 2.0.1 (Heighway's Alien) has no SDL_CreateRGBSurfaceWithFormat
	void *surface = reinterpret_cast<void *>(call(real("SDL_CreateRGBSurface"),
		{ 0, uint64_t(win->w), uint64_t(win->h), 32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000 }));
	void *r = surface ? reinterpret_cast<void *>(call(real("SDL_CreateSoftwareRenderer"), { uint64_t(surface) })) : nullptr;
	if (!r && surface) call(real("SDL_FreeSurface"), { uint64_t(surface) });
	bool pace = false;
	{
		std::lock_guard<std::mutex> l(g_mu);
		if (flags & k_renderer_vsync) {
			pace = true;
			for (auto &[other, o] : g_renderers) if (o.vsync) pace = false;
		}
		if (r) g_renderers[r] = { win, surface, pace, 0, 0 };
	}
	log("[elf] the game's renderer for \"%s\" %dx%d (driver %d, flags 0x%x): %s%s", win->title.c_str(), win->w, win->h,
		index, flags, r ? "software" : "not made: ", r ? pace ? ", presents at 60 Hz" : "" : sdl_error());
	return r;
}

void destroy_renderer(void *r)
{
	void *surface = nullptr;
	{
		std::lock_guard<std::mutex> l(g_mu);
		auto it = g_renderers.find(r);
		if (it != g_renderers.end()) { surface = it->second.surface; g_renderers.erase(it); }
	}
	call(real("SDL_DestroyRenderer"), { uint64_t(r) });
	if (surface) call(real("SDL_FreeSurface"), { uint64_t(surface) });
}

void present(void *r)
{
	block *to = nullptr;
	renderer *rr = nullptr;
	rect v = { 0, 0, 0, 0 };
	{
		std::lock_guard<std::mutex> l(g_mu);
		auto it = g_renderers.find(r);
		if (it != g_renderers.end()) {
			rr = &it->second;
			if (rr->win) { to = rr->win->to; v = shown(*rr->win); }
		}
	}
	const int w = v.w, h = v.h;
	if (to) {
		// what is queued first, outside the block's write: a frame of large layers takes longer to draw than its reader
		// waits, and a block being written most of the time shows nobody a picture (Predator's panel: 14 drawn a second,
		// fewer than one seen)
		// (an SDL before 2.0.10 has no queue, and no SDL_RenderFlush)
		static void *const flush = find_symbol(g_sdl, "SDL_RenderFlush");
		if (flush) call(flush, { uint64_t(r) });
		spooky_frames::Writer out(to->map.header());
		if (uint8_t *px = out.begin(uint32_t(w), uint32_t(h), uint32_t(w) * 4, 0)) {
			// the game's drawing so far, the part its screen shows
			const int e = int(call(real("SDL_RenderReadPixels"), { uint64_t(r), uint64_t(&v), k_argb8888, uint64_t(px), uint64_t(w) * 4 }));
			out.commit();
			if (++to->frames <= 3 && g_trace)
				log("[elf] %s: frame %llu, %dx%d%s", to->name.c_str(), (unsigned long long)to->frames, w, h, e ? " (not read)" : "");
		}
	}
	// a software renderer with no window: its present shows nothing; the game's next frame starts
	call(real("SDL_RenderPresent"), { uint64_t(r) });
	pictures_after_present(r);
	if (rr && rr->vsync) {
		const uint64_t now = now_ns_monotonic();
		if (!rr->next_ns || now > rr->next_ns + 4 * k_frame_ns) rr->next_ns = now;
		rr->next_ns += k_frame_ns;
		if (rr->next_ns > now) Sleep(DWORD((rr->next_ns - now) / 1000000));
	}
	if (rr) rr->presents++;
}

// VPMU_ELF_SDL_LOG=2: what the game draws, tallied (texture size, format, blend mode, alpha; source and destination
// sizes), the lot every 10 s: a copy at another size with blending is the software renderer's slowest path
struct copy_key {
	int tw, th, sw, sh, dw, dh; uint32_t format; int blend, alpha, scale100;
	bool operator<(const copy_key &o) const { return memcmp(this, &o, sizeof *this) < 0; }
};
std::mutex g_tally_mu;
std::map<copy_key, uint64_t> g_tally;
uint64_t g_tally_at = 0;
int g_draw_log = -1;
bool draw_log()
{
	if (g_draw_log < 0) g_draw_log = getenv("VPMU_ELF_SDL_LOG") && atoi(getenv("VPMU_ELF_SDL_LOG")) == 2;
	return g_draw_log == 1;
}
void tally(void *t, const int *src, const int *dst, void *r)
{
	uint32_t format = 0;
	int access = 0, tw = 0, th = 0, blend = 0;
	uint8_t alpha = 255;
	call(real("SDL_QueryTexture"), { uint64_t(t), uint64_t(&format), uint64_t(&access), uint64_t(&tw), uint64_t(&th) });
	call(real("SDL_GetTextureBlendMode"), { uint64_t(t), uint64_t(&blend) });
	call(real("SDL_GetTextureAlphaMod"), { uint64_t(t), uint64_t(&alpha) });
	int ow = 0, oh = 0;
	call(real("SDL_GetRendererOutputSize"), { uint64_t(r), uint64_t(&ow), uint64_t(&oh) });
	float sx = 1, sy = 1;
	call(real("SDL_RenderGetScale"), { uint64_t(r), uint64_t(&sx), uint64_t(&sy) });
	// the destination in the target's pixels (the renderer's scale applies to it)
	const int dw = dst ? int(dst[2] * sx + 0.5f) : ow, dh = dst ? int(dst[3] * sy + 0.5f) : oh;
	const copy_key k = { tw, th, src ? src[2] : tw, src ? src[3] : th, dw, dh, format, blend, alpha, int(sx * 100 + 0.5f) };
	std::lock_guard<std::mutex> l(g_tally_mu);
	g_tally[k]++;
	const uint64_t now = now_ns_monotonic();
	if (!g_tally_at) g_tally_at = now;
	if (now - g_tally_at < 10000000000ull) return;
	g_tally_at = now;
	std::vector<std::pair<uint64_t, copy_key>> all;
	for (auto &[kk, n] : g_tally) all.push_back({ n, kk });
	std::sort(all.begin(), all.end(), [](auto &a, auto &b) { return a.first > b.first; });
	log("[elf] the game's copies over 10 s, by texture (format, blend, alpha) and size: source -> destination");
	for (size_t i = 0; i < all.size() && i < 30; i++) {
		const copy_key &c = all[i].second;
		log("[elf]   %6llu x %dx%d (0x%x, blend %d, alpha %d, scale %d%%): %dx%d -> %dx%d%s", (unsigned long long)all[i].first, c.tw, c.th,
			c.format, c.blend, c.alpha, c.scale100, c.sw, c.sh, c.dw, c.dh, (c.sw != c.dw || c.sh != c.dh) ? (c.blend ? "  SCALED, BLENDED" : "  scaled") : "");
	}
	g_tally.clear();
}
int render_copy(void *r, void *t, const int *src, const int *dst)
{
	if (draw_log()) tally(t, src, dst, r);
	picture_drawn(t);
	return int(call(real("SDL_RenderCopy"), { uint64_t(r), uint64_t(t), uint64_t(src), uint64_t(dst) }));
}
int render_copy_ex(void *r, void *t, const int *src, const int *dst, double angle, const int *center, int flip)
{
	if (draw_log()) tally(t, src, dst, r);
	picture_drawn(t);
	const double angles[] = { angle };
	const uint64_t args[] = { uint64_t(r), uint64_t(t), uint64_t(src), uint64_t(dst), uint64_t(center), uint64_t(flip) };
	return int(call_v(real("SDL_RenderCopyEx"), args, 6, angles, 1));
}
// the other draws of a texture (SDL 2.0.10's and later)
int render_copy_f(void *r, void *t, const int *src, const float *dst)
{
	picture_drawn(t);
	return int(call(real("SDL_RenderCopyF"), { uint64_t(r), uint64_t(t), uint64_t(src), uint64_t(dst) }));
}
int render_copy_ex_f(void *r, void *t, const int *src, const float *dst, double angle, const float *center, int flip)
{
	picture_drawn(t);
	const double angles[] = { angle };
	const uint64_t args[] = { uint64_t(r), uint64_t(t), uint64_t(src), uint64_t(dst), uint64_t(center), uint64_t(flip) };
	return int(call_v(real("SDL_RenderCopyExF"), args, 6, angles, 1));
}
int render_geometry(void *r, void *t, const void *vertices, int n, const int *indices, int count)
{
	picture_drawn(t);
	return int(call(real("SDL_RenderGeometry"), { uint64_t(r), uint64_t(t), uint64_t(vertices), uint64_t(n), uint64_t(indices), uint64_t(count) }));
}
int render_geometry_raw(void *r, void *t, const float *xy, int xy_stride, const void *colour, int colour_stride,
	const float *uv, int uv_stride, int n, const void *indices, int count, int index_size)
{
	picture_drawn(t);
	const uint64_t args[] = { uint64_t(r), uint64_t(t), uint64_t(xy), uint64_t(xy_stride), uint64_t(colour), uint64_t(colour_stride),
		uint64_t(uv), uint64_t(uv_stride), uint64_t(n), uint64_t(indices), uint64_t(count), uint64_t(index_size) };
	return int(call_v(real("SDL_RenderGeometryRaw"), args, 12));
}
// a texture from a picture file: SDL2_image's own, its memory looked after by us
void *load_texture(void *r, const char *path)
{
	static module *image = nullptr;
	if (!image) {
		std::string e;
		image = load_library("libSDL2_image-2.0.so.0", e);
		if (!image) fatal("[elf] SDL2_image is not there: %s", e.c_str());
	}
	void *create = find_symbol(image, "IMG_LoadTexture");
	if (!create) fatal("[elf] SDL2_image has no IMG_LoadTexture");
	return picture_from_file(create, real("SDL_QueryTexture"), r, path);
}
// A frame of a video into a YUV texture. The software renderer has no YUV textures, so SDL converts them itself, and
// SDL 2.0.10 (the image's) copies an update of a whole IYUV or YV12 texture in one piece, as if its rows were the
// texture's width exactly: it drops the pitch. vidprog gives GStreamer's I420 frames as they are, rows padded to 4
// bytes (pitch (width + 3) & ~3), so its 1366-wide videos sheared 2 pixels a row; the cabinet's OpenGL renderer took
// the pitch. Such an update goes to SDL_UpdateYUVTexture instead, plane by plane, with the layout SDL itself reads
// from one buffer: Y, then the two quarter planes, (pitch + 1) / 2 wide (V first for YV12).
constexpr uint32_t k_iyuv = 0x56555949, k_yv12 = 0x32315659;   // SDL_PIXELFORMAT_IYUV, _YV12
int update_texture(void *t, const int *area, const void *pixels, int pitch)
{
	picture_written(t);
	uint32_t format = 0;
	int w = 0, h = 0;
	call(real("SDL_QueryTexture"), { uint64_t(t), uint64_t(&format), 0, uint64_t(&w), uint64_t(&h) });
	const bool whole = !area || (area[0] == 0 && area[1] == 0 && area[2] == w && area[3] == h);
	if ((format == k_iyuv || format == k_yv12) && pixels && whole && pitch != w) {
		const uint8_t *y = static_cast<const uint8_t *>(pixels);
		const int cp = (pitch + 1) / 2;
		const uint8_t *first = y + size_t(pitch) * h, *second = first + size_t(cp) * ((h + 1) / 2);
		const uint8_t *u = format == k_iyuv ? first : second, *v = format == k_iyuv ? second : first;
		return int(call(real("SDL_UpdateYUVTexture"), { uint64_t(t), uint64_t(area), uint64_t(y), uint64_t(pitch),
			uint64_t(u), uint64_t(cp), uint64_t(v), uint64_t(cp) }));
	}
	return int(call(real("SDL_UpdateTexture"), { uint64_t(t), uint64_t(area), uint64_t(pixels), uint64_t(pitch) }));
}
int set_target(void *r, void *t)
{
	static std::atomic<int> told { 0 };
	if (draw_log() && t && told++ < 20) {
		int tw = 0, th = 0;
		call(real("SDL_QueryTexture"), { uint64_t(t), 0, 0, uint64_t(&tw), uint64_t(&th) });
		log("[elf] the game draws into a texture %dx%d", tw, th);
	}
	return int(call(real("SDL_SetRenderTarget"), { uint64_t(r), uint64_t(t) }));
}

} // namespace

void register_sdl()
{
	static const fn_entry fns[] = {
		{ "SDL_Init", reinterpret_cast<void *>(init), "i:i" },
		{ "SDL_InitSubSystem", reinterpret_cast<void *>(init_sub), "i:i" },
		{ "SDL_WasInit", reinterpret_cast<void *>(was_init), "i:i" },
		{ "SDL_GetCurrentVideoDriver", reinterpret_cast<void *>(current_video_driver), "p:" },
		{ "SDL_GetNumVideoDisplays", reinterpret_cast<void *>(num_video_displays), "i:" },
		{ "SDL_GetCurrentDisplayMode", reinterpret_cast<void *>(display_mode_of), "i:ip" },
		{ "SDL_GetDesktopDisplayMode", reinterpret_cast<void *>(display_mode_of), "i:ip" },
		{ "SDL_GetDisplayBounds", reinterpret_cast<void *>(display_bounds), "i:ip" },
		{ "SDL_ShowCursor", reinterpret_cast<void *>(show_cursor), "i:i" },
		{ "SDL_CreateWindow", reinterpret_cast<void *>(create_window), "p:piiiii" },
		{ "SDL_DestroyWindow", reinterpret_cast<void *>(destroy_window), "v:p" },
		{ "SDL_SetWindowPosition", reinterpret_cast<void *>(set_window_position), "v:pii" },
		{ "SDL_CreateRenderer", reinterpret_cast<void *>(create_renderer), "p:pii" },
		{ "SDL_DestroyRenderer", reinterpret_cast<void *>(destroy_renderer), "v:p" },
		{ "SDL_RenderPresent", reinterpret_cast<void *>(present), "v:p" },
		{ "SDL_RenderCopy", reinterpret_cast<void *>(render_copy), "i:pppp" },
		{ "SDL_RenderCopyEx", reinterpret_cast<void *>(render_copy_ex), "i:ppppdpi" },
		{ "SDL_RenderCopyF", reinterpret_cast<void *>(render_copy_f), "i:pppp" },
		{ "SDL_RenderCopyExF", reinterpret_cast<void *>(render_copy_ex_f), "i:ppppdpi" },
		{ "SDL_RenderGeometry", reinterpret_cast<void *>(render_geometry), "i:pppipi" },
		{ "SDL_RenderGeometryRaw", reinterpret_cast<void *>(render_geometry_raw), "i:pppipipiipii" },
		{ "IMG_LoadTexture", reinterpret_cast<void *>(load_texture), "p:pp" },
		{ "SDL_SetRenderTarget", reinterpret_cast<void *>(set_target), "i:pp" },
		{ "SDL_UpdateTexture", reinterpret_cast<void *>(update_texture), "i:pppi" },
	};
	// SDL 1.2 (pinprog's) has SDL_Init too: ours for SDL2's programs only
	provide_for("vpmu-sdl", "libSDL2-2.0.so.0", fns, sizeof fns / sizeof fns[0]);
}

} // namespace elf_host
