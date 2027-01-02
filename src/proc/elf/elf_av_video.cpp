// license:BSD-3-Clause

// VPMU's ELF host - GStreamer for American Pinball's display program (apiav), whose set has none: as much of it as plays
// a video file the way that program does. It builds a pipeline (uridecodebin, queue, videoconvert, videobalance,
// appsink), has it play, pause and seek back to its start, and pulls frames from its end. Here the decoder is VPMU's own
// (av_video.h); the clock is the pipeline's: a frame is there when its time has come, and of those not pulled the last
// two are kept (the sink's max-buffers and drop, as the program sets them).

#include "elf_av.h"
#include "elf_host.h"
#include "../av/av_video.h"
#include "../av/av_paint.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <unordered_map>

namespace elf_host {

namespace {

using namespace vpmu_proc;

enum { st_null = 1, st_ready = 2, st_paused = 3, st_playing = 4 };
constexpr uint64_t k_g_type_string = 16 << 2, k_g_type_int = 6 << 2;

struct player;
struct gobject {
	// (what a program could look at in a GObject's head, and a GstObject's name)
	void *klass = nullptr;
	uint64_t head[3] = {};
	char *name = nullptr;
	uint64_t rest[24] = {};
	// ours
	std::string factory;
	std::map<std::string, std::string> text;
	gobject *in = nullptr;         // the pipeline an element is in; a pad's element

	std::atomic<int> refs { 1 };
};
struct caps {
	std::string media, format;
	int w = 0, h = 0;
	double fps = 0;
	std::atomic<int> refs { 1 };
};
struct sample {
	uint8_t stands_for[64] = {};   // what a mapped frame's address points at
	std::shared_ptr<const av_bitmap> frame;
	std::shared_ptr<av_shown> from;
	caps *c = nullptr;
	int w = 0, h = 0;
};

std::mutex g_samples_mu;
std::unordered_map<const void *, sample *> g_samples;

// one video as it plays
struct player : av_shown, std::enable_shared_from_this<player> {
	std::recursive_mutex mu;
	std::string uri, format;
	av_blob bytes;            // the file, where it lies
	std::unique_ptr<av_video> v;
	int state = st_null;
	bool failed = false, at_start = true, ended = false;
	uint64_t clock0 = 0;      // when the pass's first frame was due (0: not yet)
	uint64_t paused_at = 0;
	double length = 0, fps = 30;
	struct got { std::shared_ptr<const av_bitmap> f; double at; };
	std::deque<got> due, ahead;
	got still;                // the frame shown while it is paused
	bool next_pass = false;   // `ahead` has the next pass's first frame: this one is over
	long long n = 0;
	int w = 0, h = 0;

	// what videobalance does to its pictures: the program flashes a video with its brightness
	double brightness = 0, contrast = 1, saturation = 1, hue = 0;
	std::shared_ptr<const av_bitmap> balanced(const std::shared_ptr<const av_bitmap> &f) const
	{
		if (!f || (brightness == 0 && contrast == 1 && saturation == 1 && hue == 0)) return f;
		auto b = std::make_shared<av_bitmap>(*f);
		const auto byte = [](double v) { return uint8_t(std::max(0.0, std::min(255.0, std::floor(v + 0.5)))); };
		const double turn = hue * 3.14159265358979, co = std::cos(turn) * saturation, si = std::sin(turn) * saturation;
		uint8_t ty[256];
		for (int i = 0; i < 256; i++) ty[i] = byte(16 + (i - 16) * contrast + brightness * 255);
		const size_t luma = size_t(b->w) * size_t(b->h);
		if (b->yuv.size() >= luma) {
			for (size_t i = 0; i < luma; i++) b->yuv[i] = ty[b->yuv[i]];
			const size_t c = (b->yuv.size() - luma) / 2;
			if (saturation != 1 || hue != 0)
				for (size_t i = 0; i < c; i++) {
					uint8_t &cb = b->yuv[luma + i], &cr = b->yuv[luma + c + i];
					const double du = cb - 128, dv = cr - 128;
					cb = byte(128 + du * co + dv * si);
					cr = byte(128 + dv * co - du * si);
				}
		}
		if (contrast == 1 && saturation == 1 && hue == 0) brighten(b->px.data(), b->px.size(), brightness);
		else for (uint32_t &p : b->px) {
			const int a = int(p >> 24);
			if (!a) continue;
			const double k = a / 255.0, R = ((p >> 16) & 255) / k, G = ((p >> 8) & 255) / k, B = (p & 255) / k;   // (kept with the transparency multiplied in)
			const double y = ty[byte(16 + 0.257 * R + 0.504 * G + 0.098 * B)], cb = -0.148 * R - 0.291 * G + 0.439 * B, cr = 0.439 * R - 0.368 * G - 0.071 * B;
			const double du = cb * co + cr * si, dv = cr * co - cb * si, l = 1.164 * (y - 16);
			const auto out = [&](double c) { return uint32_t(byte(std::max(0.0, std::min(255.0, c)) * k)); };
			p = uint32_t(a) << 24 | out(l + 1.596 * dv) << 16 | out(l - 0.391 * du - 0.813 * dv) << 8 | out(l + 2.018 * du);
		}
		return b;
	}

	int want_w = 0, want_h = 0;
	void want(int dw, int dh) override { std::lock_guard<std::recursive_mutex> l(mu); want_w = dw; want_h = dh; if (v) v->want(dw, dh); }

	bool closed() override { std::lock_guard<std::recursive_mutex> l(mu); return state <= st_ready; }
	std::shared_ptr<const av_bitmap> again(double at) override
	{
		av_blob file;
		std::string ext;
		{
			std::lock_guard<std::recursive_mutex> l(mu);
			file = bytes;
			const size_t dot = uri.rfind('.');
			ext = dot == std::string::npos ? "" : uri.substr(dot + 1);
		}
		std::shared_ptr<const av_bitmap> f, last;
		if (!file) return nullptr;
		const auto once_more = av_video::open(file, ext, false, 0, 0, see_through());
		const uint64_t until = now_ns_monotonic() + 2000000000;
		bool start = false;
		std::string why;
		while (once_more && now_ns_monotonic() < until) {
			const int got_one = once_more->next(f, start, why, 100);
			if (got_one < 0) break;
			if (got_one == 0) continue;
			last = f;
			if (f->at + 0.001 >= at) break;
		}
		return last;
	}

	bool see_through() const { return format != "I420" && format != "YV12" && format != "NV12"; }

	bool open()
	{
		if (v) return true;
		if (failed) return false;
		std::string path = uri;
		if (path.compare(0, 7, "file://") == 0) path = path.substr(7);
		std::string plain;
		for (size_t i = 0; i < path.size(); i++) {
			if (path[i] == '%' && i + 2 < path.size() && isxdigit(uint8_t(path[i + 1])) && isxdigit(uint8_t(path[i + 2]))) { plain += char(strtol(path.substr(i + 1, 2).c_str(), nullptr, 16)); i += 2; }
			else plain += path[i];
		}
		const std::string h_ = host_path(plain);
		if (!bytes) {
			if (!h_.empty()) bytes.hold = map_host(h_, bytes.data, bytes.size);
			if (!bytes.hold) { failed = true; log("[elf] a video is not there: %s", plain.c_str()); return false; }
		}
		const size_t dot = plain.rfind('.');
		v = av_video::open(bytes, dot == std::string::npos ? "" : plain.substr(dot + 1), true, 0, 0, see_through());
		if (!v) { failed = true; log("[elf] no decoder for %s", plain.c_str()); return false; }
		if (want_w > 0) v->want(want_w, want_h);
		static std::atomic<int> told { 0 };
		if (told++ < 40) log("[elf] video %s, as %s", plain.c_str(), format.c_str());
		return true;
	}

	// from the file's first frame again
	void restart()
	{
		if (next_pass) {   // the decoder went on by itself: its first frame is here
			next_pass = false;
			while (ahead.size() > 1) ahead.pop_front();
		} else if (!at_start || ended) {
			v.reset();
			ahead.clear();
		}
		due.clear();
		at_start = true;
		ended = false;
		clock0 = 0;
		n = 0;
		still = got();
	}

	// one more frame from the decoder into `ahead`; false: none within wait_ms, or the pass is over
	bool more(int wait_ms)
	{
		if (next_pass || ended || !open()) return false;
		std::shared_ptr<const av_bitmap> f;
		bool start = false;
		std::string why;
		const int r = v->next(f, start, why, wait_ms);
		if (r < 0) { if (!why.empty()) log("[elf] video %s: %s", uri.c_str(), why.c_str()); failed = ahead.empty() && n == 0; next_pass = false; ended = true; return false; }
		if (r == 0) return false;
		if (v->fps() > 0) fps = v->fps();
		if (!w) { v->size(w, h); if (w <= 0) { w = f->own_w ? f->own_w : f->w; h = f->own_h ? f->own_h : f->h; } }
		if (start && !(at_start && n == 0 && ahead.empty())) next_pass = true;
		ahead.push_back({ f, start ? 0.0 : f->at });
		return !next_pass;
	}

	// frames whose time has come, the last two of them
	void run(uint64_t now)
	{
		if (state != st_playing) return;
		for (;;) {
			if (ahead.empty() && !more(0)) break;
			if (next_pass && ahead.size() == 1) break;   // only the next pass's first one is left
			const double at = double(n) / fps;
			if (!clock0) clock0 = now;
			if (double(now - clock0) / 1e9 + 0.0005 < at) break;
			due.push_back(ahead.front());
			ahead.pop_front();
			at_start = false;
			n++;
			if (due.size() > 2) due.pop_front();
		}
	}
	bool over(uint64_t now) const
	{
		return (ended || (next_pass && ahead.size() == 1)) && due.empty() && (!clock0 || double(now - clock0) / 1e9 >= double(n) / fps);
	}

	// the program's pull: a frame that is due, or within wait_ns; nullptr: none, or the pass is over
	sample *pull(uint64_t wait_ns)
	{
		const uint64_t until = now_ns_monotonic() + wait_ns;
		for (;;) {
			{
				std::lock_guard<std::recursive_mutex> l(mu);
				const uint64_t now = now_ns_monotonic();
				run(now);
				if (!due.empty()) {
					still = due.front();
					due.pop_front();
					return make(still.f);
				}
				if (failed || state < st_paused || over(now)) return nullptr;
			}
			if (now_ns_monotonic() >= until) return nullptr;
			Sleep(1);
			cancel_point();
		}
	}
	// the frame it stands at while it is paused
	sample *preroll(uint64_t wait_ns)
	{
		const uint64_t until = now_ns_monotonic() + wait_ns;
		for (;;) {
			{
				std::lock_guard<std::recursive_mutex> l(mu);
				if (ahead.empty()) more(0);
				if (at_start && !ahead.empty() && !next_pass) return make(ahead.front().f);
				if (still.f) return make(still.f);
				if (failed || state < st_paused) return nullptr;
			}
			if (now_ns_monotonic() >= until) return nullptr;
			Sleep(1);
			cancel_point();
		}
	}
	sample *make(const std::shared_ptr<const av_bitmap> &f)
	{
		auto *s = new sample;
		s->frame = balanced(f);
		s->from = shared_from_this();
		s->w = w;
		s->h = h;
		auto *c = new caps;
		c->media = "video/x-raw";
		c->format = format;
		c->w = w;
		c->h = h;
		c->fps = fps;
		s->c = c;
		std::lock_guard<std::mutex> l(g_samples_mu);
		g_samples[s->stands_for] = s;
		return s;
	}
	void set(int to)
	{
		std::lock_guard<std::recursive_mutex> l(mu);
		const uint64_t now = now_ns_monotonic();
		if (to == state) return;
		if (to == st_paused) { paused_at = now; open(); }
		if (to == st_playing) {
			if (state < st_paused) open();
			else if (clock0 && paused_at) clock0 += now - paused_at;
			paused_at = 0;
		}
		if (to <= st_ready) {
			v.reset();
			ahead.clear();
			due.clear();
			still = got();
			next_pass = ended = false;
			at_start = true;
			clock0 = 0;
			n = 0;
		}
		state = to;
	}
	void seek0() { std::lock_guard<std::recursive_mutex> l(mu); restart(); if (state == st_paused) paused_at = 0; }
};

// The program's `gst` pointers of these kinds are told apart by where they were made
std::mutex g_kinds_mu;
std::unordered_map<const void *, int> g_kinds;   // 1 caps, 2 sample
template<class T> T *known(T *p, int kind) { std::lock_guard<std::mutex> l(g_kinds_mu); g_kinds[p] = kind; return p; }

// (players outlive their pipeline while a texture has their frame)
std::unordered_map<gobject *, std::shared_ptr<player>> g_players;
std::mutex g_players_mu;
std::shared_ptr<player> player_of(gobject *o)
{
	gobject *p = o && o->in ? o->in : o;
	std::lock_guard<std::mutex> l(g_players_mu);
	auto it = g_players.find(p);
	return it == g_players.end() ? nullptr : it->second;
}

gobject *make_object(const char *factory, const char *name)
{
	auto *o = new gobject;
	o->factory = factory ? factory : "";
	o->name = _strdup(name ? name : o->factory.c_str());
	return o;
}

int init_check(int *, char ***, void **err) { if (err) *err = nullptr; return 1; }
char *version_string() { return _strdup("GStreamer (VPMU's)"); }
void *factory_make(const char *factory, const char *name) { return make_object(factory, name); }
void *pipeline_new(const char *name)
{
	gobject *o = make_object("pipeline", name);
	std::lock_guard<std::mutex> l(g_players_mu);
	g_players[o] = std::make_shared<player>();
	return o;
}
int bin_add(gobject *bin, gobject *e)
{
	e->in = bin;
	auto p = player_of(bin);
	if (!p) return 0;
	std::lock_guard<std::recursive_mutex> l(p->mu);
	if (auto it = e->text.find("uri"); it != e->text.end()) p->uri = it->second;
	if (auto it = e->text.find("caps"); it != e->text.end()) p->format = it->second;
	return 1;
}

void object_set(gobject *o, const char *name, sysv_va *va)
{
	for (const char *k = name; k; k = reinterpret_cast<const char *>(va_u64(va))) {
		const std::string key = k;
		std::string value;
		if (key == "uri") {
			const char *s = reinterpret_cast<const char *>(va_u64(va));
			value = s ? s : "";
		} else if (key == "caps") {
			const caps *c = reinterpret_cast<const caps *>(va_u64(va));
			value = c ? c->format : "";
		} else if (key == "saturation" || key == "contrast" || key == "brightness" || key == "hue") {
			const double d = va_f64(va);
			value = std::to_string(d);
			if (auto p = player_of(o)) {
				std::lock_guard<std::recursive_mutex> l(p->mu);
				(key == "saturation" ? p->saturation : key == "contrast" ? p->contrast : key == "brightness" ? p->brightness : p->hue) = d;
			}
		} else value = std::to_string(va_u64(va));
		o->text[key] = value;
		static std::mutex mu;
		static std::map<std::string, int> told;
		{
			std::lock_guard<std::mutex> l(mu);
			if (!told[o->factory + "." + key]++) log("[elf] GStreamer (ours): %s's %s = %s", o->factory.c_str(), k, value.c_str());
		}
		if (o->in && (key == "uri" || key == "caps"))
			if (auto p = player_of(o)) { std::lock_guard<std::recursive_mutex> l(p->mu); (key == "uri" ? p->uri : p->format) = value; }
	}
}
uint64_t signal_connect(void *, const char *, const void *, void *, const void *, int) { static std::atomic<uint64_t> id { 0 }; return ++id; }
int element_link(void *, void *) { return 1; }
void *static_pad(gobject *e, const char *name) { gobject *o = make_object("pad", name); o->in = e; return o; }
int pad_link(void *, void *) { return 0; }
void *pad_caps(gobject *, void *) { auto *c = new caps; c->media = "video/x-raw"; return known(c, 1); }

int set_state(gobject *o, int to)
{
	if (auto p = player_of(o)) p->set(to);
	return 1;   // GST_STATE_CHANGE_SUCCESS
}
int get_state(gobject *o, int *state, int *pending, uint64_t)
{
	auto p = player_of(o);
	if (state) *state = p ? p->state : int(st_null);
	if (pending) *pending = 0;
	return p && p->failed ? 0 : 1;
}
int seek_simple(gobject *o, int, int, int64_t to)
{
	auto p = player_of(o);
	if (!p) return 0;
	static std::atomic<int> told { 0 };
	if (to && told++ < 5) log("[elf] a video is sought to %lld ns: to its start instead", (long long)to);
	p->seek0();
	return 1;
}

void *pull_sample(gobject *sink, uint64_t wait) { auto p = player_of(sink); sample *s = p ? p->pull(wait) : nullptr; return s ? known(s, 2) : nullptr; }
void *pull_preroll(gobject *sink, uint64_t wait) { auto p = player_of(sink); sample *s = p ? p->preroll(wait) : nullptr; return s ? known(s, 2) : nullptr; }
int is_eos(gobject *sink)
{
	auto p = player_of(sink);
	if (!p) return 1;
	std::lock_guard<std::recursive_mutex> l(p->mu);
	return p->failed || p->state < st_paused || p->over(now_ns_monotonic());
}
void sink_set(void *, int) {}
int sink_get(void *) { return 1; }

// GObject's casts of the program's own pointers, and the types they name: any type fits
uint64_t type_of_any() { return k_g_type_string; }
void *instance_cast(void *o, uint64_t) { return o; }
// a whole pipeline from a line of text (a video laid over another one, its key colour see-through): not done, the program goes on without it
void *parse_launch(const char *line, void **error)
{
	static std::atomic<int> told { 0 };
	if (told++ < 10) log("[elf] a video made of two is not done here: %s", line ? line : "");
	if (error) *error = nullptr;
	return nullptr;
}
void *bin_by_name(void *, const char *) { return nullptr; }
void printerr(const char *text, sysv_va *) { log("[elf] the program says: %s", text ? text : ""); }

void *caps_new(const char *media, const char *field, sysv_va *va)
{
	auto *c = new caps;
	c->media = media ? media : "";
	for (const char *k = field; k; k = reinterpret_cast<const char *>(va_u64(va))) {
		const uint64_t type = va_u64(va);
		const uint64_t v = va_u64(va);
		if (type == k_g_type_string && !strcmp(k, "format")) c->format = reinterpret_cast<const char *>(v);
		else if (type == k_g_type_int && !strcmp(k, "width")) c->w = int(v);
		else if (type == k_g_type_int && !strcmp(k, "height")) c->h = int(v);
		else if (type != k_g_type_string && type != k_g_type_int) { log("[elf] GStreamer (ours): caps' %s of type %llu", k, (unsigned long long)type); break; }
	}
	return known(c, 1);
}
char *caps_to_string(const caps *c)
{
	return _strdup((c->media + ", format=(string)" + c->format + ", width=(int)" + std::to_string(c->w) + ", height=(int)" + std::to_string(c->h)).c_str());
}
const void *caps_structure(const caps *c, int) { return c; }
const char *structure_name(const caps *c) { return c->media.c_str(); }
int has_prefix(const char *s, const char *p) { return s && p && !strncmp(s, p, strlen(p)); }

void *sample_caps(const sample *s) { return s->c; }
void *sample_buffer(sample *s) { return s; }
uint32_t buffer_flags(const void *) { return 0; }
int buffer_map(sample *s, uint8_t *info, int)
{
	memset(info, 0, 32);
	const void *p = s->stands_for;
	const uint64_t size = s->c->format == "I420" ? uint64_t(s->w) * uint64_t(s->h) * 3 / 2 : uint64_t(s->w) * uint64_t(s->h) * 4;
	memcpy(info + 16, &p, 8);
	memcpy(info + 24, &size, 8);
	return 1;
}
void buffer_unmap(void *, void *) {}
int video_info(uint8_t *info, const caps *c)
{
	const int w4 = (c->w + 3) & ~3, h2 = (c->h + 1) & ~1, c4 = (w4 / 2 + 3) & ~3;
	memcpy(info + 16, &c->w, 4);
	memcpy(info + 20, &c->h, 4);
	uint64_t offset[4] = {};
	int stride[4] = {};
	if (c->format == "I420" || c->format == "YV12") {
		stride[0] = w4;
		stride[1] = stride[2] = c4;
		offset[1] = uint64_t(w4) * uint64_t(h2);
		offset[2] = offset[1] + uint64_t(c4) * uint64_t(h2 / 2);
	} else stride[0] = c->w * 4;
	const int32_t ratios[4] = { 1, 1, int32_t(std::lround((c->fps > 0 ? c->fps : 30) * 1000)), 1000 };   // pixels' shape, frames a second
	memcpy(info + 56, ratios, sizeof ratios);
	memcpy(info + 72, offset, sizeof offset);
	memcpy(info + 104, stride, sizeof stride);
	return 1;
}

void mini_unref(void *p)
{
	int kind = 0;
	{
		std::lock_guard<std::mutex> l(g_kinds_mu);
		auto it = g_kinds.find(p);
		if (it == g_kinds.end()) return;
		kind = it->second;
		g_kinds.erase(it);
	}
	if (kind == 1) { delete static_cast<caps *>(p); return; }
	auto *s = static_cast<sample *>(p);
	{
		std::lock_guard<std::mutex> l(g_samples_mu);
		g_samples.erase(s->stands_for);
	}
	delete s->c;
	delete s;
}
void object_unref(gobject *o)
{
	if (!o) return;
	if (o->factory == "pad") { free(o->name); delete o; return; }
	if (o->factory != "pipeline") return;   // (an element is its pipeline's; the program may look at it again)
	std::shared_ptr<player> p;
	{
		std::lock_guard<std::mutex> l(g_players_mu);
		auto it = g_players.find(o);
		if (it == g_players.end()) return;
		p = std::move(it->second);
		g_players.erase(it);
	}
	p->set(st_null);
}

} // namespace

std::string av_videos_held()
{
	std::vector<std::shared_ptr<player>> all;
	{
		std::lock_guard<std::mutex> l(g_players_mu);
		for (auto &[o, p] : g_players) all.push_back(p);
	}
	size_t frames = 0, samples = 0;
	for (auto &p : all) {
		std::lock_guard<std::recursive_mutex> l(p->mu);
		frames += p->ahead.size() + p->due.size() + (p->still.f != nullptr);
	}
	std::lock_guard<std::mutex> l(g_samples_mu);
	samples = g_samples.size();
	return std::to_string(all.size()) + " videos, " + std::to_string(frames) + " frames of theirs kept, " + std::to_string(samples) + " more with the program";
}

bool av_frame_at(const void *pixels, std::shared_ptr<const av_bitmap> &frame, std::shared_ptr<av_shown> &from)
{
	std::lock_guard<std::mutex> l(g_samples_mu);
	auto it = g_samples.find(pixels);
	if (it == g_samples.end()) return false;
	frame = it->second->frame;
	from = it->second->from;
	return true;
}

void register_av_video()
{
#define S(n, f, sig) { n, reinterpret_cast<void *>(&f), sig }
	static const fn_entry gst[] = {
		S("gst_init_check", init_check, "i:ppp"),
		S("gst_version_string", version_string, "p:"),
		S("gst_element_factory_make", factory_make, "p:pp"),
		S("gst_pipeline_new", pipeline_new, "p:p"),
		S("gst_bin_add", bin_add, "i:pp"),
		S("gst_bin_get_type", type_of_any, "i:"),
		S("gst_bin_get_by_name", bin_by_name, "p:pp"),
		S("gst_parse_launch", parse_launch, "p:pp"),
		S("gst_element_link", element_link, "i:pp"),
		S("gst_element_get_static_pad", static_pad, "p:pp"),
		S("gst_pad_link", pad_link, "i:pp"),
		S("gst_pad_query_caps", pad_caps, "p:pp"),
		S("gst_element_set_state", set_state, "i:pi"),
		S("gst_element_get_state", get_state, "i:pppi"),
		S("gst_element_seek_simple", seek_simple, "i:piii"),
		S("gst_caps_new_simple", caps_new, "p:pp."),
		S("gst_caps_to_string", caps_to_string, "p:p"),
		S("gst_caps_get_structure", caps_structure, "p:pi"),
		S("gst_structure_get_name", structure_name, "p:p"),
		S("gst_sample_get_caps", sample_caps, "p:p"),
		S("gst_sample_get_buffer", sample_buffer, "p:p"),
		S("gst_buffer_get_flags", buffer_flags, "i:p"),
		S("gst_buffer_map", buffer_map, "i:ppi"),
		S("gst_buffer_unmap", buffer_unmap, "v:pp"),
		S("gst_mini_object_unref", mini_unref, "v:p"),
		S("gst_object_unref", object_unref, "v:p"),
	};
	static const fn_entry app[] = {
		S("gst_app_sink_try_pull_sample", pull_sample, "p:pi"),
		S("gst_app_sink_try_pull_preroll", pull_preroll, "p:pi"),
		S("gst_app_sink_is_eos", is_eos, "i:p"),
		S("gst_app_sink_set_max_buffers", sink_set, "v:pi"),
		S("gst_app_sink_set_drop", sink_set, "v:pi"),
	};
	static const fn_entry base[] = { S("gst_base_sink_set_sync", sink_set, "v:pi"), S("gst_base_sink_get_sync", sink_get, "i:p"), S("gst_base_sink_get_type", type_of_any, "i:") };
	static const fn_entry video[] = { S("gst_video_info_from_caps", video_info, "i:pp") };
	static const fn_entry gobj[] = { S("g_object_set", object_set, "v:pp."), S("g_signal_connect_data", signal_connect, "i:pppppi"), S("g_type_check_instance_cast", instance_cast, "p:pi") };
	static const fn_entry glib[] = { S("g_str_has_prefix", has_prefix, "i:pp"), S("g_printerr", printerr, "v:p.") };
#undef S
	provide("libgstreamer-1.0.so.0", gst, sizeof gst / sizeof gst[0]);
	provide("libgstapp-1.0.so.0", app, sizeof app / sizeof app[0]);
	provide("libgstbase-1.0.so.0", base, sizeof base / sizeof base[0]);
	provide("libgstvideo-1.0.so.0", video, sizeof video / sizeof video[0]);
	provide("libgobject-2.0.so.0", gobj, sizeof gobj / sizeof gobj[0]);
	provide("libglib-2.0.so.0", glib, sizeof glib / sizeof glib[0]);
}

} // namespace elf_host
