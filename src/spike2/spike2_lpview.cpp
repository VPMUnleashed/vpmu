// spike2_lptest's window: see spike2_lpview.h. Three threads meet here: the emulation's (frames and
// sound in, copied under a short lock), the window's (its own message loop: draws, keys) and the
// speaker's (waveOut, fed from a ring the emulation fills).

#include "spike2_lpview.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX // std::min and std::max, not windows.h's macros (MSVC)
#endif
#include <windows.h>
#include <mmsystem.h>

namespace lpview {

cabinet cabinet_for(const std::string &set)
{
	// spike2.vbs's spike2Cabinet, title by title (keep the two alike). Select is 1009 where the CPU
	// board's inputs are 1001 on (the interlock past 1000), as spike2.c numbers them, else 109
	struct row { const char *title; int coin, start, launch, tilt, slam, door, ll, lr, ul, ur; };
	static const row rows[] = {
		{ "aero",     76,  73,  70,  81,  84,  123,  9, 10, 13, 0 },
		{ "dpool",    86,  83,  80,  91,  94,  124,  9, 10, 0,  0 },
		{ "dnd",      96,  93,  90,  101, 104, 1024, 9, 10, 0,  14 },
		{ "kkong",    96,  93,  90,  101, 104, 1024, 9, 10, 13, 14 },
		{ "jpark",    76,  73,  70,  81,  84,  125,  9, 10, 0,  14 },
		{ "swars",    76,  73,  70,  81,  84,  124,  9, 10, 0,  0 },
		{ "beatles",  76,  73,  0,   81,  84,  124,  9, 10, 13, 14 },
		{ "rush",     76,  73,  70,  81,  84,  1024, 9, 10, 0,  14 },
		{ "munsters", 96,  93,  90,  101, 104, 1024, 9, 10, 13, 14 },
		{ "iron",     76,  73,  70,  81,  84,  124,  9, 10, 13, 14 },
		{ "beastie",  76,  73,  70,  81,  84,  124,  9, 10, 13, 14 },   // Iron Maiden's Beastie Boys MOD
		{ "gotg",     90,  84,  80,  95,  98,  124,  9, 10, 0,  0 },
		{ "stle",     96,  93,  90,  101, 104, 1024, 9, 10, 0,  0 },
		{ "ff",       106, 103, 100, 111, 114, 1024, 9, 10, 13, 14 },
		{ "tmnt",     86,  83,  80,  91,  94,  124,  9, 10, 13, 0 },
		{ "godzilla", 76,  73,  70,  81,  84,  125,  9, 10, 13, 0 },
		{ "mtlr",     96,  93,  90,  101, 104, 1024, 9, 10, 0,  0 },
		{ "bm66",     85,  82,  79,  90,  93,  124,  9, 10, 0,  0 },
		{ "aiq",      76,  73,  70,  81,  84,  125,  9, 10, 13, 0 },
		{ "jw",       96,  93,  90,  101, 104, 1024, 9, 10, 0,  0 },
		{ "bksor",    106, 103, 100, 111, 113, 1025, 9, 10, 0,  14 },
		{ "ehoh",     106, 103, 100, 111, 114, 1024, 9, 10, 0,  0 },
		{ "jaws",     96,  93,  90,  101, 104, 1024, 9, 10, 0,  14 },
		{ "mando",    86,  83,  80,  91,  94,  124,  9, 10, 13, 14 },
		{ "uxm",      96,  93,  90,  101, 104, 1024, 9, 10, 13, 0 },
		{ "venom",    106, 103, 100, 111, 114, 1024, 9, 10, 0,  0 },
		{ "jb60",     101, 98,  95,  106, 109, 1024, 9, 10, 0,  0 },
		{ "jb007",    106, 103, 100, 111, 114, 1024, 9, 10, 13, 0 },
		{ "lz",       91,  88,  85,  96,  99,  124,  9, 10, 0,  14 },
	};
	// The other machines VPMU runs, Select first and counting down (Enter, Up, Down, Escape):
	// the Chicago Gaming remakes and Cactus Canyon keep Williams WPC-95's numbers (wpc.vbs: coins 1-4,
	// Escape/Down/Up/Enter 5-8, START 13, tilt 14, slam 21, coin door 22, Fliptronic flippers 112-118);
	// FunHouse 2.0 Williams' too, its buttons two switches each (47/48 left, 45/46 right); Pulp Fiction
	// cgc.vbs's (coins 72-74, START 65, flippers 70/71 with 68/69, Escape/Down/Up/Enter 76-79)
	// (the coin door's switch is closed while it is shut: their tables close it at the start)
	struct other { const char *title; int coin, start, tilt, slam, door, ll, lr, ul, ur, select; const char *extra; };
	static const other others[] = {
		{ "mmr",   1,  13, 14, 21, 22, 114, 112, 118, 116, 8,  "--set 0:22:1" },
		{ "afmr",  1,  13, 14, 21, 22, 114, 112, 118, 116, 8,  "--set 0:22:1" },
		{ "mbr",   1,  13, 14, 21, 22, 114, 112, 118, 116, 8,  "--set 0:22:1" },
		{ "ccr",   1,  13, 14, 21, 22, 114, 112, 118, 116, 8,  "--set 0:22:1" },
		{ "fh2",   1,  13, 14, 21, 22, 47,  45,  48,  46,  8,  "--set 0:22:1" },
		{ "pulpf", 72, 65, 66, 75, 67, 70,  71,  68,  69,  79, "--set 0:67:1" },
	};
	std::string title = set.substr(0, set.find('_'));
	for (char &c : title) c = char(std::tolower(uint8_t(c)));
	const bool pro = !set.empty() && std::tolower(uint8_t(set.back())) != 'h'; // a SPIKE 2 set without h
	cabinet cab;
	for (const row &r : rows) {
		if (title != r.title) continue;
		cab.coin = r.coin; cab.start = r.start; cab.launch = r.launch; cab.tilt = r.tilt; cab.slam = r.slam; cab.door = r.door;
		cab.ll = r.ll; cab.lr = r.lr; cab.ul = r.ul; cab.ur = r.ur;
		cab.service = r.door > 1000 ? 1009 : 109;
		cab.known = true;
		// a Pro (no h) of these has no second pair of flippers (spike2.vbs: the Munsters Pro, Foo Fighters Pro)
		if (pro && title == "munsters") cab.ul = cab.ur = 0;
		if (pro && title == "ff") cab.ul = 0;
	}
	for (const other &o : others) {
		if (title != o.title) continue;
		cab.coin = o.coin; cab.start = o.start; cab.tilt = o.tilt; cab.slam = o.slam; cab.door = o.door;
		cab.ll = o.ll; cab.lr = o.lr; cab.ul = o.ul; cab.ur = o.ur;
		cab.service = o.select;
		cab.service_step = -1;
		cab.extra = o.extra;
		cab.known = true;
	}
	// what the title's table always does for its machine
	if (title == "tmnt" && !pro) cab.extra = "--set 0:58:1 --set 0:15:0"; // LE: glider lock empty, 5 balls in the trough
	// Batman 66's crane (mech 0, switches 54-59) and turntable (mech 1, 63-66): the library moves them and closes their
	// switches; only with SPIKE2_TOYS=0 (the toys left to the table, the mech the drive) does the view move them
	const char *toys = std::getenv("SPIKE2_TOYS");
	if (title == "bm66" && toys && std::string(toys) == "0")
		cab.extra = "--axis 0:1500:0.02:0:59@0,58@0.2,57@0.4,56@0.6,55@0.8,54@1"
		            " --axis 1:7200:0.02:0:64@0,65@0.333,66@1,63@0,63@0.333,63@0.667,63@1";
	return cab;
}

namespace {

using clock_type = std::chrono::steady_clock;
const clock_type::time_point g_t0 = clock_type::now();
double now_s() { return std::chrono::duration<double>(clock_type::now() - g_t0).count(); }

options g_opt;
std::thread g_thread;
std::atomic<HWND> g_hwnd{nullptr};
std::atomic<bool> g_closing{false}, g_frame_posted{false}, g_mute{false};
constexpr UINT WM_APP_FRAME = WM_APP + 1, WM_APP_DONE = WM_APP + 2;
constexpr UINT_PTR TIMER_STATUS = 1, TIMER_PULSE = 100; // a pulse's timer is TIMER_PULSE + its number
constexpr int STRIP = 44, GAP = 8, MAXDISP = 8;

// One display: the emulation writes `incoming`, the window swaps it out and draws `pixels`
struct view {
	std::mutex lock;
	std::vector<uint8_t> incoming;
	bool fresh = false;
	int kind = 0, width = 0, height = 0, depth = 0; // kind 1 video, 2 DMD (one byte a dot, 0-255)
	std::atomic<bool> shown{false};
	std::atomic<unsigned> updates{0}, changes{0};
	// the window's own
	std::vector<uint8_t> work;
	std::vector<uint32_t> pixels;
	int w = 0, h = 0, pkind = 0;
	RECT at{};
	unsigned updates_was = 0, changes_was = 0;
	double fps = 0.0, pictures = 0.0;
};
std::array<view, MAXDISP> g_views;

// ---- the speaker: waveOut at the game's rate, fed from a ring. A Spike 2 machine runs a little slower
// than real time (57-59 of its 60 frames a second), so its sound comes a few % short of the rate: the
// ring is read at the speed the sound comes in (measured over a few seconds, 85-105%), nudged by how
// full the ring is, so it plays without gaps (a few % low, as the game itself runs). The sound is
// some 130 ms behind the picture (80 in the ring, 50 queued in waveOut)
struct speaker {
	std::mutex lock;
	std::vector<int16_t> ring; // interleaved frames
	size_t read = 0, count = 0; // in values
	int channels = 0, rate = 0;
	std::thread thread;
	std::atomic<bool> stop{false};
	std::atomic<unsigned> underruns{0}, dropped{0};
	std::atomic<unsigned long long> received{0}; // frames in
	double ratio = 1.0, speed = 0.0;
} g_spk;

void speaker_run()
{
	speaker &s = g_spk;
	const int ch = s.channels, rate = s.rate;
	WAVEFORMATEX fmt{};
	fmt.wFormatTag = WAVE_FORMAT_PCM;
	fmt.nChannels = WORD(ch);
	fmt.nSamplesPerSec = DWORD(rate);
	fmt.wBitsPerSample = 16;
	fmt.nBlockAlign = WORD(ch * 2);
	fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
	HANDLE done = CreateEventA(nullptr, FALSE, FALSE, nullptr);
	HWAVEOUT out = nullptr;
	if (waveOutOpen(&out, WAVE_MAPPER, &fmt, DWORD_PTR(done), 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
		std::fprintf(stderr, "[view] no sound: waveOutOpen failed\n");
		CloseHandle(done);
		return;
	}
	constexpr int NBUF = 5;
	const int frames = std::max(64, rate / 100); // 10 ms a buffer, 50 ms queued at most
	// ring frames to keep: 80 ms. The machine stops for 50-150 ms now and then (a clip starting, START): 40
	// ms gave a gap at each (TMNT: 17 in 50 s), 80 ms one at START only. LPVIEW_DEBUG=1 prints both
	const size_t target = size_t(rate) * 80 / 1000;
	std::array<WAVEHDR, NBUF> hdr{};
	std::array<std::vector<int16_t>, NBUF> buf;
	for (int i = 0; i < NBUF; i++) {
		buf[size_t(i)].assign(size_t(frames) * ch, 0);
		hdr[size_t(i)].lpData = reinterpret_cast<LPSTR>(buf[size_t(i)].data());
		hdr[size_t(i)].dwBufferLength = DWORD(frames * ch * 2);
		waveOutPrepareHeader(out, &hdr[size_t(i)], sizeof(WAVEHDR));
		hdr[size_t(i)].dwFlags |= WHDR_DONE; // free to fill
	}
	double pos = 0.0; // fraction of a frame into the ring's first frame
	bool playing = false;
	double measured_at = now_s();
	unsigned long long measured = s.received;
	while (!s.stop) {
		WaitForSingleObject(done, 20);
		if (const double t = now_s(); t - measured_at >= 0.5) { // how fast the sound comes in
			const unsigned long long r = s.received;
			const double inst = double(r - measured) / (t - measured_at) / rate;
			if (r > measured) s.speed = s.speed > 0.0 ? s.speed * 0.85 + inst * 0.15 : inst;
			measured = r;
			measured_at = t;
		}
		for (auto &h : hdr) {
			if (!(h.dwFlags & WHDR_DONE)) continue;
			int16_t *o = reinterpret_cast<int16_t *>(h.lpData);
			{
				std::lock_guard<std::mutex> lock(s.lock);
				const size_t have = s.count / size_t(ch), cap = s.ring.size() / size_t(ch);
				if (!playing && have < target) break; // fill up before the first buffer
				playing = true;
				// far too much (a stall caught up): drop down to the target
				if (have > target * 6) {
					const size_t drop = have - target;
					s.read = (s.read + drop * ch) % s.ring.size();
					s.count -= drop * ch;
					s.dropped += unsigned(drop);
				}
				const double fill = double(s.count / size_t(ch)) / double(target);
				s.ratio = std::clamp((s.speed > 0.0 ? s.speed : 1.0) * (1.0 + 0.05 * std::clamp(fill - 1.0, -1.0, 1.0)), 0.85, 1.05);
				int n = 0;
				for (; n < frames; n++) {
					const size_t i0 = size_t(pos);
					if (i0 + 1 >= s.count / size_t(ch)) break;
					const double f = pos - double(i0);
					const size_t a = (s.read / size_t(ch) + i0) % cap, b = (a + 1) % cap;
					for (int c = 0; c < ch; c++)
						o[n * ch + c] = int16_t(std::lround(s.ring[a * ch + size_t(c)] * (1.0 - f) + s.ring[b * ch + size_t(c)] * f));
					pos += s.ratio;
				}
				const size_t used = size_t(pos);
				s.read = (s.read + used * ch) % s.ring.size();
				s.count -= used * ch;
				pos -= double(used);
				if (n < frames) { // ran dry: silence, and fill up again before playing on (no crackle)
					std::memset(o + n * ch, 0, size_t(frames - n) * ch * 2);
					if (n) {
						s.underruns++;
						if (std::getenv("LPVIEW_DEBUG")) std::printf("[view %7.3f] gap: %d of %d frames, speed %.3f ratio %.3f\n", now_s(), n, frames, s.speed, s.ratio);
					}
					playing = false;
				}
			}
			if (g_mute) std::memset(o, 0, size_t(frames) * ch * 2);
			h.dwFlags &= ~DWORD(WHDR_DONE);
			waveOutWrite(out, &h, sizeof(WAVEHDR));
		}
	}
	waveOutReset(out);
	for (auto &h : hdr) waveOutUnprepareHeader(out, &h, sizeof(WAVEHDR));
	waveOutClose(out);
	CloseHandle(done);
}

void speaker_stop()
{
	if (!g_spk.thread.joinable()) return;
	g_spk.stop = true;
	g_spk.thread.join();
	g_spk.stop = false;
}

// ---- switches: a key closes its switches while it is held (counted, as two keys can share one)
std::mutex g_sw_lock;
std::map<int, int> g_refs;
std::map<UINT, std::vector<int>> g_held; // by key (scan code | extended << 8): the switches it closed
struct pulse { int sw = 0, rest = 0; };
std::map<UINT_PTR, pulse> g_pulses;
UINT_PTR g_next_pulse = TIMER_PULSE;
bool g_door_open = false;
// typing a switch's number: S (or a number-pad digit) starts it
bool g_entry = false, g_entry_neg = false;
std::string g_entry_digits;
std::string g_last_action;
bool g_full = false;
WINDOWPLACEMENT g_placement{};
HFONT g_font = nullptr;

void set_sw(int sw, int closed)
{
	if (sw > 0 && g_opt.set_switch) g_opt.set_switch(sw, closed);
}

void note(const std::string &what)
{
	g_last_action = what;
	std::printf("[view %7.3f] %s\n", now_s(), what.c_str());
}

void hold(int sw)
{
	if (sw <= 0) return;
	std::lock_guard<std::mutex> lock(g_sw_lock);
	if (g_refs[sw]++ == 0) set_sw(sw, 1);
}

void release(int sw)
{
	if (sw <= 0) return;
	std::lock_guard<std::mutex> lock(g_sw_lock);
	auto it = g_refs.find(sw);
	if (it == g_refs.end() || it->second <= 0) return;
	if (--it->second == 0) set_sw(sw, 0);
}

void release_all()
{
	for (auto &k : g_held)
		for (int sw : k.second) release(sw);
	g_held.clear();
}

void start_pulse(HWND hwnd, int sw, bool opened_at_rest)
{
	const int rest = opened_at_rest ? 0 : 1; // what the switch is at rest is the other way round from "rest" here
	set_sw(sw, rest);
	const UINT_PTR id = g_next_pulse++;
	g_pulses[id] = { sw, rest ? 0 : 1 };
	SetTimer(hwnd, id, UINT(std::max(10, g_opt.pulse_ms)), nullptr);
	note("switch " + std::to_string(sw) + (opened_at_rest ? " opened" : " closed") + " for " + std::to_string(g_opt.pulse_ms) + " ms");
}

// The switches a key closes while held, by its virtual key (left and right told apart)
std::vector<int> switches_for(UINT vk)
{
	const cabinet &c = g_opt.cab;
	auto coin = [&](int n) { return c.coin ? std::vector<int>{ c.coin + n } : std::vector<int>{}; };
	switch (vk) {
	case '5': return coin(0); // VPX's keys: 5, 4, 3, 6 are coin slots 1-4
	case '4': return coin(1);
	case '3': return coin(2);
	case '6': return coin(3);
	case '1': return { c.start };
	case VK_LSHIFT: return { c.ll, c.ul }; // an upper flipper on the button's second leaf
	case VK_RSHIFT: return { c.lr, c.ur };
	case 'A': return { c.ul };
	case VK_OEM_7: return { c.ur }; // '
	case VK_SPACE: case VK_RETURN: return { c.launch }; // the Action / Lockdown Button
	case 'T': return { c.tilt };
	case VK_HOME: return { c.slam };
	case '0': return { c.service };                       // Select
	case '9': return { c.service ? c.service + c.service_step : 0 };      // Plus (Up)
	case '8': return { c.service ? c.service + 2 * c.service_step : 0 };  // Minus (Down)
	case '7': return { c.service ? c.service + 3 * c.service_step : 0 };  // Back (Escape)
	default: return {};
	}
}

const char *key_name(UINT vk)
{
	switch (vk) {
	case VK_LSHIFT: return "left Shift"; case VK_RSHIFT: return "right Shift"; case VK_SPACE: return "Space";
	case VK_RETURN: return "Enter"; case VK_HOME: return "Home"; case VK_OEM_7: return "'";
	default: { static char s[2]; s[0] = char(vk); s[1] = 0; return s; }
	}
}

std::string status_line()
{
	char s[512];
	int n = std::snprintf(s, sizeof(s), "%s", g_opt.set.c_str());
	for (int i = 0; i < MAXDISP; i++) {
		const view &v = g_views[size_t(i)];
		if (!v.shown || !v.w) continue;
		n += std::snprintf(s + n, sizeof(s) - size_t(n), "   display %d %dx%d: %.0f fps, %.0f new/s", i, v.w, v.h, v.fps, v.pictures);
	}
	if (g_spk.channels)
		n += std::snprintf(s + n, sizeof(s) - size_t(n), "   sound %s at %.1f%% speed, %u gaps", g_mute ? "muted" : "on", g_spk.ratio * 100.0, g_spk.underruns.load());
	if (g_opt.cab.door) n += std::snprintf(s + n, sizeof(s) - size_t(n), "   coin door %s", g_door_open ? "OPEN" : "closed");
	if (g_closing) std::snprintf(s + n, sizeof(s) - size_t(n), "   stopping: saving NVRAM...");
	return s;
}

std::string keys_line()
{
	if (g_entry)
		return "switch number: " + std::string(g_entry_neg ? "-" : "") + g_entry_digits + "_    Enter = press for " + std::to_string(g_opt.pulse_ms) +
			" ms (- first: open it, for one closed at rest)   H = hold closed / let go   Backspace   Esc = cancel";
	std::string k = g_opt.cab.known ? "" : "(no cabinet numbers for this set: --coin --start --flippers)   ";
	k += "5 4 3 6 coin   1 START   Shift flippers   Space action   T tilt   7 8 9 0 Back Minus Plus Select   End door   S + number: any switch   M mute   F11 full screen   Esc quit";
	if (!g_last_action.empty()) k += "      " + g_last_action;
	return k;
}

// ---- drawing
void layout(HWND hwnd)
{
	RECT rc;
	GetClientRect(hwnd, &rc);
	const int cw = rc.right, ch = std::max(1, int(rc.bottom) - STRIP);
	int total_w = 0, total_h = 0, shown = 0;
	for (auto &v : g_views) {
		if (!v.shown || !v.w) continue;
		const int scale = v.pkind == 2 ? std::max(1, 768 / std::max(1, v.w)) : 1; // a DMD drawn large
		total_w += v.w * scale + (shown ? GAP : 0);
		total_h = std::max(total_h, v.h * scale);
		shown++;
	}
	if (!shown) return;
	const double k = std::min(double(cw) / total_w, double(ch) / total_h);
	int x = (cw - int(total_w * k)) / 2;
	const int y = (ch - int(total_h * k)) / 2;
	for (auto &v : g_views) {
		if (!v.shown || !v.w) continue;
		const int scale = v.pkind == 2 ? std::max(1, 768 / std::max(1, v.w)) : 1;
		const int w = int(v.w * scale * k), h = int(v.h * scale * k);
		v.at = { x, y, x + w, y + h };
		x += w + int(GAP * k);
	}
}

// The window's size for the displays shown, at most 90% of the screen's work area, never enlarged
void fit_window(HWND hwnd)
{
	if (g_full) return;
	int total_w = 0, total_h = 0, shown = 0;
	for (auto &v : g_views) {
		if (!v.shown || !v.w) continue;
		const int scale = v.pkind == 2 ? std::max(1, 768 / std::max(1, v.w)) : 1;
		total_w += v.w * scale + (shown ? GAP : 0);
		total_h = std::max(total_h, v.h * scale);
		shown++;
	}
	if (!shown) { total_w = 1360; total_h = 768; }
	MONITORINFO mi{}; mi.cbSize = sizeof(mi);
	GetMonitorInfoA(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
	const int aw = int(mi.rcWork.right - mi.rcWork.left), ah = int(mi.rcWork.bottom - mi.rcWork.top);
	const double k = std::min({ 1.0, aw * 0.9 / total_w, (ah * 0.9 - STRIP - 40) / total_h });
	RECT r{ 0, 0, int(total_w * k), int(total_h * k) + STRIP };
	AdjustWindowRect(&r, DWORD(GetWindowLongPtrA(hwnd, GWL_STYLE)), FALSE);
	const int ww = r.right - r.left, wh = r.bottom - r.top;
	SetWindowPos(hwnd, nullptr, mi.rcWork.left + (aw - ww) / 2, mi.rcWork.top + (ah - wh) / 2, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
}

void draw_view(HDC dc, view &v)
{
	if (v.pixels.empty()) return;
	BITMAPINFO bi{};
	bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bi.bmiHeader.biWidth = v.w;
	bi.bmiHeader.biHeight = -v.h; // top down
	bi.bmiHeader.biPlanes = 1;
	bi.bmiHeader.biBitCount = 32;
	bi.bmiHeader.biCompression = BI_RGB;
	const int dw = v.at.right - v.at.left, dh = v.at.bottom - v.at.top;
	SetStretchBltMode(dc, v.pkind == 1 && (dw < v.w || dh < v.h) ? HALFTONE : COLORONCOLOR);
	SetBrushOrgEx(dc, 0, 0, nullptr);
	StretchDIBits(dc, v.at.left, v.at.top, dw, dh, 0, 0, v.w, v.h, v.pixels.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
}

void draw_strip(HDC dc, const RECT &client)
{
	RECT r{ 0, client.bottom - STRIP, client.right, client.bottom };
	HDC mem = CreateCompatibleDC(dc);
	HBITMAP bmp = CreateCompatibleBitmap(dc, std::max(1L, r.right), STRIP);
	HGDIOBJ old_bmp = SelectObject(mem, bmp), old_font = SelectObject(mem, g_font);
	RECT m{ 0, 0, r.right, STRIP };
	HBRUSH bg = CreateSolidBrush(RGB(28, 28, 32));
	FillRect(mem, &m, bg);
	DeleteObject(bg);
	SetBkMode(mem, TRANSPARENT);
	SetTextColor(mem, RGB(230, 230, 230));
	RECT t1{ 8, 3, m.right - 8, STRIP / 2 + 1 }, t2{ 8, STRIP / 2, m.right - 8, STRIP - 2 };
	const std::string a = status_line(), b = keys_line();
	DrawTextA(mem, a.c_str(), int(a.size()), &t1, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
	SetTextColor(mem, g_entry ? RGB(255, 210, 90) : RGB(160, 160, 170));
	DrawTextA(mem, b.c_str(), int(b.size()), &t2, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
	BitBlt(dc, 0, r.top, r.right, STRIP, mem, 0, 0, SRCCOPY);
	SelectObject(mem, old_font);
	SelectObject(mem, old_bmp);
	DeleteObject(bmp);
	DeleteDC(mem);
}

void paint_all(HWND hwnd, HDC dc)
{
	RECT rc;
	GetClientRect(hwnd, &rc);
	RECT area{ 0, 0, rc.right, std::max(0L, rc.bottom - STRIP) };
	// black round the displays (an exclusion clip, so the pictures themselves never flash)
	SaveDC(dc);
	bool any = false;
	for (auto &v : g_views)
		if (v.shown && !v.pixels.empty()) { ExcludeClipRect(dc, v.at.left, v.at.top, v.at.right, v.at.bottom); any = true; }
	FillRect(dc, &area, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
	if (!any) {
		HGDIOBJ old = SelectObject(dc, g_font);
		SetBkMode(dc, TRANSPARENT);
		SetTextColor(dc, RGB(200, 200, 200));
		const std::string text = "starting " + g_opt.set + " (a set's first start reads gigabytes: it can take a minute)";
		DrawTextA(dc, text.c_str(), int(text.size()), &area, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
		SelectObject(dc, old);
	}
	RestoreDC(dc, -1);
	for (auto &v : g_views)
		if (v.shown) draw_view(dc, v);
	draw_strip(dc, rc);
}

// Take each display's newest frame, as 32-bit pixels; true if a display was shown for the first time
bool take_frames(std::vector<int> &changed)
{
	bool new_display = false;
	for (int i = 0; i < MAXDISP; i++) {
		view &v = g_views[size_t(i)];
		int kind, width, height, depth;
		{
			std::lock_guard<std::mutex> lock(v.lock);
			if (!v.fresh) continue;
			v.fresh = false;
			v.work.swap(v.incoming);
			kind = v.kind; width = v.width; height = v.height; depth = v.depth;
		}
		const size_t n = size_t(width) * size_t(height);
		if (v.pixels.size() != n || v.w != width || v.h != height || v.pkind != kind) {
			new_display = new_display || v.pixels.empty() || v.w != width || v.h != height;
			v.pixels.assign(n, 0);
			v.w = width; v.h = height; v.pkind = kind;
		}
		const uint8_t *p = v.work.data();
		uint32_t *o = v.pixels.data();
		if (kind == 2) { // a DMD: brightness 0-255, drawn in a lit dot's orange
			for (size_t k = 0; k < n; k++) {
				const uint32_t b = p[k];
				o[k] = (b << 16) | ((b * 100 / 255) << 8) | (b * 20 / 255);
			}
		} else if (depth == 16) { // 5.6.5, red high
			const uint16_t *q = reinterpret_cast<const uint16_t *>(p);
			for (size_t k = 0; k < n; k++) {
				const uint32_t c = q[k], r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
				o[k] = (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
			}
		} else if (depth == 32) { // b,g,r,a: with a plugin host that shows such frames (--memmap, PINMAME_DISPLAY_BGRA=1)
			for (size_t k = 0; k < n; k++, p += 4) o[k] = (uint32_t(p[2]) << 16) | (uint32_t(p[1]) << 8) | p[0];
		} else { // r, g, b
			for (size_t k = 0; k < n; k++, p += 3) o[k] = (uint32_t(p[0]) << 16) | (uint32_t(p[1]) << 8) | p[2];
		}
		changed.push_back(i);
	}
	return new_display;
}

void toggle_full(HWND hwnd)
{
	const LONG_PTR style = GetWindowLongPtrA(hwnd, GWL_STYLE);
	if (!g_full) {
		MONITORINFO mi{}; mi.cbSize = sizeof(mi);
		g_placement.length = sizeof(g_placement);
		if (!GetWindowPlacement(hwnd, &g_placement) || !GetMonitorInfoA(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) return;
		SetWindowLongPtrA(hwnd, GWL_STYLE, style & ~LONG_PTR(WS_OVERLAPPEDWINDOW));
		SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
			mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
		g_full = true;
	} else {
		SetWindowLongPtrA(hwnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
		SetWindowPlacement(hwnd, &g_placement);
		SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
		g_full = false;
	}
}

void redraw_strip(HWND hwnd)
{
	HDC dc = GetDC(hwnd);
	RECT rc;
	GetClientRect(hwnd, &rc);
	draw_strip(dc, rc);
	ReleaseDC(hwnd, dc);
}

// A key's virtual key with left and right told apart
UINT real_vk(WPARAM wp, LPARAM lp)
{
	const UINT scan = (UINT(lp) >> 16) & 0xff;
	const bool ext = (lp >> 24) & 1;
	switch (wp) {
	case VK_SHIFT: return MapVirtualKeyA(scan, MAPVK_VSC_TO_VK_EX);
	case VK_CONTROL: return ext ? VK_RCONTROL : VK_LCONTROL;
	case VK_MENU: return ext ? VK_RMENU : VK_LMENU;
	default: return UINT(wp);
	}
}

bool entry_key(HWND hwnd, UINT vk)
{
	if (vk >= '0' && vk <= '9') { if (g_entry_digits.size() < 5) g_entry_digits += char(vk); return true; }
	if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) { if (g_entry_digits.size() < 5) g_entry_digits += char('0' + (vk - VK_NUMPAD0)); return true; }
	if (vk == VK_OEM_MINUS || vk == VK_SUBTRACT) { g_entry_neg = !g_entry_neg; return true; }
	if (vk == VK_BACK) { if (!g_entry_digits.empty()) g_entry_digits.pop_back(); else g_entry_neg = false; return true; }
	if (vk == VK_ESCAPE) { g_entry = false; return true; }
	const int sw = g_entry_digits.empty() ? 0 : std::atoi(g_entry_digits.c_str());
	if (vk == VK_RETURN) {
		if (sw > 0) start_pulse(hwnd, sw, g_entry_neg);
		g_entry = false;
		return true;
	}
	if (vk == 'H') {
		if (sw > 0 && g_opt.get_switch) {
			const int now = g_opt.get_switch(sw);
			set_sw(sw, !now);
			note("switch " + std::to_string(sw) + (now ? " let go (open)" : " held closed: H on it again lets go"));
		}
		g_entry = false;
		return true;
	}
	return false;
}

LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg) {
	case WM_APP_FRAME: {
		g_frame_posted = false;
		std::vector<int> changed;
		if (take_frames(changed)) {
			fit_window(hwnd);
			layout(hwnd);
			InvalidateRect(hwnd, nullptr, FALSE);
			return 0;
		}
		if (changed.empty()) return 0;
		HDC dc = GetDC(hwnd);
		for (int i : changed) draw_view(dc, g_views[size_t(i)]);
		ReleaseDC(hwnd, dc);
		return 0;
	}
	case WM_TIMER:
		if (wp == TIMER_STATUS) {
			static double last = now_s();
			const double t = now_s(), dt = std::max(0.1, t - last);
			last = t;
			for (auto &v : g_views) {
				const unsigned u = v.updates, c = v.changes;
				v.fps = (u - v.updates_was) / dt;
				v.pictures = (c - v.changes_was) / dt;
				v.updates_was = u;
				v.changes_was = c;
			}
			redraw_strip(hwnd);
			return 0;
		}
		if (auto it = g_pulses.find(wp); it != g_pulses.end()) {
			set_sw(it->second.sw, it->second.rest);
			g_pulses.erase(it);
			KillTimer(hwnd, wp);
		}
		return 0;
	case WM_SIZE:
		layout(hwnd);
		InvalidateRect(hwnd, nullptr, FALSE);
		return 0;
	case WM_ERASEBKGND:
		return 1;
	case WM_PAINT: {
		PAINTSTRUCT ps;
		HDC dc = BeginPaint(hwnd, &ps);
		paint_all(hwnd, dc);
		EndPaint(hwnd, &ps);
		return 0;
	}
	case WM_PRINTCLIENT: // PrintWindow: a picture of the window without bringing it forward
		paint_all(hwnd, reinterpret_cast<HDC>(wp));
		return 0;
	case WM_KEYDOWN:
	case WM_SYSKEYDOWN: {
		const UINT vk = real_vk(wp, lp);
		if (msg == WM_SYSKEYDOWN && vk == VK_F4) break; // Alt+F4 closes, as anywhere
		if (lp & (1 << 30)) return 0; // auto-repeat: the switch is already closed
		if (g_entry) {
			if (entry_key(hwnd, vk)) { redraw_strip(hwnd); return 0; }
		} else if (vk == 'S' || (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9)) {
			g_entry = true;
			g_entry_neg = false;
			g_entry_digits.clear();
			if (vk != 'S') entry_key(hwnd, vk);
			redraw_strip(hwnd);
			return 0;
		}
		if (vk == VK_ESCAPE || vk == 'Q') { PostMessageA(hwnd, WM_CLOSE, 0, 0); return 0; }
		if (vk == VK_F11) { toggle_full(hwnd); return 0; }
		if (vk == 'M') { g_mute = !g_mute; note(g_mute ? "sound muted" : "sound on"); redraw_strip(hwnd); return 0; }
		if (vk == VK_END && g_opt.cab.door) { // the coin door: a key press opens or shuts it, as VPX's End
			g_door_open = !g_door_open;
			set_sw(g_opt.cab.door, g_door_open ? 0 : 1); // the interlock is closed while the door is shut
			note(std::string("coin door ") + (g_door_open ? "open (switch " : "shut (switch ") + std::to_string(g_opt.cab.door) + (g_door_open ? " open)" : " closed)"));
			redraw_strip(hwnd);
			return 0;
		}
		std::vector<int> sws = switches_for(vk);
		sws.erase(std::remove(sws.begin(), sws.end(), 0), sws.end());
		if (sws.empty()) break;
		const UINT key = vk;
		if (g_held.count(key)) return 0;
		for (int sw : sws) hold(sw);
		g_held[key] = sws;
		std::string list;
		for (int sw : sws) list += (list.empty() ? "" : ", ") + std::to_string(sw);
		note(std::string(key_name(vk)) + ": switch " + list);
		return 0;
	}
	case WM_KEYUP:
	case WM_SYSKEYUP: {
		const UINT vk = real_vk(wp, lp);
		auto it = g_held.find(vk);
		if (it == g_held.end()) break;
		for (int sw : it->second) release(sw);
		g_held.erase(it);
		return 0;
	}
	case WM_KILLFOCUS:
		release_all(); // a flipper must not stay up because the window lost the key's release
		return 0;
	case WM_CLOSE:
		if (!g_closing) note("quit: stopping the machine (NVRAM is saved as it stops)");
		g_closing = true;
		redraw_strip(hwnd);
		return 0; // the window goes once the machine has stopped (close())
	case WM_APP_DONE:
		DestroyWindow(hwnd);
		return 0;
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcA(hwnd, msg, wp, lp);
}

void window_thread(std::atomic<int> *made)
{
	SetProcessDPIAware(); // the LCD's pixels as pixels, not stretched by Windows' scaling
	WNDCLASSA wc{};
	wc.lpfnWndProc = wndproc;
	wc.hInstance = GetModuleHandleA(nullptr);
	wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
	wc.hIcon = LoadIconA(nullptr, IDI_APPLICATION);
	wc.lpszClassName = "spike2_lpview";
	RegisterClassA(&wc);
	g_font = CreateFontA(-15, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
	const std::string title = "VPMU view - " + g_opt.set;
	HWND hwnd = CreateWindowExA(0, wc.lpszClassName, title.c_str(), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1024, 640,
		nullptr, nullptr, wc.hInstance, nullptr);
	if (!hwnd) { *made = -1; return; }
	g_hwnd = hwnd;
	fit_window(hwnd);
	ShowWindow(hwnd, g_opt.background ? SW_SHOWNOACTIVATE : SW_SHOW); // never forced to the front: keys typed elsewhere stay there
	SetTimer(hwnd, TIMER_STATUS, 500, nullptr);
	*made = 1;
	MSG m;
	while (GetMessageA(&m, nullptr, 0, 0) > 0) {
		TranslateMessage(&m);
		DispatchMessageA(&m);
	}
	g_hwnd = nullptr;
	DeleteObject(g_font);
}

} // namespace

bool open(const options &o)
{
	g_opt = o;
	std::atomic<int> made{0};
	g_thread = std::thread(window_thread, &made);
	while (!made) std::this_thread::sleep_for(std::chrono::milliseconds(5));
	if (made < 0) { g_thread.join(); return false; }
	return true;
}

void display_updated(int index, const void *data, const PinmameDisplayLayout *l)
{
	if (index < 0 || index >= MAXDISP || !l || (l->type & PINMAME_DISPLAY_TYPE_NODISP)) return;
	const int seg = l->type & PINMAME_DISPLAY_TYPE_SEGMASK;
	const int kind = seg == PINMAME_DISPLAY_TYPE_VIDEO ? 1 : seg == PINMAME_DISPLAY_TYPE_DMD ? 2 : 0;
	if (!kind) return; // segment displays: libpinmame hands a DMD made of them too
	view &v = g_views[size_t(index)];
	v.updates++;
	if (!data) return;
	v.changes++;
	const size_t bytes = size_t(l->width) * size_t(l->height) * (kind == 2 ? 1 : l->depth == 16 ? 2 : l->depth == 32 ? 4 : 3);
	{
		std::lock_guard<std::mutex> lock(v.lock);
		v.incoming.assign(static_cast<const uint8_t *>(data), static_cast<const uint8_t *>(data) + bytes);
		v.kind = kind; v.width = l->width; v.height = l->height; v.depth = l->depth;
		v.fresh = true;
	}
	v.shown = true;
	HWND hwnd = g_hwnd;
	if (hwnd && !g_frame_posted.exchange(true)) PostMessageA(hwnd, WM_APP_FRAME, 0, 0);
}

void audio_available(int channels, int rate)
{
	if (!g_opt.sound || channels < 1 || channels > 2 || rate <= 0) return;
	if (g_spk.thread.joinable() && g_spk.channels == channels && g_spk.rate == rate) return;
	speaker_stop();
	{
		std::lock_guard<std::mutex> lock(g_spk.lock);
		g_spk.channels = channels;
		g_spk.rate = rate;
		g_spk.ring.assign(size_t(rate) * size_t(channels), 0); // a second
		g_spk.read = g_spk.count = 0;
	}
	g_spk.thread = std::thread(speaker_run);
}

void audio_updated(const float *samples, int frames)
{
	speaker &s = g_spk;
	if (!s.channels || !samples || frames <= 0) return;
	const size_t n = size_t(frames) * size_t(s.channels);
	s.received += unsigned(frames);
	if (static const bool debug = std::getenv("LPVIEW_DEBUG") != nullptr; debug) {
		static double last = 0.0;
		const double t = now_s();
		if (last > 0.0 && t - last > 0.04) std::printf("[view %7.3f] sound came %.0f ms after the last (%d frames)\n", t, (t - last) * 1000.0, frames);
		last = t;
	}
	std::lock_guard<std::mutex> lock(s.lock);
	const size_t cap = s.ring.size();
	for (size_t i = 0; i < n; i++) {
		if (s.count == cap) { s.read = (s.read + size_t(s.channels)) % cap; s.count -= size_t(s.channels); s.dropped++; } // full: the oldest go
		const float f = std::clamp(samples[i], -1.0f, 1.0f);
		s.ring[(s.read + s.count) % cap] = int16_t(std::lround(f * 32767.0f));
		s.count++;
	}
}

bool closing() { return g_closing; }

void request_close() { g_closing = true; }

void close()
{
	speaker_stop();
	if (HWND hwnd = g_hwnd) PostMessageA(hwnd, WM_APP_DONE, 0, 0);
	if (g_thread.joinable()) g_thread.join();
	std::printf("[view] closed: sound read at %.1f%% speed at the end, %u gaps, %u sound frames dropped\n", g_spk.ratio * 100.0,
		g_spk.underruns.load(), g_spk.dropped.load());
}

} // namespace lpview
