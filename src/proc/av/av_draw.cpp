// license:BSD-3-Clause

#include "av_draw.h"
#include "av_files.h"
#include "av_scene.h"
#include "av_video.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <list>
#include <map>
#include <set>
#include <unordered_map>

#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4244 4245 4456 4457 4701 4702 4100 4505 4127 4996)
#endif
#include "../../../ext/stb/stb_image.h"   // stb_image 2.30, public domain (or MIT): Sean Barrett's
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "../../../ext/imgui/imstb_truetype.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace vpmu_proc {

namespace {

double now_s()
{
	return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string lower_trim(const std::string &s)
{
	size_t a = 0, b = s.size();
	while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) a++;
	while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) b--;
	std::string out = s.substr(a, b - a);
	for (char &c : out) c = char(std::tolower(static_cast<unsigned char>(c)));
	return out;
}

// a value as the game's text shows it (as Python's str())
std::string text_of(const json &v)
{
	if (v.is_string()) return v.get<std::string>();
	if (v.is_null()) return std::string();
	if (v.is_number_integer()) return std::to_string(v.get<long long>());
	if (v.is_number()) {
		const double d = v.get<double>();
		char b[40];
		if (d == std::floor(d) && std::fabs(d) < 1e15) snprintf(b, sizeof b, "%.1f", d);
		else snprintf(b, sizeof b, "%.12g", d);
		return b;
	}
	if (v.is_boolean()) return v.get<bool>() ? "True" : "False";
	return v.dump();
}

// a size or place: a number, or "NN%" of ref
double dim(const json &v, double ref, double def)
{
	if (v.is_null()) return def;
	if (v.is_number()) return v.get<double>();
	if (v.is_boolean()) return v.get<bool>() ? 1.0 : 0.0;
	if (v.is_string()) {
		std::string s = lower_trim(v.get<std::string>());
		const bool pct = !s.empty() && s.back() == '%';
		if (pct) s.pop_back();
		const char *start = s.c_str();
		char *end = nullptr;
		const double d = strtod(start, &end);
		if (end == start) return def;
		while (*end == ' ') end++;
		if (*end) return def;
		return pct ? ref * d / 100.0 : d;
	}
	return def;
}

struct rgba {
	int r = 0, g = 0, b = 0, a = 255;
};

// [r, g, b(, a)] or "RRGGBB(AA)"
bool color(const json &v, rgba &out)
{
	if (v.is_array()) {
		int c[4] = { 0, 0, 0, 255 };
		size_t n = 0;
		for (const json &x : v) {
			if (n >= 4) break;
			c[n++] = int(std::max(0.0, std::min(255.0, std::round(av_scene::to_num(x, 0)))));
		}
		out = rgba { c[0], c[1], c[2], n >= 4 ? c[3] : 255 };
		return true;
	}
	if (v.is_string()) {
		std::string s = v.get<std::string>();
		while (!s.empty() && (s[0] == ' ' || s[0] == '#')) s.erase(0, 1);
		while (!s.empty() && s.back() == ' ') s.pop_back();
		if (s.size() != 6 && s.size() != 8) return false;
		int c[4] = { 0, 0, 0, 255 };
		for (size_t i = 0; i < s.size(); i += 2) {
			char *end = nullptr;
			const std::string pair = s.substr(i, 2);
			c[i / 2] = int(strtol(pair.c_str(), &end, 16));
			if (!end || *end) return false;
		}
		out = rgba { c[0], c[1], c[2], c[3] };
		return true;
	}
	return false;
}

// halign / valign: the object's left (top) in its parent; "NN%": halign puts its centre there, valign its top
double align(const json &a, double pw, double w, bool vertical)
{
	if (!a.is_string()) return 0.0;
	std::string t = lower_trim(a.get<std::string>());
	if (!t.empty() && t.back() == '%') {
		t.pop_back();
		char *end = nullptr;
		const double d = strtod(t.c_str(), &end);
		if (end == t.c_str()) return 0.0;
		return pw * d / 100.0 - (vertical ? 0.0 : w / 2.0);
	}
	if (t == "center" || t == "middle" || t == "centre") return (pw - w) / 2.0;
	if (t == "right" || t == "bottom") return pw - w;
	return 0.0;
}

double justify(const json &j, double box, double size)
{
	const std::string t = j.is_string() ? lower_trim(j.get<std::string>()) : std::string();
	if (t == "center" || t == "middle" || t == "centre") return (box - size) / 2.0;
	if (t == "right" || t == "bottom") return box - size;
	return 0.0;
}

// UTF-8 -> code points (a stray byte stands for itself)
std::vector<uint32_t> code_points(const std::string &s)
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

inline uint32_t premul(uint32_t r, uint32_t g, uint32_t b, uint32_t a)
{
	return (a << 24) | (((r * a + 127) / 255) << 16) | (((g * a + 127) / 255) << 8) | ((b * a + 127) / 255);
}

// a premultiplied source over the opaque screen, the source weighed k/255
inline uint32_t over(uint32_t d, uint32_t s, uint32_t k)
{
	if (k != 255) {
		const uint32_t rb = (((s & 0x00FF00FFu) * k + 0x00800080u) >> 8) & 0x00FF00FFu;
		const uint32_t ag = (((s >> 8) & 0x00FF00FFu) * k + 0x00800080u) & 0xFF00FF00u;
		s = rb | ag;
	}
	const uint32_t sa = s >> 24;
	if (sa == 0) return d;
	if (sa == 255) return s & 0x00FFFFFFu;
	const uint32_t inv = 255 - sa;
	const uint32_t rb = ((((d & 0x00FF00FFu) * inv + 0x00800080u) >> 8) & 0x00FF00FFu) + (s & 0x00FF00FFu);
	const uint32_t g = ((((d & 0x0000FF00u) * inv + 0x00008000u) >> 8) & 0x0000FF00u) + (s & 0x0000FF00u);
	return (rb & 0x00FF00FFu) | (g & 0x0000FF00u);
}

// two premultiplied pixels mixed, t/256 of b
inline uint32_t mix(uint32_t a, uint32_t b, uint32_t t)
{
	const uint32_t rb = ((a & 0x00FF00FFu) * (256 - t) + (b & 0x00FF00FFu) * t) >> 8;
	const uint32_t ag = ((a >> 8) & 0x00FF00FFu) * (256 - t) + ((b >> 8) & 0x00FF00FFu) * t;
	return (rb & 0x00FF00FFu) | (ag & 0xFF00FF00u);
}

#if defined(_M_X64) || defined(__SSE2__)
#define VPMU_AV_SSE2 1
// over() and mix() four and two pixels at a time, their results exactly
inline __m128i over4(__m128i d, __m128i s, __m128i k, bool weigh)
{
	const __m128i zero = _mm_setzero_si128(), half = _mm_set1_epi16(128), rgb = _mm_set1_epi32(0x00FFFFFF);
	if (weigh) {
		const __m128i lo = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(s, zero), k), half), 8);
		const __m128i hi = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(s, zero), k), half), 8);
		s = _mm_packus_epi16(lo, hi);
	}
	const __m128i sa = _mm_srli_epi32(s, 24);
	const __m128i none = _mm_cmpeq_epi32(sa, zero);   // clear: the screen stays
	__m128i inv = _mm_sub_epi32(_mm_set1_epi32(255), sa);
	inv = _mm_or_si128(inv, _mm_slli_epi32(inv, 16));
	const __m128i dl = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(d, zero), _mm_unpacklo_epi32(inv, inv)), half), 8);
	const __m128i dh = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(d, zero), _mm_unpackhi_epi32(inv, inv)), half), 8);
	const __m128i r = _mm_and_si128(_mm_add_epi8(_mm_packus_epi16(dl, dh), s), rgb);
	return _mm_or_si128(_mm_and_si128(none, d), _mm_andnot_si128(none, r));
}
#endif

// n premultiplied pixels over the screen's, weighed k/255
void over_row(uint32_t *d, const uint32_t *s, int n, uint32_t k)
{
	int x = 0;
#ifdef VPMU_AV_SSE2
	const __m128i kk = _mm_set1_epi16(short(k));
	for (; x + 4 <= n; x += 4) {
		const __m128i p = _mm_loadu_si128(reinterpret_cast<const __m128i *>(s + x));
		__m128i *to = reinterpret_cast<__m128i *>(d + x);
		_mm_storeu_si128(to, over4(_mm_loadu_si128(to), p, kk, k != 255));
	}
#endif
	for (; x < n; x++) d[x] = over(d[x], s[x], k);
}

// n pixels between two rows of a picture, each at its column u[x] (and the next), weights wu[x] and wv of 256
void mix_row(uint32_t *out, const uint32_t *top, const uint32_t *bottom, const int *u, const uint32_t *wu, uint32_t wv, int n)
{
	int x = 0;
#ifdef VPMU_AV_SSE2
	const __m128i zero = _mm_setzero_si128(), v1 = _mm_set1_epi16(short(wv)), v0 = _mm_set1_epi16(short(256 - wv));
	for (; x < n; x++) {
		const __m128i t = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(top + u[x])), b = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(bottom + u[x]));
		const __m128i w1 = _mm_set1_epi16(short(wu[x])), w0 = _mm_set1_epi16(short(256 - wu[x]));
		// the two left pixels, the two right: across first, then down, cut off after each as mix() does
		const __m128i l = _mm_unpacklo_epi8(_mm_unpacklo_epi32(t, b), zero), r = _mm_unpackhi_epi8(_mm_unpacklo_epi32(t, b), zero);
		const __m128i h = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(l, w0), _mm_mullo_epi16(r, w1)), 8);
		const __m128i p = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(h, v0), _mm_mullo_epi16(_mm_unpackhi_epi64(h, h), v1)), 8);
		out[x] = uint32_t(_mm_cvtsi128_si32(_mm_packus_epi16(p, zero)));
	}
#endif
	for (; x < n; x++) {
		const uint32_t *a = top + u[x], *b = bottom + u[x];
		out[x] = mix(mix(a[0], a[1], wu[x]), mix(b[0], b[1], wu[x]), wv);
	}
}

// a picture scaled for the screen, kept while it is shown there at the same size
struct scaled_t {
	std::shared_ptr<const av_bitmap> src;
	int sx = 0, sy = 0, sw = 0, sh = 0, dw = 0, dh = 0, flip = 0;
	std::vector<uint32_t> px;   // empty: this size was drawn once, and is kept when it comes again
};

// a thing to draw: a rectangle in a colour (no bm), or a picture
struct op_t {
	std::shared_ptr<const av_bitmap> bm;
	double X = 0, Y = 0, w = 0, h = 0, alpha = 0, angle = 0;
	rgba c {};
	int flip = 0, sx = 0, sy = 0, sw = 0, sh = 0;
	std::shared_ptr<scaled_t> kept;

	bool same(const op_t &o) const
	{
		return bm == o.bm && X == o.X && Y == o.Y && w == o.w && h == o.h && alpha == o.alpha && angle == o.angle && c.r == o.c.r && c.g == o.c.g
			&& c.b == o.c.b && c.a == o.c.a && flip == o.flip && sx == o.sx && sy == o.sy && sw == o.sw && sh == o.sh;
	}
};

// the frame a child is drawn in: its parent's top-left on the screen, the scale so far, the parent's own size
struct frame_t {
	double ox, oy, s, pw, ph;
};

// what the drawing keeps for an object
struct obj_rt : av_media {
	uint64_t start_tick = 0, last_tick = 0;   // a picture's or a text's first frame, and the one it was drawn in last
	bool started = false;
	uint64_t drawn = 0;                   // the drawing it was in last: in the others something above hides it
	// a video's
	std::unique_ptr<av_video> dec;
	std::shared_ptr<const av_bitmap> frame;
	av_callbacks cbs;
	long long shown = -1, in_pass = -1;   // frames taken: in all (the clock's), in this pass (the callbacks')
	std::vector<int> due;                 // frames taken whose callbacks wait for the scene's next step (-1: the end)
	bool ended = false, loop = false, on_gpu = false;
	double t0 = 0, pause_t = -1;
	bool waits = false;                   // at a pass's end since it was hidden so: the next one starts when it shows again
	int want_w = 0, want_h = 0, want_n = 0;   // the size it was drawn at last, and for how many frames
	// its picture as scaled for the screen (a text's shadow: the second)
	std::shared_ptr<scaled_t> kept[2];
};

struct glyph {
	std::vector<uint8_t> a;
	int w = 0, h = 0, xoff = 0, yoff = 0;
	float adv = 0;
};

struct font_t {
	av_blob data;
	stbtt_fontinfo info {};
	bool ok = false;
	std::unordered_map<uint64_t, glyph> glyphs;   // (size << 32) | glyph index
};

struct text_ent {
	av_bitmap bm;
	int fa = 255;   // the fill's alpha, which the whole text is drawn with (as the maker's display; not hollow text)
};

struct sheet_t {
	std::shared_ptr<av_bitmap> atlas;
	int cell = 0;
	std::vector<int> widths;
};

} // namespace

struct av_draw::impl {
	av_scene &sc;
	av_files &files;
	uint32_t *dst = nullptr;
	int W = 0, H = 0;
	double now = 0;

	// pictures, the most recently used last
	struct img_ent {
		std::shared_ptr<av_bitmap> bm;
		std::list<std::string>::iterator at;
	};
	std::unordered_map<std::string, img_ent> images;
	std::list<std::string> image_lru;
	size_t image_bytes = 0, image_budget = size_t(640) << 20;
	uint64_t images_loaded = 0, images_failed = 0;
	std::map<std::string, std::vector<std::string>> patterns;
	std::map<std::string, std::shared_ptr<sheet_t>> sheets;
	std::map<std::string, std::unique_ptr<font_t>> fonts;
	std::unordered_map<std::string, std::shared_ptr<text_ent>> texts;
	std::list<std::string> text_lru;
	std::set<av_obj *> playing;   // the videos shown (its own frames go on also when something above hides one)
	uint64_t draws = 0, draw_tick = 0, prev_tick = 0;   // the drawings, and the scene's frame in this one and in the one before
	uint64_t texts_made = 0, videos_started = 0, video_frames = 0, video_frames_seethrough = 0, video_frames_gpu = 0;
	uint64_t drawn = 0, unchanged = 0;
	std::vector<op_t> ops, last_ops;   // this frame's things to draw, and those of the one on the screen
	const uint32_t *last_dst = nullptr;
	int last_W = 0, last_H = 0;

	const bool v171;

	impl(av_scene &s, av_files &f, bool a) : sc(s), files(f), v171(a) {}

	obj_rt &rt(av_obj *o)
	{
		if (!o->media) o->media.reset(new obj_rt);
		return *static_cast<obj_rt *>(o->media.get());
	}

	uint64_t since(const obj_rt &r, uint64_t def) const { return sc.tick_count() - std::min(sc.tick_count(), r.started ? r.start_tick : def); }

	// ------------------------------------------------------------ pictures
	std::shared_ptr<av_bitmap> decode(const std::string &rel)
	{
		const av_blob b = files.get("screen/" + rel);
		if (!b || b.size > 0x7fffffff) return nullptr;
		int w = 0, h = 0, n = 0;
		unsigned char *p = stbi_load_from_memory(b.data, int(b.size), &w, &h, &n, 4);
		if (!p) return nullptr;
		auto bm = std::make_shared<av_bitmap>();
		bm->w = w;
		bm->h = h;
		bm->px.resize(size_t(w) * size_t(h));
		bool opaque = true;
		for (size_t i = 0; i < bm->px.size(); i++) {
			const unsigned char *q = p + i * 4;
			bm->px[i] = premul(q[0], q[1], q[2], q[3]);
			opaque = opaque && q[3] == 255;
		}
		bm->opaque = opaque;
		stbi_image_free(p);
		return bm;
	}

	std::shared_ptr<av_bitmap> image(const std::string &rel)
	{
		auto it = images.find(rel);
		if (it != images.end()) {
			image_lru.splice(image_lru.end(), image_lru, it->second.at);
			return it->second.bm;
		}
		std::shared_ptr<av_bitmap> bm = decode(rel);
		if (!bm) {
			images_failed++;
			sc.warn_once("img:" + rel, "display: image not loadable: " + rel);
		} else images_loaded++;
		image_lru.push_back(rel);
		images[rel] = img_ent { bm, std::prev(image_lru.end()) };
		image_bytes += bm ? bm->px.size() * 4 : 0;
		while (image_bytes > image_budget && image_lru.size() > 1) {
			auto old = images.find(image_lru.front());
			if (old != images.end()) {
				image_bytes -= old->second.bm ? old->second.bm->px.size() * 4 : 0;
				images.erase(old);
			}
			image_lru.pop_front();
		}
		return bm;
	}

	// "dir/frame_%03d.png": the frames from 0 while they are there
	const std::vector<std::string> &expand(const std::string &pattern)
	{
		auto it = patterns.find(pattern);
		if (it != patterns.end()) return it->second;
		std::vector<std::string> out;
		const size_t pc = pattern.find('%');
		size_t d = pc + 1;
		while (d < pattern.size() && std::isdigit(static_cast<unsigned char>(pattern[d]))) d++;
		if (pc != std::string::npos && d < pattern.size() && pattern[d] == 'd') {
			const std::string spec = pattern.substr(pc, d + 1 - pc);
			for (int i = 0; i < 5000; i++) {
				char num[32];
				snprintf(num, sizeof num, spec.c_str(), i);
				const std::string rel = pattern.substr(0, pc) + num + pattern.substr(d + 1);
				if (!files.exists("screen/" + rel)) break;
				out.push_back(rel);
			}
		}
		if (out.empty()) sc.warn_once("pat:" + pattern, "display: image sequence pattern matched nothing: " + pattern);
		return patterns.emplace(pattern, out).first->second;
	}

	std::shared_ptr<av_bitmap> image_current(av_obj *o)
	{
		json paths = sc.get(o, "pathnames");
		if (paths.is_string()) paths = json::array({ paths });
		if (!paths.is_array() || paths.empty()) {
			const json p = sc.get(o, "pathname");
			paths = p.is_array() ? p : (p.is_string() && !p.get<std::string>().empty() ? json::array({ p }) : json::array());
		}
		std::vector<std::string> list;
		for (const json &p : paths) {
			if (p.is_string()) list.push_back(sc.subst(p.get<std::string>()));
			else if (p.is_array() && !p.empty() && p[0].is_string()) list.push_back(sc.subst(p[0].get<std::string>()));
			else list.push_back(std::string());
		}
		if (list.size() == 1 && list[0].find('%') != std::string::npos) list = expand(list[0]);
		if (list.empty()) return nullptr;
		long long i = 0;
		auto fi = o->attrs.find("frameIndex");
		if (fi != o->attrs.end() && !fi->is_null()) {
			i = (long long)dim(sc.subst(*fi), 0, 0);
		} else {
			std::vector<long long> seq;
			const json fs = sc.get(o, "frameSequence");
			if (fs.is_array()) for (const json &x : fs) seq.push_back((long long)av_scene::to_num(x, 0));
			if (seq.empty()) for (size_t k = 0; k < list.size(); k++) seq.push_back((long long)k);
			const uint64_t fpi = uint64_t(std::max<long long>(1, (long long)sc.num(o, "framesPerImage", 1)));
			const long long n = (long long)(since(rt(o), sc.tick_count()) / fpi);
			if (sc.flag(o, "loop", true)) i = seq[size_t(n % (long long)seq.size())];
			else {
				if (n >= (long long)seq.size() && !sc.flag(o, "holdLastFrame", true)) return nullptr;
				i = seq[size_t(std::min<long long>(n, (long long)seq.size() - 1))];
			}
		}
		i = std::max<long long>(0, std::min<long long>(i, (long long)list.size() - 1));
		return list[size_t(i)].empty() ? nullptr : image(list[size_t(i)]);
	}

	// ------------------------------------------------------------ fonts and text
	font_t *font_file(const std::string &rel)
	{
		auto it = fonts.find(rel);
		if (it != fonts.end()) return it->second->ok ? it->second.get() : nullptr;
		std::unique_ptr<font_t> f(new font_t);
		f->data = files.get("screen/" + rel);
		if (f->data && f->data.size < 0x7fffffff) {
			const int off = stbtt_GetFontOffsetForIndex(f->data.data, 0);
			f->ok = off >= 0 && stbtt_InitFont(&f->info, f->data.data, off) != 0;
		}
		if (!f->ok) sc.warn_once("font:" + rel, "display: font not loadable: " + rel);
		font_t *out = f->ok ? f.get() : nullptr;
		fonts.emplace(rel, std::move(f));
		return out;
	}

	const av_obj *font_obj(const std::string &id)
	{
		const av_obj *f = sc.font(id);
		return f ? f : sc.font("default_font");
	}

	const glyph &glyph_of(font_t *f, int size, int index)
	{
		const uint64_t key = (uint64_t(uint32_t(size)) << 32) | uint32_t(index);
		auto it = f->glyphs.find(key);
		if (it != f->glyphs.end()) return it->second;
		glyph g;
		const float scale = stbtt_ScaleForMappingEmToPixels(&f->info, float(size));
		int adv = 0, lsb = 0;
		stbtt_GetGlyphHMetrics(&f->info, index, &adv, &lsb);
		g.adv = adv * scale;
		int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
		stbtt_GetGlyphBitmapBox(&f->info, index, scale, scale, &x0, &y0, &x1, &y1);
		if (x1 > x0 && y1 > y0) {
			g.w = x1 - x0;
			g.h = y1 - y0;
			g.xoff = x0;
			g.yoff = y0;
			g.a.resize(size_t(g.w) * size_t(g.h));
			stbtt_MakeGlyphBitmap(&f->info, g.a.data(), g.w, g.h, g.w, scale, scale, index);
		}
		return f->glyphs.emplace(key, std::move(g)).first->second;
	}

	// the text's coverage, a byte a pixel: lines of the font's height, each from the left (as the maker's display
	// program 1.1.3 has them); line_align 1: each centred on the widest, 2: each to its right (SDL_ttf's wrapped
	// alignment, which the maker's 1.7.1 sets)
	bool text_mask(font_t *f, int size, const std::string &txt, std::vector<uint8_t> &mask, int &w, int &h, int line_align = 0)
	{
		const float scale = stbtt_ScaleForMappingEmToPixels(&f->info, float(size));
		int asc = 0, desc = 0, gap = 0;
		stbtt_GetFontVMetrics(&f->info, &asc, &desc, &gap);
		const int ascent = int(std::ceil(asc * scale)), height = int(std::ceil((asc - desc) * scale));
		const int skip = int(std::ceil((asc - desc + gap) * scale));
		// a line ends at \n, and at \r as SDL_ttf's wrapped text (the maker's display) has it: Galactic Tank Force's
		// "Shoot Flashing Lane\ror Mission Start" is two lines; \r\n is one break
		std::vector<std::vector<uint32_t>> lines(1);
		const auto cps = code_points(txt);
		for (size_t i = 0; i < cps.size(); i++) {
			const uint32_t cp = cps[i];
			if (cp == '\r' && i + 1 < cps.size() && cps[i + 1] == '\n') continue;
			if (cp == '\n' || cp == '\r') lines.emplace_back();
			else lines.back().push_back(cp);
		}
		struct placed {
			const glyph *g;
			int x;
		};
		std::vector<std::vector<placed>> pos(lines.size());
		std::vector<int> width(lines.size(), 0);   // each line's advance
		for (size_t l = 0; l < lines.size(); l++) {
			float pen = 0;
			int prev = 0;
			for (uint32_t cp : lines[l]) {
				const int index = stbtt_FindGlyphIndex(&f->info, int(cp));
				if (prev) pen += stbtt_GetGlyphKernAdvance(&f->info, prev, index) * scale;
				prev = index;
				const glyph &g = glyph_of(f, size, index);
				pos[l].push_back(placed { &g, int(std::floor(pen + 0.5f)) });
				pen += g.adv;
			}
			width[l] = int(std::ceil(pen));
		}
		const int widest = width.empty() ? 0 : *std::max_element(width.begin(), width.end());
		int minx = 0, maxx = 0;
		for (size_t l = 0; l < lines.size(); l++) {
			const int dx = line_align == 1 ? (widest - width[l]) / 2 : line_align == 2 ? widest - width[l] : 0;
			for (placed &p : pos[l]) {
				p.x += dx;
				if (p.g->w) {
					minx = std::min(minx, p.x + p.g->xoff);
					maxx = std::max(maxx, p.x + p.g->xoff + p.g->w);
				}
			}
			maxx = std::max(maxx, dx + width[l]);
		}
		w = maxx - minx;
		h = lines.size() > 1 ? skip * int(lines.size() - 1) + height : height;
		if (w <= 0 || h <= 0 || w > 16384 || h > 16384) return false;
		mask.assign(size_t(w) * size_t(h), 0);
		for (size_t l = 0; l < lines.size(); l++) {
			const int base = int(l) * skip + ascent;
			for (const placed &p : pos[l]) {
				const glyph &g = *p.g;
				for (int y = 0; y < g.h; y++) {
					const int ty = base + g.yoff + y;
					if (ty < 0 || ty >= h) continue;
					for (int x = 0; x < g.w; x++) {
						const int tx = p.x + g.xoff + x - minx;
						if (tx < 0 || tx >= w) continue;
						uint8_t &px = mask[size_t(ty) * size_t(w) + size_t(tx)];
						px = uint8_t(std::min(255, px + g.a[size_t(y) * size_t(g.w) + size_t(x)]));
					}
				}
			}
		}
		return true;
	}

	// squared distances along one row or column (Felzenszwalb and Huttenlocher's lower envelope)
	static void edt_pass(std::vector<double> &f, int n, size_t base, size_t step, std::vector<double> &g, std::vector<double> &z, std::vector<int> &v)
	{
		const double inf = 1e20;
		g.resize(size_t(n));
		z.resize(size_t(n) + 1);
		v.resize(size_t(n));
		for (int q = 0; q < n; q++) g[size_t(q)] = f[base + size_t(q) * step];
		int k = -1;
		for (int q = 0; q < n; q++) {
			if (g[size_t(q)] >= inf) continue;
			double s = -inf;
			while (k >= 0) {
				const int p = v[size_t(k)];
				s = ((g[size_t(q)] + double(q) * q) - (g[size_t(p)] + double(p) * p)) / (2.0 * (q - p));
				if (s > z[size_t(k)]) break;
				k--;
			}
			k++;
			v[size_t(k)] = q;
			z[size_t(k)] = k == 0 ? -inf : s;
			z[size_t(k) + 1] = inf;
		}
		if (k < 0) return;   // nothing inside on this line: it stays far
		int j = 0;
		for (int q = 0; q < n; q++) {
			while (z[size_t(j) + 1] < q) j++;
			const int p = v[size_t(j)];
			f[base + size_t(q) * step] = double(q - p) * (q - p) + g[size_t(p)];
		}
	}

	// the outline's coverage: the text grown by r pixels (by exact distance, anti-aliased), r all round it
	static std::vector<uint8_t> outline(const std::vector<uint8_t> &mask, int w, int h, int r)
	{
		const int W2 = w + 2 * r, H2 = h + 2 * r;
		std::vector<double> d(size_t(W2) * size_t(H2), 1e20);
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++)
				if (mask[size_t(y) * size_t(w) + size_t(x)] >= 128) d[size_t(y + r) * size_t(W2) + size_t(x + r)] = 0;
		std::vector<double> g, z;
		std::vector<int> v;
		for (int x = 0; x < W2; x++) edt_pass(d, H2, size_t(x), size_t(W2), g, z, v);
		for (int y = 0; y < H2; y++) edt_pass(d, W2, size_t(y) * size_t(W2), 1, g, z, v);
		std::vector<uint8_t> out(size_t(W2) * size_t(H2));
		for (size_t i = 0; i < out.size(); i++) {
			const double cov = std::max(0.0, std::min(1.0, r + 0.5 - std::sqrt(d[i])));
			out[i] = uint8_t(std::lround(cov * 255));
		}
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				uint8_t &o = out[size_t(y + r) * size_t(W2) + size_t(x + r)];
				o = std::max(o, mask[size_t(y) * size_t(w) + size_t(x)]);
			}
		return out;
	}

	// text: a string or list; textLineDuration (ticks, or one for each line) shows one line at a time
	std::string text_lines(av_obj *o)
	{
		const json t = sc.get(o, "text");
		const json dur = sc.get(o, "textLineDuration");
		std::vector<long long> durs;
		if (dur.is_array()) {
			for (const json &x : dur) durs.push_back(std::max<long long>(1, (long long)dim(x, 0, 1)));
			if (durs.empty()) durs.push_back(1);
		} else {
			const long long n = (long long)dim(dur, 0, 0);
			if (n > 0) durs.push_back(n);
		}
		std::vector<std::string> lines;
		if (t.is_array()) {
			for (const json &x : t) lines.push_back(x.is_string() ? sc.subst(x.get<std::string>()) : text_of(x));
		} else {
			const std::string s = t.is_string() ? sc.subst(t.get<std::string>()) : text_of(t);
			if (durs.empty() || s.find('\n') == std::string::npos) return s;
			size_t at = 0;
			for (;;) {
				const size_t nl = s.find('\n', at);
				lines.push_back(s.substr(at, nl == std::string::npos ? std::string::npos : nl - at));
				if (nl == std::string::npos) break;
				at = nl + 1;
			}
		}
		if (durs.empty() || lines.empty()) {
			std::string all;
			for (size_t i = 0; i < lines.size(); i++) all += (i ? "\n" : "") + lines[i];
			return all;
		}
		long long total = 0;
		std::vector<long long> per;
		for (size_t i = 0; i < lines.size(); i++) {
			per.push_back(durs[i % durs.size()]);
			total += per.back();
		}
		long long el = (long long)since(rt(o), sc.tick_count()) % total;
		for (size_t i = 0; i < lines.size(); i++) {
			if (el < per[i]) return lines[i];
			el -= per[i];
		}
		return lines.back();
	}

	std::shared_ptr<sheet_t> sheet(const std::string &id)
	{
		auto it = sheets.find(id);
		if (it != sheets.end()) return it->second;
		std::shared_ptr<sheet_t> out;
		const av_obj *so = sc.sheet(id);
		if (so) {
			const std::string fmt = sc.str(so, "format", "csv-sg-font");
			auto atlas = decode(sc.str(so, "atlasPathname"));
			const av_blob meta = files.get("screen/" + sc.str(so, "metadataPathname"));
			std::vector<int> widths;
			if (meta) {
				std::string text(reinterpret_cast<const char *>(meta.data), meta.size);
				std::replace(text.begin(), text.end(), '\n', ',');
				size_t at = 0;
				while (at <= text.size()) {
					size_t c = text.find(',', at);
					if (c == std::string::npos) c = text.size();
					const std::string cell = text.substr(at, c - at);
					if (cell.find_first_not_of(" \r\t") != std::string::npos) widths.push_back(int(std::strtod(cell.c_str(), nullptr)));
					at = c + 1;
				}
			}
			if (atlas && !widths.empty() && fmt == "csv-sg-font") {
				out = std::make_shared<sheet_t>();
				out->atlas = atlas;
				out->cell = atlas->w / 10;
				out->widths = widths;
			}
		}
		if (!out) sc.warn_once("sheet:" + id, "display: sprite sheet " + id + " unusable");
		sheets[id] = out;
		return out;
	}

	std::shared_ptr<text_ent> cache_text(const std::string &key, std::shared_ptr<text_ent> e)
	{
		texts[key] = e;
		text_lru.push_back(key);
		texts_made++;
		if (text_lru.size() > 600) {
			texts.erase(text_lru.front());
			text_lru.pop_front();
		}
		return e;
	}

	// a sprite font's text: each character's cell, as wide as the CSV says, side by side
	std::shared_ptr<text_ent> sprite_text(const av_obj *fobj, const std::string &font_id, const std::string &txt, av_obj *o)
	{
		json list = sc.get(fobj, "spritesheets");
		if (!list.is_array() || list.empty()) list = json::array({ sc.get(fobj, "spritesheet") });
		const size_t n = list.size();
		const uint64_t fpi = uint64_t(std::max<long long>(1, (long long)sc.num(fobj, "framesPerImage", 1)));
		const size_t frame = n > 1 ? size_t((since(rt(o), 0) / fpi) % n) : 0;
		const std::string key = "sprite\x1f" + font_id + "\x1f" + txt + "\x1f" + std::to_string(frame);
		auto it = texts.find(key);
		if (it != texts.end()) return it->second;
		const std::string sid = list[frame].is_string() ? sc.subst(list[frame].get<std::string>()) : std::string();
		std::shared_ptr<sheet_t> s = sheet(sid);
		if (!s || s->cell <= 0) return nullptr;
		std::vector<int> codes;
		int total = 0;
		for (uint32_t cp : code_points(txt)) {
			const int c = int(cp) - 32;
			codes.push_back(c);
			if (c >= 0 && c < int(s->widths.size()) && s->widths[size_t(c)] > 0) total += s->widths[size_t(c)];
		}
		if (total <= 0) return nullptr;
		auto e = std::make_shared<text_ent>();
		e->bm.w = total;
		e->bm.h = s->cell;
		e->bm.px.assign(size_t(total) * size_t(s->cell), 0);
		int x = 0;
		const av_bitmap &a = *s->atlas;
		for (int c : codes) {
			if (c < 0 || c >= int(s->widths.size()) || s->widths[size_t(c)] <= 0) continue;
			const int cw = s->widths[size_t(c)], sx = (c % 10) * s->cell, sy = (c / 10) * s->cell;
			for (int y = 0; y < s->cell && sy + y < a.h; y++)
				for (int k = 0; k < cw && sx + k < a.w && x + k < total; k++)
					e->bm.px[size_t(y) * size_t(total) + size_t(x + k)] = a.px[size_t(sy + y) * size_t(a.w) + size_t(sx + k)];
			x += cw;
		}
		return cache_text(key, e);
	}

	// the text's picture; shadow: the same glyphs (and outline) in one colour; line_align as text_mask's
	std::shared_ptr<text_ent> text_picture(av_obj *o, const rgba *shadow, int line_align = 0)
	{
		const std::string txt = text_lines(o);
		if (txt.find_first_not_of(" \t\r\n") == std::string::npos) return nullptr;
		const std::string font_id = sc.str(o, "font", "default_font");
		const av_obj *fobj = font_obj(font_id);
		if (fobj && sc.str(fobj, "type") == "SpriteFont") return shadow ? nullptr : sprite_text(fobj, font_id, txt, o);
		rgba fill, bc;
		if (!color(sc.get(o, "textColor"), fill) && !color(sc.get(o, "fillColor"), fill)) fill = rgba { 0, 0, 0, 255 };
		const int bw = int(sc.num(o, "borderWidth", 0));
		if (!color(sc.get(o, "borderColor"), bc)) bc = rgba { 0, 0, 0, 255 };
		if (shadow) fill = bc = rgba { shadow->r, shadow->g, shadow->b, 255 };
		if (fobj && sc.str(fobj, "type") != "TrueType") fobj = sc.font("default_font");
		const std::string path = fobj ? sc.str(fobj, "pathname", "fonts/Impact.ttf") : std::string("fonts/Impact.ttf");
		const int size = std::max(1, int(fobj ? sc.num(fobj, "pointSize", 36) : 36));
		char ck[96];
		snprintf(ck, sizeof ck, "\x1f%d,%d,%d,%d\x1f%d\x1f%d,%d,%d,%d\x1f%d", fill.r, fill.g, fill.b, fill.a, bw, bc.r, bc.g, bc.b, bc.a, line_align);
		const std::string key = path + "\x1f" + std::to_string(size) + "\x1f" + txt + ck;
		auto it = texts.find(key);
		if (it != texts.end()) return it->second;
		font_t *f = font_file(path);
		if (!f) return nullptr;
		std::vector<uint8_t> mask;
		int w = 0, h = 0;
		if (!text_mask(f, size, txt, mask, w, h, line_align)) return nullptr;
		auto e = std::make_shared<text_ent>();
		if (bw <= 0) {
			e->bm.w = w;
			e->bm.h = h;
			e->bm.px.resize(mask.size());
			for (size_t i = 0; i < mask.size(); i++) e->bm.px[i] = premul(uint32_t(fill.r), uint32_t(fill.g), uint32_t(fill.b), mask[i]);
			e->fa = fill.a;
			return cache_text(key, e);
		}
		const std::vector<uint8_t> ol = outline(mask, w, h, bw);
		const int W2 = w + 2 * bw, H2 = h + 2 * bw;
		e->bm.w = W2;
		e->bm.h = H2;
		e->bm.px.resize(size_t(W2) * size_t(H2));
		const bool hollow = fill.a < 255;
		for (int y = 0; y < H2; y++)
			for (int x = 0; x < W2; x++) {
				const size_t i = size_t(y) * size_t(W2) + size_t(x);
				const int fx = x - bw, fy = y - bw;
				const uint32_t F = fx >= 0 && fy >= 0 && fx < w && fy < h ? mask[size_t(fy) * size_t(w) + size_t(fx)] : 0;
				// the outline under the fill; hollow: the fill's glyphs cut out of the outline, then put back at its alpha
				const uint32_t ob = uint32_t(ol[i]) * (255 - F) / 255;
				const uint32_t fk = hollow ? F * uint32_t(fill.a) / 255 : F;
				const uint32_t a = std::min<uint32_t>(255, ob + fk);
				const uint32_t r = (uint32_t(bc.r) * ob + uint32_t(fill.r) * fk + 127) / 255;
				const uint32_t g = (uint32_t(bc.g) * ob + uint32_t(fill.g) * fk + 127) / 255;
				const uint32_t b = (uint32_t(bc.b) * ob + uint32_t(fill.b) * fk + 127) / 255;
				e->bm.px[i] = (a << 24) | (std::min(r, a) << 16) | (std::min(g, a) << 8) | std::min(b, a);
			}
		e->fa = hollow ? 255 : fill.a;
		return cache_text(key, e);
	}

	// ------------------------------------------------------------ videos
	void video_start(av_obj *o)
	{
		obj_rt &r = rt(o);
		r.dec.reset();
		r.ended = false;
		r.shown = r.in_pass = -1;
		r.due.clear();
		o->restart = false;
		json p = sc.get(o, "pathname");
		if (p.is_array()) p = p.empty() ? json() : p[0];
		const std::string rel = p.is_string() ? sc.subst(p.get<std::string>()) : std::string();
		const av_blob b = rel.empty() ? av_blob() : files.get("screen/" + rel);
		if (!b) {
			sc.warn_once("vid:" + rel, "display: video not found: " + rel);
			r.ended = true;
			return;
		}
		const size_t dot = rel.find_last_of('.');
		std::string ext = dot == std::string::npos ? std::string() : rel.substr(dot + 1);
		for (char &c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
		r.loop = sc.flag(o, "loop", false);
		r.dec = av_video::open(b, ext, r.loop);
		if (!r.dec) {
			sc.warn_once("novideo", "display: videos are not decoded on this system");
			r.ended = true;
			return;
		}
		json cb = sc.get(o, "frameCallbacks");
		if (cb.is_null()) cb = sc.get(o, "frameCallback");
		r.cbs = av_scene::parse_callbacks(cb);
		r.t0 = now;
		r.pause_t = -1;
		r.waits = false;
		playing.insert(o);
		r.want_n = r.want_w = r.want_h = 0;
		r.on_gpu = false;
		videos_started++;
	}

	// the callbacks of the frames taken since the last step; what comes after an end waits for the next
	void video_callbacks(av_obj *o)
	{
		obj_rt &r = rt(o);
		while (!r.due.empty()) {
			const int f = r.due.front();
			r.due.erase(r.due.begin());
			if (f < 0) return video_end(o, r);
			sc.fire_callbacks(o, r.cbs, f);   // (one may start it over, or stop it: nothing is due then)
		}
	}

	// the end of a video (of a pass, looping): its -1 callbacks, and those of the containers above it that have one
	void video_end(av_obj *o, obj_rt &r)
	{
		sc.fire_callbacks(o, r.cbs, -1);
		for (av_obj *p = o->parent; p && p->parent; p = p->parent) {
			if (p->kind != "Container") continue;
			json pc = sc.get(p, "frameCallbacks");
			if (pc.is_null()) pc = sc.get(p, "frameCallback");
			const av_callbacks cbs = av_scene::parse_callbacks(pc);
			if (cbs.count(-1)) sc.fire_callbacks(p, cbs, -1);
		}
	}

	// a sequence of pictures or a text's lines are drawn: they stood still while something above hid them
	void drawn_again(av_obj *o)
	{
		obj_rt &r = rt(o);
		if (r.drawn + 1 != draws && prev_tick > r.last_tick) r.start_tick += prev_tick - r.last_tick;
		r.drawn = draws;
		r.last_tick = draw_tick;
	}

	// the frames the clock has reached since the video started. While something above hides it (covered) 1.7.1's runs on,
	// to the end of the pass at most: the frames gone by meanwhile are not counted, the end's callbacks come when it
	// shows; 1.1.3's stands still
	void video_advance(av_obj *o, bool covered = false)
	{
		obj_rt &r = rt(o);
		if (o->restart) video_start(o);
		if (!r.dec) return;
		if (sc.flag(o, "paused", false) || (covered && !v171)) {
			if (r.pause_t < 0) r.pause_t = now;
			return;
		}
		if (r.pause_t >= 0) {
			r.t0 += now - r.pause_t;
			r.pause_t = -1;
		}
		const double fps = r.dec->fps() > 0 ? r.dec->fps() : 30.0;
		if (r.waits) {
			if (covered) return;
			r.waits = false;
			r.t0 = now - double(r.shown) / fps;
		}
		const long long target = (long long)((now - r.t0) * fps);
		while (r.shown < target && r.due.size() < 64) {
			std::shared_ptr<const av_bitmap> f;
			bool pass = false;
			std::string err;
			const int got = r.dec->next(f, pass, err);
			if (got == 0) break;
			if (got < 0) {
				if (!err.empty()) sc.warn_once("viderr:" + sc.str(o, "pathname"), "display: video " + sc.str(o, "pathname") + ": " + err);
				r.dec.reset();
				r.ended = true;
				if (r.shown >= 0 && r.in_pass < 0 && r.cbs.count(0)) r.due.push_back(0);
				r.due.push_back(-1);
				return;
			}
			r.shown++;
			r.frame = f;
			video_frames++;
			if (f && !f->opaque) video_frames_seethrough++;   // a WebM's, with its transparency
			const bool was_gpu = r.on_gpu;
			r.on_gpu = r.dec->on_gpu();
			if (r.on_gpu) video_frames_gpu++;
			if (r.shown == 0 || (was_gpu && !r.on_gpu)) {   // also when the graphics card stops on the way
				const std::string n = r.dec->note();
				if (!n.empty()) sc.warn_once("vidnote:" + n, "display: video " + sc.str(o, "pathname") + ": " + n);
			}
			if (pass) {
				if (r.in_pass < 0 && r.cbs.count(0)) r.due.push_back(0);   // hidden so since it started
				r.due.push_back(-1);   // a looping video's pass ended
				r.in_pass = -1;
				r.waits = covered;
			}
			if (covered && !r.waits) continue;
			r.in_pass++;
			if (r.cbs.count(int(r.in_pass)) && (v171 || !pass)) r.due.push_back(int(r.in_pass));   // (1.1.3 tells the first pass's 0 only)
			if (r.waits) return;
		}
	}

	// ------------------------------------------------------------ drawing
	// each drawing first makes the list of what it draws, bottom up (fill_rect, blit); draw_ops() then draws it
	void fill_rect(double X, double Y, double w, double h, const rgba &c, double alpha)
	{
		if (c.a == 0 || int(c.a * alpha) <= 0) return;
		op_t o;
		o.X = X;
		o.Y = Y;
		o.w = w;
		o.h = h;
		o.c = c;
		o.alpha = alpha;
		ops.push_back(std::move(o));
	}
	void blit(const std::shared_ptr<const av_bitmap> &bm, double X, double Y, double w, double h, double alpha, double angle, int flip,
		int sx, int sy, int sw, int sh, std::shared_ptr<scaled_t> &kept)
	{
		if (int(255 * alpha) <= 0 || bm->w <= 0 || bm->h <= 0) return;
		if (!kept) kept = std::make_shared<scaled_t>();
		op_t o;
		o.bm = bm;
		o.X = X;
		o.Y = Y;
		o.w = w;
		o.h = h;
		o.alpha = alpha;
		o.angle = angle;
		o.flip = flip;
		o.sx = sx;
		o.sy = sy;
		o.sw = sw;
		o.sh = sh;
		o.kept = kept;
		ops.push_back(std::move(o));
	}

	static bool turned(double angle) { return std::fmod(std::fabs(angle), 360.0) > 1e-6; }

	// it hides all below it: opaque, over the whole screen
	bool hides(const op_t &o) const
	{
		if (o.bm ? !o.bm->opaque || int(255 * o.alpha) < 255 || turned(o.angle) : int(o.c.a * o.alpha) < 255) return false;
		const int x = int(std::lround(o.X)), y = int(std::lround(o.Y));
		return x <= 0 && y <= 0 && x + int(std::lround(o.w)) >= W && y + int(std::lround(o.h)) >= H;
	}

	// the list drawn; false: the screen has it already
	bool draw_ops()
	{
		const bool same = dst == last_dst && W == last_W && H == last_H && ops.size() == last_ops.size()
			&& std::equal(ops.begin(), ops.end(), last_ops.begin(), [](const op_t &a, const op_t &b) { return a.same(b); });
		if (same) {
			unchanged++;
			return false;
		}
		size_t from = ops.size();
		while (from > 0 && !hides(ops[from - 1])) from--;
		if (from == 0) std::fill(dst, dst + size_t(W) * size_t(H), 0u);
		else from--;
		for (size_t i = from; i < ops.size(); i++) {
			const op_t &o = ops[i];
			if (o.bm) draw_picture(*o.bm, o.X, o.Y, o.w, o.h, o.alpha, o.angle, o.flip, o.sx, o.sy, o.sw, o.sh, o);
			else draw_rect(o.X, o.Y, o.w, o.h, o.c, o.alpha);
		}
		last_ops.swap(ops);
		last_dst = dst;
		last_W = W;
		last_H = H;
		drawn++;
		return true;
	}

	void draw_rect(double X, double Y, double w, double h, const rgba &c, double alpha)
	{
		if (c.a == 0) return;
		const int a = int(c.a * alpha);
		if (a <= 0) return;
		int x0 = int(std::lround(X)), y0 = int(std::lround(Y));
		int x1 = x0 + int(std::lround(w)), y1 = y0 + int(std::lround(h));
		x0 = std::max(x0, 0);
		y0 = std::max(y0, 0);
		x1 = std::min(x1, W);
		y1 = std::min(y1, H);
		if (x0 >= x1 || y0 >= y1) return;
		const uint32_t s = premul(uint32_t(c.r), uint32_t(c.g), uint32_t(c.b), uint32_t(std::min(a, 255)));
		std::vector<uint32_t> line((s >> 24) == 255 ? 0 : size_t(x1 - x0), s);
		for (int y = y0; y < y1; y++) {
			uint32_t *row = dst + size_t(y) * size_t(W);
			if ((s >> 24) == 255) std::fill(row + x0, row + x1, s & 0x00FFFFFFu);
			else over_row(row + x0, line.data(), x1 - x0, 255);
		}
	}

	void border_rect(double X, double Y, double w, double h, int bw, const rgba &c, double alpha)
	{
		if (bw <= 0) return;
		fill_rect(X, Y, w, bw, c, alpha);
		fill_rect(X, Y + h - bw, w, bw, c, alpha);
		fill_rect(X, Y + bw, bw, h - 2 * bw, c, alpha);
		fill_rect(X + w - bw, Y + bw, bw, h - 2 * bw, c, alpha);
	}

	static void put_row(uint32_t *row, const uint32_t *px, int n, bool copy, uint32_t k)
	{
		if (copy) for (int x = 0; x < n; x++) row[x] = px[x] & 0x00FFFFFFu;
		else over_row(row, px, n, k);
	}

	// a picture (its part sx,sy,sw,sh) into the rectangle X,Y,w,h: scaled (bilinear), turned angle degrees
	// clockwise about the rectangle's centre, flipped (1 across, 2 up and down)
	void draw_picture(const av_bitmap &bm, double X, double Y, double w, double h, double alpha, double angle, int flip,
		int sx, int sy, int sw, int sh, const op_t &op)
	{
		const int k = int(255 * alpha);
		if (k <= 0 || bm.w <= 0 || bm.h <= 0) return;
		const uint32_t kk = uint32_t(std::min(k, 255));
		sx = std::max(0, std::min(sx, bm.w - 1));
		sy = std::max(0, std::min(sy, bm.h - 1));
		sw = std::max(1, std::min(sw, bm.w - sx));
		sh = std::max(1, std::min(sh, bm.h - sy));
		const int dx = int(std::lround(X)), dy = int(std::lround(Y));
		const int dw = int(std::lround(w)), dh = int(std::lround(h));
		if (dw <= 0 || dh <= 0) return;
		const bool turned = impl::turned(angle);
		const bool copy = bm.opaque && kk == 255;
		if (!turned && !flip && dw == sw && dh == sh) {
			const int x0 = std::max(dx, 0), x1 = std::min(dx + dw, W);
			const int y0 = std::max(dy, 0), y1 = std::min(dy + dh, H);
			for (int y = y0; y < y1; y++) {
				const uint32_t *src = &bm.px[size_t(sy + y - dy) * size_t(bm.w) + size_t(sx + x0 - dx)];
				uint32_t *row = dst + size_t(y) * size_t(W);
				if (copy) for (int x = x0; x < x1; x++) row[x] = src[x - x0] & 0x00FFFFFFu;
				else over_row(row + x0, src, x1 - x0, kk);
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
			const bool again = kept.sx == sx && kept.sy == sy && kept.sw == sw && kept.sh == sh && kept.dw == dw && kept.dh == dh && kept.flip == flip;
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
		// turned: the screen's pixels the turned rectangle can reach, each mapped back into the picture
		const double cx = dx + dw / 2.0, cy = dy + dh / 2.0;
		const double rad = angle * 3.14159265358979323846 / 180.0, cs = std::cos(rad), sn = std::sin(rad);
		const double ex = std::fabs(dw / 2.0 * cs) + std::fabs(dh / 2.0 * sn), ey = std::fabs(dw / 2.0 * sn) + std::fabs(dh / 2.0 * cs);
		const int x0 = std::max(0, int(std::floor(cx - ex))), x1 = std::min(W, int(std::ceil(cx + ex)));
		const int y0 = std::max(0, int(std::floor(cy - ey))), y1 = std::min(H, int(std::ceil(cy + ey)));
		for (int y = y0; y < y1; y++) {
			uint32_t *row = dst + size_t(y) * size_t(W);
			for (int x = x0; x < x1; x++) {
				const double lx = x + 0.5 - cx, ly = y + 0.5 - cy;
				double u = lx * cs + ly * sn + dw / 2.0, v = -lx * sn + ly * cs + dh / 2.0;
				if (u < 0 || v < 0 || u >= dw || v >= dh) continue;
				if (flip & 1) u = dw - u;
				if (flip & 2) v = dh - v;
				const double fu = u * kx - 0.5, fv = v * ky - 0.5;
				const int iu = int(std::floor(fu)), iv = int(std::floor(fv));
				const uint32_t wu = uint32_t((fu - iu) * 256), wv = uint32_t((fv - iv) * 256);
				const uint32_t p = mix(mix(at(iu, iv), at(iu + 1, iv), wu), mix(at(iu, iv + 1), at(iu + 1, iv + 1), wu), wv);
				row[x] = over(row[x], p, kk);
			}
		}
	}

	struct box {
		double X, Y, w, h;
	};

	box place(av_obj *o, double pw, double ph, double natw, double nath)
	{
		const double w = dim(sc.get(o, "width"), pw, natw), h = dim(sc.get(o, "height"), ph, nath);
		const double x = dim(sc.get(o, "x"), pw, 0.0), y = dim(sc.get(o, "y"), ph, 0.0);
		return box { align(sc.get(o, "halign"), pw, w, false) + x, align(sc.get(o, "valign"), ph, h, true) + y, w, h };
	}

	// Text scales about its centre; the others from their top-left unless centerPoint is "center"
	bool centered(av_obj *o)
	{
		const json cp = sc.get(o, "centerPoint");
		if (cp.is_string()) {
			const std::string t = lower_trim(cp.get<std::string>());
			return t == "center" || t == "centre" || t == "middle";
		}
		return o->kind == "Text";
	}

	box scaled(av_obj *o, box b)
	{
		const double s = sc.num(o, "scale", 1.0);
		const double sx = sc.num(o, "scale_x", 1.0) * s, sy = sc.num(o, "scale_y", 1.0) * s;
		if (sx == 1.0 && sy == 1.0) return b;
		const double nw = b.w * sx, nh = b.h * sy;
		if (centered(o)) return box { b.X + (b.w - nw) / 2.0, b.Y + (b.h - nh) / 2.0, nw, nh };
		return box { b.X, b.Y, nw, nh };
	}

	static box to_abs(const frame_t &f, box b) { return box { f.ox + b.X * f.s, f.oy + b.Y * f.s, b.w * f.s, b.h * f.s }; }

	int flip_of(av_obj *o) { return (sc.flag(o, "flip_x", false) ? 1 : 0) | (sc.flag(o, "flip_y", false) ? 2 : 0); }

	// sourceRect [x, y, w, h]: only that part of the picture; with no width given the part fits its parent
	bool source_rect(av_obj *o, int bw, int bh, double pw, double ph, int &sx, int &sy, int &sw, int &sh, double &nw, double &nh)
	{
		sx = sy = 0;
		sw = bw;
		sh = bh;
		nw = bw;
		nh = bh;
		const json r = sc.get(o, "sourceRect");
		if (!r.is_array() || r.size() != 4) return false;
		sx = int(av_scene::to_num(r[0], 0));
		sy = int(av_scene::to_num(r[1], 0));
		sw = std::max(1, std::min(int(av_scene::to_num(r[2], 1)), bw - sx));
		sh = std::max(1, std::min(int(av_scene::to_num(r[3], 1)), bh - sy));
		nw = sw;
		nh = sh;
		if (pw > 0 && ph > 0 && sc.get(o, "width").is_null()) {
			const double k = std::min(pw / sw, ph / sh);
			nw = sw * k;
			nh = sh * k;
		}
		return true;
	}

	// the size a picture is placed at when it has no width or height: its own, that of its part, or its parent's
	void own_size(av_obj *o, int bw, int bh, double pw, double ph, int &sx, int &sy, int &sw, int &sh, double &nw, double &nh, bool &part)
	{
		part = source_rect(o, bw, bh, pw, ph, sx, sy, sw, sh, nw, nh);
		if (!part && sc.flag(o, "autoscale", false) && sc.get(o, "width").is_null()) {
			nw = pw;
			nh = ph;
		}
	}

	// an object's box in its parent's; false: not known (a text's, a picture's that is not there)
	bool box_of(av_obj *o, double pw, double ph, box &b)
	{
		double nw = pw, nh = ph;
		if (o->kind == "Text") return false;
		if ((o->kind == "Image" || o->kind == "Video") && (sc.get(o, "width").is_null() || sc.get(o, "height").is_null())) {
			int w = 0, h = 0, sx, sy, sw, sh;
			bool part;
			if (o->kind == "Image") {
				const std::shared_ptr<av_bitmap> bm = image_current(o);
				if (bm) { w = bm->w; h = bm->h; }
			} else if (const std::shared_ptr<const av_bitmap> f = rt(o).frame) {
				w = f->own_w ? f->own_w : f->w;
				h = f->own_h ? f->own_h : f->h;
			}
			if (w <= 0 || h <= 0) return false;
			own_size(o, w, h, pw, ph, sx, sy, sw, sh, nw, nh, part);
		}
		b = scaled(o, place(o, pw, ph, nw, nh));
		return true;
	}

	// a Rectangle's fill: black when it has none, and a colour with no alpha at all is one without transparency
	rgba rect_fill(av_obj *o)
	{
		rgba c { 0, 0, 0, 255 };
		if (!color(sc.get(o, "fillColor"), c)) c = rgba { 0, 0, 0, 255 };
		if (c.a == 0) c.a = 255;
		return c;
	}

	// it lets nothing through, whatever its alpha is
	bool solid(av_obj *o)
	{
		if (sc.flag(o, "transparent", false)) return false;
		if (o->kind == "Container") {
			if (!v171) return true;
			for (const av_obj *c : o->children) if (c->enabled) return true;
			return false;
		}
		if (o->kind == "Video") {
			const std::shared_ptr<const av_bitmap> frame = rt(o).frame;
			return frame && frame->opaque;
		}
		if (o->kind == "Rectangle") return rect_fill(o).a == 255;
		if (o->kind == "Image") {
			const std::shared_ptr<av_bitmap> bm = image_current(o);
			return bm && bm->opaque;
		}
		return false;
	}

	void uncover(std::vector<av_obj *> &kids, double pw, double ph)
	{
		const auto holds = [](const box &a, const box &b) {
			const double e = 1e-6;
			return a.X <= b.X + e && a.Y <= b.Y + e && a.X + a.w >= b.X + b.w - e && a.Y + a.h >= b.Y + b.h - e;
		};
		const box all { 0, 0, pw, ph };
		std::vector<box> over;   // those of the solid ones so far, from the top down
		bool full = false;       // one holds all of the container
		for (size_t i = kids.size(); i-- > 0;) {
			av_obj *o = kids[i];
			box b;
			bool gone = false;
			if (!over.empty()) {
				// a text, or a picture with no size of its own, below one that holds all: not measured, for speed
				const bool sized = o->kind == "Container" || o->kind == "Rectangle" || !(sc.get(o, "width").is_null() || sc.get(o, "height").is_null());
				if (full && (o->kind == "Text" || !sized)) gone = true;
				else if (box_of(o, pw, ph, b))
					for (const box &a : over) if (holds(a, b)) { gone = true; break; }
			}
			if (gone) {
				kids.erase(kids.begin() + std::ptrdiff_t(i));
				continue;
			}
			if (i > 0 && solid(o) && box_of(o, pw, ph, b)) {
				over.push_back(b);
				full = full || holds(b, all);
			}
		}
	}

	void draw_children(av_obj *o, const frame_t &f, double alpha)
	{
		std::vector<av_obj *> kids = sc.layers(o);
		uncover(kids, f.pw, f.ph);
		for (av_obj *c : kids) {
			try {
				draw_node(c, f, alpha);
			} catch (const std::exception &e) {
				sc.warn_once("draw:" + c->id, "display: drawing " + c->id + " failed: " + e.what());
			}
		}
	}

	void draw_node(av_obj *o, const frame_t &f, double alpha)
	{
		const std::string &k = o->kind;
		const double pw = f.pw, ph = f.ph, s = f.s;
		const double a = alpha * std::max(0.0, std::min(255.0, sc.num(o, "alpha", 255))) / 255.0;
		const double angle = sc.num(o, "angle", 0.0);
		rgba c;
		if (k == "Container") {
			const box b = place(o, pw, ph, pw, ph);
			double cs = sc.num(o, "scale", 1.0);
			if (cs == 0) cs = 1.0;
			if (angle) sc.warn_once("cangle:" + o->id, "display: container rotation not drawn (" + o->id + ")");
			const double s2 = s * cs;
			double ox, oy;
			if (centered(o)) {
				const double ccx = f.ox + (b.X + b.w / 2.0) * s, ccy = f.oy + (b.Y + b.h / 2.0) * s;
				ox = ccx - b.w / 2.0 * s2;
				oy = ccy - b.h / 2.0 * s2;
			} else {
				ox = f.ox + b.X * s;
				oy = f.oy + b.Y * s;
			}
			if (color(sc.get(o, "fillColor"), c)) fill_rect(ox, oy, b.w * s2, b.h * s2, c, a);
			draw_children(o, frame_t { ox, oy, s2, b.w, b.h }, a);
		} else if (k == "Rectangle") {
			const box b = to_abs(f, scaled(o, place(o, pw, ph, pw, ph)));
			fill_rect(b.X, b.Y, b.w, b.h, rect_fill(o), a);
			const double bw = sc.num(o, "borderWidth", 0);
			if (bw > 0) {
				if (!color(sc.get(o, "borderColor"), c)) c = rgba { 0, 0, 0, 255 };
				border_rect(b.X, b.Y, b.w, b.h, std::max(1, int(std::lround(bw * s))), c, a);
			}
		} else if (k == "Image") {
			drawn_again(o);
			std::shared_ptr<av_bitmap> bm = image_current(o);
			if (!bm) return;
			int sx, sy, sw, sh;
			double tw, th;
			bool part;
			own_size(o, bm->w, bm->h, pw, ph, sx, sy, sw, sh, tw, th, part);
			const box b = to_abs(f, scaled(o, place(o, pw, ph, tw, th)));
			blit(bm, b.X, b.Y, b.w, b.h, a, angle, flip_of(o), sx, sy, sw, sh, rt(o).kept[0]);
		} else if (k == "Video") {
			video_advance(o);
			obj_rt &r = rt(o);
			r.drawn = draws;
			if (!r.frame) return;   // an ended video keeps showing its last frame
			const av_bitmap &bm = *r.frame;
			// the video's own size places it, also when its decoder scaled the frame already
			const int own_w = bm.own_w ? bm.own_w : bm.w, own_h = bm.own_h ? bm.own_h : bm.h;
			int sx, sy, sw, sh;
			double vw, vh;
			bool part;
			own_size(o, own_w, own_h, pw, ph, sx, sy, sw, sh, vw, vh, part);
			const box b = to_abs(f, scaled(o, place(o, pw, ph, vw, vh)));
			if (bm.own_w) {   // the same part of the scaled frame
				const double kx = double(bm.w) / own_w, ky = double(bm.h) / own_h;
				sx = int(std::lround(sx * kx));
				sy = int(std::lround(sy * ky));
				sw = std::max(1, int(std::lround(sw * kx)));
				sh = std::max(1, int(std::lround(sh * ky)));
			}
			if (r.dec) {
				// shown whole at one size for a few frames: its decoder may scale the next ones there. While the size
				// changes, or only a part shows, they come at their own
				const int ww = int(std::lround(b.w)), wh = int(std::lround(b.h));
				const bool fits = !part && ww > 0 && wh > 0 && ww <= 2 * W && wh <= 2 * H;
				if (fits && ww == r.want_w && wh == r.want_h) r.want_n = std::min(r.want_n + 1, 1000);
				else r.want_n = 0;
				r.want_w = ww;
				r.want_h = wh;
				if (r.want_n == 2) r.dec->want(ww, wh);
				else if (r.want_n == 0) r.dec->want(0, 0);
			}
			blit(r.frame, b.X, b.Y, b.w, b.h, a, angle, flip_of(o), sx, sy, sw, sh, r.kept[0]);
		} else if (k == "Text") {
			drawn_again(o);
			o->dirty = false;
			std::shared_ptr<text_ent> e = text_picture(o, nullptr);
			if (!e) return;
			// the box is the parent's width unless "width" says otherwise, its height the text's unless given
			const json bw_box = sc.get(o, "width"), bh_box = sc.get(o, "height");
			const double boxw = dim(bw_box, pw, pw);
			const json ha = sc.get(o, "halign");
			const std::string hs = ha.is_string() ? ha.get<std::string>() : std::string("left");
			json hj = sc.get(o, "hjustify");
			if (hj.is_null()) hj = (hs == "left" || hs == "center" || hs == "middle" || hs == "right") ? json(hs) : json("left");
			// the maker's 1.7.1: a text narrower than its box has its lines centred or to the right as it is justified
			// (SDL_ttf's wrapped alignment); a wider one, each from the left
			int line_align = 0;
			if (v171 && hj.is_string() && e->bm.w < boxw) {
				const std::string j = lower_trim(hj.get<std::string>());
				line_align = j == "center" || j == "middle" || j == "centre" ? 1 : j == "right" ? 2 : 0;
				if (line_align) {
					std::shared_ptr<text_ent> aligned = text_picture(o, nullptr, line_align);
					if (aligned) e = aligned;
				}
			}
			const double tw = e->bm.w, th = e->bm.h;
			const double boxh = dim(bh_box, ph, th);
			double ts = 1.0;
			if (!bw_box.is_null() && tw > boxw && boxw > 0 && sc.flag(o, "autoscale", true)) ts = boxw / tw;
			const double dw = tw * ts, dh = th * ts;
			const box b = place(o, pw, ph, boxw, !bh_box.is_null() ? boxh : dh);
			json vj = sc.get(o, "vjustify");
			if (vj.is_null()) vj = "top";
			const box t = scaled(o, box { b.X + justify(hj, b.w, dw), b.Y + justify(vj, b.h, dh), dw, dh });
			const double sox = sc.num(o, "shadowOffsetX", 0), soy = sc.num(o, "shadowOffsetY", 0);
			if (sox || soy) {
				rgba scol { 0, 0, 0, 128 };
				color(sc.get(o, "shadowColor"), scol);
				std::shared_ptr<text_ent> se = text_picture(o, &scol, line_align);
				if (se) {
					const double k2 = dw ? t.w / dw : 1.0;
					const box sb = to_abs(f, box { t.X + sox * k2, t.Y + soy * k2, t.w, t.h });
					blit(std::shared_ptr<const av_bitmap>(se, &se->bm), sb.X, sb.Y, sb.w, sb.h, a * scol.a / 255.0, angle, 0, 0, 0, se->bm.w, se->bm.h, rt(o).kept[1]);
				}
			}
			const box tb = to_abs(f, t);
			blit(std::shared_ptr<const av_bitmap>(e, &e->bm), tb.X, tb.Y, tb.w, tb.h, a * e->fa / 255.0, angle, 0, 0, 0, e->bm.w, e->bm.h, rt(o).kept[0]);
		}
	}
};

av_draw::av_draw(av_scene &scene, av_files &files, bool v171) : m(new impl(scene, files, v171)) {}
av_draw::~av_draw() {}

void av_draw::shown(av_obj *o)
{
	if (o->kind == "Video") {
		m->now = now_s();
		m->video_start(o);
	} else if (o->kind == "Image" || o->kind == "Text") {
		obj_rt &r = m->rt(o);
		r.start_tick = m->sc.next_shown();
		r.last_tick = r.start_tick - 1;
		r.drawn = 0;
		r.started = true;
	}
}

void av_draw::hidden(av_obj *o)
{
	if (!o->media) return;
	obj_rt &r = m->rt(o);
	if (o->kind == "Video") {
		r.dec.reset();
		r.due.clear();
		m->playing.erase(o);
	}
	for (std::shared_ptr<scaled_t> &k : r.kept) k.reset();
}

void av_draw::uncover(std::vector<av_obj *> &layers, double w, double h) { m->uncover(layers, w, h); }

void av_draw::size(av_obj *o, double &w, double &h)
{
	const impl::box b = m->place(o, w, h, w, h);
	w = b.w;
	h = b.h;
}

void av_draw::video(av_obj *o)
{
	m->now = now_s();
	m->video_advance(o);
	m->video_callbacks(o);
}

bool av_draw::draw(uint32_t *dst, int width, int height)
{
	m->dst = dst;
	m->W = width;
	m->H = height;
	m->now = now_s();
	m->ops.clear();
	m->draws++;
	m->prev_tick = m->draw_tick;
	m->draw_tick = m->sc.tick_count();
	m->draw_children(m->sc.root(), frame_t { 0.0, 0.0, 1.0, double(width), double(height) }, 1.0);
	for (av_obj *o : m->playing)
		if (m->rt(o).drawn != m->draws) m->video_advance(o, true);
	return m->draw_ops();
}

std::string av_draw::describe() const
{
	char b[400];
	snprintf(b, sizeof b, "images %llu decoded (%llu not), %zu MB kept; %llu texts drawn; %llu videos started, %llu frames (%llu see-through, %llu from the graphics card); "
		"%llu pictures drawn, %llu the same as before",
		(unsigned long long)m->images_loaded, (unsigned long long)m->images_failed, m->image_bytes >> 20,
		(unsigned long long)m->texts_made, (unsigned long long)m->videos_started, (unsigned long long)m->video_frames,
		(unsigned long long)m->video_frames_seethrough, (unsigned long long)m->video_frames_gpu, (unsigned long long)m->drawn, (unsigned long long)m->unchanged);
	return b;
}

} // namespace vpmu_proc
