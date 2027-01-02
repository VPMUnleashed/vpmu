// license:BSD-3-Clause

// VPMU's ELF host - SDL2, SDL2_image and SDL2_ttf for a program whose set has none of them: American Pinball's display
// program (apiav), which is all its games' sets have of it. The program decides what is on a screen, where, in which
// order and when; these draw it: its rectangles, pictures, texts and video frames are kept as a list until it presents,
// then drawn into PinMAME's picture of that screen (VPMU_PROC_FRAMES, as elf_sdl.cpp's) by the code of our own display
// (av_paint.h, av_font.h), unless the screen has the same already. Only what that program calls is here.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>

#include "elf_av.h"
#include "elf_host.h"
#include "../av/av_font.h"
#include "../av/av_paint.h"
#include "../proc_sound_ring.h"
#include "../../spooky/spooky_frames.h"
#include "../../vpmu_common/vpmu_image.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>

extern "C" void elf_fpu_init();

namespace elf_host {

extern std::atomic<int> g_master_volume;   // percent (elf_stdio.cpp)

void zero_stack_below();

namespace {

using namespace vpmu_proc;

constexpr uint32_t k_argb = 0x16362004, k_abgr = 0x16762004, k_rgba = 0x16462004, k_bgra = 0x16862004, k_xrgb = 0x16161804, k_xbgr = 0x16561804,
	k_yv12 = 0x32315659, k_iyuv = 0x56555949;
constexpr uint64_t k_frame_ns = 1000000000ull / 60;

// SDL's own structures, as the program's headers have them (64-bit)
struct srect { int x, y, w, h; };
struct spixel_format {
	uint32_t format = k_argb, pad0 = 0;
	void *palette = nullptr;
	uint8_t bits = 32, bytes = 4, pad[2] = {};
	uint32_t rmask = 0x00FF0000, gmask = 0x0000FF00, bmask = 0x000000FF, amask = 0xFF000000;
	uint8_t loss[4] = {}, shift[4] = { 16, 8, 0, 24 };
	int refcount = 1;
	void *next = nullptr;
};
// a picture file the program loaded: it loads them all at its start (Barry O's: 1.9 GB of pixels), so each is decoded
// when it is drawn, and the ones longest not drawn are forgotten beyond k_pictures_most
struct picture_file {
	std::string name, host;
	int w = 0, h = 0;
	bool failed = false;
	std::shared_ptr<const av_bitmap> bm;
	std::shared_ptr<scaled_t> kept;
	uint64_t drawn = 0, used = 0;         // when it was last drawn, and drawn or decoded: in pictures drawn
	std::weak_ptr<picture_file> before;   // the one loaded before it, and
	std::weak_ptr<picture_file> after;    // after it: a series' next one
};
struct ssurface {
	uint32_t flags = 0, pad0 = 0;
	spixel_format *format = nullptr;
	int w = 0, h = 0, pitch = 0, pad1 = 0;
	void *pixels = nullptr, *userdata = nullptr;
	int locked = 0, pad2 = 0;
	void *list = nullptr;
	srect clip = {};
	void *map = nullptr;
	int refcount = 1;
	// ours, after SDL's
	std::shared_ptr<picture_file> file;   // a file's picture, px empty: see pictures
	int blend = 1;
	std::vector<uint32_t> px;   // 0xAARRGGBB, straight alpha
};
static_assert(offsetof(ssurface, pixels) == 32 && offsetof(ssurface, clip) == 64 && offsetof(ssurface, refcount) == 88, "SDL_Surface");

struct block {
	std::string name;
	uint32_t w = 0, h = 0;
	spooky_frames::Mapping map;
	bool open = false, taken = false;
};
struct renderer;
struct window {
	std::string title;
	uint32_t id = 0;
	int w = 0, h = 0;
	block *to = nullptr;
	renderer *r = nullptr;
};
std::atomic<int> g_textures { 0 }, g_textures_video { 0 }, g_surfaces { 0 }, g_frames_away { 0 }, g_frames_again { 0 };   // there now, for the log
struct texture {
	texture() { g_textures++; }
	~texture();
	renderer *r = nullptr;
	uint32_t format = k_argb;
	int access = 0, w = 0, h = 0, alpha = 255, blend = 0;
	std::shared_ptr<const av_bitmap> bm;     // what it shows now
	std::shared_ptr<picture_file> file;      // or a file's picture
	std::vector<uint32_t> px;                // a target's pixels, as SDL would have them; a locked one's
	std::vector<uint8_t> locked;
	bool drawn = false;                      // a target drawn on since bm was made from it
	std::shared_ptr<scaled_t> kept = std::make_shared<scaled_t>();
	std::shared_ptr<av_shown> video;
	double video_at = 0;                     // the time in its file of the frame it shows
	uint64_t used_ns = 0;                    // when that was last given or drawn
	bool put_away = false;                   // the frame is to be decoded again when it is drawn: see rest_videos
	int want_w = 0, want_h = 0, want_n = 0;
};
// The program keeps the last texture of each video it has played. The frame of one not drawn for a while, its video
// closed, is put away: 8 MB each
std::mutex g_video_textures_mu;
std::set<texture *> g_video_textures;
texture::~texture()
{
	g_textures--;
	if (!video) return;
	g_textures_video--;
	std::lock_guard<std::mutex> l(g_video_textures_mu);
	g_video_textures.erase(this);
}
void rest_videos(const renderer *r, uint64_t now)
{
	std::lock_guard<std::mutex> l(g_video_textures_mu);
	for (texture *t : g_video_textures) {
		if (t->r != r || !t->bm || now - t->used_ns < 10000000000ull || !t->video->closed()) continue;
		t->bm.reset();
		t->kept = std::make_shared<scaled_t>();
		t->put_away = true;
		g_frames_away++;
	}
}
struct renderer : av_painter {
	window *win = nullptr;
	bool vsync = false;
	rgba ink { 0, 0, 0, 255 };
	int blend = 0;
	texture *target = nullptr;
	std::vector<op_t> ops, last;
	rgba back {}, last_back {};
	bool shown = false;
	std::vector<uint32_t> px;
	uint64_t next_ns = 0;
	// every 10 s, for the log
	uint64_t rested_ns = 0;
	uint64_t since_ns = 0, draw_ns = 0, most_ns = 0, busy_ns = 0, frame_from = 0;
	int presents = 0, drawn = 0;
};
struct font {
	std::shared_ptr<font_t> f;
	int size = 0, outline = 0, style = 0, hinting = 0, align = 0;
};

std::mutex g_mu;
std::vector<std::unique_ptr<block>> g_blocks;
std::vector<window *> g_windows;
uint32_t g_inited = 0;
const uint64_t g_start = now_ns_monotonic();
thread_local std::string t_error;
spixel_format g_format, g_format_solid = [] {   // the program looks at the alpha mask: a picture without one hides what it covers
	spixel_format f;
	f.format = k_xrgb;
	f.amask = 0;
	f.loss[3] = 8;
	f.shift[3] = 0;
	return f;
}();

int fail_sdl(const char *fmt, ...)
{
	char b[400];
	va_list a;
	va_start(a, fmt);
	vsnprintf(b, sizeof b, fmt, a);
	va_end(a);
	t_error = b;
	return -1;
}
void once(const std::string &what)
{
	static std::mutex mu;
	static std::map<std::string, int> told;
	std::lock_guard<std::mutex> l(mu);
	if (!told[what]++) log("[elf] SDL2 (ours): %s", what.c_str());
}

// VPMU_ELF_AV_TRACE=1: every text made, and what each new picture of a screen consists of
const bool g_trace = getenv("VPMU_ELF_AV_TRACE") && atoi(getenv("VPMU_ELF_AV_TRACE")) == 1;

int no_renderer() { return fail_sdl("Invalid renderer"); }
int no_texture() { return fail_sdl("Invalid texture"); }

const char *get_error() { return t_error.c_str(); }

// ---- the screens

void read_blocks()
{
	static bool read = false;
	if (read) return;
	read = true;
	const char *spec = getenv("VPMU_PROC_FRAMES");
	const std::string all = spec ? spec : "";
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

int init(uint32_t flags) { g_inited |= flags; return 0; }
uint32_t was_init(uint32_t flags) { return flags ? g_inited & flags : g_inited; }
void quit() { g_inited = 0; }
void get_version(uint8_t *v) { v[0] = 2; v[1] = 26; v[2] = 5; }
const char *get_revision() { return "VPMU"; }
uint32_t get_ticks() { return uint32_t((now_ns_monotonic() - g_start) / 1000000); }
void delay(uint32_t ms) { Sleep(ms); }
int poll_event(void *) { return 0; }

void *create_window(const char *title, int x, int y, int w, int h, uint32_t flags)
{
	std::lock_guard<std::mutex> l(g_mu);
	read_blocks();
	auto *n = new window;
	n->title = title ? title : "";
	n->w = w;
	n->h = h;
	for (auto &b : g_blocks) if (!b->taken && b->open && int(b->w) == w && int(b->h) == h) { n->to = b.get(); b->taken = true; break; }
	g_windows.push_back(n);
	n->id = uint32_t(g_windows.size());
	log("[elf] the game's window \"%s\", %dx%d at %d,%d, flags 0x%x: %s", n->title.c_str(), w, h, x, y, flags, n->to ? n->to->name.c_str() : "no screen of this size");
	return n;
}
void destroy_window(window *w)
{
	std::lock_guard<std::mutex> l(g_mu);
	for (auto &p : g_windows) if (p == w) p = nullptr;
	if (w->to) w->to->taken = false;
	delete w;
}
void *window_from_id(uint32_t id) { std::lock_guard<std::mutex> l(g_mu); return id && id <= g_windows.size() ? g_windows[id - 1] : nullptr; }
const char *window_title(window *w) { return w ? w->title.c_str() : ""; }

void *create_renderer(window *w, int, uint32_t flags)
{
	if (!w) { fail_sdl("Invalid window"); return nullptr; }
	auto *r = new renderer;
	r->win = w;
	w->r = r;
	r->vsync = (flags & 4) != 0;
	r->W = w->w;
	r->H = w->h;
	r->px.assign(size_t(w->w) * size_t(w->h), 0u);
	r->dst = r->px.data();
	log("[elf] its renderer: flags 0x%x%s", flags, r->vsync ? ", presents at 60 Hz" : "");
	return r;
}
void destroy_renderer(renderer *r) { if (r && r->win) r->win->r = nullptr; delete r; }
int renderer_info(renderer *r, uint8_t *info)
{
	if (!r) return no_renderer();
	static const uint32_t formats[] = { k_argb, k_abgr, k_xrgb, k_xbgr, k_yv12, k_iyuv };
	memset(info, 0, 88);
	const char *name = "opengl";
	memcpy(info, &name, 8);
	const uint32_t flags = 2 | 8 | (r->vsync ? 4 : 0), n = 6;
	memcpy(info + 8, &flags, 4);
	memcpy(info + 12, &n, 4);
	memcpy(info + 16, formats, sizeof formats);
	const int most = 16384;
	memcpy(info + 80, &most, 4);
	memcpy(info + 84, &most, 4);
	return 0;
}
int output_size(renderer *r, int *w, int *h)
{
	if (w) *w = 0;
	if (h) *h = 0;
	if (!r) return no_renderer();
	if (w) *w = r->target ? r->target->w : r->win->w;
	if (h) *h = r->target ? r->target->h : r->win->h;
	return 0;
}
const char *format_name(uint32_t f)
{
	switch (f) {
	case k_argb: return "SDL_PIXELFORMAT_ARGB8888";
	case k_abgr: return "SDL_PIXELFORMAT_ABGR8888";
	case k_rgba: return "SDL_PIXELFORMAT_RGBA8888";
	case k_bgra: return "SDL_PIXELFORMAT_BGRA8888";
	case k_xrgb: return "SDL_PIXELFORMAT_RGB888";
	case k_xbgr: return "SDL_PIXELFORMAT_BGR888";
	case k_yv12: return "SDL_PIXELFORMAT_YV12";
	case k_iyuv: return "SDL_PIXELFORMAT_IYUV";
	}
	return "SDL_PIXELFORMAT_UNKNOWN";
}

// ---- surfaces

ssurface *new_surface(int w, int h)
{
	auto *s = new ssurface;
	g_surfaces++;
	s->format = &g_format;
	s->w = w;
	s->h = h;
	s->pitch = w * 4;
	s->clip = { 0, 0, w, h };
	s->px.assign(size_t(w) * size_t(h), 0u);
	s->pixels = s->px.data();
	return s;
}
// a file's picture with its pixels, for what works on them
bool real(ssurface *s)
{
	if (!s->file) return true;
	std::vector<uint8_t> bytes;
	vpmu_image::picture pic;
	std::string why;
	if (!read_host(s->file->host, bytes) || !vpmu_image::decode(bytes.data(), bytes.size(), pic, why) || pic.w != s->w || pic.h != s->h) return false;
	s->px = std::move(pic.px);
	s->pixels = s->px.data();
	s->file.reset();
	return true;
}
void free_surface(ssurface *s) { if (s && --s->refcount <= 0) { delete s; g_surfaces--; } }
int surface_blend(ssurface *s, int mode) { if (!s) return fail_sdl("Invalid surface"); s->blend = mode; return 0; }
void *create_rgb_surface(uint32_t, int w, int h, int, uint32_t, uint32_t, uint32_t, uint32_t) { return new_surface(w, h); }
uint32_t map_rgba(const void *, uint8_t r, uint8_t g, uint8_t b, uint8_t a) { return uint32_t(a) << 24 | uint32_t(r) << 16 | uint32_t(g) << 8 | b; }
int fill_surface(ssurface *s, const srect *r, uint32_t c)
{
	if (!s || !real(s)) return fail_sdl("Invalid surface");
	const srect a = r ? *r : srect { 0, 0, s->w, s->h };
	for (int y = std::max(0, a.y); y < std::min(s->h, a.y + a.h); y++)
		for (int x = std::max(0, a.x); x < std::min(s->w, a.x + a.w); x++) s->px[size_t(y) * size_t(s->w) + size_t(x)] = c;
	return 0;
}

int upper_blit(ssurface *s, const srect *from, ssurface *d, srect *to)
{
	if (!s || !d || !real(s) || !real(d)) return fail_sdl("SDL_UpperBlit: passed a NULL surface");
	srect f = from ? *from : srect { 0, 0, s->w, s->h };
	int dx = to ? to->x : 0, dy = to ? to->y : 0;
	if (f.x < 0) { f.w += f.x; dx -= f.x; f.x = 0; }
	if (f.y < 0) { f.h += f.y; dy -= f.y; f.y = 0; }
	if (dx < 0) { f.w += dx; f.x -= dx; dx = 0; }
	if (dy < 0) { f.h += dy; f.y -= dy; dy = 0; }
	f.w = std::min({ f.w, s->w - f.x, d->w - dx });
	f.h = std::min({ f.h, s->h - f.y, d->h - dy });
	if (to) { to->x = dx; to->y = dy; to->w = std::max(0, f.w); to->h = std::max(0, f.h); }
	for (int y = 0; y < f.h; y++) {
		const uint32_t *sp = &s->px[size_t(f.y + y) * size_t(s->w) + size_t(f.x)];
		uint32_t *dp = &d->px[size_t(dy + y) * size_t(d->w) + size_t(dx)];
		if (s->blend == 0) { memcpy(dp, sp, size_t(std::max(0, f.w)) * 4); continue; }
		for (int x = 0; x < f.w; x++) {
			const uint32_t c = sp[x], e = dp[x], a = c >> 24, inv = 255 - a;
			if (!a) continue;
			if (a == 255) { dp[x] = c; continue; }
			uint32_t o = std::min(255u, a + div255((e >> 24) * inv + 127)) << 24;
			for (int at = 0; at < 24; at += 8) o |= div255(((c >> at) & 255) * a + ((e >> at) & 255) * inv + 127) << at;
			dp[x] = o;
		}
	}
	return 0;
}

std::mutex g_pictures_mu;
std::weak_ptr<picture_file> g_picture_last;
void *load_image(const char *path)
{
	std::vector<uint8_t> file;
	const std::string h = host_path(path ? path : "");
	if (h.empty() || !host_file(h) || !read_host(h, file, 65536)) { fail_sdl("Couldn't open %s", path ? path : ""); return nullptr; }
	int iw = 0, ih = 0;
	bool alpha = false;
	if (!vpmu_image::size(file.data(), file.size(), iw, ih, alpha) && !(read_host(h, file) && vpmu_image::size(file.data(), file.size(), iw, ih, alpha))) {
		fail_sdl("%s: not a picture VPMU reads", path);
		return nullptr;
	}
	auto f = std::make_shared<picture_file>();
	f->name = path;
	f->host = h;
	f->w = iw;
	f->h = ih;
	{
		std::lock_guard<std::mutex> l(g_pictures_mu);
		if (auto p = g_picture_last.lock()) {
			p->after = f;
			f->before = p;
		}
		g_picture_last = f;
	}
	ssurface *s = new_surface(0, 0);
	s->w = iw;
	s->h = ih;
	s->pitch = iw * 4;
	s->clip = { 0, 0, iw, ih };
	s->pixels = nullptr;
	s->file = std::move(f);
	if (!alpha) s->format = &g_format_solid;
	return s;
}

// ---- textures

std::shared_ptr<const av_bitmap> bitmap_of(const uint32_t *px, int w, int h)
{
	auto b = std::make_shared<av_bitmap>();
	b->w = w;
	b->h = h;
	b->px.assign(px, px + size_t(w) * size_t(h));
	b->opaque = premultiply(b->px.data(), b->px.size());
	return b;
}

// the pictures of the files drawn: decoded when first drawn; of a series (drawn one after the other as they were
// loaded) the next two ahead, on a thread of their own
constexpr size_t k_pictures_most = size_t(512) << 20;
std::condition_variable g_pictures_cv;
std::vector<std::shared_ptr<picture_file>> g_pictures, g_pictures_ahead;   // the decoded ones; those to decode
size_t g_pictures_bytes = 0;
uint64_t g_pictures_drawn = 0, g_pictures_decoded = 0, g_pictures_late = 0;

std::shared_ptr<const av_bitmap> decode_file(const picture_file &f)
{
	std::vector<uint8_t> bytes;
	vpmu_image::picture pic;
	std::string why = "not there";
	if (!read_host(f.host, bytes) || !vpmu_image::decode(bytes.data(), bytes.size(), pic, why) || pic.w != f.w || pic.h != f.h) {
		once("a picture not loadable, " + f.name + ": " + why);
		return nullptr;
	}
	auto b = std::make_shared<av_bitmap>();
	b->w = pic.w;
	b->h = pic.h;
	b->px = std::move(pic.px);
	b->opaque = premultiply(b->px.data(), b->px.size());
	return b;
}
// (g_pictures_mu held)
void keep_picture(const std::shared_ptr<picture_file> &f, std::shared_ptr<const av_bitmap> bm)
{
	g_pictures_decoded++;
	if (!bm) { f->failed = true; return; }
	if (f->bm) return;
	g_pictures_bytes += bm->px.size() * 4;
	f->bm = std::move(bm);
	f->used = g_pictures_drawn;
	g_pictures.push_back(f);
	while (g_pictures_bytes > k_pictures_most && g_pictures.size() > 1) {
		auto old = std::min_element(g_pictures.begin(), g_pictures.end(), [](const auto &a, const auto &b) { return a->used < b->used; });
		if (*old == f) break;
		g_pictures_bytes -= (*old)->bm->px.size() * 4;
		(*old)->bm.reset();
		(*old)->kept.reset();
		g_pictures.erase(old);
	}
}
DWORD WINAPI pictures_thread(void *)
{
	for (;;) {
		std::shared_ptr<picture_file> f;
		{
			std::unique_lock<std::mutex> l(g_pictures_mu);
			g_pictures_cv.wait(l, [] { return !g_pictures_ahead.empty(); });
			f = g_pictures_ahead.front();
			g_pictures_ahead.erase(g_pictures_ahead.begin());
			if (f->bm || f->failed) continue;
		}
		auto bm = decode_file(*f);
		std::lock_guard<std::mutex> l(g_pictures_mu);
		keep_picture(f, std::move(bm));
	}
}
std::shared_ptr<const av_bitmap> picture_now(const std::shared_ptr<picture_file> &f, std::shared_ptr<scaled_t> &kept)
{
	std::unique_lock<std::mutex> l(g_pictures_mu);
	if (!f->bm && !f->failed) {
		g_pictures_late++;
		l.unlock();
		auto bm = decode_file(*f);
		l.lock();
		keep_picture(f, std::move(bm));
	}
	const uint64_t now = ++g_pictures_drawn, lately = now > 240 ? now - 240 : 1;
	const auto before = f->before.lock();
	if (f->drawn < lately && before && before->drawn >= lately) {
		static const HANDLE worker = CreateThread(nullptr, 1 << 20, pictures_thread, nullptr, 0, nullptr);
		auto next = f->after.lock();
		for (int i = 0; worker && i < 2 && next; i++, next = next->after.lock())
			if (!next->bm && !next->failed && std::find(g_pictures_ahead.begin(), g_pictures_ahead.end(), next) == g_pictures_ahead.end()) g_pictures_ahead.push_back(next);
		if (!g_pictures_ahead.empty()) g_pictures_cv.notify_one();
	}
	f->drawn = f->used = now;
	if (!f->kept) f->kept = std::make_shared<scaled_t>();
	kept = f->kept;
	return f->bm;
}

void *create_texture(renderer *r, uint32_t format, int access, int w, int h)
{
	if (!r) { no_renderer(); return nullptr; }
	auto *t = new texture;
	t->r = r;
	t->format = format;
	t->access = access;
	t->w = w;
	t->h = h;
	if (access == 2) t->px.assign(size_t(w) * size_t(h), 0u);
	t->drawn = access == 2;
	if (strcmp(format_name(format), "SDL_PIXELFORMAT_UNKNOWN") == 0) once("a texture of format " + std::to_string(format));
	return t;
}
void *texture_from_surface(renderer *r, const ssurface *s)
{
	if (!r) { no_renderer(); return nullptr; }
	if (!s || s->w <= 0 || s->h <= 0) { fail_sdl("no surface"); return nullptr; }
	auto *t = static_cast<texture *>(create_texture(r, k_argb, 0, s->w, s->h));
	if (s->file) t->file = s->file;
	else t->bm = bitmap_of(s->px.data(), s->w, s->h);
	t->blend = s->blend;
	return t;
}
void destroy_texture(texture *t) { delete t; }
int query_texture(const texture *t, uint32_t *format, int *access, int *w, int *h)
{
	if (!t) return fail_sdl("Invalid texture");
	if (format) *format = t->format;
	if (access) *access = t->access;
	if (w) *w = t->w;
	if (h) *h = t->h;
	return 0;
}
int texture_alpha(texture *t, uint8_t a) { if (!t) return no_texture(); t->alpha = a; return 0; }
int texture_blend(texture *t, int m) { if (!t) return no_texture(); t->blend = m; return 0; }
int get_texture_blend(const texture *t, int *m) { if (!t) return no_texture(); *m = t->blend; return 0; }

// pixels in a texture's format to 0xAARRGGBB
uint32_t to_argb(uint32_t p, uint32_t format)
{
	switch (format) {
	case k_abgr: return (p & 0xFF00FF00u) | ((p & 255) << 16) | ((p >> 16) & 255);
	case k_rgba: return (p >> 8) | (p << 24);
	case k_bgra: return ((p >> 24) & 255) | ((p >> 8) & 0xFF00u) | ((p << 8) & 0xFF0000u) | (p << 24);
	case k_xrgb: return p | 0xFF000000u;
	case k_xbgr: return 0xFF000000u | (p & 0xFF00u) | ((p & 255) << 16) | ((p >> 16) & 255);
	}
	return p;
}
void show_frame(texture *t, std::shared_ptr<const av_bitmap> &f, std::shared_ptr<av_shown> &from)
{
	if (!t->video) {
		g_textures_video++;
		std::lock_guard<std::mutex> l(g_video_textures_mu);
		g_video_textures.insert(t);
	}
	t->video_at = f->at;
	t->used_ns = now_ns_monotonic();
	t->put_away = false;
	t->bm = std::move(f);
	t->video = std::move(from);
}
int update_texture(texture *t, const srect *rc, const void *pixels, int pitch)
{
	if (!t || !pixels) return no_texture();
	std::shared_ptr<const av_bitmap> f;
	std::shared_ptr<av_shown> from;
	if (av_frame_at(pixels, f, from)) { show_frame(t, f, from); return 0; }
	const srect a = rc ? *rc : srect { 0, 0, t->w, t->h };
	if (t->px.empty()) t->px.assign(size_t(t->w) * size_t(t->h), 0u);
	for (int y = 0; y < a.h; y++) {
		if (a.y + y < 0 || a.y + y >= t->h) continue;
		const uint8_t *row = static_cast<const uint8_t *>(pixels) + ptrdiff_t(y) * pitch;
		for (int x = 0; x < a.w; x++) {
			if (a.x + x < 0 || a.x + x >= t->w) continue;
			uint32_t p;
			memcpy(&p, row + size_t(x) * 4, 4);
			t->px[size_t(a.y + y) * size_t(t->w) + size_t(a.x + x)] = to_argb(p, t->format);
		}
	}
	t->drawn = true;
	return 0;
}
void from_yuv(texture *t, const uint8_t *Y, int yp, const uint8_t *U, int up, const uint8_t *V, int vp)
{
	auto b = std::make_shared<av_bitmap>();
	b->w = t->w;
	b->h = t->h;
	b->opaque = true;
	b->px.resize(size_t(t->w) * size_t(t->h));
	for (int y = 0; y < t->h; y++)
		for (int x = 0; x < t->w; x++) {
			const int c = 298 * (Y[y * yp + x] - 16) + 128, u = U[y / 2 * up + x / 2] - 128, v = V[y / 2 * vp + x / 2] - 128;
			const auto at = [](int n) { return uint32_t(std::max(0, std::min(255, n >> 8))); };
			b->px[size_t(y) * size_t(t->w) + size_t(x)] = 0xFF000000u | at(c + 409 * v) << 16 | at(c - 100 * u - 208 * v) << 8 | at(c + 516 * u);
		}
	t->bm = b;
}
int update_yuv(texture *t, const srect *, const uint8_t *Y, int yp, const uint8_t *U, int up, const uint8_t *V, int vp)
{
	if (!t || !Y) return no_texture();
	std::shared_ptr<const av_bitmap> f;
	std::shared_ptr<av_shown> from;
	if (av_frame_at(Y, f, from)) { show_frame(t, f, from); return 0; }
	from_yuv(t, Y, yp, U, up, V, vp);
	return 0;
}
int lock_texture(texture *t, const srect *rc, void **pixels, int *pitch)
{
	if (!t) return no_texture();
	const bool yuv = t->format == k_iyuv || t->format == k_yv12;
	const size_t n = size_t(t->w) * size_t(t->h);
	t->locked.assign(yuv ? n + 2 * (size_t(t->w + 1) / 2) * (size_t(t->h + 1) / 2) : n * 4, 0);
	if (rc) once("a part of a texture locked");
	*pixels = t->locked.data();
	*pitch = yuv ? t->w : t->w * 4;
	return 0;
}
void unlock_texture(texture *t)
{
	if (!t || t->locked.empty()) return;
	if (t->format == k_iyuv || t->format == k_yv12) {
		const uint8_t *y = t->locked.data(), *a = y + size_t(t->w) * size_t(t->h), *b = a + (size_t(t->w + 1) / 2) * (size_t(t->h + 1) / 2);
		from_yuv(t, y, t->w, t->format == k_iyuv ? a : b, (t->w + 1) / 2, t->format == k_iyuv ? b : a, (t->w + 1) / 2);
	} else update_texture(t, nullptr, t->locked.data(), t->w * 4);
	std::vector<uint8_t>().swap(t->locked);
}

// ---- drawing

int set_target(renderer *r, texture *t) { if (!r) return no_renderer(); r->target = t; return 0; }
void *get_target(renderer *r) { return !r ? nullptr : r->target; }
int draw_blend(renderer *r, int m) { if (!r) return no_renderer(); r->blend = m; return 0; }
int draw_color(renderer *r, uint8_t cr, uint8_t g, uint8_t b, uint8_t a) { if (!r) return no_renderer(); r->ink = rgba { cr, g, b, a }; return 0; }

// a thing for the screen, or at once into the target
void put(renderer *r, op_t &&o)
{
	if (!r->target) { r->ops.push_back(std::move(o)); return; }
	texture *t = r->target;
	av_painter p;
	p.dst = t->px.data();
	p.W = t->w;
	p.H = t->h;
	p.solid = 0xFF000000u;
	if (o.bm) p.draw_picture(*o.bm, o);
	else p.draw_rect(o.X, o.Y, o.w, o.h, o.c, o.alpha);
	t->drawn = true;
}

int clear(renderer *r)
{
	if (!r) return no_renderer();
	if (r->target) {
		std::fill(r->target->px.begin(), r->target->px.end(), uint32_t(r->ink.a) << 24 | uint32_t(r->ink.r) << 16 | uint32_t(r->ink.g) << 8 | uint32_t(r->ink.b));
		r->target->drawn = true;
		return 0;
	}
	if (!r->frame_from) r->frame_from = now_ns_monotonic();
	r->ops.clear();
	r->back = r->ink;
	return 0;
}
int fill(renderer *r, const srect *a)
{
	if (!r) return no_renderer();
	op_t o;
	o.X = a ? a->x : 0;
	o.Y = a ? a->y : 0;
	o.w = a ? a->w : r->target ? r->target->w : r->W;
	o.h = a ? a->h : r->target ? r->target->h : r->H;
	o.c = r->ink;
	if (!r->blend) o.c.a = 255;
	o.alpha = 255;
	if (o.w > 0 && o.h > 0 && o.c.a > 0) put(r, std::move(o));
	return 0;
}
int outline(renderer *r, const srect *a)
{
	if (!r) return no_renderer();
	const srect b = a ? *a : srect { 0, 0, r->target ? r->target->w : r->W, r->target ? r->target->h : r->H };
	if (b.w <= 0 || b.h <= 0) return 0;
	const srect s[4] = { { b.x, b.y, b.w, 1 }, { b.x, b.y + b.h - 1, b.w, b.h > 1 ? 1 : 0 }, { b.x, b.y + 1, 1, b.h - 2 }, { b.x + b.w - 1, b.y + 1, b.w > 1 ? 1 : 0, b.h - 2 } };
	for (const srect &e : s) fill(r, &e);
	return 0;
}

int copy_ex(renderer *r, texture *t, const srect *from, const srect *to, double angle, const int *center, int flip)
{
	if (!r) return no_renderer();
	if (!t) return no_texture();
	if (t->drawn) {
		t->bm = bitmap_of(t->px.data(), t->w, t->h);
		t->drawn = false;
	}
	if (t->video && t->alpha > 0) {
		t->used_ns = now_ns_monotonic();
		if (t->put_away) {
			t->put_away = false;
			t->bm = t->video->again(t->video_at);
			g_frames_again++;
		}
	}
	std::shared_ptr<scaled_t> kept = t->kept;
	const std::shared_ptr<const av_bitmap> bm = t->file && t->alpha > 0 ? picture_now(t->file, kept) : t->bm;
	if (!bm || t->alpha <= 0) {
		if (g_trace) log("[elf] not drawn: a texture %dx%d %s, alpha %d", t->w, t->h, bm ? "" : "with nothing in it", t->alpha);
		return 0;
	}
	srect s = from ? *from : srect { 0, 0, t->w, t->h };
	if (s.x < 0) { s.w += s.x; s.x = 0; }
	if (s.y < 0) { s.h += s.y; s.y = 0; }
	s.w = std::min(s.w, t->w - s.x);
	s.h = std::min(s.h, t->h - s.y);
	const srect d = to ? *to : srect { 0, 0, r->target ? r->target->w : r->W, r->target ? r->target->h : r->H };
	if (s.w <= 0 || s.h <= 0 || d.w <= 0 || d.h <= 0) return 0;
	const bool part = s.w != t->w || s.h != t->h;
	op_t o;
	o.bm = bm;
	if (t->blend == 0 && !bm->opaque) once("a picture with transparency copied without blending");
	if (t->blend > 1) once("blend mode " + std::to_string(t->blend));
	if (bm->w != t->w || bm->h != t->h) {   // a video's frame its decoder scaled: the same part of it
		const double kx = double(bm->w) / t->w, ky = double(bm->h) / t->h;
		s = { int(std::lround(s.x * kx)), int(std::lround(s.y * ky)), std::max(1, int(std::lround(s.w * kx))), std::max(1, int(std::lround(s.h * ky))) };
	}
	if (t->video) {   // (as our own display tells it: av_draw.cpp, scale_there)
		const bool fits = !part && d.w <= 2 * r->W && d.h <= 2 * r->H;
		if (fits && d.w == t->want_w && d.h == t->want_h) t->want_n = std::min(t->want_n + 1, 1000);
		else t->want_n = 0;
		t->want_w = d.w;
		t->want_h = d.h;
		if (t->want_n == 2) t->video->want(d.w, d.h);
		else if (t->want_n == 0) t->video->want(0, 0);
	}
	o.X = d.x;
	o.Y = d.y;
	o.w = d.w;
	o.h = d.h;
	o.alpha = t->alpha;
	o.angle = angle;
	o.px = center ? center[0] : d.w / 2;
	o.py = center ? center[1] : d.h / 2;
	o.flip = flip & 3;
	o.sx = s.x;
	o.sy = s.y;
	o.sw = s.w;
	o.sh = s.h;
	o.kept = kept;
	put(r, std::move(o));
	return 0;
}
int copy(renderer *r, texture *t, const srect *from, const srect *to) { return copy_ex(r, t, from, to, 0, nullptr, 0); }

void present(renderer *r)
{
	if (!r) { no_renderer(); return; }
	const uint64_t from = now_ns_monotonic();
	const auto eq = [](const rgba &a, const rgba &b) { return a.r == b.r && a.g == b.g && a.b == b.b; };
	const bool same = r->shown && eq(r->back, r->last_back) && r->ops.size() == r->last.size()
		&& std::equal(r->ops.begin(), r->ops.end(), r->last.begin(), [](const op_t &a, const op_t &b) { return a.same(b); });
	if (!same) {
		if (g_trace) {
			log("[elf] %dx%d, a new picture: %zu parts", r->W, r->H, r->ops.size());
			for (const op_t &o : r->ops)
				log("   %s at %d,%d %dx%d alpha %d turned %g flip %d of %dx%d part %d,%d %dx%d%s colour %d,%d,%d,%d", o.bm ? "picture" : "rectangle", o.X, o.Y, o.w, o.h, o.alpha, o.angle, o.flip,
					o.bm ? o.bm->w : 0, o.bm ? o.bm->h : 0, o.sx, o.sy, o.sw, o.sh, o.bm && o.bm->opaque ? " opaque" : "", o.c.r, o.c.g, o.c.b, o.c.a);
		}
		size_t at = r->ops.size();
		while (at > 0 && !r->hides(r->ops[at - 1])) at--;
		if (at == 0) std::fill(r->px.begin(), r->px.end(), uint32_t(r->back.r) << 16 | uint32_t(r->back.g) << 8 | uint32_t(r->back.b));
		else at--;
		for (; at < r->ops.size(); at++) {
			const op_t &o = r->ops[at];
			if (o.bm) r->draw_picture(*o.bm, o);
			else r->draw_rect(o.X, o.Y, o.w, o.h, o.c, o.alpha);
		}
		if (block *to = r->win->to) {
			spooky_frames::Writer out(to->map.header());
			if (uint8_t *px = out.begin(uint32_t(r->W), uint32_t(r->H), uint32_t(r->W) * 4, 0)) {
				memcpy(px, r->px.data(), r->px.size() * 4);
				out.commit();
			}
		}
		r->last = r->ops;
		r->last_back = r->back;
		r->shown = true;
		r->drawn++;
	}
	r->ops.clear();
	const uint64_t now = now_ns_monotonic();
	r->draw_ns += now - from;
	r->most_ns = std::max(r->most_ns, now - from);
	if (r->frame_from) r->busy_ns += now - r->frame_from;
	r->frame_from = 0;
	r->presents++;
	if (!r->since_ns) r->since_ns = now;
	if (now - r->rested_ns >= 1000000000) {
		r->rested_ns = now;
		rest_videos(r, now);
	}
	if (now - r->since_ns >= 10000000000ull) {
		log("[elf] %dx%d: %.1f frames a second, %.1f of them new, drawn in %.1f ms (at most %.1f), a frame's work in all %.1f ms", r->W, r->H,
			r->presents * 1e9 / double(now - r->since_ns), r->drawn * 1e9 / double(now - r->since_ns), double(r->draw_ns) / 1e6 / r->presents,
			double(r->most_ns) / 1e6, double(r->busy_ns) / 1e6 / r->presents);
		if (r->win->id == 1) {
			std::lock_guard<std::mutex> l(g_pictures_mu);
			log("[elf] pictures: %llu decoded, %llu of them only when drawn; %zu kept, %zu MB", static_cast<unsigned long long>(g_pictures_decoded), static_cast<unsigned long long>(g_pictures_late), g_pictures.size(), g_pictures_bytes >> 20);
			log("[elf] %s; %d textures, %d of them of videos, %d of those put away, %d decoded again; %d surfaces", av_videos_held().c_str(), g_textures.load(), g_textures_video.load(), g_frames_away.load(), g_frames_again.load(), g_surfaces.load());
		}
		r->since_ns = now;
		r->draw_ns = r->most_ns = r->busy_ns = 0;
		r->presents = r->drawn = 0;
	}
	if (r->vsync) {
		if (!r->next_ns || now > r->next_ns + 4 * k_frame_ns) r->next_ns = now;
		r->next_ns += k_frame_ns;
		if (r->next_ns > now) Sleep(DWORD((r->next_ns - now) / 1000000));
	}
}

// ---- text

std::mutex g_text_mu;
av_text g_text;

int ttf_init() { return 0; }
void *open_font(const char *path, int size)
{
	static std::map<std::string, std::shared_ptr<font_t>> files;
	std::lock_guard<std::mutex> l(g_text_mu);
	std::shared_ptr<font_t> &f = files[path ? path : ""];
	if (!f) {
		auto bytes = std::make_shared<std::vector<uint8_t>>();
		const std::string h = host_path(path ? path : "");
		if (h.empty() || !host_file(h) || !read_host(h, *bytes)) { fail_sdl("Couldn't open %s", path ? path : ""); return nullptr; }
		auto n = std::make_shared<font_t>();
		n->data.data = bytes->data();
		n->data.size = bytes->size();
		n->data.hold = bytes;
		const int off = stbtt_GetFontOffsetForIndex(n->data.data, 0);
		n->ok = off >= 0 && stbtt_InitFont(&n->info, n->data.data, off) != 0;
		if (!n->ok) { fail_sdl("%s: no font", path); return nullptr; }
		f = n;
	}
	auto *o = new font;
	o->f = f;
	o->size = size;
	return o;
}
void close_font(font *f) { delete f; }
void font_hinting(font *f, int h) { f->hinting = h; if (h != 1) once("font hinting " + std::to_string(h)); }
void font_outline(font *f, int o) { f->outline = o; }
void font_style(font *f, int s) { f->style = s; if (s & ~6) once("font style " + std::to_string(s)); }
void font_align(font *f, int a) { f->align = a; }
int our_style(const font *f) { return (f->style & 2 ? k_italic : 0) | (f->style & 4 ? k_underline : 0); }

int text_size(font *f, const char *text, int *w, int *h)
{
	std::lock_guard<std::mutex> l(g_text_mu);
	const std::vector<uint32_t> cps = code_points(text ? text : "");
	const int style = our_style(f);
	if (w) *w = cps.empty() ? 0 : g_text.measure(f->f.get(), f->size, style, cps.data(), cps.size()) + 2 * f->outline;
	if (h) *h = g_text.metrics(f->f.get(), f->size, style).height + 2 * f->outline;
	return 0;
}
// color: r, g, b, a from the lowest byte up
void *render_wrapped(font *f, const char *text, uint32_t color, uint32_t wrap)
{
	std::lock_guard<std::mutex> l(g_text_mu);
	if (g_trace) log("[elf] text \"%s\" size %d outline %d style %d align %d colour %08x wrap %u", text ? text : "", f->size, f->outline, f->style, f->align, color, wrap);
	const std::vector<uint32_t> cps = code_points(text ? text : "");
	if (cps.empty()) { fail_sdl("Text has zero width"); return nullptr; }
	const int style = our_style(f), border = f->outline;
	std::vector<text_line> lines = g_text.wrapped(f->f.get(), f->size, style, cps, int(wrap), border);
	if (lines.empty()) { fail_sdl("Text has zero width"); return nullptr; }
	int longest = 0;
	for (const text_line &t : lines) longest = std::max(longest, t.w + 2 * border);
	const int w = wrap == 0 ? longest : lines.size() > 1 || f->align ? int(wrap) : std::min(int(wrap), longest);
	const av_text::font_metrics fm = g_text.metrics(f->f.get(), f->size, style);
	const int h = fm.height + 2 * border + fm.skip * (int(lines.size()) - 1);
	if (w <= 0 || h <= 0 || w > 16384 || h > 16384) { fail_sdl("Text has zero width"); return nullptr; }
	for (text_line &t : lines)
		t.x = border + std::max(0, f->align == 1 ? w / 2 - (t.w + 2 * border) / 2 : f->align == 2 ? w - t.w - 2 * border : 0);
	std::vector<uint8_t> mask(size_t(w) * size_t(h));
	g_text.put_lines(mask, w, h, f->f.get(), f->size, style, lines, 0, border, border);
	ssurface *s = new_surface(w, h);
	const uint32_t rgb = (color & 255) << 16 | (color & 0xFF00u) | ((color >> 16) & 255), a = color >> 24 ? color >> 24 : 255;   // (SDL_ttf: 0 is solid too)
	for (size_t i = 0; i < mask.size(); i++) s->px[i] = rgb | div255(mask[i] * a + 127) << 24;
	return s;
}

// ---- sound: the program mixes its own, floats, and is asked for it here; out as elf_dsp.cpp's device

struct audio_spec { int freq; uint16_t format; uint8_t channels, silence; uint16_t samples, pad; uint32_t size; void *callback, *userdata; };
static_assert(offsetof(audio_spec, callback) == 16, "SDL_AudioSpec");
audio_spec g_audio = {};
std::atomic<bool> g_audio_on { false }, g_audio_paused { true };

// the cabinet's sound card has the game's master volume, which the game sets (amixer), not this program: VPMU's host of
// the game tells it in a datagram, {"vpmu": {"masterVolume": 0..1}}, to VPMU_ELF_VOLUME_PORT
SOCKET volume_port()
{
	const int port = getenv("VPMU_ELF_VOLUME_PORT") ? atoi(getenv("VPMU_ELF_VOLUME_PORT")) : 0;
	WSADATA d;
	if (port <= 0 || port > 65535 || WSAStartup(0x0202, &d)) return INVALID_SOCKET;
	const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	sockaddr_in a = {};
	a.sin_family = AF_INET;
	a.sin_port = htons(uint16_t(port));
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	u_long on = 1;
	if (s != INVALID_SOCKET && !bind(s, reinterpret_cast<sockaddr *>(&a), sizeof a) && !ioctlsocket(s, FIONBIO, &on)) return s;
	if (s != INVALID_SOCKET) closesocket(s);
	log("[elf] no port for the game's master volume (its volume buttons do nothing)");
	return INVALID_SOCKET;
}
void hear_volume(SOCKET s)
{
	char b[256];
	for (int n; s != INVALID_SOCKET && (n = recv(s, b, sizeof b - 1, 0)) > 0;) {
		b[n] = 0;
		const char *at = strstr(b, "\"masterVolume\":");
		if (!at) continue;
		const int v = int(std::lround(100 * std::max(0.0, std::min(1.0, atof(at + 15)))));
		if (v == g_master_volume.exchange(v)) continue;
		log("[elf] the game's master volume: %d%%", v);
		// into VPMU's ring too: should this program end, the display that takes its place goes on at it
		vpmu_proc_sound::ring r;
		const char *name = getenv("VPMU_PROC_SOUND");
		if (name && *name && r.open(name)) r.set_volume(v);
	}
}

DWORD WINAPI audio_thread(void *)
{
	elf_fpu_init();
	thread_starts();
	zero_stack_below();
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
	const size_t n = size_t(g_audio.samples) * g_audio.channels;
	std::vector<float> in(n);
	std::vector<int16_t> out(n);
	std::shared_ptr<dsp_device> d = dsp_open();
	int shift = 0;
	while ((size_t(1) << shift) < n * 2) shift++;
	int fragment = 2 << 16 | shift, format = 0x10, channels = g_audio.channels, rate = g_audio.freq;
	dsp_ioctl(*d, 0xc004500a, &fragment);
	dsp_ioctl(*d, 0xc0045005, &format);
	dsp_ioctl(*d, 0xc0045006, &channels);
	dsp_ioctl(*d, 0xc0045002, &rate);
	const SOCKET volume = volume_port();
	while (g_audio_on) {
		hear_volume(volume);
		std::fill(in.begin(), in.end(), 0.0f);
		if (!g_audio_paused) call(g_audio.callback, { uint64_t(g_audio.userdata), uint64_t(in.data()), n * sizeof(float) });
		for (size_t i = 0; i < n; i++) out[i] = int16_t(std::max(-32768.0f, std::min(32767.0f, in[i] * 32767.0f)));
		if (dsp_write(*d, out.data(), n * 2) < 0) Sleep(10);
	}
	if (volume != INVALID_SOCKET) closesocket(volume);
	return 0;
}
int audio_devices(int) { return 1; }
const char *audio_name(int, int) { return "VPMU"; }
uint32_t open_audio(const char *, int, const audio_spec *want, audio_spec *got, int)
{
	if (g_audio_on) { fail_sdl("the sound device is open"); return 0; }
	g_audio = *want;
	if (want->format != 0x8120) log("[elf] the program's sound: format 0x%x asked for, it gets floats", want->format);
	g_audio.format = 0x8120;
	g_audio.freq = 44100;
	g_audio.channels = 2;
	if (!g_audio.samples) g_audio.samples = 1024;
	g_audio.size = uint32_t(g_audio.samples) * 8;
	if (got) *got = g_audio;
	log("[elf] the program's sound: %d Hz, %d channels, %d at a time (asked for %d Hz, %d)", g_audio.freq, g_audio.channels, g_audio.samples, want->freq, want->channels);
	g_audio_on = true;
	g_audio_paused = true;
	CloseHandle(CreateThread(nullptr, 2 << 20, audio_thread, nullptr, 0, nullptr));
	return 2;
}
void pause_audio(uint32_t, int on) { g_audio_paused = on != 0; }
void close_audio(uint32_t) { g_audio_on = false; }

} // namespace

bool register_av()
{
	if (image_has("libSDL2-2.0.so.0")) return false;
#define S(n, f, sig) { n, reinterpret_cast<void *>(&f), sig }
	static const fn_entry sdl[] = {
		S("SDL_GetError", get_error, "p:"),
		S("SDL_Init", init, "i:i"),
		S("SDL_InitSubSystem", init, "i:i"),
		S("SDL_WasInit", was_init, "i:i"),
		S("SDL_Quit", quit, "v:"),
		S("SDL_GetVersion", get_version, "v:p"),
		S("SDL_GetRevision", get_revision, "p:"),
		S("SDL_GetTicks", get_ticks, "i:"),
		S("SDL_Delay", delay, "v:i"),
		S("SDL_PollEvent", poll_event, "i:p"),
		S("SDL_CreateWindow", create_window, "p:piiiii"),
		S("SDL_DestroyWindow", destroy_window, "v:p"),
		S("SDL_GetWindowFromID", window_from_id, "p:i"),
		S("SDL_GetWindowTitle", window_title, "p:p"),
		S("SDL_CreateRenderer", create_renderer, "p:pii"),
		S("SDL_DestroyRenderer", destroy_renderer, "v:p"),
		S("SDL_GetRendererInfo", renderer_info, "i:pp"),
		S("SDL_GetRendererOutputSize", output_size, "i:ppp"),
		S("SDL_GetPixelFormatName", format_name, "p:i"),
		S("SDL_FreeSurface", free_surface, "v:p"),
		S("SDL_SetSurfaceBlendMode", surface_blend, "i:pi"),
		S("SDL_CreateRGBSurface", create_rgb_surface, "p:iiiiiiii"),
		S("SDL_MapRGBA", map_rgba, "i:piiii"),
		S("SDL_FillRect", fill_surface, "i:ppi"),
		S("SDL_UpperBlit", upper_blit, "i:pppp"),
		S("SDL_CreateTexture", create_texture, "p:piiii"),
		S("SDL_CreateTextureFromSurface", texture_from_surface, "p:pp"),
		S("SDL_DestroyTexture", destroy_texture, "v:p"),
		S("SDL_QueryTexture", query_texture, "i:ppppp"),
		S("SDL_SetTextureAlphaMod", texture_alpha, "i:pi"),
		S("SDL_SetTextureBlendMode", texture_blend, "i:pi"),
		S("SDL_GetTextureBlendMode", get_texture_blend, "i:pp"),
		S("SDL_UpdateTexture", update_texture, "i:pppi"),
		S("SDL_UpdateYUVTexture", update_yuv, "i:pppipipi"),
		S("SDL_LockTexture", lock_texture, "i:pppp"),
		S("SDL_UnlockTexture", unlock_texture, "v:p"),
		S("SDL_SetRenderTarget", set_target, "i:pp"),
		S("SDL_GetRenderTarget", get_target, "p:p"),
		S("SDL_SetRenderDrawBlendMode", draw_blend, "i:pi"),
		S("SDL_SetRenderDrawColor", draw_color, "i:piiii"),
		S("SDL_RenderClear", clear, "i:p"),
		S("SDL_RenderFillRect", fill, "i:pp"),
		S("SDL_RenderDrawRect", outline, "i:pp"),
		S("SDL_RenderCopy", copy, "i:pppp"),
		S("SDL_RenderCopyEx", copy_ex, "i:ppppdpi"),
		S("SDL_RenderPresent", present, "v:p"),
		S("SDL_GetNumAudioDevices", audio_devices, "i:i"),
		S("SDL_GetAudioDeviceName", audio_name, "p:ii"),
		S("SDL_OpenAudioDevice", open_audio, "i:pippi"),
		S("SDL_PauseAudioDevice", pause_audio, "v:ii"),
		S("SDL_CloseAudioDevice", close_audio, "v:i"),
	};
	static const fn_entry img[] = { S("IMG_Load", load_image, "p:p") };
	static const fn_entry ttf[] = {
		S("TTF_Init", ttf_init, "i:"),
		S("TTF_OpenFont", open_font, "p:pi"),
		S("TTF_CloseFont", close_font, "v:p"),
		S("TTF_SetFontHinting", font_hinting, "v:pi"),
		S("TTF_SetFontOutline", font_outline, "v:pi"),
		S("TTF_SetFontStyle", font_style, "v:pi"),
		S("TTF_SetFontWrappedAlign", font_align, "v:pi"),
		S("TTF_SizeUTF8", text_size, "i:pppp"),
		S("TTF_RenderUTF8_Blended_Wrapped", render_wrapped, "p:ppii"),
	};
#undef S
	provide("libSDL2-2.0.so.0", sdl, sizeof sdl / sizeof sdl[0]);
	provide("libSDL2_image-2.0.so.0", img, sizeof img / sizeof img[0]);
	provide("libSDL2_ttf-2.0.so.0", ttf, sizeof ttf / sizeof ttf[0]);
	register_av_video();
	register_epoll();
	if (!image_has("libgcc_s.so.1")) register_unwind();
	return true;
}

} // namespace elf_host
