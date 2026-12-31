// license:BSD-3-Clause

#include "av_draw.h"
#include "av_files.h"
#include "av_scene.h"
#include "av_video.h"

#include <algorithm>
#include <array>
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

// hjustify, vjustify: 2 in the middle, 3 to the right (at the bottom), 1 for all others
int justify(const json &j, const char *far_side)
{
	const std::string t = j.is_string() ? j.get<std::string>() : std::string();
	return t == "center" || t == "middle" ? 2 : t == far_side ? 3 : 1;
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

// where and how a text is drawn: its picture's rectangle on the screen, the lines' part of it
struct text_at {
	av_rect r, part;
	av_rect box;                              // a sprite font's, all of which it takes, whatever its characters fill
	bool boxed = false;
	std::shared_ptr<const layout_t> lay;      // (or a sprite font's)
	std::shared_ptr<const av_bitmap> sprite;
	const struct font_t *font = nullptr;
	int size = 0, style = 0, border = 0;
	bool ok = false;
};

// what the drawing keeps for an object
struct obj_rt : av_media {
	uint64_t start_tick = 0, last_tick = 0;   // a text's first frame, and the one it was drawn in last
	bool started = false;
	uint64_t drawn = 0;                   // the drawing it was in last: in the others something above hides it
	av_callbacks cbs;                     // a video's or a picture series'
	// a picture series'
	std::vector<std::string> files;
	bool files_known = false, blank = false;
	int at = 0, ticks = -1;               // its place, and the frames it was drawn there (-1: none yet)
	// a video's
	std::unique_ptr<av_video> dec;
	std::shared_ptr<const av_bitmap> frame;
	long long shown = -1, in_pass = -1;   // frames taken: in all (the clock's), in this pass (the callbacks')
	std::vector<int> due;                 // frames taken whose callbacks wait for the scene's next step (-1: the end)
	bool ended = false, loop = false, on_gpu = false;
	double t0 = 0, pause_t = -1;
	bool waits = false;                   // at a pass's end since it was hidden so: the next one starts when it shows again
	int want_w = 0, want_h = 0, want_n = 0;   // the size it was drawn at last, and for how many frames
	// its picture as scaled for the screen (a text's shadow: the second)
	std::shared_ptr<scaled_t> kept[2];
	// a text's place, worked out once a frame
	text_at text;
	uint64_t text_tick = 0, text_changes = 0;
	av_rect text_in;
	bool text_known = false;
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
	std::unordered_map<uint64_t, glyph> glyphs;   // by index, size, part of a pixel, slant and outline
	std::unordered_map<uint64_t, std::array<int, 4>> boxes;   // by index, size and slant
	std::unordered_map<std::string, std::shared_ptr<const layout_t>> layouts;
	std::unordered_map<int, std::vector<std::pair<float, float>>> levels;   // by size: heights, and where they are put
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
	std::unordered_map<std::string, std::pair<int, int>> image_sizes;
	std::list<std::string> image_lru;
	size_t image_bytes = 0, image_budget = size_t(640) << 20;
	uint64_t images_loaded = 0, images_failed = 0;
	std::map<std::string, std::vector<std::string>> patterns;
	std::map<std::string, std::shared_ptr<sheet_t>> sheets;
	std::map<std::string, std::unique_ptr<font_t>> fonts;
	std::unordered_map<std::string, std::shared_ptr<av_bitmap>> texts;
	std::list<std::string> text_lru;
	std::set<av_obj *> playing;   // the videos shown (its own frames go on also when something above hides one)
	int screen_w = 0;             // of the text being laid out
	uint64_t draws = 0, draw_tick = 0, prev_tick = 0;   // the drawings, and the scene's frame in this one and in the one before
	uint64_t texts_made = 0, videos_started = 0, video_frames = 0, video_frames_seethrough = 0, video_frames_gpu = 0;
	uint64_t drawn = 0, unchanged = 0;
	std::vector<op_t> ops;   // this frame's things to draw
	struct shown_t {         // what a screen has: the last frame's, and where it was drawn
		std::vector<op_t> ops;
		const uint32_t *dst = nullptr;
		int W = 0, H = 0;
	};
	std::map<const av_obj *, shown_t> on_screen;   // by the screen's root

	const bool v16, v171;   // the maker's display program is 1.6B or later, 1.7.1 or later

	impl(av_scene &s, av_files &f, int version) : sc(s), files(f), v16(version >= k_version_16b), v171(version >= k_version_171) {}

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

	// an Image's files, as its definition has them: the display program loads them then, a message does not change them
	const std::vector<std::string> &pictures(av_obj *o)
	{
		obj_rt &r = rt(o);
		if (r.files_known) return r.files;
		r.files_known = true;
		json paths = sc.get(o, "pathnames");
		if (paths.is_string()) paths = json::array({ paths });
		if (!paths.is_array() || paths.empty()) {
			const json p = sc.get(o, "pathname");
			paths = p.is_array() ? p : (p.is_string() && !p.get<std::string>().empty() ? json::array({ p }) : json::array());
		}
		for (const json &p : paths) {
			if (p.is_string()) r.files.push_back(sc.subst(p.get<std::string>()));
			else if (p.is_array() && !p.empty() && p[0].is_string()) r.files.push_back(sc.subst(p[0].get<std::string>()));
			else r.files.push_back(std::string());
		}
		if (r.files.size() == 1 && r.files[0].find('%') != std::string::npos) r.files = expand(r.files[0]);
		json cb = sc.get(o, "frameCallbacks");
		if (cb.is_null()) cb = sc.get(o, "frameCallback");
		r.cbs = av_scene::parse_callbacks(cb);
		return r.files;
	}

	// what its series shows, place by place: the files' numbers, from its frameSequence or one after the other
	std::vector<long long> places(av_obj *o, size_t files_n) const
	{
		std::vector<long long> seq;
		const json fs = sc.get(o, "frameSequence");
		if (fs.is_array()) for (const json &x : fs) seq.push_back((long long)av_scene::to_num(x, 0));
		if (seq.empty()) for (size_t k = 0; k < files_n; k++) seq.push_back((long long)k);
		return seq;
	}

	// a frame of a picture series: each place stays framesPerImage frames, the last one from then on unless it loops
	// (without holdLastFrame it is gone every framesPerImage frames for one). A new frameIndex goes to that place. It goes on
	// only in frames it is drawn in, also when it was hidden meanwhile. The callbacks: a place's on its first frame, the
	// end's (-1) on the last one's last, as often as that comes
	void series_frame(av_obj *o)
	{
		const std::vector<std::string> &files_of = pictures(o);
		obj_rt &r = rt(o);
		r.blank = false;
		if (files_of.empty()) return;
		const bool hold = sc.flag(o, "holdLastFrame", true);
		if (files_of.size() == 1 && hold && r.cbs.empty()) return;
		const int n = int(places(o, files_of.size()).size()), each = std::max(1, int(sc.num(o, "framesPerImage", 1)));
		const bool loop = sc.flag(o, "loop", false);
		if (o->seek >= 0) {
			r.at = o->seek;
			r.ticks = -1;
			o->seek = -1;
		}
		if (++r.ticks >= each) {
			r.ticks = 0;
			if (++r.at >= n) {
				r.at = loop ? 0 : n - 1;
				r.blank = !loop && !hold;
			}
		}
		r.at = std::min(r.at, n - 1);
		if (r.cbs.empty()) return;
		const int at = r.at;
		const bool end = !loop && at == n - 1 && r.ticks == each - 1;
		if (!r.ticks) sc.fire_callbacks(o, r.cbs, at);
		if (end) sc.fire_callbacks(o, r.cbs, -1);
	}

	// the file an Image shows now; none: empty
	std::string image_path(av_obj *o)
	{
		const std::vector<std::string> &list = pictures(o);
		const obj_rt &r = rt(o);
		if (list.empty() || r.blank) return std::string();
		if (list.size() == 1) return list[0];
		const std::vector<long long> seq = places(o, list.size());
		const long long at = std::min<long long>(o->seek >= 0 ? o->seek : r.at, (long long)seq.size() - 1);
		return list[size_t(std::max<long long>(0, std::min<long long>(seq[size_t(at)], (long long)list.size() - 1)))];
	}

	std::shared_ptr<av_bitmap> image_current(av_obj *o)
	{
		const std::string rel = image_path(o);
		return rel.empty() ? nullptr : image(rel);
	}

	// a picture's size, from its file's first bytes: what lies hidden is not decoded for it
	bool image_size(const std::string &rel, int &w, int &h)
	{
		if (rel.empty()) return false;
		auto it = image_sizes.find(rel);
		if (it == image_sizes.end()) {
			std::pair<int, int> z(0, 0);
			const auto have = images.find(rel);
			if (have != images.end()) {
				if (have->second.bm) z = { have->second.bm->w, have->second.bm->h };
			} else {
				const av_blob b = files.get("screen/" + rel);
				int n = 0;
				if (!b || b.size > 0x7fffffff || !stbi_info_from_memory(b.data, int(b.size), &z.first, &z.second, &n)) {
					const std::shared_ptr<av_bitmap> bm = image(rel);
					z = bm ? std::make_pair(bm->w, bm->h) : std::make_pair(0, 0);
				}
			}
			it = image_sizes.emplace(rel, z).first;
		}
		w = it->second.first;
		h = it->second.second;
		return w > 0 && h > 0;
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
			const float far = std::fabs(round - flat) * k;
			if (far > 0.75f) continue;
			const float to = std::floor(flat * k + 0.5f);
			const float beyond = far < 0.5f ? 0.0f : 0.5f + std::floor((far - 0.5f + 0.25f) * 2) / 2;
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

	// a glyph, sub quarters of a pixel to the right, slanted if style says so; r: its outline, r pixels to
	// both sides of its edge (round at the corners, as FreeType's stroker has it)
	const glyph &glyph_of(font_t *f, int index, int size, int sub, int style, int r)
	{
		const uint64_t key = uint64_t(uint32_t(index) & 0xffffu) | uint64_t(uint32_t(size) & 0xffffu) << 16 | uint64_t(sub) << 32
			| uint64_t(style & k_italic) << 35 | uint64_t(uint32_t(r) & 0xffu) << 36;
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
				p[i].x = p[i].x * scale + (style & k_italic ? k_slant * y : 0.0f) + float(sub) / 4;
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
		const glyph &g = glyph_of(f, index, size, 0, style, 0);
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
			pen += int(adv * scale);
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

	// a text for a box bw wide, justified hj. From 1.6B on its lines are centred or to the right as it is, unless it is
	// wider than the box; over: one that is wider is not broken there
	std::shared_ptr<const layout_t> layout(font_t *f, int size, int style, int border, const std::string &txt, int bw, int hj, bool over)
	{
		char k[96];
		snprintf(k, sizeof k, "%d,%d,%d,%d,%d,%d,%d\x1f", size, style, border, bw, hj, int(over), screen_w);
		const std::string key = k + txt;
		auto it = f->layouts.find(key);
		if (it != f->layouts.end()) return it->second;
		if (f->layouts.size() > 2000) f->layouts.clear();
		const std::vector<uint32_t> cps = code_points(txt);
		auto l = std::make_shared<layout_t>();
		int wrap = bw, side = 1, longest = 0;
		if (v16) {
			for (const text_line &t : wrapped(f, size, style, cps, 0, 0)) longest = std::max(longest, t.w + 2 * border);
			if (longest < bw) side = hj;
			else if (over && longest > bw) wrap = screen_w;
		}
		const auto put = [&](std::vector<text_line> &lines, int width, int b, int left) {
			const int w = lines.size() > 1 || side != 1 ? width : std::min(width, lines.empty() ? 0 : lines[0].w + 2 * b);
			for (text_line &t : lines) t.x = left + b + std::max(0, side == 2 ? w / 2 - (t.w + 2 * b) / 2 : side == 3 ? w - t.w - 2 * b : 0);
			return w;
		};
		l->lines = wrapped(f, size, style, cps, wrap, border);
		l->w = put(l->lines, wrap, border, 0);
		if (border > 0) {
			const int inner = v16 ? wrap - 2 * border : wrap;
			l->fill = wrapped(f, size, style, cps, inner, 0);
			put(l->fill, inner, 0, border);
		}
		const font_metrics fm = metrics(f, size, style);
		l->h = fm.height + 2 * border + fm.skip * (int(l->lines.size()) - 1);
		int x0 = l->w, x1 = 0;
		for (const text_line &t : l->lines) {
			x0 = std::min(x0, t.x - border);
			x1 = std::max(x1, t.x + t.w + border);
		}
		l->x = std::max(0, x0);
		l->part = std::min(l->w, x1) - l->x;
		f->layouts[key] = l;
		return l;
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
				const int sub = ((p.x & 63) + 8) >> 4;   // to a quarter of a pixel
				const glyph &g = glyph_of(f, p.index, size, sub & 3, style, r);
				const int gx = l.x - x + start + (p.x >> 6) + (sub >> 2) + g.xoff, gy = top + fm.ascent + g.yoff;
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

	// text: a string, or a list whose lines (those with something in them) show one at a time, textLineDuration ticks
	// each (or, from 1.6B on, one number for each; one of 0 stays). false: it has none, not even an empty one
	bool text_lines(av_obj *o, std::string &out)
	{
		const json t = sc.get(o, "text");
		out.clear();
		if (t.is_null()) return false;
		if (!t.is_array()) {
			out = t.is_string() ? t.get<std::string>() : text_of(t);   // (get filled its settings in)
			return true;
		}
		if (t.empty()) return false;
		const json dur = sc.get(o, "textLineDuration");
		std::vector<std::pair<std::string, long long>> lines;
		long long total = 0;
		for (size_t i = 0; i < t.size(); i++) {
			std::string s = t[i].is_string() ? sc.subst(t[i].get<std::string>()) : text_of(t[i]);
			if (s.empty()) continue;
			long long n = 1;
			if (!dur.is_array()) n = (long long)dim(dur, 0, 30);
			else if (v16 && !dur.empty()) n = (long long)dim(dur[i % dur.size()], 0, 30);
			if (n <= 0) n = v16 ? 1ll << 40 : 1;
			lines.emplace_back(std::move(s), n);
			total += n;
		}
		if (lines.empty()) return true;
		long long at = (long long)since(rt(o), sc.tick_count()) % total;
		size_t i = 0;
		while (at >= lines[i].second) at -= lines[i++].second;
		out = std::move(lines[i].first);
		return true;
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

	std::shared_ptr<av_bitmap> cache_text(const std::string &key, std::shared_ptr<av_bitmap> e)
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

	// a sprite font's text in its box: each character's cell, as wide as the CSV says, side by side, a line broken where
	// the box ends. The display program puts them, at their own size, into a picture as large as the box is unscaled,
	// which cuts them, and scales that; but where they begin (hj, vj) it works out from their scaled sizes. The part of
	// the picture they take is what comes back, and where on the screen that is
	std::shared_ptr<av_bitmap> sprite_text(const av_obj *fobj, const std::string &font_id, const std::string &txt, av_obj *o, const av_rect &box, int hj, int vj, av_rect &at)
	{
		json list = sc.get(fobj, "spritesheets");
		if (!list.is_array() || list.empty()) list = json::array({ sc.get(fobj, "spritesheet") });
		const size_t n = list.size();
		const uint64_t fpi = uint64_t(std::max<long long>(1, (long long)sc.num(fobj, "framesPerImage", 1)));
		const size_t frame = n > 1 ? size_t((since(rt(o), 0) / fpi) % n) : 0;
		const std::string sid = list[frame].is_string() ? sc.subst(list[frame].get<std::string>()) : std::string();
		std::shared_ptr<sheet_t> s = sheet(sid);
		if (!s || s->cell <= 0) return nullptr;
		struct put { int c, w, x, y; };
		std::vector<put> puts;
		const int across = int(float(box.w) / box.cx), high = int(float(s->cell) * box.cy);
		int tw = 0, th = 0, x = 0, y = 0;   // as large as it is scaled
		for (uint32_t cp : code_points(txt)) {
			const bool ends = cp == '\r' || cp == '\n';
			const int c = int(cp) - 32, w = c >= 0 && c < int(s->widths.size()) ? s->widths[size_t(c)] : 0;
			if (!ends && w <= 0) continue;
			puts.push_back({ ends ? -1 : c, w, 0, 0 });
			const int sw = int(float(w) * box.cx);
			if (ends || box.w < x + sw) {
				y += th;
				x = th = 0;
			}
			if (ends) continue;
			x += sw;
			tw = std::max(tw, x);
			th = high;
		}
		th += y;
		const int x0 = hj == 2 ? std::max(0, (box.w - tw) / 2) : hj == 3 ? std::max(0, box.w - tw) : 0;
		const int y0 = vj == 2 ? std::max(0, (box.h - th) / 2) : vj == 3 ? std::max(0, box.h - th) : 0;
		const int bw = o->geo.w, bh = o->geo.h;
		int l = bw, t = bh, r = 0, b = 0, line = 0;
		x = x0;
		y = y0;
		for (put &p : puts) {
			if (p.c < 0 || across < x + p.w) {
				y += line;
				x = x0;
				line = 0;
			}
			if (p.c < 0) continue;
			p.x = x;
			p.y = y;
			x += p.w;
			line = s->cell;
			l = std::min(l, p.x);
			t = std::min(t, p.y);
			r = std::max(r, std::min(bw, x));
			b = std::max(b, std::min(bh, y + s->cell));
		}
		if (r <= l || b <= t) return nullptr;
		at = box;
		at.x += int(std::lround(float(l) * box.cx));
		at.y += int(std::lround(float(t) * box.cy));
		at.w = std::max(1, int(std::lround(float(r - l) * box.cx)));
		at.h = std::max(1, int(std::lround(float(b - t) * box.cy)));
		std::string key = "sprite\x1f" + font_id + "\x1f" + std::to_string(frame) + "\x1f" + std::to_string(r - l) + "x" + std::to_string(b - t);
		for (const put &p : puts)
			if (p.c >= 0) key += "\x1f" + std::to_string(p.c) + "," + std::to_string(p.x - l) + "," + std::to_string(p.y - t);
		auto it = texts.find(key);
		if (it != texts.end()) return it->second;
		auto e = std::make_shared<av_bitmap>();
		e->w = r - l;
		e->h = b - t;
		e->px.assign(size_t(e->w) * size_t(e->h), 0);
		const av_bitmap &a = *s->atlas;
		for (const put &p : puts) {
			if (p.c < 0) continue;
			const int sx = (p.c % 10) * s->cell, sy = (p.c / 10) * s->cell, dx = p.x - l, dy = p.y - t;
			for (int j = 0; j < s->cell && sy + j < a.h && dy + j < e->h; j++)
				for (int k = 0; k < p.w && sx + k < a.w && dx + k < e->w; k++)
					e->px[size_t(dy + j) * size_t(e->w) + size_t(dx + k)] = a.px[size_t(sy + j) * size_t(a.w) + size_t(sx + k)];
		}
		return cache_text(key, e);
	}

	// a colour with no alpha at all is one without transparency
	static rgba seen(rgba c)
	{
		if (c.a == 0) c.a = 255;
		return c;
	}

	// where a text is: its box as wide and high as its size says (its parent's, when it has none), its picture in
	// there as it is justified, squeezed when it does not fit
	const text_at &text_here(av_obj *o, const av_rect &in)
	{
		obj_rt &r = rt(o);
		const av_rect &was = r.text_in;
		if (r.text_known && r.text_tick == sc.tick_count() && r.text_changes == sc.changes() && was.x == in.x && was.y == in.y && was.w == in.w
			&& was.h == in.h && was.cx == in.cx && was.cy == in.cy) return r.text;
		r.text = place_text(o, in);
		r.text_in = in;
		r.text_tick = sc.tick_count();
		r.text_changes = sc.changes();
		r.text_known = true;
		return r.text;
	}

	text_at place_text(av_obj *o, const av_rect &in)
	{
		text_at t;
		std::string txt;
		if (!text_lines(o, txt)) return t;
		const av_obj *top = o;
		while (top->parent) top = top->parent;
		screen_w = top->geo.w;
		const av_geom &g = o->geo;
		const float cx = g.sx * in.cx, cy = g.sy * in.cy;
		const int bw = int(float(g.w) * cx), bh = int(float(g.h) * cy);
		if (bw <= 0 || bh <= 0) return t;
		av_rect &r = t.r;
		r.cx = cx;
		r.cy = cy;
		r.x = in.x + (g.ax == 1 ? int(float(g.x) * in.cx) : bw > in.w ? 0 : g.ax == 2 ? (in.w - bw) / 2 : in.w - bw);
		r.y = in.y + (g.ay == 1 ? int(float(g.y) * in.cy) : bh > in.h ? 0 : g.ay == 2 ? (in.h - bh) / 2 : in.h - bh);
		if (txt.empty()) {   // it takes all of its box, and hides what is below
			r.w = bw;
			r.h = bh;
			t.ok = true;
			return t;
		}
		const json h = sc.get(o, "hjustify"), v = sc.get(o, "vjustify"), as = sc.get(o, "autoscale");
		int hj = h.is_null() ? g.tx : justify(h, "right"), vj = v.is_null() ? g.ty : justify(v, "bottom");
		const std::string how = v16 && as.is_string() ? as.get<std::string>() : std::string();
		const bool fit_w = how == "overflow" || how == "overflowWidth", fit_h = how == "overflow" || how == "overflowHeight";
		const std::string font_id = sc.str(o, "font", "default_font");
		const av_obj *fobj = font_obj(font_id);
		if (fobj && sc.str(fobj, "type") == "SpriteFont") {
			t.box = av_rect(r);
			t.box.w = bw;
			t.box.h = bh;
			t.boxed = true;
			t.sprite = sprite_text(fobj, font_id, txt, o, t.box, hj, vj, r);
			t.part = r;
			t.ok = t.sprite != nullptr;
			return t;
		}
		if (fobj && sc.str(fobj, "type") != "TrueType") fobj = sc.font("default_font");
		font_t *f = font_file(fobj ? sc.str(fobj, "pathname", "fonts/Impact.ttf") : std::string("fonts/Impact.ttf"));
		if (!f) return t;
		t.font = f;
		t.size = std::max(1, std::min(2000, int(fobj ? sc.num(fobj, "pointSize", 36) : 36)));
		if (v16 && fobj) {
			const std::string s = sc.str(fobj, "fontStyle");
			t.style = s == "italic" ? k_italic : s == "underline" ? k_underline : 0;
		}
		t.border = std::max(0, std::min(100, int(sc.num(o, "borderWidth", 0))));
		t.lay = layout(f, t.size, t.style, t.border, txt, bw, hj, fit_w);
		const int tw = t.lay->w, th = t.lay->h, left = t.lay->x, part = t.lay->part;
		if (tw <= 0 || th <= 0) return t;
		int pw = tw, ph = th;
		if (as.is_boolean() && as.get<bool>()) {
			pw = bw;
			ph = bh;
		}
		if (fit_w && bw < pw) {
			pw = bw;
			hj = 1;
		}
		if (fit_h && bh < ph) {
			ph = bh;
			vj = 1;
		}
		int pad[4] = { 0, 0, 0, 0 };   // top, right, bottom, left
		if (v16) {
			const json p = sc.get(o, "padding");
			static const char *const side[4] = { "padding-top", "padding-right", "padding-bottom", "padding-left" };
			for (size_t i = 0; i < 4; i++) {
				if (p.is_array() && i < p.size()) pad[i] = int(av_scene::to_num(p[i], 0));
				pad[i] = int(sc.num(o, side[i], pad[i]));
			}
		}
		r.w = std::min(bw, int(cx * float(pw)));
		r.h = std::min(bh, int(cy * float(ph)));
		r.x += hj == 2 ? (bw - r.w) / 2 : hj == 3 ? bw - r.w - pad[1] : pad[3];
		r.y += vj == 2 ? (bh - r.h) / 2 : vj == 3 ? bh - r.h - pad[2] : pad[0];
		t.part = r;
		if (part < tw) {
			const auto at = [&](int x) { return int(std::lround(double(x) * r.w / tw)); };
			t.part.x = r.x + at(left);
			t.part.w = at(left + part) - at(left);
		}
		t.ok = r.w > 0 && r.h > 0;
		return t;
	}

	// the picture of a text's lines (of the part they take); shadow: all of it in one colour
	std::shared_ptr<av_bitmap> text_picture(av_obj *o, const text_at &t, const rgba *shadow)
	{
		if (!t.lay || t.lay->part <= 0) return nullptr;
		const layout_t &l = *t.lay;
		rgba fill { 0, 0, 0, 255 }, edge { 0, 0, 0, 255 };
		if (!color(sc.subst(o->ink), fill)) fill = rgba { 0, 0, 0, 255 };
		if (!color(sc.get(o, "borderColor"), edge)) edge = rgba { 0, 0, 0, 255 };
		if (shadow) fill = edge = rgba { shadow->r, shadow->g, shadow->b, 255 };
		fill = seen(fill);
		edge = seen(edge);
		char ck[160];
		snprintf(ck, sizeof ck, "%p,%d,%d,%d,%d\x1f%d,%d,%d,%d\x1f%d,%d,%d,%d", static_cast<const void *>(t.font), t.size, t.style, t.border, l.h, fill.r, fill.g, fill.b, fill.a,
			edge.r, edge.g, edge.b, edge.a);
		std::string key = ck;
		for (const std::vector<text_line> *lines : { &l.lines, &l.fill })
			for (const text_line &a : *lines) {
				key += "\x1f" + std::to_string(a.x - l.x) + ",";
				key.append(reinterpret_cast<const char *>(a.cps.data()), a.cps.size() * sizeof(uint32_t));
			}
		auto it = texts.find(key);
		if (it != texts.end()) return it->second;
		const int w = l.part, h = l.h;
		if (w > 16384 || h > 16384) return nullptr;
		font_t *f = const_cast<font_t *>(t.font);
		std::vector<uint8_t> in(size_t(w) * size_t(h)), out;
		put_lines(in, w, h, f, t.size, t.style, t.border > 0 ? l.fill : l.lines, l.x, t.border, 0);
		if (t.border > 0) {
			out.resize(in.size());
			put_lines(out, w, h, f, t.size, t.style, l.lines, l.x, t.border, t.border);
		}
		auto e = std::make_shared<av_bitmap>();
		e->w = w;
		e->h = h;
		e->px.resize(in.size());
		// (the display program does not put a fill of less than half on an outline at all)
		const uint32_t fa = t.border > 0 && fill.a < 128 ? 0u : uint32_t(fill.a);
		const uint32_t fr = uint32_t(fill.r), fg = uint32_t(fill.g), fb = uint32_t(fill.b), er = uint32_t(edge.r), eg = uint32_t(edge.g), eb = uint32_t(edge.b);
		for (size_t i = 0; i < in.size(); i++) {
			const uint32_t F = in[i] * fa / 255;
			if (t.border <= 0) {
				e->px[i] = premul(fr, fg, fb, F);
				continue;
			}
			// the fill over the outline
			const uint32_t under = 255 - F, O = out[i] * uint32_t(edge.a) / 255;
			e->px[i] = premul((fr * F + er * under + 127) / 255, (fg * F + eg * under + 127) / 255, (fb * F + eb * under + 127) / 255, F + O * under / 255);
		}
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
		const json see = sc.get(o, "transparent");   // the word true alone, and not in 1.1.3
		r.dec = av_video::open(b, ext, r.loop, 0, 0, v16 && see.is_boolean() && see.get<bool>());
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

	// a text's lines are drawn: they stood still while something above hid them
	void drawn_again(av_obj *o)
	{
		obj_rt &r = rt(o);
		if (r.drawn + 1 != draws && prev_tick > r.last_tick) {
			r.start_tick += prev_tick - r.last_tick;
			r.text_known = false;
		}
		r.drawn = draws;
		r.last_tick = draw_tick;
	}

	// the frames the clock has reached since the video started. While something above hides it (covered) it runs on in
	// 1.6B and 1.7.1, to the end of the pass at most: the frames gone by meanwhile are not counted, the end's callbacks
	// come when it shows; in 1.1.3 it stands still. Paused before its first picture came: that one still shows and
	// stays, but not in 1.7.1
	void video_advance(av_obj *o, bool covered = false)
	{
		obj_rt &r = rt(o);
		if (o->restart) video_start(o);
		if (!r.dec) return;
		const bool paused = sc.flag(o, "paused", false);
		if (paused && !covered && !v171 && r.shown < 0) {
			r.t0 = now;
			r.pause_t = -1;
		} else if (paused || (covered && !v16)) {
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
			if (r.cbs.count(int(r.in_pass)) && (v171 || !pass)) r.due.push_back(int(r.in_pass));   // (before 1.7.1: the first pass's 0 only)
			if (r.waits) return;
		}
	}

	// ------------------------------------------------------------ drawing
	// each drawing first makes the list of what it draws, bottom up (fill_rect, blit); draw_ops() then draws it
	void fill_rect(int X, int Y, int w, int h, const rgba &c, int alpha)
	{
		if (c.a * alpha / 255 <= 0) return;
		op_t o;
		o.X = X;
		o.Y = Y;
		o.w = w;
		o.h = h;
		o.c = c;
		o.alpha = alpha;
		ops.push_back(std::move(o));
	}
	void blit(const std::shared_ptr<const av_bitmap> &bm, const av_rect &at, int alpha, double angle, int px, int py, int flip,
		int sx, int sy, int sw, int sh, std::shared_ptr<scaled_t> &kept)
	{
		if (alpha <= 0 || at.w <= 0 || at.h <= 0 || bm->w <= 0 || bm->h <= 0) return;
		if (!kept) kept = std::make_shared<scaled_t>();
		op_t o;
		o.bm = bm;
		o.X = at.x;
		o.Y = at.y;
		o.w = at.w;
		o.h = at.h;
		o.alpha = alpha;
		o.angle = angle;
		o.px = px;
		o.py = py;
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
		if (o.alpha < 255 || (o.bm ? !o.bm->opaque || turned(o.angle) : o.c.a < 255)) return false;
		return o.X <= 0 && o.Y <= 0 && o.X + o.w >= W && o.Y + o.h >= H;
	}

	// the list drawn; false: the screen has it already
	bool draw_ops(shown_t &last)
	{
		const bool same = dst == last.dst && W == last.W && H == last.H && ops.size() == last.ops.size()
			&& std::equal(ops.begin(), ops.end(), last.ops.begin(), [](const op_t &a, const op_t &b) { return a.same(b); });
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
			if (o.bm) draw_picture(*o.bm, o);
			else draw_rect(o.X, o.Y, o.w, o.h, o.c, o.alpha);
		}
		last.ops.swap(ops);
		last.dst = dst;
		last.W = W;
		last.H = H;
		drawn++;
		return true;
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
			if ((s >> 24) == 255) std::fill(row + x0, row + x1, s & 0x00FFFFFFu);
			else over_row(row + x0, line.data(), x1 - x0, 255);
		}
	}

	void border_rect(int X, int Y, int w, int h, int bw, const rgba &c, int alpha)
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

	// a picture (its part sx,sy,sw,sh) into its rectangle: scaled (bilinear), turned angle degrees clockwise about
	// px, py in the rectangle, flipped (1 across, 2 up and down)
	void draw_picture(const av_bitmap &bm, const op_t &op)
	{
		const uint32_t kk = uint32_t(std::min(op.alpha, 255));
		const int sx = std::max(0, std::min(op.sx, bm.w - 1)), sy = std::max(0, std::min(op.sy, bm.h - 1));
		const int sw = std::max(1, std::min(op.sw, bm.w - sx)), sh = std::max(1, std::min(op.sh, bm.h - sy));
		const int dx = op.X, dy = op.Y, dw = op.w, dh = op.h, flip = op.flip;
		const bool turned = impl::turned(op.angle);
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
		const double rad = op.angle * 3.14159265358979323846 / 180.0, cs = std::cos(rad), sn = std::sin(rad);
		const double mx = dw / 2.0 - op.px, my = dh / 2.0 - op.py;   // its middle, from what it turns about
		const double cx = dx + op.px + mx * cs - my * sn, cy = dy + op.py + mx * sn + my * cs;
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

	int flip_of(av_obj *o) { return (sc.flag(o, "flip_x", false) ? 1 : 0) | (sc.flag(o, "flip_y", false) ? 2 : 0); }

	// sourceRect [x, y, w, h]: only that part of the picture, drawn as large as all of it
	void source_rect(av_obj *o, int bw, int bh, int &sx, int &sy, int &sw, int &sh)
	{
		sx = sy = 0;
		sw = bw;
		sh = bh;
		const json r = sc.get(o, "sourceRect");
		if (!r.is_array() || r.size() != 4) return;
		sx = int(av_scene::to_num(r[0], 0));
		sy = int(av_scene::to_num(r[1], 0));
		sw = std::max(1, std::min(int(av_scene::to_num(r[2], 1)), bw - sx));
		sh = std::max(1, std::min(int(av_scene::to_num(r[3], 1)), bh - sy));
	}

	// alpha 0-255, within its parent's: whole numbers (one with a fraction is 0, as the display program reads it)
	int alpha_of(av_obj *o, int in)
	{
		const json v = sc.get(o, "alpha");
		long long a = 255;
		if (v.is_number_integer()) a = v.get<long long>();
		else if (v.is_string()) a = strtol(v.get_ref<const std::string &>().c_str(), nullptr, 10);
		else if (!v.is_null()) a = 0;
		return int(float(std::max<long long>(0, std::min<long long>(255, a))) * (float(in) / 255.0f));
	}

	// an object's rectangle on the screen; false: not known (a picture that is not there, a text that is empty)
	bool rect_of(av_obj *o, const av_rect &in, av_rect &r)
	{
		if (o->kind == "Text") {
			const text_at &t = text_here(o, in);
			r = t.boxed ? t.box : t.r;
			return t.ok || t.boxed;
		}
		const av_geom &g = o->geo;
		int w = g.w, h = g.h;
		const bool video = o->kind == "Video";
		if (o->kind == "Image" && !(w && h)) {
			if (!image_size(image_path(o), w, h)) return false;
		} else if (video && !sc.flag(o, "autoscale", true)) {
			const std::shared_ptr<const av_bitmap> f = rt(o).frame;
			if (!f) return false;
			w = f->own_w ? f->own_w : f->w;
			h = f->own_h ? f->own_h : f->h;
		}
		r = av_within(in, g, w, h);
		if (video && g.ax != 1 && r.w > in.w) r.x = 0;
		if (video && g.ay != 1 && r.h > in.h) r.y = 0;
		return true;
	}

	// what a picture turns about, from its top-left: from 1.6B on its middle, if centerPoint is "center" (scaled once
	// more, as the display program has it); else a point as far from its corner as its middle is from its parent's
	void turn_point(av_obj *o, const av_rect &r, int &x, int &y)
	{
		const json cp = sc.get(o, "centerPoint");
		x = r.w / 2;
		y = r.h / 2;
		if (v16 && cp.is_string() && cp.get_ref<const std::string &>() == "center") {
			x = int(float(x) * r.cx);
			y = int(float(y) * r.cy);
			return;
		}
		x += int(float(o->geo.x) * r.cx);
		y += int(float(o->geo.y) * r.cy);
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
		if (o->kind == "Video") return rt(o).frame != nullptr;
		if (o->kind == "Rectangle") return rect_fill(o).a == 255;
		if (o->kind == "Image") {
			const std::shared_ptr<av_bitmap> bm = image_current(o);
			return bm && bm->opaque;
		}
		return o->kind == "Text";
	}

	void uncover(std::vector<av_obj *> &kids, const av_rect &in)
	{
		const auto holds = [](const av_rect &a, const av_rect &b) {
			return a.x <= b.x && a.y <= b.y && a.x + a.w >= b.x + b.w && a.y + a.h >= b.y + b.h;
		};
		std::vector<av_rect> over;   // those of the solid ones so far, from the top down
		for (size_t i = kids.size(); i-- > 0;) {
			av_obj *o = kids[i];
			av_rect r;
			bool gone = false;
			if (!over.empty() && rect_of(o, in, r))
				for (const av_rect &a : over) if (holds(a, r)) { gone = true; break; }
			if (gone) {
				kids.erase(kids.begin() + std::ptrdiff_t(i));
				continue;
			}
			if (i > 0 && solid(o) && rect_of(o, in, r)) over.push_back(r);
		}
	}

	void draw_children(av_obj *o, const av_rect &in, int alpha)
	{
		std::vector<av_obj *> kids = sc.layers(o);
		uncover(kids, in);
		for (av_obj *c : kids) {
			try {
				draw_node(c, in, alpha);
			} catch (const std::exception &e) {
				sc.warn_once("draw:" + c->id, "display: drawing " + c->id + " failed: " + e.what());
			}
		}
	}

	void draw_node(av_obj *o, const av_rect &in, int alpha)
	{
		const std::string &k = o->kind;
		av_rect r;
		if (k == "Container") {
			draw_children(o, av_within(in, o->geo, o->geo.w, o->geo.h), alpha_of(o, alpha));
		} else if (k == "Rectangle") {
			if (!rect_of(o, in, r)) return;
			const int a = v16 ? alpha_of(o, alpha) : 255;
			fill_rect(r.x, r.y, r.w, r.h, rect_fill(o), a);
			const int bw = int(sc.num(o, "borderWidth", 0));
			rgba c;
			if (!color(sc.get(o, "borderColor"), c)) c = rgba { 255, 255, 255, 255 };
			border_rect(r.x, r.y, r.w, r.h, bw, c, a);
		} else if (k == "Image" || k == "Video") {
			std::shared_ptr<const av_bitmap> bm;
			if (k == "Image") {
				bm = image_current(o);
			} else {
				video_advance(o);
				rt(o).drawn = draws;
				bm = rt(o).frame;   // an ended video keeps showing its last frame
			}
			if (!bm || !rect_of(o, in, r)) return;
			// the video's own size counts, also when its decoder scaled the frame already
			const int own_w = bm->own_w ? bm->own_w : bm->w, own_h = bm->own_h ? bm->own_h : bm->h;
			int sx, sy, sw, sh, px = 0, py = 0;
			source_rect(o, own_w, own_h, sx, sy, sw, sh);
			const bool part = sw != own_w || sh != own_h;
			if (bm->own_w) {   // the same part of the scaled frame
				const double kx = double(bm->w) / own_w, ky = double(bm->h) / own_h;
				sx = int(std::lround(sx * kx));
				sy = int(std::lround(sy * ky));
				sw = std::max(1, int(std::lround(sw * kx)));
				sh = std::max(1, int(std::lround(sh * ky)));
			}
			if (k == "Video") scale_there(rt(o), r, part);
			const double angle = sc.num(o, "angle", 0.0);
			if (turned(angle)) turn_point(o, r, px, py);
			blit(bm, r, alpha_of(o, alpha), angle, px, py, flip_of(o), sx, sy, sw, sh, rt(o).kept[0]);
		} else if (k == "Text") {
			drawn_again(o);
			o->dirty = false;
			const text_at t = text_here(o, in);
			if (!t.ok) return;
			const int a = alpha_of(o, alpha);
			const double sox = v171 ? sc.num(o, "shadowOffsetX", 0) : 0, soy = v171 ? sc.num(o, "shadowOffsetY", 0) : 0;
			if (sox || soy) {
				rgba c { 0, 0, 0, 128 };
				color(sc.get(o, "shadowColor"), c);
				if (const std::shared_ptr<av_bitmap> bm = text_picture(o, t, &c)) {
					av_rect at = t.part;
					at.x += int(std::lround(sox * t.r.cx));
					at.y += int(std::lround(soy * t.r.cy));
					blit(bm, at, a * c.a / 255, 0, 0, 0, 0, 0, 0, bm->w, bm->h, rt(o).kept[1]);
				}
			}
			const std::shared_ptr<const av_bitmap> bm = t.sprite ? t.sprite : std::shared_ptr<const av_bitmap>(text_picture(o, t, nullptr));
			if (bm) blit(bm, t.part, a, 0, 0, 0, 0, 0, 0, bm->w, bm->h, rt(o).kept[0]);
		}
	}

	// a video shown whole at one size for a few frames: its decoder may scale the next ones there. While the size
	// changes, or only a part shows, they come at their own
	void scale_there(obj_rt &r, const av_rect &at, bool part)
	{
		if (!r.dec) return;
		const bool fits = !part && at.w > 0 && at.h > 0 && at.w <= 2 * W && at.h <= 2 * H;
		if (fits && at.w == r.want_w && at.h == r.want_h) r.want_n = std::min(r.want_n + 1, 1000);
		else r.want_n = 0;
		r.want_w = at.w;
		r.want_h = at.h;
		if (r.want_n == 2) r.dec->want(at.w, at.h);
		else if (r.want_n == 0) r.dec->want(0, 0);
	}
};

av_draw::av_draw(av_scene &scene, av_files &files, int version) : m(new impl(scene, files, version)) {}
av_draw::~av_draw() {}

void av_draw::shown(av_obj *o)
{
	if (o->kind == "Video") {
		m->now = now_s();
		if (!m->v171) m->rt(o).frame.reset();   // (1.7.1 shows its old picture until the first one comes)
		m->video_start(o);
	} else if (o->kind == "Text") {
		obj_rt &r = m->rt(o);
		r.start_tick = m->sc.next_shown();
		r.last_tick = r.start_tick - 1;
		r.drawn = 0;
		r.started = true;
		r.text_known = false;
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

void av_draw::uncover(std::vector<av_obj *> &layers, const av_rect &in) { m->uncover(layers, in); }

void av_draw::frame(av_obj *o)
{
	if (o->kind == "Image") return m->series_frame(o);
	m->now = now_s();
	m->video_advance(o);
	m->video_callbacks(o);
}

void av_draw::draw(std::vector<av_out> &screens)
{
	m->now = now_s();
	m->draws++;
	m->prev_tick = m->draw_tick;
	m->draw_tick = m->sc.tick_count();
	for (av_out &s : screens) {
		m->dst = s.dst;
		m->W = s.width;
		m->H = s.height;
		m->ops.clear();
		m->draw_children(s.root, m->sc.container_rect(s.root), 255);
		s.fresh = m->draw_ops(m->on_screen[s.root]);
	}
	for (av_obj *o : m->playing)
		if (m->rt(o).drawn != m->draws) m->video_advance(o, true);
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
