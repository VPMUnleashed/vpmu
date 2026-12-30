// license:BSD-3-Clause

// libproc_native.so - preloaded (LD_PRELOAD) under a game that is a Linux program of its own (Pinball Brothers' Alien:
// pinprog and vidprog), run natively on Linux, inside bubblewrap, by VPMU's P-ROC game starter (proc_game.cpp). It is
// the Linux side of what VPMU's ELF host does for such a program on Windows (src/proc/elf), for the two things that
// are not files: the program's windows and its sound. libspooky_host.so, preloaded before it, gives the boards'
// serial lines (pseudo-terminals carried to VPMU), keeps the program from starting others and ends it with VPMU (its
// lifeline).
//
//   1. The windows (as elf_sdl.cpp). The image's SDL2 draws into X11 windows on the cabinet's screens; here SDL's
//      video stays off, a window the game makes is a record of ours, and its renderer is SDL's own software renderer
//      drawing into a picture of the window's size, so the game's drawing is the image's own code. At each
//      SDL_RenderPresent the picture goes into the block VPMU made for a window of its size (VPMU_PROC_FRAMES:
//      "<block>=<w>x<h> ...", spooky_frames.h). The screens are the cabinet's, side by side from the left
//      (VPMU_ELF_SCREENS "1366x768,800x480"); a window's picture is the part of it its screen shows. A renderer the game
//      asked to wait for the screen's refresh presents at 60 frames a second. SDL 1.2 (pinprog's) has SDL_Init and
//      SDL_ShowCursor too: those calls go to it as they are.
//      Where SDL's offscreen driver starts (EGL on the computer's GPU, no window system: SDL 2.0.16 and later), the
//      game's windows are SDL's own on it and its renderer SDL's GLES2 one, so the game draws as on its cabinet's GPU
//      (Predator's 1920x1080 layers over its videos are too much for SDL's software blending); each present is read
//      back into the block the same way. Elsewhere, or with VPMU_NATIVE_GPU=0, the software renderer above.
//   2. The sound (as elf_dsp.cpp). SDL 1.2's OSS driver (SDL_AUDIODRIVER=dsp, AUDIODEV=/dev/dsp) opens /dev/dsp, sets it
//      up with OSS's ioctls and writes its mix there. Here /dev/dsp is a pipe whose other end a thread of ours reads
//      into VPMU's sound ring (VPMU_PROC_SOUND, proc_sound_ring.h), for PinMAME's sound: a write waits while the ring
//      holds a fragment and 1024 frames more, as OSS's would while its fragments are full. When VPMU does not read
//      (no sound in PinMAME), or the format is not 44.1 kHz stereo 16-bit, the sound is dropped at its own pace.
//
//   3. The program's own path (/proc/self/exe), for one started by this computer's ELF interpreter (VPMU_NATIVE_EXE).
//
//   4. What the program asks of its machine as its root: its memory is not locked, and its "date" reads the clock.
//
//   5. Calls whose stack is 8 off System V's alignment, from code added to a program by hand (Heighway Pinball's Alien 1.8,
//      a second code segment): see below. VPMU_NATIVE_ALIGN=0/1: never / for any program.
//
//   VPMU_NATIVE_LOG=1 logs each window's first frames; the lines go to the program's error output (its log).

#include "../../spooky/spooky_frames.h"
#include "../proc_sound_ring.h"

#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <pthread.h>
#include <stdarg.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#define EXPORT extern "C" __attribute__((visibility("default")))

namespace {

void log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void log(const char *fmt, ...)
{
	char line[600];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(line, sizeof line - 1, fmt, ap);
	va_end(ap);
	if (n < 0) return;
	if (n > int(sizeof line) - 2) n = int(sizeof line) - 2;
	line[n++] = '\n';
	const ssize_t w = write(2, line, size_t(n));
	(void)w;
}

uint64_t now_ns()
{
	timespec t {};
	clock_gettime(CLOCK_MONOTONIC, &t);
	return uint64_t(t.tv_sec) * 1000000000ull + uint64_t(t.tv_nsec);
}

void sleep_ns(uint64_t ns)
{
	timespec t { time_t(ns / 1000000000ull), long(ns % 1000000000ull) };
	while (nanosleep(&t, &t) != 0 && errno == EINTR) {}
}

// the function the program would have called, in the library after this one
template <typename F> F next(const char *name)
{
	return reinterpret_cast<F>(dlsym(RTLD_NEXT, name));
}

// ---------------------------------------------------------------------------------------------------- 1. the windows

constexpr uint32_t k_init_video = 0x20, k_init_events = 0x4000;
constexpr uint32_t k_renderer_vsync = 0x4;
constexpr uint32_t k_argb8888 = 0x16362004;   // SDL_PIXELFORMAT_ARGB8888: B G R A in memory
constexpr uint32_t k_rgb888 = 0x16161804;     // SDL_PIXELFORMAT_RGB888: an X screen's
constexpr uint64_t k_frame_ns = 16666667;     // 60 Hz
constexpr uint32_t k_window_magic = 0x574d5056;   // "VPMW"

// the program's SDL is SDL2 (vidprog), not SDL 1.2 (pinprog): SDL2 has windows
bool sdl2()
{
	static const bool is = dlsym(RTLD_NEXT, "SDL_CreateWindow") != nullptr;
	return is;
}

struct screen { int x, y, w, h; };
const std::vector<screen> &cabinet_screens()
{
	static const std::vector<screen> list = [] {
		std::vector<screen> l;
		const char *spec = getenv("VPMU_ELF_SCREENS");
		const std::string all = spec && *spec ? spec : "1366x768 480x480";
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
	bool open = false, taken = false;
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
std::unordered_map<void *, window *> g_offscreen;   // SDL's own windows (on the GPU): their records
bool g_video = false;   // the game started SDL's video (ours)
bool g_gpu = false;     // its video is SDL's, on its offscreen driver: the game draws on the GPU
bool g_trace = false;

const char *sdl_error()
{
	static const auto f = next<const char *(*)()>("SDL_GetError");
	return f ? f() : "";
}
int set_error(const char *text)
{
	static const auto f = next<int (*)(const char *, ...)>("SDL_SetError");
	if (f) f("%s", text);
	return -1;
}

// SDL's video, first: on SDL's offscreen driver (EGL, no window system), the game's renderer then on the GPU
// (VPMU_NATIVE_GPU=0: never). Returns real's result, or -2 when this is not for it
template <typename F> int gpu_init(F real, uint32_t flags)
{
	{
		std::lock_guard<std::mutex> l(g_mu);
		if (!(flags & k_init_video) || g_gpu) return -2;
		if (g_video) return -2;   // tried, and it was not to be
	}
	const char *no = getenv("VPMU_NATIVE_GPU");
	if (no && strcmp(no, "0") == 0) return -2;
	setenv("SDL_VIDEODRIVER", "offscreen", 1);
	if (!getenv("SDL_RENDER_DRIVER")) setenv("SDL_RENDER_DRIVER", "opengles2", 1);
	const int r = real(flags);
	std::lock_guard<std::mutex> l(g_mu);
	g_video = true;
	if (r == 0) {
		g_gpu = true;
		log("[native] SDL's video: its offscreen driver, the game's drawing on the GPU");
		return 0;
	}
	log("[native] SDL's offscreen video does not start (%s): the game draws in software", sdl_error());
	unsetenv("SDL_VIDEODRIVER");
	return -2;
}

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

// VPMU's blocks, once (under g_mu)
void read_blocks()
{
	if (g_blocks_read) return;
	g_blocks_read = true;
	g_trace = getenv("VPMU_NATIVE_LOG") && atoi(getenv("VPMU_NATIVE_LOG")) == 1;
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
		log("[native] VPMU's block for a %ux%u window: %s%s", w, h, b->name.c_str(), b->open ? "" : " (not opened)");
		g_blocks.push_back(std::move(b));
	}
	if (g_blocks.empty()) log("[native] no blocks for the game's windows (VPMU_PROC_FRAMES): their pictures go nowhere");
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
	const std::vector<screen> &all = cabinet_screens();
	auto on_screen = [&](int which) {
		const uint32_t kind = uint32_t(win.x) & 0xFFFF0000u;
		const int d = kind == 0x1FFF0000u || kind == 0x2FFF0000u ? int(win.x & 0xFFFF) : -1;
		const screen &sc = all[size_t(which)];
		const screen &on = d >= 0 && d < int(all.size()) ? all[size_t(d)] : sc;
		const int x = place(win.x, win.w, on.x, on.w), y = place(win.y, win.h, on.y, on.h);
		const int l = std::max(x, sc.x), t = std::max(y, sc.y);
		const int r = std::min(x + win.w, sc.x + sc.w), b = std::min(y + win.h, sc.y + sc.h);
		return r > l && b > t ? rect { l - x, t - y, r - l, b - t } : rect { 0, 0, 0, 0 };
	};
	rect best = { 0, 0, 0, 0 };
	for (int i = 0; i < int(all.size()); i++) {
		const rect c = on_screen(i);
		if (int64_t(c.w) * c.h > int64_t(best.w) * best.h) best = c;
	}
	return best.w ? best : rect { 0, 0, win.w, win.h };
}

// a window of the game's: one of ours, or SDL's own on the GPU (under g_mu)
window *window_of(void *p)
{
	if (!p) return nullptr;
	if (g_gpu) {
		const auto it = g_offscreen.find(p);
		return it == g_offscreen.end() ? nullptr : it->second;
	}
	window *w = static_cast<window *>(p);
	return w->magic == k_window_magic ? w : nullptr;
}

// ---------------------------------------------------------------------------------------------------- 2. the sound

// OSS (linux/soundcard.h)
constexpr int k_afmt_u8 = 0x08, k_afmt_s16_le = 0x10;
constexpr unsigned long k_reset = 0x00005000, k_sync = 0x00005001, k_speed = 0xc0045002, k_stereo = 0xc0045003,
	k_getblksize = 0xc0045004, k_setfmt = 0xc0045005, k_channels = 0xc0045006, k_post = 0x00005008,
	k_subdivide = 0xc0045009, k_setfragment = 0xc004500a, k_getfmts = 0x8004500b, k_getospace = 0x8010500c,
	k_nonblock = 0x0000500e, k_getcaps = 0x8004500f, k_gettrigger = 0x80045010, k_settrigger = 0x40045010,
	k_getodelay = 0x80045017, k_getversion = 0x80044d76;
constexpr int k_cap_trigger = 0x1000, k_cap_batch = 0x200;

struct dsp {
	std::mutex mu;
	int fmt = k_afmt_u8, channels = 1, rate = 8000;   // OSS's defaults
	unsigned frag_shift = 12;
	int read_end = -1;
	vpmu_proc_sound::ring ring;
	bool ring_checked = false, ring_mode = false, reader_gone = false;
	uint64_t reader_seen = 0, reader_at = 0, written = 0;

	size_t frag_bytes() const { return size_t(1) << frag_shift; }
	size_t frame_bytes() const { return size_t(channels) * (fmt == k_afmt_s16_le ? 2 : 1); }
	// what may wait in the ring: a fragment, and 1024 frames more
	uint64_t ring_depth() const { return std::max<uint64_t>(frag_bytes() / 4, 1024) + 1024; }

	// the ring's when VPMU plays the sound and the format is its own; once for each format the game sets (under mu)
	bool use_ring()
	{
		if (ring_checked) return ring_mode;
		ring_checked = true;
		ring_mode = false;
		const char *name = getenv("VPMU_PROC_SOUND");
		if (!name || !*name) { log("[native] /dev/dsp: no VPMU sound ring: the sound is dropped"); return false; }
		if (!(fmt == k_afmt_s16_le && channels == 2 && rate == int(vpmu_proc_sound::k_rate))) {
			log("[native] /dev/dsp: %d Hz, %d channels, %d bits is not PinMAME's sound: dropped", rate, channels, fmt == k_afmt_s16_le ? 16 : 8);
			return false;
		}
		if (!ring.is_open() && !ring.open(name)) { log("[native] /dev/dsp: VPMU's sound ring %s is not there", name); return false; }
		if (!ring.claim()) { log("[native] /dev/dsp: another program plays into VPMU's sound: dropped"); return false; }
		ring_mode = true;
		reader_seen = ring.read_count();
		reader_at = now_ns();
		log("[native] /dev/dsp: into PinMAME's sound, 44100 Hz stereo, fragments of %zu bytes", frag_bytes());
		return true;
	}

	// what the program wrote, a piece at a time: into the ring at PinMAME's pace, else dropped at its own
	void take(const uint8_t *p, size_t n)
	{
		std::unique_lock<std::mutex> l(mu);
		written += n;
		if (!use_ring()) {
			const double ns = 1e9 * double(n) / double(frame_bytes() * size_t(rate));
			l.unlock();
			sleep_ns(uint64_t(ns));
			return;
		}
		const int16_t *s = reinterpret_cast<const int16_t *>(p);
		size_t frames = n / 4, sent = 0;
		while (sent < frames) {
			const uint64_t q = ring.queued(), depth = ring_depth();
			if (q < depth) {
				sent += ring.write(s + sent * 2, std::min<size_t>(frames - sent, size_t(depth - q)));
				continue;
			}
			// full: VPMU reads at PinMAME's pace. Not read for a while: no sound in PinMAME, so dropped at its pace
			const uint64_t now = now_ns(), r = ring.read_count();
			if (r != reader_seen) {
				reader_seen = r;
				reader_at = now;
				if (reader_gone) log("[native] /dev/dsp: PinMAME reads the sound again");
				reader_gone = false;
			}
			if (now - reader_at > 500000000ull) {
				if (!reader_gone) log("[native] /dev/dsp: PinMAME does not read the sound: dropped, at its pace");
				reader_gone = true;
				const uint64_t ns = uint64_t(1e9 * double(frames - sent) / double(rate));
				l.unlock();
				sleep_ns(ns);
				return;
			}
			l.unlock();
			sleep_ns(1000000);
			l.lock();
		}
	}
};

// by the program's end of the pipe. Never destroyed, and not looked at while no /dev/dsp is open: every library's close
// and ioctl come here, those of its start before ours and those of the program's exit too
std::mutex g_dsp_mu;
std::atomic<int> g_dsp_open { 0 };
std::unordered_map<int, std::shared_ptr<dsp>> &dsps()
{
	static auto *all = new std::unordered_map<int, std::shared_ptr<dsp>>;
	return *all;
}

std::shared_ptr<dsp> dsp_of(int fd)
{
	if (!g_dsp_open) return nullptr;
	std::lock_guard<std::mutex> l(g_dsp_mu);
	const auto it = dsps().find(fd);
	return it == dsps().end() ? nullptr : it->second;
}

void *dsp_reader(void *arg)
{
	std::shared_ptr<dsp> d = *static_cast<std::shared_ptr<dsp> *>(arg);
	delete static_cast<std::shared_ptr<dsp> *>(arg);
	std::vector<uint8_t> buf(16384);
	size_t have = 0;
	for (;;) {
		const ssize_t got = read(d->read_end, buf.data() + have, buf.size() - have);
		if (got < 0 && errno == EINTR) continue;
		if (got <= 0) break;   // the program closed /dev/dsp
		have += size_t(got);
		// whole frames only (4 bytes at most)
		const size_t whole = have / 4 * 4;
		if (whole) {
			d->take(buf.data(), whole);
			memmove(buf.data(), buf.data() + whole, have - whole);
			have -= whole;
		}
	}
	close(d->read_end);
	std::lock_guard<std::mutex> l(d->mu);
	if (d->ring_mode) d->ring.release();
	log("[native] /dev/dsp closed: %.1f s of sound", double(d->written) / double(d->frame_bytes() * size_t(d->rate)));
	return nullptr;
}

// /dev/dsp opened: the program's end of a pipe of a page (so a write waits about as long as on the cabinet), the
// other end read by a thread of ours
int open_dsp(int flags)
{
	int p[2];
	if (pipe2(p, O_CLOEXEC) != 0) return -1;
	fcntl(p[1], F_SETPIPE_SZ, 4096);
	if (flags & O_NONBLOCK) fcntl(p[1], F_SETFL, fcntl(p[1], F_GETFL) | O_NONBLOCK);
	if (!(flags & O_CLOEXEC)) fcntl(p[1], F_SETFD, 0);
	auto d = std::make_shared<dsp>();
	d->read_end = p[0];
	{
		std::lock_guard<std::mutex> l(g_dsp_mu);
		dsps()[p[1]] = d;
		g_dsp_open = int(dsps().size());
	}
	pthread_t th;
	auto *arg = new std::shared_ptr<dsp>(d);
	if (pthread_create(&th, nullptr, dsp_reader, arg) == 0) pthread_detach(th);
	else { delete arg; log("[native] /dev/dsp: no thread to read it"); }
	log("[native] /dev/dsp opened (fd %d)", p[1]);
	return p[1];
}

int dsp_ioctl(dsp &d, unsigned long req, void *arg)
{
	std::lock_guard<std::mutex> l(d.mu);
	int *v = static_cast<int *>(arg);
	switch (req) {
	case k_reset: d.ring_checked = false; return 0;
	case k_sync: case k_post: case k_subdivide: case k_settrigger: case k_nonblock: return 0;
	case k_getfmts: if (v) *v = k_afmt_u8 | k_afmt_s16_le; return 0;
	case k_setfmt:
		if (!v) { errno = EFAULT; return -1; }
		if ((*v == k_afmt_u8 || *v == k_afmt_s16_le) && *v != d.fmt) { d.fmt = *v; d.ring_checked = false; }
		*v = d.fmt;
		return 0;
	case k_channels: case k_stereo: {
		if (!v) { errno = EFAULT; return -1; }
		const int c = req == k_stereo ? (*v ? 2 : 1) : std::clamp(*v, 1, 2);
		if (c != d.channels) { d.channels = c; d.ring_checked = false; }
		*v = req == k_stereo ? (d.channels == 2) : d.channels;
		return 0;
	}
	case k_speed:
		if (!v) { errno = EFAULT; return -1; }
		if (*v >= 4000 && *v <= 192000 && *v != d.rate) { d.rate = *v; d.ring_checked = false; }
		*v = d.rate;
		return 0;
	case k_setfragment:
		if (!v) { errno = EFAULT; return -1; }
		d.frag_shift = std::clamp(unsigned(*v & 0xffff), 8u, 16u);
		return 0;
	case k_getblksize: if (v) *v = int(d.frag_bytes()); return 0;
	case k_getospace: {
		// audio_buf_info: fragments free, fragments in all, fragment size, bytes free
		if (!v) { errno = EFAULT; return -1; }
		const size_t total = size_t(d.ring_depth()) * 4, q = std::min(d.ring_mode ? size_t(d.ring.queued()) * 4 : 0, total);
		v[0] = int((total - q) / d.frag_bytes());
		v[1] = int(total / d.frag_bytes());
		v[2] = int(d.frag_bytes());
		v[3] = int(total - q);
		return 0;
	}
	case k_getodelay: if (v) *v = d.ring_mode ? int(d.ring.queued() * 4) : 0; return 0;
	case k_getcaps: if (v) *v = k_cap_trigger | k_cap_batch | 1; return 0;
	case k_gettrigger: if (v) *v = 2; return 0;   // PCM_ENABLE_OUTPUT
	case k_getversion: if (v) *v = 0x030000; return 0;
	}
	log("[native] /dev/dsp: ioctl 0x%lx not done", req);
	errno = EINVAL;
	return -1;
}

bool is_dsp(const char *path) { return path && strcmp(path, "/dev/dsp") == 0; }

} // namespace

// ---------------------------------------------------------------------------------------------------- the calls

// SDL (SDL2's video ours; SDL 1.2's calls of the same names its own)
EXPORT int SDL_Init(uint32_t flags)
{
	static const auto real = next<int (*)(uint32_t)>("SDL_Init");
	if (!sdl2()) return real(flags);
	const int g = gpu_init(real, flags);
	if (g != -2) return g;
	const int r = real(without_video(flags));
	if (r) log("[native] SDL_Init(0x%x): %d, %s", flags, r, sdl_error());
	return r;
}

EXPORT int SDL_InitSubSystem(uint32_t flags)
{
	static const auto real = next<int (*)(uint32_t)>("SDL_InitSubSystem");
	if (!sdl2()) return real(flags);
	const int g = gpu_init(real, flags);
	if (g != -2) return g;
	const int r = real(without_video(flags));
	if (r) log("[native] SDL_InitSubSystem(0x%x): %d, %s", flags, r, sdl_error());
	return r;
}

EXPORT uint32_t SDL_WasInit(uint32_t flags)
{
	static const auto real = next<uint32_t (*)(uint32_t)>("SDL_WasInit");
	uint32_t r = real(flags);
	if (!sdl2()) return r;
	std::lock_guard<std::mutex> l(g_mu);
	if (!g_gpu && g_video && (flags == 0 || (flags & k_init_video))) r |= k_init_video;
	return r;
}

EXPORT int SDL_ShowCursor(int toggle)
{
	static const auto real = next<int (*)(int)>("SDL_ShowCursor");
	return sdl2() ? 0 : real(toggle);
}

EXPORT const char *SDL_GetCurrentVideoDriver()
{
	std::lock_guard<std::mutex> l(g_mu);
	return g_video ? "x11" : nullptr;
}

EXPORT int SDL_GetNumVideoDisplays() { return int(cabinet_screens().size()); }

// SDL_DisplayMode: format, w, h, refresh_rate, driverdata
struct display_mode { uint32_t format; int w, h, refresh_rate; void *driverdata; };
EXPORT int SDL_GetCurrentDisplayMode(int i, display_mode *m)
{
	if (i < 0 || i >= SDL_GetNumVideoDisplays() || !m) return set_error("Invalid display index");
	const screen &sc = cabinet_screens()[size_t(i)];
	*m = { k_rgb888, sc.w, sc.h, 60, nullptr };
	return 0;
}
EXPORT int SDL_GetDesktopDisplayMode(int i, display_mode *m) { return SDL_GetCurrentDisplayMode(i, m); }

// SDL_Rect: x, y, w, h
EXPORT int SDL_GetDisplayBounds(int i, int *r)
{
	if (i < 0 || i >= SDL_GetNumVideoDisplays() || !r) return set_error("Invalid display index");
	const screen &sc = cabinet_screens()[size_t(i)];
	r[0] = sc.x; r[1] = sc.y; r[2] = sc.w; r[3] = sc.h;
	return 0;
}

EXPORT void *SDL_CreateWindow(const char *title, int x, int y, int w, int h, uint32_t flags)
{
	static const auto real = next<void *(*)(const char *, int, int, int, int, uint32_t)>("SDL_CreateWindow");
	if (w <= 0 || h <= 0 || w > 16384 || h > 16384) { set_error("Window is too large."); return nullptr; }
	bool gpu;
	{
		std::lock_guard<std::mutex> l(g_mu);
		gpu = g_gpu;
	}
	// on the GPU: SDL's own window, of the game's size (not full screen: the offscreen driver's one display is not the
	// cabinet's)
	void *sdl = gpu ? real(title, 0, 0, w, h, flags & ~uint32_t(0x1001)) : nullptr;
	if (gpu && !sdl) { log("[native] the game's window \"%s\" %dx%d: not made, %s", title ? title : "", w, h, sdl_error()); return nullptr; }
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
	if (sdl) g_offscreen[sdl] = win;
	char part[64] = "";
	if (v.w != w || v.h != h) snprintf(part, sizeof part, ", its screen shows %dx%d at %d,%d of it", v.w, v.h, v.x, v.y);
	log("[native] the game's window \"%s\" %dx%d at %d,%d (flags 0x%x)%s: %s", win->title.c_str(), w, h, x, y, flags, part,
		win->to ? win->to->name.c_str() : "no block of its size");
	return sdl ? sdl : win;
}

EXPORT void SDL_DestroyWindow(void *p)
{
	static const auto real = next<void (*)(void *)>("SDL_DestroyWindow");
	bool sdl = false;
	window *win;
	{
		std::lock_guard<std::mutex> l(g_mu);
		win = window_of(p);
		sdl = g_gpu;
		if (win) {
			if (win->to) win->to->taken = false;
			for (auto &kv : g_renderers) if (kv.second.win == win) kv.second.win = nullptr;
			g_offscreen.erase(p);
		}
	}
	if (sdl) real(p);
	if (!win) return;
	win->magic = 0;
	delete win;
}

EXPORT void SDL_SetWindowPosition(void *p, int x, int y)
{
	std::lock_guard<std::mutex> l(g_mu);
	if (window *win = window_of(p)) { win->x = x; win->y = y; }
}

EXPORT void *SDL_CreateRenderer(void *p, int index, uint32_t flags)
{
	static const auto make_surface = next<void *(*)(uint32_t, int, int, int, uint32_t, uint32_t, uint32_t, uint32_t)>("SDL_CreateRGBSurface");
	static const auto make_renderer = next<void *(*)(void *)>("SDL_CreateSoftwareRenderer");
	static const auto free_surface = next<void (*)(void *)>("SDL_FreeSurface");
	static const auto real = next<void *(*)(void *, int, uint32_t)>("SDL_CreateRenderer");
	static const auto info = next<int (*)(void *, void *)>("SDL_GetRendererInfo");
	bool gpu;
	window *win;
	{
		std::lock_guard<std::mutex> l(g_mu);
		gpu = g_gpu;
		win = window_of(p);
	}
	if (!win) { set_error("Invalid window"); return nullptr; }
	void *surface = nullptr, *r = nullptr;
	const char *kind = "software";
	if (gpu) {
		// SDL's own renderer for its window, paced here (a pbuffer has no refresh to wait for)
		r = real(p, index, flags & ~k_renderer_vsync);
		struct { const char *name; uint32_t flags, formats; uint32_t format[16]; int w, h; } ri {};
		if (r && info && info(r, &ri) == 0 && ri.name) kind = ri.name;
	} else {
		// ARGB8888 by its masks: SDL 2.0.1 (Heighway's Alien) has no SDL_CreateRGBSurfaceWithFormat
		surface = make_surface(0, win->w, win->h, 32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000);
		r = surface ? make_renderer(surface) : nullptr;
		if (!r && surface) { free_surface(surface); surface = nullptr; }
	}
	bool pace = false;
	{
		std::lock_guard<std::mutex> l(g_mu);
		if (flags & k_renderer_vsync) {
			pace = true;
			for (auto &kv : g_renderers) if (kv.second.vsync) pace = false;
		}
		if (r) g_renderers[r] = { win, surface, pace, 0, 0 };
	}
	log("[native] the game's renderer for \"%s\" %dx%d (driver %d, flags 0x%x): %s%s", win->title.c_str(), win->w, win->h, index, flags,
		r ? kind : "not made: ", r ? pace ? ", presents at 60 Hz" : "" : sdl_error());
	return r;
}

EXPORT void SDL_DestroyRenderer(void *r)
{
	static const auto real = next<void (*)(void *)>("SDL_DestroyRenderer");
	static const auto free_surface = next<void (*)(void *)>("SDL_FreeSurface");
	void *surface = nullptr;
	{
		std::lock_guard<std::mutex> l(g_mu);
		const auto it = g_renderers.find(r);
		if (it != g_renderers.end()) { surface = it->second.surface; g_renderers.erase(it); }
	}
	real(r);
	if (surface) free_surface(surface);
}

EXPORT void SDL_RenderPresent(void *r)
{
	static const auto real = next<void (*)(void *)>("SDL_RenderPresent");
	static const auto read_pixels = next<int (*)(void *, const rect *, uint32_t, void *, int)>("SDL_RenderReadPixels");
	// (an SDL before 2.0.10 has no queue, and no SDL_RenderFlush)
	static const auto flush = next<int (*)(void *)>("SDL_RenderFlush");
	block *to = nullptr;
	renderer *rr = nullptr;
	rect v = { 0, 0, 0, 0 };
	{
		std::lock_guard<std::mutex> l(g_mu);
		const auto it = g_renderers.find(r);
		if (it != g_renderers.end()) {
			rr = &it->second;
			if (rr->win) { to = rr->win->to; v = shown(*rr->win); }
		}
	}
	if (to) {
		// what is queued first, outside the block's write: a block being written most of the time shows nobody a picture
		if (flush) flush(r);
		spooky_frames::Writer out(to->map.header());
		if (uint8_t *px = out.begin(uint32_t(v.w), uint32_t(v.h), uint32_t(v.w) * 4, 0)) {
			const int e = read_pixels(r, &v, k_argb8888, px, v.w * 4);
			out.commit();
			if (++to->frames <= 3 && g_trace)
				log("[native] %s: frame %llu, %dx%d%s", to->name.c_str(), (unsigned long long)to->frames, v.w, v.h, e ? " (not read)" : "");
		}
	}
	// a software renderer with no window, or SDL's on a pbuffer: its present shows nothing; the game's next frame starts
	real(r);
	if (rr && rr->vsync) {
		const uint64_t now = now_ns();
		if (!rr->next_ns || now > rr->next_ns + 4 * k_frame_ns) rr->next_ns = now;
		rr->next_ns += k_frame_ns;
		if (rr->next_ns > now) sleep_ns(rr->next_ns - now);
	}
	if (rr) rr->presents++;
}

// A frame of a video into a YUV texture. The software renderer has no YUV textures, so SDL converts them itself, and
// SDL 2.0.10 (the image's) copies an update of a whole IYUV or YV12 texture in one piece, as if its rows were the
// texture's width exactly: it drops the pitch. vidprog gives GStreamer's I420 frames as they are, rows padded to 4
// bytes, so its 1366-wide videos would shear 2 pixels a row. Such an update goes to SDL_UpdateYUVTexture instead,
// plane by plane, with the layout SDL itself reads from one buffer: Y, then the two quarter planes, (pitch + 1) / 2 wide
constexpr uint32_t k_iyuv = 0x56555949, k_yv12 = 0x32315659;   // SDL_PIXELFORMAT_IYUV, _YV12
EXPORT int SDL_UpdateTexture(void *t, const int *area, const void *pixels, int pitch)
{
	static const auto real = next<int (*)(void *, const int *, const void *, int)>("SDL_UpdateTexture");
	static const auto query = next<int (*)(void *, uint32_t *, int *, int *, int *)>("SDL_QueryTexture");
	static const auto yuv = next<int (*)(void *, const int *, const uint8_t *, int, const uint8_t *, int, const uint8_t *, int)>("SDL_UpdateYUVTexture");
	uint32_t format = 0;
	int w = 0, h = 0;
	if (query) query(t, &format, nullptr, &w, &h);
	const bool whole = !area || (area[0] == 0 && area[1] == 0 && area[2] == w && area[3] == h);
	if (yuv && (format == k_iyuv || format == k_yv12) && pixels && whole && pitch != w) {
		const uint8_t *y = static_cast<const uint8_t *>(pixels);
		const int cp = (pitch + 1) / 2;
		const uint8_t *first = y + size_t(pitch) * size_t(h), *second = first + size_t(cp) * size_t((h + 1) / 2);
		const uint8_t *u = format == k_iyuv ? first : second, *vv = format == k_iyuv ? second : first;
		return yuv(t, area, y, pitch, u, cp, vv, cp);
	}
	return real(t, area, pixels, pitch);
}

// /dev/dsp
EXPORT int open(const char *path, int flags, ...)
{
	static const auto real = next<int (*)(const char *, int, ...)>("open");
	if (is_dsp(path)) return open_dsp(flags);
	va_list ap;
	va_start(ap, flags);
	const int mode = (flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE ? va_arg(ap, int) : 0;
	va_end(ap);
	return real(path, flags, mode);
}
EXPORT int open64(const char *path, int flags, ...)
{
	static const auto real = next<int (*)(const char *, int, ...)>("open64");
	if (is_dsp(path)) return open_dsp(flags);
	va_list ap;
	va_start(ap, flags);
	const int mode = (flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE ? va_arg(ap, int) : 0;
	va_end(ap);
	return real(path, flags, mode);
}
EXPORT int __open_2(const char *path, int flags)
{
	static const auto real = next<int (*)(const char *, int)>("__open_2");
	return is_dsp(path) ? open_dsp(flags) : real(path, flags);
}
EXPORT int __open64_2(const char *path, int flags)
{
	static const auto real = next<int (*)(const char *, int)>("__open64_2");
	return is_dsp(path) ? open_dsp(flags) : real(path, flags);
}

EXPORT int ioctl(int fd, unsigned long req, ...)
{
	static const auto real = next<int (*)(int, unsigned long, ...)>("ioctl");
	va_list ap;
	va_start(ap, req);
	void *arg = va_arg(ap, void *);
	va_end(ap);
	if (const std::shared_ptr<dsp> d = dsp_of(fd)) return dsp_ioctl(*d, req, arg);
	return real(fd, req, arg);
}

EXPORT int close(int fd)
{
	static const auto real = next<int (*)(int)>("close");
	if (g_dsp_open) {
		std::lock_guard<std::mutex> l(g_dsp_mu);
		dsps().erase(fd);
		g_dsp_open = int(dsps().size());
	}
	return real(fd);
}

// The program's own path. A program whose ELF interpreter this computer has elsewhere (Predator's Yocto programs ask for
// /lib/ld-linux-x86-64.so.2) runs as an argument of this computer's (proc_game.cpp), so /proc/self/exe is the loader:
// the program reads it to find its own folder, so it is told the program's (VPMU_NATIVE_EXE)
namespace {
bool is_self_exe(const char *path) { return path && (strcmp(path, "/proc/self/exe") == 0); }
ssize_t self_exe(char *buf, size_t n)
{
	const char *exe = getenv("VPMU_NATIVE_EXE");
	const size_t length = std::min(strlen(exe), n);
	memcpy(buf, exe, length);   // as readlink's: no terminating zero
	return ssize_t(length);
}
bool told_exe(const char *path) { return is_self_exe(path) && getenv("VPMU_NATIVE_EXE") && *getenv("VPMU_NATIVE_EXE"); }
} // namespace

EXPORT ssize_t readlink(const char *path, char *buf, size_t n)
{
	static const auto real = next<ssize_t (*)(const char *, char *, size_t)>("readlink");
	return told_exe(path) ? self_exe(buf, n) : real(path, buf, n);
}
EXPORT ssize_t readlinkat(int dir, const char *path, char *buf, size_t n)
{
	static const auto real = next<ssize_t (*)(int, const char *, char *, size_t)>("readlinkat");
	return told_exe(path) ? self_exe(buf, n) : real(dir, path, buf, n);
}
EXPORT ssize_t __readlink_chk(const char *path, char *buf, size_t n, size_t buf_size)
{
	static const auto real = next<ssize_t (*)(const char *, char *, size_t, size_t)>("__readlink_chk");
	return told_exe(path) ? self_exe(buf, std::min(n, buf_size)) : real(path, buf, n, buf_size);
}

// mlockall: the machine's program locks its memory against paging, all it takes later included. An ordinary user may lock
// some megabytes only, and past them each new thread's stack fails: pinprog names the thread it did not get, and
// crashes. Not locked here, as under the ELF host
EXPORT int mlockall(int) { return 0; }

// The clock: pinprog reads it with popen("/usr/bin/date +\"%-y %-m %-d %H %M\""), and libspooky_host.so runs no program:
// it asks here for what the command would say (1: said). Setting the clock (-s) is not done
EXPORT int vpmu_native_shell(const char *cmd, char *out, size_t size)
{
	const char *at = cmd ? strstr(cmd, "date +") : nullptr;
	if (!at || (at != cmd && at[-1] != '/' && at[-1] != ' ')) return 0;
	std::string format = at + 6;
	if (!format.empty() && (format[0] == '"' || format[0] == '\'')) {
		const size_t end = format.find(format[0], 1);
		if (end == std::string::npos) return 0;
		format = format.substr(1, end - 1);
	}
	const time_t now = time(nullptr);
	struct tm t;
	if (!localtime_r(&now, &t) || !strftime(out, size, format.c_str(), &t)) return 0;
	return 1;
}

// ---------------------------------------------------------------------------------------------- 5. the stack's alignment
//
// Code added to a program by hand (Heighway Pinball's Alien 1.8) calls the program's own functions with a stack 8 off System
// V's alignment, and those call the libraries so: the cabinet's old ones did not mind, this computer's C library uses
// instructions that do, and the program crashes. Such a program is known by its second code segment. Each library function
// it calls gets a stub of ours in its table (its GOT): a call in line goes straight on; one out of line gets a frame in
// line with a copy of its stack arguments (up to 32), as VPMU's ELF host does on Windows (elf_thunk.cpp). Not carried: a setjmp
// or vfork the program itself calls out of line, which would come back into a frame that is gone (1.8 has none)

extern "C" {   // both in the assembly below: link-time optimisation drops a table only assembly names
__attribute__((visibility("hidden"))) extern const char vpmu_align_stubs[];
__attribute__((visibility("hidden"))) extern void *vpmu_align_to[256];
}
asm(R"(
	.text
	.p2align 4
	.type vpmu_align_common, @function
vpmu_align_common:
	.cfi_startproc
	leaq vpmu_align_to(%rip), %r10
	movq (%r10,%r11,8), %r11
	testb $8, %spl
	jz 1f
	jmp *%r11
1:	pushq %rbp
	.cfi_def_cfa_offset 16
	.cfi_offset %rbp, -16
	movq %rsp, %rbp
	.cfi_def_cfa_register %rbp
	subq $264, %rsp
	.set vpmu_off, 0
	.rept 32
	movq 16+vpmu_off(%rbp), %r10
	movq %r10, vpmu_off(%rsp)
	.set vpmu_off, vpmu_off+8
	.endr
	call *%r11
	leave
	.cfi_def_cfa %rsp, 8
	ret
	.cfi_endproc
	.size vpmu_align_common, .-vpmu_align_common
	.p2align 4
	.hidden vpmu_align_stubs
	.globl vpmu_align_stubs
vpmu_align_stubs:
	.set vpmu_i, 0
	.rept 256
	.p2align 4
	movl $vpmu_i, %r11d
	jmp vpmu_align_common
	.set vpmu_i, vpmu_i+1
	.endr
	.hidden vpmu_align_to
	.globl vpmu_align_to
	.type vpmu_align_to, @object
	.size vpmu_align_to, 2048
	.bss
	.p2align 4
vpmu_align_to:
	.zero 2048
	.text
)");

namespace {

struct program_image {
	uintptr_t base = 0, from = UINTPTR_MAX, to = 0;
	int code = 0;   // segments of code
	const ElfW(Dyn) *dynamic = nullptr;
};

int first_image(dl_phdr_info *info, size_t, void *out)   // the program itself comes first
{
	program_image &p = *static_cast<program_image *>(out);
	p.base = info->dlpi_addr;
	for (int i = 0; i < info->dlpi_phnum; i++) {
		const ElfW(Phdr) &h = info->dlpi_phdr[i];
		if (h.p_type == PT_DYNAMIC) p.dynamic = reinterpret_cast<const ElfW(Dyn) *>(p.base + h.p_vaddr);
		if (h.p_type != PT_LOAD) continue;
		p.code += (h.p_flags & PF_X) != 0;
		p.from = std::min(p.from, uintptr_t(p.base + h.p_vaddr));
		p.to = std::max(p.to, uintptr_t(p.base + h.p_vaddr + h.p_memsz));
	}
	return 1;
}

__attribute__((constructor)) void align_calls()
{
	const char *want = getenv("VPMU_NATIVE_ALIGN");
	program_image p;
	dl_iterate_phdr(first_image, &p);
	if (!p.dynamic || (want && *want ? *want == '0' : p.code < 2)) return;
	uintptr_t strings = 0, symbols = 0, relocs = 0, versions = 0, needed = 0;
	size_t bytes = 0;
	for (const ElfW(Dyn) *d = p.dynamic; d->d_tag != DT_NULL; d++) {
		// this computer's loader has made the addresses of these absolute, all but the versions' on some
		const uintptr_t at = d->d_un.d_ptr < p.base ? p.base + d->d_un.d_ptr : d->d_un.d_ptr;
		if (d->d_tag == DT_STRTAB) strings = at;
		else if (d->d_tag == DT_SYMTAB) symbols = at;
		else if (d->d_tag == DT_JMPREL) relocs = at;
		else if (d->d_tag == DT_PLTRELSZ) bytes = d->d_un.d_val;
		else if (d->d_tag == DT_VERSYM) versions = at;
		else if (d->d_tag == DT_VERNEED) needed = at;
		else if (d->d_tag == DT_BIND_NOW || (d->d_tag == DT_FLAGS && (d->d_un.d_val & DF_BIND_NOW)) ||
			(d->d_tag == DT_FLAGS_1 && (d->d_un.d_val & DF_1_NOW))) return;   // its table may be read-only by now
	}
	if (!strings || !symbols || !relocs) return;
	const char *names = reinterpret_cast<const char *>(strings);
	std::unordered_map<unsigned, const char *> version;
	for (uintptr_t at = needed; at;) {
		const ElfW(Verneed) *n = reinterpret_cast<const ElfW(Verneed) *>(at);
		uintptr_t a = at + n->vn_aux;
		for (int i = 0; i < n->vn_cnt; i++) {
			const ElfW(Vernaux) *x = reinterpret_cast<const ElfW(Vernaux) *>(a);
			version[x->vna_other & 0x7fff] = names + x->vna_name;
			a += x->vna_next;
		}
		at = n->vn_next ? at + n->vn_next : 0;
	}
	const ElfW(Rela) *r = reinterpret_cast<const ElfW(Rela) *>(relocs);
	size_t done = 0, left = 0;
	for (size_t i = 0; i < bytes / sizeof *r; i++) {
		if (ELF64_R_TYPE(r[i].r_info) != R_X86_64_JUMP_SLOT) continue;
		const size_t symbol = ELF64_R_SYM(r[i].r_info);
		const char *name = names + reinterpret_cast<const ElfW(Sym) *>(symbols)[symbol].st_name;
		const auto v = versions ? version.find(reinterpret_cast<const uint16_t *>(versions)[symbol] & 0x7fff) : version.end();
		void *to = nullptr;
		// the function as the loader would find it; not the program's own entry for it (one whose address it takes)
		for (void *where : { RTLD_DEFAULT, RTLD_NEXT }) {
			to = dlsym(where, name);
			// the version it was built for, when that is the same library's. Another library's came first in the loader's
			// order: a function we stand in for (ours have no version, and dlvsym passes them by)
			void *const built_for = v != version.end() ? dlvsym(where, name, v->second) : nullptr;
			Dl_info first {}, second {};
			if (built_for && (!to || (dladdr(to, &first) && dladdr(built_for, &second) && first.dli_fbase == second.dli_fbase))) to = built_for;
			if (uintptr_t(to) < p.from || uintptr_t(to) >= p.to) break;
			to = nullptr;
		}
		if (!to || done == 256) { left++; continue; }
		vpmu_align_to[done] = to;
		*reinterpret_cast<const void **>(p.base + r[i].r_offset) = vpmu_align_stubs + 16 * done++;
	}
	log("[native] code was added to this program: its calls into %zu library functions get their stack in line (%zu as they are)", done, left);
}

} // namespace
