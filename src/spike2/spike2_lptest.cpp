// Runs a Spike 2 set through libpinmame (pinmame64.dll) the way a VPX table does, without VPX: the
// library is loaded at run time, the game started by its set name, coins dropped and START pressed
// on a timetable (seconds from when the machine runs: loading gigabytes of set takes a while), and
// the LCD saved as PNG pictures once a second, with the coils, lamps and sound the library hands
// out reported along the way.
//
//    spike2_lptest <set> [--library <dll>] [--vpm <folder>] [--roms <folder>[;<folder>...]] [--nvram <folder>]
//    spike2_lptest <pinmame64.dll> <vpm path> <set> [--seconds N] [--frames <dir>]
//                  [--coin <switch>] [--coins N] [--coin-at <s>] [--start <switch>] [--start-at <s>]
//                  [--press <s>:<switch>[:<ms>]]... [--lamp <n>]...
//                  [--devices <dir>]
//                  [--axis <mech>:<ms>:<half>:<start>:<switch>@<place>[,...]]...
//                  [--memmap <platform.json> <map.json> [--states <s>]] [--read-memory <address>:<bytes>]...
//                  [--window [--mute] [--background] [--flippers <L>:<R>[:<UL>:<UR>]] [--launch <sw>] [--door <sw>]
//                   [--service <Select sw>] [--pulse <ms>]]
//
// --window shows the displays live in a window, plays the sound and takes keys for the cabinet's
// switches (spike2_lpview.cpp; the numbers by title as spike2.vbs has them, --coin/--start/--flippers/
// --launch/--door/--service to change them); it runs until the window is closed (Esc), and drops no
// coins and presses no START unless --coins / --start-at ask. Built with -DSPIKE2_LPTEST_VIEW it is
// vpmu_view, the window on without --window. Ctrl+C stops the machine as quitting does: NVRAM saved.
//
// The vpm path (the PinMAME folder) holds roms/<set>.zip and nvram/<set>.nv as PinMAME has them;
// --roms (several folders, ';' between) and --nvram put those elsewhere (PinmameSetPath), so a set
// is read where it is. With the set's name alone the library and folders come from <exe>.ini beside
// the exe (library=, vpm=, roms=, nvram=, and env=NAME=VALUE lines set for the library when the
// environment has none), else as the VPMU plugin finds them in VPX: VPX's own setting for it
// ([Plugin.VPMU] PinMAMEPath in the settings file VPX is started with: --vpx-ini <file>, else the ones
// chosen in the VPMU app, else the newest %APPDATA%\VPinballX\<version>\VPinballX.ini; else the
// pinmame folder there), then Visual PinMAME's (its install folder and its folder settings); the
// library from vpmu64.dll or pinmame64.dll beside the exe if none is named. A viewer also gives each
// title what its table always does (cabinet_for: switches at rest, motors) before the command line's
// options. The LCD needs ANGLE (libEGL.dll, libGLESv2.dll) beside the library or in the directory
// SPIKE2_ANGLE names; SPIKE2_LOG passes the subsystem's log on.
// --memmap hands the library a memory map (PinmameSetMemMap, the files VPX's PinMAME plugin loads
// from its memmaps folder) and reads the states it makes of it, the plugin bus group "Game States",
// every --states seconds (default 1) as a plugin does, printing each one that changed; the tool is
// the plugin host for that (MsgPlugin.h). --read-memory prints those bytes of the game's memory
// (PinmameReadMainCPUMemory) as they change. (Both as spike1_lptest has them.) --devices writes the
// machine's devices - every switch, coil, servo, motor and lamp, by the number a table uses and the
// game's own name - to <dir>/<set>.csv: it sets PINMAME_DEVICES for the library, which writes the file
// (the folder is made if it is not there).

#include "../libpinmame/libpinmame.h"
#include "../libpinmame/PinMAMEPlugin.h"
#include "../libpinmame/plugins/MsgPlugin.h"
#include "../libpinmame/plugins/ControllerPlugin.h"
#include "spike2_lpview.h"

#include <array>
#include <atomic>
#include <chrono>
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <cstdarg>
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

namespace {

using clock_type = std::chrono::steady_clock;
clock_type::time_point g_t0 = clock_type::now();
double now_s() { return std::chrono::duration<double>(clock_type::now() - g_t0).count(); }

std::string g_frames;
bool g_window = false; // --window: the displays, sound and keys in a window (spike2_lpview.cpp)
std::atomic<int> g_state{0};
std::atomic<unsigned> g_display_updates{0}, g_display_changes{0}, g_saved{0}, g_solenoid_changes{0};
std::atomic<long long> g_audio_samples{0};
std::mutex g_peak_lock;
// --react: a solenoid turning on sets switches, as a table's mechanism would (applied by the main loop)
struct reaction { int sol, sw, level; };
std::vector<reaction> g_reactions;
std::mutex g_react_lock;
std::vector<std::pair<int, int>> g_react_pending;
// --bank: a two-position mechanism a coil moves, as Jurassic Park's table moves its raptor bank: it
// rests up (its up switch closed); each turn-on of the coil sends it to the other end, both switches
// open while it travels, and the switch at that end closes when it gets there
struct bank { int sol = 0, down = 0, up = 0, ms = 0, pos = 0, target = 0; bool moving = false; double arrive = 0.0; };
std::vector<bank> g_banks;
std::vector<int> g_bank_pending;
// --tilt: a head a motor channel drives up and down, as Jurassic Park's table moves the T-Rex's: the
// mech's sign is the drive (-1 up, +1 down), the head crosses its travel in `ms`, and the Up / Mid /
// Down switches close within `half` (of the travel) of 0, `mid` and 1; it starts up
struct tilt { int mech = -1, up = 0, mid = 0, down = 0, ms = 0; double mid_at = 0.5, half = 0.05, pos = 0.0, last_t = -1.0; int drive = 0, closed = -1; };
tilt g_tilt;
// --axis: a toy a motor channel drives along a track, as Batman 66's table moves its crane and turntable:
// the mech's sign is the drive (-1 toward 0, +1 toward 1), it crosses the track in `ms`, and each listed
// switch is closed while the toy is within `half` (of the track) of that switch's place (a switch may be
// listed at several places); it starts at `start`
struct axis { int mech = -1, ms = 0, drive = 0; double half = 0.02, pos = 0.0, last_t = -1.0; std::vector<std::pair<int, double>> sw; std::map<int, int> closed; };
std::vector<axis> g_axes;
// --cam: a cam a coil turns one way round while it is on, as The Uncanny X-Men's table turns the Sentinel head's
// (Sentinel Motor 13; Head Down 72 at the bottom, Head Up 71 at the top): it goes once round in `ms`, and each listed
// switch is closed while the cam is within `half` (of a turn) of that switch's place; it starts at `start`
struct cam { int sol = 0, ms = 0; bool on = false; double half = 0.03, pos = 0.0, last_t = -1.0; std::vector<std::pair<int, double>> sw; std::map<int, int> closed; };
std::vector<cam> g_cams;
std::array<std::atomic<int>, 256> g_sol_level{}; // each solenoid's level as last reported (--cam)
float g_peak = 0.0f;

bool write_png(const std::string &path, const std::vector<uint8_t> &rgb, uint32_t w, uint32_t h)
{
	static std::array<uint32_t, 256> crc_table = [] {
		std::array<uint32_t, 256> t{};
		for (uint32_t n = 0; n < 256; n++) {
			uint32_t c = n;
			for (int k = 0; k < 8; k++) c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
			t[n] = c;
		}
		return t;
	}();
	auto crc = [](const uint8_t *p, size_t n, uint32_t c = 0xffffffffu) {
		for (size_t i = 0; i < n; i++) c = crc_table[(c ^ p[i]) & 0xff] ^ (c >> 8);
		return c;
	};
	std::vector<uint8_t> raw;
	raw.reserve(size_t(h) * (size_t(w) * 3 + 1));
	for (uint32_t y = 0; y < h; y++) {
		raw.push_back(0); // no filter
		raw.insert(raw.end(), rgb.begin() + ptrdiff_t(size_t(y) * w * 3), rgb.begin() + ptrdiff_t(size_t(y + 1) * w * 3));
	}
	std::vector<uint8_t> z = { 0x78, 0x01 };
	uint32_t a = 1, b2 = 0;
	for (uint8_t v : raw) { a = (a + v) % 65521; b2 = (b2 + a) % 65521; }
	for (size_t at = 0; at < raw.size(); ) {
		const size_t n = std::min<size_t>(65535, raw.size() - at);
		z.push_back(at + n == raw.size() ? 1 : 0);
		z.push_back(uint8_t(n)); z.push_back(uint8_t(n >> 8)); z.push_back(uint8_t(~n)); z.push_back(uint8_t(~n >> 8));
		z.insert(z.end(), raw.begin() + ptrdiff_t(at), raw.begin() + ptrdiff_t(at + n));
		at += n;
	}
	const uint32_t adler = (b2 << 16) | a;
	z.push_back(uint8_t(adler >> 24)); z.push_back(uint8_t(adler >> 16)); z.push_back(uint8_t(adler >> 8)); z.push_back(uint8_t(adler));
	std::FILE *fp = std::fopen(path.c_str(), "wb");
	if (!fp) return false;
	auto be32 = [](uint32_t v, uint8_t *o) { o[0] = uint8_t(v >> 24); o[1] = uint8_t(v >> 16); o[2] = uint8_t(v >> 8); o[3] = uint8_t(v); };
	auto chunk = [&](const char *type, const uint8_t *data, size_t n) {
		uint8_t head[8];
		be32(uint32_t(n), head);
		std::memcpy(head + 4, type, 4);
		std::fwrite(head, 1, 8, fp);
		if (n) std::fwrite(data, 1, n, fp);
		uint32_t c = crc(head + 4, 4);
		c = crc(data, n, c) ^ 0xffffffffu;
		uint8_t tail[4];
		be32(c, tail);
		std::fwrite(tail, 1, 4, fp);
	};
	static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a };
	std::fwrite(sig, 1, 8, fp);
	uint8_t ihdr[13];
	be32(w, ihdr); be32(h, ihdr + 4);
	ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
	chunk("IHDR", ihdr, 13);
	chunk("IDAT", z.data(), z.size());
	chunk("IEND", nullptr, 0);
	std::fclose(fp);
	return true;
}

void PINMAMECALLBACK on_state(int state, void *)
{
	g_state = state;
	std::printf("[%7.3f] state %d\n", now_s(), state);
}

void PINMAMECALLBACK on_display_available(int index, int count, PinmameDisplayLayout *l, void *)
{
	std::printf("[%7.3f] display %d of %d: type %d, %dx%d at %d,%d, depth %d\n", now_s(), index, count, l->type, l->width, l->height, l->left, l->top, l->depth);
}

void PINMAMECALLBACK on_display_updated(int index, void *data, PinmameDisplayLayout *l, void *)
{
	// the library passes the frame only when it changed: the last one stands for the screen until
	// then, each display's its own
	if (g_window) lpview::display_updated(index, data, l);
	static std::map<int, std::vector<uint8_t>> frames;
	static std::map<int, int> next_save;
	std::vector<uint8_t> &last = frames[index];
	int &g_next_save = next_save[index];
	g_display_updates++;
	if (data) {
		g_display_changes++;
		const uint8_t *p = static_cast<const uint8_t *>(data);
		// only video is saved, and only a video frame has 2, 3 or 4 bytes a pixel: a DMD's (Spike 1) is
		// one byte a dot, whatever its depth says
		if ((l->type & PINMAME_DISPLAY_TYPE_VIDEO) == PINMAME_DISPLAY_TYPE_VIDEO)
			last.assign(p, p + size_t(l->width) * l->height * (l->depth == 16 ? 2 : l->depth == 32 ? 4 : 3));
	}
	if (last.empty() || g_frames.empty() || (l->type & PINMAME_DISPLAY_TYPE_VIDEO) != PINMAME_DISPLAY_TYPE_VIDEO) return;
	const int second = int(now_s());
	if (second < g_next_save) return;
	g_next_save = second + 1;
	const uint32_t w = uint32_t(l->width), h = uint32_t(l->height);
	std::vector<uint8_t> rgb(size_t(w) * h * 3);
	if (l->depth == 16) { // 5.6.5
		const uint16_t *p = reinterpret_cast<const uint16_t *>(last.data());
		for (size_t i = 0; i < size_t(w) * h; i++) {
			const uint16_t c = p[i];
			rgb[3 * i] = uint8_t(((c >> 11) & 0x1f) * 255 / 31);
			rgb[3 * i + 1] = uint8_t(((c >> 5) & 0x3f) * 255 / 63);
			rgb[3 * i + 2] = uint8_t((c & 0x1f) * 255 / 31);
		}
	}
	else if (l->depth == 32) { // b,g,r,a: a plugin host is set (--memmap) and shows such frames (PINMAME_DISPLAY_BGRA=1)
		const uint8_t *p = last.data();
		for (size_t i = 0; i < size_t(w) * h; i++, p += 4) {
			rgb[3 * i] = p[2];
			rgb[3 * i + 1] = p[1];
			rgb[3 * i + 2] = p[0];
		}
	}
	else std::memcpy(rgb.data(), last.data(), rgb.size());
	char name[64];
	std::snprintf(name, sizeof(name), "/lcd%d_%03d.png", index, second);
	if (write_png(g_frames + name, rgb, w, h)) g_saved++;
}

FILE *g_wav = nullptr;
int g_wav_channels = 2, g_wav_rate = 44100;
long long g_wav_values = 0;

void wav_header(FILE *f, long long values)
{
	auto u32 = [f](uint32_t v) { std::fwrite(&v, 4, 1, f); };
	auto u16 = [f](uint16_t v) { std::fwrite(&v, 2, 1, f); };
	const uint32_t bytes = uint32_t(values * 4);
	std::fseek(f, 0, SEEK_SET);
	std::fwrite("RIFF", 1, 4, f); u32(36 + bytes); std::fwrite("WAVEfmt ", 1, 8, f);
	u32(16); u16(3); u16(uint16_t(g_wav_channels)); u32(uint32_t(g_wav_rate)); u32(uint32_t(g_wav_rate * g_wav_channels * 4)); u16(uint16_t(g_wav_channels * 4)); u16(32);
	std::fwrite("data", 1, 4, f); u32(bytes);
}

int PINMAMECALLBACK on_audio_available(PinmameAudioInfo *a, void *)
{
	g_wav_channels = a->channels;
	g_wav_rate = int(a->sampleRate);
	std::printf("[%7.3f] audio: format %d, %d channels, %.0f Hz, %.2f fps, %d samples a frame, buffer %d\n", now_s(),
		a->format, a->channels, a->sampleRate, a->framesPerSecond, a->samplesPerFrame, a->bufferSize);
	if (g_window) lpview::audio_available(a->channels, int(a->sampleRate));
	return a->samplesPerFrame;
}

int PINMAMECALLBACK on_audio_updated(void *buffer, int samples, void *)
{
	const float *f = static_cast<const float *>(buffer);
	float peak = 0.0f;
	for (int i = 0; i < samples; i++) peak = std::max(peak, std::fabs(f[i]));
	{
		std::lock_guard<std::mutex> lock(g_peak_lock);
		g_peak = std::max(g_peak, peak);
	}
	g_audio_samples += samples;
	if (g_window) lpview::audio_updated(f, samples);
	if (g_wav) { std::fwrite(f, sizeof(float), size_t(samples) * g_wav_channels, g_wav); g_wav_values += (long long)samples * g_wav_channels; }
	return samples;
}

void PINMAMECALLBACK on_mech_available(int, PinmameMechInfo *, void *) {}
void PINMAMECALLBACK on_mech_updated(int, PinmameMechInfo *, void *) {}

void PINMAMECALLBACK on_solenoid(PinmameSolenoidState *s, void *)
{
	if (g_solenoid_changes++ < 200) {
		if (s->state && s->state != 1) std::printf("[%7.3f] solenoid %d on (level %d)\n", now_s(), s->solNo, s->state);
		else std::printf("[%7.3f] solenoid %d %s\n", now_s(), s->solNo, s->state ? "on" : "off");
	}
	if (s->solNo >= 0 && s->solNo < int(g_sol_level.size())) g_sol_level[size_t(s->solNo)] = s->state;
	if (s->state) {
		std::lock_guard<std::mutex> lock(g_react_lock);
		for (const reaction &r : g_reactions) if (r.sol == s->solNo) g_react_pending.push_back({ r.sw, r.level });
		for (const bank &b : g_banks) if (b.sol == s->solNo) g_bank_pending.push_back(b.sol);
	}
}

void PINMAMECALLBACK on_console(void *, int, void *) {}
int PINMAMECALLBACK is_key_pressed(PINMAME_KEYCODE, void *) { return 0; }

void PINMAMECALLBACK on_log(PINMAME_LOG_LEVEL level, const char *format, va_list args, void *)
{
	char buffer[1024];
	std::vsnprintf(buffer, sizeof(buffer), format, args);
	std::printf("[%7.3f] %s: %s\n", now_s(), level == PINMAME_LOG_LEVEL_ERROR ? "ERROR" : level == PINMAME_LOG_LEVEL_INFO ? "INFO" : "DEBUG", buffer);
}

void PINMAMECALLBACK on_sound_command(int, int, void *) {}

// The plugin host for --memmap: just enough of MsgPlugin.h for the library to register its state
// blocks at the game start (from RunOnMainThread) and for the tool to ask for them (GetStateSrc)
namespace host {

constexpr uint32_t TOOL_ENDPOINT = 1, PINMAME_ENDPOINT = 2;
std::mutex g_lock;
std::vector<std::string> g_msg_names; // a message's id is its index + 1
struct subscription { uint32_t endpoint; unsigned msg; msgpi_msg_callback callback; void *context; };
std::vector<subscription> g_subs;
struct pending { clock_type::time_point at; msgpi_timer_callback callback; void *data; bool *done; };
std::vector<pending> g_pending;
std::condition_variable g_ran;
std::thread::id g_main;

unsigned MSGPIAPI get_endpoint(const char *) { return 0; }
void MSGPIAPI get_endpoint_info(const uint32_t, MsgEndpointInfo *info) { *info = { "lptest", "spike2_lptest", "", "", "", "" }; }
unsigned MSGPIAPI get_msg_id(const char *name_space, const char *name)
{
	const std::string key = std::string(name_space) + '/' + name;
	std::lock_guard<std::mutex> lock(g_lock);
	for (size_t i = 0; i < g_msg_names.size(); i++) if (g_msg_names[i] == key) return unsigned(i + 1);
	g_msg_names.push_back(key);
	return unsigned(g_msg_names.size());
}
void MSGPIAPI subscribe(const uint32_t endpoint, const unsigned msg, const msgpi_msg_callback callback, void *context)
{
	std::lock_guard<std::mutex> lock(g_lock);
	g_subs.push_back({ endpoint, msg, callback, context });
}
void MSGPIAPI unsubscribe(const unsigned msg, const msgpi_msg_callback callback, void *context)
{
	std::lock_guard<std::mutex> lock(g_lock);
	g_subs.erase(std::remove_if(g_subs.begin(), g_subs.end(), [&](const subscription &s) { return s.msg == msg && s.callback == callback && s.context == context; }), g_subs.end());
}
void deliver(const unsigned msg, const uint32_t target, void *data) // target 0: every subscriber
{
	std::vector<subscription> to;
	{
		std::lock_guard<std::mutex> lock(g_lock);
		for (const auto &s : g_subs) if (s.msg == msg && (!target || s.endpoint == target)) to.push_back(s);
	}
	for (const auto &s : to) s.callback(msg, s.context, data);
}
void MSGPIAPI broadcast(const uint32_t, const unsigned msg, void *data) { deliver(msg, 0, data); }
void MSGPIAPI send(const uint32_t, const unsigned msg, const uint32_t target, void *data) { deliver(msg, target, data); }
void MSGPIAPI release_msg_id(const unsigned) {}
void MSGPIAPI register_setting(const uint32_t, MsgSettingDef *) {}
void MSGPIAPI save_setting(const uint32_t, MsgSettingDef *) {}
// Run on the tool's own thread from pump(); a negative delay waits for it (at once from that thread)
void MSGPIAPI run_on_main_thread(const uint32_t, const double delay, const msgpi_timer_callback callback, void *data)
{
	if (delay < 0 && std::this_thread::get_id() == g_main) { callback(data); return; }
	bool done = false;
	std::unique_lock<std::mutex> lock(g_lock);
	g_pending.push_back({ clock_type::now() + std::chrono::microseconds(int64_t(std::max(0.0, delay) * 1e6)), callback, data, delay < 0 ? &done : nullptr });
	if (delay < 0) g_ran.wait_for(lock, std::chrono::seconds(5), [&] { return done; });
}
void pump()
{
	for (;;) {
		pending p{};
		{
			std::lock_guard<std::mutex> lock(g_lock);
			const auto due = std::find_if(g_pending.begin(), g_pending.end(), [](const pending &q) { return q.at <= clock_type::now(); });
			if (due == g_pending.end()) return;
			p = *due;
			g_pending.erase(due);
		}
		p.callback(p.data);
		if (p.done) {
			std::lock_guard<std::mutex> lock(g_lock);
			*p.done = true;
			g_ran.notify_all();
		}
	}
}
void MSGPIAPI flush(const uint32_t) { pump(); }

MsgPluginAPI g_api = { 1, get_endpoint, get_endpoint_info, get_msg_id, subscribe, unsubscribe, broadcast, send, release_msg_id,
	register_setting, save_setting, run_on_main_thread, flush };

// The library's "Game States" block, each state as text, by its group and name
std::map<std::string, std::string> game_states()
{
	std::map<std::string, std::string> out;
	std::vector<StateSrcId> entries(64);
	GetStateSrcMsg msg = { unsigned(entries.size()), 0, entries.data() };
	broadcast(TOOL_ENDPOINT, get_msg_id(CTLPI_NAMESPACE, CTLPI_STATE_GET_SRC_MSG), &msg);
	for (unsigned i = 0; i < std::min(msg.count, msg.maxEntryCount); i++) {
		const StateSrcId &src = entries[i];
		if (!src.name || std::string(src.name) != "Game States") continue;
		for (unsigned k = 0; k < src.nStates; k++) {
			const StateDef &d = src.stateDefs[k];
			if (!d.GetState) continue;
			std::string value;
			if (d.dataFormat == CTLPI_STATE_FORMAT_STRING) {
				const char *text = nullptr;
				d.GetState(d.callContext, &text);
				value = '"' + std::string(text ? text : "") + '"';
			} else if (d.dataFormat == CTLPI_STATE_FORMAT_INT64) {
				int64_t v = 0;
				d.GetState(d.callContext, &v);
				value = std::to_string(v);
			} else value = "(format " + std::to_string(d.dataFormat) + ")";
			out[std::string(d.desc ? d.desc : "") + " | " + (d.name ? d.name : "")] = value;
		}
	}
	return out;
}

} // namespace host

template <typename T> bool bind(HMODULE dll, T &fn, const char *name)
{
	fn = reinterpret_cast<T>(reinterpret_cast<void *>(GetProcAddress(dll, name)));
	if (!fn) std::fprintf(stderr, "%s is not in the library\n", name);
	return fn != nullptr;
}

// Where the library and the game's folders come from when the command line gives only a set
// (vpmu_view <set>): the command line first, then the settings file beside the exe, then what the
// VPMU plugin itself uses in VPX on Windows: Visual PinMAME's install folder and its own folder
// settings. Nothing about anyone's folders is built in.
struct folders {
	std::string library, vpm, roms, nvram, samples, cfg, hiscore;
	std::vector<std::pair<std::string, std::string>> env; // the settings file's env=NAME=VALUE lines
	std::string ini;                                       // that file, when there is one
	std::string vpm_from;                                  // where vpm came from, for the log
};

std::string exe_path()
{
	char path[MAX_PATH * 2] = {};
	const DWORD n = GetModuleFileNameA(nullptr, path, DWORD(sizeof(path)));
	return n ? std::string(path, n) : std::string();
}

std::string dir_of(const std::string &path)
{
	const size_t slash = path.find_last_of("\\/");
	return slash == std::string::npos ? std::string(".") : path.substr(0, slash);
}

bool is_file(const std::string &path)
{
	const DWORD a = GetFileAttributesA(path.c_str());
	return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

std::string trim(const std::string &s)
{
	const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
	return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

// <exe without its extension>.ini: key=value lines (library, vpm, roms, nvram, env=NAME=VALUE), ; or # comments
void read_settings(folders &f)
{
	std::string path = exe_path();
	const size_t dot = path.find_last_of('.');
	if (dot == std::string::npos || dot < path.find_last_of("\\/") + 1) return;
	path = path.substr(0, dot) + ".ini";
	std::ifstream in(path);
	if (!in) return;
	f.ini = path;
	for (std::string line; std::getline(in, line);) {
		line = trim(line);
		if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[') continue;
		const size_t eq = line.find('=');
		if (eq == std::string::npos) continue;
		std::string key = trim(line.substr(0, eq));
		const std::string value = trim(line.substr(eq + 1));
		for (char &c : key) c = char(std::tolower(uint8_t(c)));
		if (key == "library") f.library = value;
		else if (key == "vpm") f.vpm = value;
		else if (key == "roms") f.roms = value;
		else if (key == "nvram") f.nvram = value;
		else if (key == "env") {
			const size_t eq2 = value.find('=');
			if (eq2 != std::string::npos && eq2 > 0) f.env.emplace_back(trim(value.substr(0, eq2)), trim(value.substr(eq2 + 1)));
		}
	}
}

#ifndef RRF_SUBKEY_WOW6464KEY // Windows 7's (older MinGW headers lack them)
#define RRF_SUBKEY_WOW6464KEY 0x00010000
#define RRF_SUBKEY_WOW6432KEY 0x00020000
#endif

std::string registry_string(HKEY root, const char *key, const char *name, DWORD view)
{
	char value[2048] = {};
	DWORD size = DWORD(sizeof(value));
	if (RegGetValueA(root, key, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | view, nullptr, value, &size) != ERROR_SUCCESS) return {};
	return value;
}

// Visual PinMAME's folders, as the VPMU plugin reads them: its install folder (VPinMAME.dll's), and
// its own folder settings (each may list several folders, ';' between them)
void visual_pinmame_folders(folders &f)
{
	const char *globals = "Software\\Freeware\\Visual PinMame\\globals";
	const std::string roms = registry_string(HKEY_CURRENT_USER, globals, "rompath", 0);
	for (const DWORD view : { DWORD(0), DWORD(RRF_SUBKEY_WOW6464KEY), DWORD(RRF_SUBKEY_WOW6432KEY) }) {
		const std::string dll = registry_string(HKEY_CLASSES_ROOT, "CLSID\\{F389C8B7-144F-4C63-A2E3-246D168F9D39}\\InprocServer32", nullptr, view);
		if (!dll.empty() && is_file(dll)) { f.vpm = dir_of(dll); break; }
	}
	if (f.vpm.empty() && !roms.empty()) { // not installed (anymore): the folder holding the first ROM folder
		std::string first = roms.substr(0, roms.find(';'));
		while (!first.empty() && (first.back() == '\\' || first.back() == '/')) first.pop_back();
		if (!first.empty()) f.vpm = dir_of(first);
	}
	if (f.vpm.empty()) return;
	f.vpm_from = "Visual PinMAME's settings";
	if (f.roms.empty()) f.roms = roms;
	if (f.nvram.empty()) f.nvram = registry_string(HKEY_CURRENT_USER, globals, "nvram_directory", 0);
	f.samples = registry_string(HKEY_CURRENT_USER, globals, "samplepath", 0);
	f.cfg = registry_string(HKEY_CURRENT_USER, globals, "cfg_directory", 0);
	f.hiscore = registry_string(HKEY_CURRENT_USER, globals, "hiscore_directory", 0);
}

// VPX's user folders, %APPDATA%\VPinballX\<version>, the newest first (10.10 before 10.9 before 10.8)
std::vector<std::filesystem::path> vpx_user_dirs()
{
	std::vector<std::filesystem::path> out;
	const char *appdata = std::getenv("APPDATA");
	if (!appdata || !*appdata) return out;
	std::error_code ec;
	std::vector<std::pair<std::vector<int>, std::filesystem::path>> versions;
	for (const auto &e : std::filesystem::directory_iterator(std::filesystem::path(appdata) / "VPinballX", ec)) {
		if (!e.is_directory(ec)) continue;
		std::vector<int> v;
		std::stringstream parts(e.path().filename().string());
		for (std::string p; std::getline(parts, p, '.');) v.push_back(std::isdigit(uint8_t(p.empty() ? 'x' : p[0])) ? std::atoi(p.c_str()) : -1);
		versions.emplace_back(v, e.path());
	}
	std::sort(versions.begin(), versions.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
	for (const auto &[v, dir] : versions) out.push_back(dir);
	return out;
}

// The VPMU library when none is beside the exe: the viewer beside the VPMU app (the package's top folder, or VPMU's
// folder as its setup made it). The package's plugins\vpmu below it, the plugin folder the setup's state file there
// names (plugin=), else the newest VPX user folder's plugins\vpmu
std::string library_near(const std::string &here)
{
	const std::string package = here + "\\plugins\\vpmu\\vpmu64.dll";
	if (is_file(package)) return package;
	std::ifstream state(here + "\\vpmu-setup.ini");
	for (std::string line; std::getline(state, line);) {
		line = trim(line);
		if (line.rfind("plugin=", 0) != 0) continue;
		const std::string dll = line.substr(7) + "\\vpmu64.dll";
		if (is_file(dll)) return dll;
	}
	for (const std::filesystem::path &dir : vpx_user_dirs()) {
		const std::string dll = (dir / "plugins" / "vpmu" / "vpmu64.dll").string();
		if (is_file(dll)) return dll;
	}
	return {};
}

// [Plugin.VPMU] PinMAMEPath in one of VPX's settings files; empty when it has none
std::string vpmu_pinmame_path(const std::filesystem::path &ini)
{
	std::ifstream in(ini);
	bool section = false;
	for (std::string line; std::getline(in, line);) {
		line = trim(line);
		if (!line.empty() && line[0] == '[') {
			std::string name = line;
			for (char &c : name) c = char(std::tolower(uint8_t(c)));
			section = name == "[plugin.vpmu]";
			continue;
		}
		const size_t eq = line.find('=');
		if (!section || eq == std::string::npos) continue;
		std::string key = trim(line.substr(0, eq));
		for (char &c : key) c = char(std::tolower(uint8_t(c)));
		const std::string value = trim(line.substr(eq + 1));
		if (key == "pinmamepath" && !value.empty()) return value;
	}
	return {};
}

// The settings files chosen in the VPMU app for the Visual Pinball X it starts (vpx-ini-1, vpx-ini-2, ... in its
// settings file: VPMU_SETTINGS, else %LOCALAPPDATA%\VPMU\settings.ini)
std::vector<std::filesystem::path> chosen_inis()
{
	std::filesystem::path file;
	if (const char *s = std::getenv("VPMU_SETTINGS"); s && *s) file = s;
	else if (const char *l = std::getenv("LOCALAPPDATA"); l && *l) file = std::filesystem::path(l) / "VPMU" / "settings.ini";
	std::map<int, std::filesystem::path> found;
	std::ifstream in(file);
	for (std::string line; std::getline(in, line);) {
		line = trim(line);
		const size_t eq = line.find('=');
		if (eq == std::string::npos) continue;
		std::string key = trim(line.substr(0, eq));
		for (char &c : key) c = char(std::tolower(uint8_t(c)));
		if (key.rfind("vpx-ini-", 0) != 0 || key.size() == 8) continue;
		const int n = std::atoi(key.c_str() + 8);
		if (n > 0 && !found.count(n)) { const std::string v = trim(line.substr(eq + 1)); found[n] = std::filesystem::path(std::u8string(v.begin(), v.end())); } // UTF-8, as the app writes it
	}
	std::vector<std::filesystem::path> out;
	for (const auto &[n, f] : found) out.push_back(f);
	return out;
}

// VPX's own settings, as the VPMU plugin reads them in VPX: [Plugin.VPMU] PinMAMEPath in the settings file VPX is
// started with (-ini <file>: the ones given, else the ones chosen in the VPMU app), else in the newest
// %APPDATA%\VPinballX\<version>\VPinballX.ini; else the pinmame folder in that user folder (VPX's preferences)
void vpx_folders(folders &f, const std::vector<std::filesystem::path> &given)
{
	std::error_code ec;
	const std::vector<std::filesystem::path> inis = given.empty() ? chosen_inis() : given;
	for (const std::filesystem::path &ini : inis) {
		const std::string value = vpmu_pinmame_path(ini);
		if (!value.empty()) { f.vpm = value; f.vpm_from = ini.string() + " [Plugin.VPMU]"; return; }
	}
	for (const std::filesystem::path &dir : vpx_user_dirs()) {
		const std::filesystem::path ini = dir / "VPinballX.ini";
		if (inis.empty()) {
			if (!std::filesystem::is_regular_file(ini, ec)) continue;
			const std::string value = vpmu_pinmame_path(ini);
			if (!value.empty()) { f.vpm = value; f.vpm_from = ini.string() + " [Plugin.VPMU]"; return; }
		}
		if (std::filesystem::is_directory(dir / "pinmame", ec)) { f.vpm = (dir / "pinmame").string(); f.vpm_from = "VPX's preferences folder"; return; }
		return; // the newest VPX's settings decide, as in VPX
	}
}

// How many values an option takes, so the set's name can be told from them
int values_of(const std::string &option)
{
	if (option == "--window" || option == "--mute" || option == "--background") return 0;
	if (option == "--memmap") return 2;
	return 1;
}

} // namespace

int main(int argc, char **argv)
{
	setvbuf(stdout, nullptr, _IONBF, 0); // a crash loses nothing logged before it (Windows has no line buffering)
#ifdef SPIKE2_LPTEST_VIEW
	g_window = true;
	const char *self = "vpmu_view";
#else
	const char *self = "spike2_lptest";
#endif
	// the set's name alone (folders from --library/--vpm/--roms/--nvram, the settings file, Visual
	// PinMAME's settings), or <library> <vpm path> <set> as before; options anywhere
	std::vector<std::string> names, options;
	for (int i = 1; i < argc; i++) {
		const std::string a = argv[i];
		if (a.rfind("--", 0) != 0) { names.push_back(a); continue; }
		options.push_back(a);
		for (int k = values_of(a); k > 0 && i + 1 < argc; k--) options.push_back(argv[++i]);
	}
	folders where;
	std::vector<std::filesystem::path> vpx_inis; // --vpx-ini: the settings files VPX is started with
	std::string set;
	if (names.size() == 3) { where.library = names[0]; where.vpm = names[1]; set = names[2]; where.vpm_from = "the command line"; }
	else if (names.size() == 1) set = names[0];
	if (set.empty()) {
		std::fprintf(stderr, "usage: %s <set> [--library <dll>] [--vpm <folder>] [--roms <folder>[;<folder>...]] [--nvram <folder>]\n"
		                     "       %s <library.dll> <vpm path> <set>\n"
		                     "       [--seconds N] [--frames <dir>] [--wav <file>]\n"
		                     "       [--coin <switch>] [--coins N] [--coin-at <s>] [--start <switch>] [--start-at <s>]\n"
		                     "       [--press <s>:<switch>[:<ms>]]... [--window] [--mute] [--background] [--flippers <L>:<R>[:<UL>:<UR>]]\n"
		                     "       [--launch <switch>] [--door <switch>] [--service <Select switch>] [--pulse <ms>] [--vpx-ini <file>]...\n"
		                     "Folders not given come from %s.ini beside the exe (library=, vpm=, roms=, nvram=, env=NAME=VALUE),\n"
		                     "then from VPX's setting for the VPMU plugin ([Plugin.VPMU] PinMAMEPath in the settings file VPX is started\n"
		                     "with: --vpx-ini, else the ones chosen in the VPMU app, else VPinballX.ini), then from Visual PinMAME's.\n"
		                     "The library: vpmu64.dll beside the exe, else VPMU's plugin (plugins\\vpmu below the exe, the folder\n"
		                     "VPMU's setup names in vpmu-setup.ini beside the exe, the newest %%APPDATA%%\\VPinballX\\<version>\\plugins\\vpmu).\n",
		                     self, self, self);
		return 2;
	}
	for (size_t i = 0; i + 1 < options.size(); i++) { // the folder options: taken out here, the rest below
		const std::string &a = options[i];
		if (a == "--library") where.library = options[i + 1];
		else if (a == "--vpm") { where.vpm = options[i + 1]; where.vpm_from = "the command line"; }
		else if (a == "--roms") where.roms = options[i + 1];
		else if (a == "--nvram") where.nvram = options[i + 1];
		else if (a == "--vpx-ini") vpx_inis.push_back(std::filesystem::path(options[i + 1])); // as main's argv has it (the ANSI code page)
		else { i += size_t(values_of(a)); continue; }
		options.erase(options.begin() + std::ptrdiff_t(i), options.begin() + std::ptrdiff_t(i) + 2);
		i--;
	}
	{
		folders file;
		read_settings(file);
		where.ini = file.ini;
		where.env = file.env;
		if (where.library.empty()) where.library = file.library;
		if (where.vpm.empty() && !file.vpm.empty()) { where.vpm = file.vpm; where.vpm_from = file.ini; }
		if (where.roms.empty()) where.roms = file.roms;
		if (where.nvram.empty()) where.nvram = file.nvram;
		const std::string here = dir_of(exe_path());
		for (const char *name : { "vpmu64.dll", "pinmame64.dll" })
			if (where.library.empty() && is_file(here + "\\" + name)) where.library = here + "\\" + name;
		if (where.library.empty()) where.library = library_near(here);
		// then VPX's own setting for the plugin, then Visual PinMAME's; its folder settings only with
		// its own folder: never another PinMAME folder's NVRAM sent to Visual PinMAME's
		if (where.vpm.empty()) vpx_folders(where, vpx_inis);
		if (where.vpm.empty()) visual_pinmame_folders(where);
	}
	if (where.library.empty() || where.vpm.empty()) {
		std::fprintf(stderr, "%s: no %s: give %s, or put %s in %s.ini beside the exe\n", set.c_str(),
			where.library.empty() ? "library (vpmu64.dll)" : "PinMAME folder", where.library.empty() ? "--library <dll>" : "--vpm <folder>",
			where.library.empty() ? "library=<dll>" : "vpm=<folder>", self);
		return 2;
	}
	if (!where.vpm.empty() && where.vpm.back() != '\\' && where.vpm.back() != '/') where.vpm += '\\';
	const std::string dll_path = where.library, vpm = where.vpm;
	double seconds = 30.0, coin_at = 8.0, start_at = 12.0; // seconds of a running machine
	bool seconds_given = false, coins_given = false, coin_given = false, start_given = false, start_at_given = false, mute = false, background = false;
	lpview::cabinet cab = lpview::cabinet_for(set);
	int pulse_ms = 200;
	struct press { double at = 0.0; int sw = 0, ms = 200; bool down = false, done = false; };
	double report_every = 5.0;
	std::vector<press> presses;
	int mechs = 0; // --mechs N: print GetMech(0..N-1) as they change
	std::vector<int> watched_lamps; // --lamp N (repeatable): print that lamp's level as it changes
	struct setting { double at = 0.0; int sw = 0, level = 1; bool done = false; };
	std::vector<setting> settings;
	int coin = 76, coins = 4, start = 73;
	std::string memmap_platform, memmap_game;
	double states_every = 1.0;
	std::vector<std::pair<uint32_t, int>> memory_reads;
	// a viewer gives the machine what the title's table always gives it (cabinet_for: switches at rest,
	// motors), then the command line's options, which can add to or change it
	if (std::find(options.begin(), options.end(), std::string("--window")) != options.end()) g_window = true;
	std::vector<std::string> args;
	if (g_window) { std::istringstream extra(cab.extra); for (std::string t; extra >> t;) args.push_back(t); }
	args.insert(args.end(), options.begin(), options.end());
	for (size_t i = 0; i < args.size(); i++) {
		const std::string a = args[i];
		auto next = [&]() -> const char * { return i + 1 < args.size() ? args[++i].c_str() : ""; };
		if (a == "--seconds") { seconds = std::atof(next()); seconds_given = true; }
		else if (a == "--frames") g_frames = next();
		else if (a == "--coin") { coin = cab.coin = std::atoi(next()); coin_given = true; }
		else if (a == "--coins") { coins = std::atoi(next()); coins_given = true; }
		else if (a == "--coin-at") coin_at = std::atof(next());
		else if (a == "--start") { start = cab.start = std::atoi(next()); start_given = true; }
		else if (a == "--start-at") { start_at = std::atof(next()); start_at_given = true; }
		else if (a == "--window") g_window = true;
		else if (a == "--mute") mute = true;
		else if (a == "--background") background = true; // the window opens without taking the keyboard
		else if (a == "--flippers") std::sscanf(next(), "%d:%d:%d:%d", &cab.ll, &cab.lr, &cab.ul, &cab.ur); // <L>:<R>[:<UL>:<UR>]
		else if (a == "--launch") cab.launch = std::atoi(next());
		else if (a == "--door") cab.door = std::atoi(next());
		else if (a == "--service") cab.service = std::atoi(next()); // Select; Plus, Minus, Back the next three
		else if (a == "--pulse") pulse_ms = std::atoi(next());
		else if (a == "--report") report_every = std::atof(next());
		else if (a == "--wav") { g_wav = std::fopen(next(), "wb"); if (g_wav) wav_header(g_wav, 0); } // the host's audio, 32-bit float
		else if (a == "--set") { // <s>:<switch>:<level>: set it and leave it
			setting st;
			if (std::sscanf(next(), "%lf:%d:%d", &st.at, &st.sw, &st.level) == 3) settings.push_back(st);
		}
		else if (a == "--react") { // <solenoid>:<switch>:<level>: when the solenoid turns on, set the switch
			reaction r{};
			if (std::sscanf(next(), "%d:%d:%d", &r.sol, &r.sw, &r.level) == 3) g_reactions.push_back(r);
		}
		else if (a == "--bank") { // <solenoid>:<down switch>:<up switch>:<ms of travel>
			bank b;
			if (std::sscanf(next(), "%d:%d:%d:%d", &b.sol, &b.down, &b.up, &b.ms) == 4) g_banks.push_back(b);
		}
		else if (a == "--tilt") { // <mech>:<up switch>:<mid switch>:<down switch>:<ms of travel>:<mid, 0-1>:<half window, 0-1>[:<start, 0-1>]
			tilt h;
			if (std::sscanf(next(), "%d:%d:%d:%d:%d:%lf:%lf:%lf", &h.mech, &h.up, &h.mid, &h.down, &h.ms, &h.mid_at, &h.half, &h.pos) >= 7) g_tilt = h;
		}
		else if (a == "--axis") { // <mech>:<ms of travel>:<half window, 0-1>:<start, 0-1>:<switch>@<place, 0-1>[,<switch>@<place>]...
			axis x;
			const std::string v = next();
			int used = 0;
			if (std::sscanf(v.c_str(), "%d:%d:%lf:%lf:%n", &x.mech, &x.ms, &x.half, &x.pos, &used) == 4 && used > 0) {
				std::stringstream list(v.substr(size_t(used)));
				for (std::string item; std::getline(list, item, ',');) {
					int s = 0;
					double at = 0.0;
					if (std::sscanf(item.c_str(), "%d@%lf", &s, &at) == 2) x.sw.emplace_back(s, at);
				}
				g_axes.push_back(x);
			}
		}
		else if (a == "--cam") { // <solenoid>:<ms a turn>:<half window, 0-1>:<start, 0-1>:<switch>@<place, 0-1>[,<switch>@<place>]...
			cam c;
			const std::string v = next();
			int used = 0;
			if (std::sscanf(v.c_str(), "%d:%d:%lf:%lf:%n", &c.sol, &c.ms, &c.half, &c.pos, &used) == 4 && used > 0 && c.ms > 0) {
				std::stringstream list(v.substr(size_t(used)));
				for (std::string item; std::getline(list, item, ',');) {
					int s = 0;
					double at = 0.0;
					if (std::sscanf(item.c_str(), "%d@%lf", &s, &at) == 2) c.sw.emplace_back(s, at);
				}
				g_cams.push_back(c);
			}
		}
		else if (a == "--mechs") mechs = std::atoi(next());
		else if (a == "--lamp") watched_lamps.push_back(std::atoi(next()));
		else if (a == "--memmap") { memmap_platform = next(); memmap_game = next(); }
		else if (a == "--states") states_every = std::atof(next());
		else if (a == "--read-memory") { // <address>:<bytes>
			const std::string v = next();
			memory_reads.emplace_back(uint32_t(std::strtoul(v.c_str(), nullptr, 0)), std::atoi(v.substr(v.find(':') + 1).c_str()));
		}
		else if (a == "--devices") { // for the library, whichever C runtime it has: a shared one (ucrtbase) keeps its own copy of the
			// environment, which _putenv changes; a static one copies the process's when the library loads
			std::error_code none;
			const std::filesystem::path dir = std::filesystem::absolute(next(), none);
			std::filesystem::create_directories(dir, none);
			_putenv_s("PINMAME_DEVICES", dir.string().c_str());
			SetEnvironmentVariableA("PINMAME_DEVICES", dir.string().c_str());
		}
		else if (a == "--press") { // <s>:<switch>[:<ms>]; a negative switch is opened (one closed at rest)
			press p;
			if (std::sscanf(next(), "%lf:%d:%d", &p.at, &p.sw, &p.ms) >= 2) presses.push_back(p);
		}
	}

	if (g_window) {
		// a viewer runs until it is closed, and drops coins / presses START only when asked to
		if (!seconds_given) seconds = 1e12;
		if (!coins_given) coins = 0;
		if (!start_at_given) start_at = 1e12;
		if (!coin_given && cab.coin) coin = cab.coin;
		if (!start_given && cab.start) start = cab.start;
		std::printf("[view] %s: cabinet %s: coin %d (keys 5 4 3 6 = slots 1-4), START %d, flippers %d/%d (second %d/%d), action %d, tilt %d,"
			" slam %d, door %d, Select %d%s%s\n", set.c_str(), cab.known ? "as its VPX script has it" : "UNKNOWN (give --coin --start --flippers)",
			cab.coin, cab.start, cab.ll, cab.lr, cab.ul, cab.ur, cab.launch, cab.tilt, cab.slam, cab.door, cab.service,
			*cab.extra ? "; always " : "", cab.extra);
	}
	// the settings file's environment, for the library to read (a variable already set is kept)
	for (const auto &[name, value] : where.env) {
		if (!std::getenv(name.c_str())) { SetEnvironmentVariableA(name.c_str(), value.c_str()); _putenv((name + "=" + value).c_str()); }
		std::printf("[view] environment (%s): %s=%s\n", where.ini.c_str(), name.c_str(), std::getenv(name.c_str()) ? std::getenv(name.c_str()) : "");
	}
	std::printf("[view] library %s; PinMAME folder %s (%s)%s%s%s%s\n", dll_path.c_str(), vpm.c_str(), where.vpm_from.c_str(),
		where.roms.empty() ? "" : "; sets from ", where.roms.c_str(), where.nvram.empty() ? "" : "; NVRAM in ", where.nvram.c_str());
	static std::atomic<bool> interrupted{false};
	SetConsoleCtrlHandler([](DWORD type) -> BOOL { // Ctrl+C: stop the machine as quitting does (NVRAM saved); a second one kills
		if (type != CTRL_C_EVENT && type != CTRL_BREAK_EVENT && type != CTRL_CLOSE_EVENT) return FALSE;
		if (interrupted.exchange(true)) return FALSE;
		lpview::request_close();
		if (type == CTRL_CLOSE_EVENT) std::this_thread::sleep_for(std::chrono::seconds(4)); // the console's close box: Windows waits ~5 s
		return TRUE;
	}, TRUE);

	HMODULE dll = LoadLibraryExA(dll_path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
	if (!dll) { std::fprintf(stderr, "cannot load %s (%lu)\n", dll_path.c_str(), GetLastError()); return 1; }
	{
		// ANGLE draws SPIKE 2's LCD (the game's own OpenGL ES): the library takes libEGL and libGLESv2
		// from SPIKE2_ANGLE's folder, else from its own, plugins\vpmu, where the VPMU package puts them.
		// ANGLE's shader compiler, d3dcompiler_47.dll, comes with Windows 10 and 11.
		const char *env = std::getenv("SPIKE2_ANGLE");
		const std::string angle = env && *env ? std::string(env) : dir_of(dll_path);
		std::string missing;
		for (const char *file : { "libEGL.dll", "libGLESv2.dll" })
			if (!is_file(angle + "\\" + file)) missing += std::string(missing.empty() ? "" : ", ") + file;
		if (missing.empty())
			std::printf("[view] ANGLE (draws a SPIKE 2 LCD): libEGL.dll, libGLESv2.dll in %s\n", angle.c_str());
		else
			std::printf("[view] WARNING: %s not in %s: a SPIKE 2 game's LCD stays black. ANGLE's files come in the VPMU\n"
			            "       package's plugins\\vpmu, beside vpmu64.dll: use the library there, or set SPIKE2_ANGLE to\n"
			            "       a folder that has them\n", missing.c_str(), angle.c_str());
	}
	decltype(&PinmameSetConfig) set_config;
	decltype(&PinmameSetHandleKeyboard) set_keyboard;
	decltype(&PinmameSetHandleMechanics) set_mechanics;
	decltype(&PinmameSetSolenoidMask) set_solenoid_mask;
	decltype(&PinmameRun) run;
	decltype(&PinmameIsRunning) is_running;
	decltype(&PinmameStop) stop;
	decltype(&PinmameSetSwitch) set_switch;
	decltype(&PinmameGetHardwareGen) hardware_gen;
	decltype(&PinmameGetMech) get_mech;
	decltype(&PinmameGetMaxLamps) max_lamps;
	decltype(&PinmameGetChangedLamps) changed_lamps;
	if (!bind(dll, set_config, "PinmameSetConfig") || !bind(dll, set_keyboard, "PinmameSetHandleKeyboard")
		|| !bind(dll, set_mechanics, "PinmameSetHandleMechanics") || !bind(dll, set_solenoid_mask, "PinmameSetSolenoidMask")
		|| !bind(dll, run, "PinmameRun") || !bind(dll, is_running, "PinmameIsRunning") || !bind(dll, stop, "PinmameStop")
		|| !bind(dll, set_switch, "PinmameSetSwitch") || !bind(dll, hardware_gen, "PinmameGetHardwareGen")
		|| !bind(dll, get_mech, "PinmameGetMech")
		|| !bind(dll, max_lamps, "PinmameGetMaxLamps") || !bind(dll, changed_lamps, "PinmameGetChangedLamps"))
		return 1;

	PinmameConfig config = {
		PINMAME_AUDIO_FORMAT_FLOAT, 44100, "",
		&on_state, &on_display_available, &on_display_updated, &on_audio_available, &on_audio_updated,
		&on_mech_available, &on_mech_updated, &on_solenoid, &on_console, &is_key_pressed, &on_log, &on_sound_command,
	};
	std::snprintf(const_cast<char *>(config.vpmPath), PINMAME_MAX_PATH, "%s", vpm.c_str());
	set_config(&config);
	{
		// the folders that are not below the PinMAME folder (sets read in place, from one or several folders)
		const std::pair<PINMAME_FILE_TYPE, const std::string *> paths[] = {
			{ PINMAME_FILE_TYPE_ROMS, &where.roms }, { PINMAME_FILE_TYPE_NVRAM, &where.nvram }, { PINMAME_FILE_TYPE_SAMPLES, &where.samples },
			{ PINMAME_FILE_TYPE_CONFIG, &where.cfg }, { PINMAME_FILE_TYPE_HIGHSCORE, &where.hiscore },
		};
		auto set_path = reinterpret_cast<decltype(&PinmameSetPath)>(reinterpret_cast<void *>(GetProcAddress(dll, "PinmameSetPath")));
		for (const auto &[type, path] : paths) {
			if (path->empty()) continue;
			if (!set_path) { std::fprintf(stderr, "%s cannot take folders of its own (no PinmameSetPath): give --vpm only\n", dll_path.c_str()); return 1; }
			if (set_path(type, path->c_str()) != PINMAME_STATUS_OK) { std::fprintf(stderr, "PinmameSetPath(%d, %s) failed\n", int(type), path->c_str()); return 1; }
		}
		auto available = reinterpret_cast<decltype(&PinmameIsGameRomsetAvailable)>(reinterpret_cast<void *>(GetProcAddress(dll, "PinmameIsGameRomsetAvailable")));
		if (available && !available(set.c_str())) {
			std::fprintf(stderr, "%s: no such set in %s (the library does not know it, or %s.zip is not in %s)\n", set.c_str(), dll_path.c_str(),
				set.c_str(), where.roms.empty() ? (vpm + "roms").c_str() : where.roms.c_str());
			return 1;
		}
	}
	set_keyboard(0);
	set_mechanics(mechs > 0 || g_tilt.mech >= 0 || !g_axes.empty() ? 0xFF : 0); // --mechs, --tilt, --axis: PinMAME's own (a VPX table's GetMech), else none
	set_solenoid_mask(2, 2); // the lamps and coils as levels, as VPX tables for Spike 1 ask

	decltype(&PinmameReadMainCPUMemory) read_memory = nullptr;
	if (!memory_reads.empty() && !bind(dll, read_memory, "PinmameReadMainCPUMemory")) return 1;
	std::string platform_json, map_json; // the library parses them at PinmameSetMemMap; kept to the end
	if (!memmap_game.empty()) {
		decltype(&PinmameSetMsgAPI) set_msg_api;
		decltype(&PinmameSetMemMap) set_mem_map;
		if (!bind(dll, set_msg_api, "PinmameSetMsgAPI") || !bind(dll, set_mem_map, "PinmameSetMemMap")) return 1;
		auto slurp = [](const std::string &path, std::string &out) {
			std::ifstream in(path, std::ios::binary);
			std::ostringstream text;
			text << in.rdbuf();
			out = text.str();
			return in.good() || in.eof();
		};
		if (!slurp(memmap_platform, platform_json) || !slurp(memmap_game, map_json) || map_json.empty()) {
			std::fprintf(stderr, "cannot read %s or %s\n", memmap_platform.c_str(), memmap_game.c_str());
			return 1;
		}
		host::g_main = std::this_thread::get_id();
		set_msg_api(&host::g_api, host::PINMAME_ENDPOINT);
		set_mem_map(reinterpret_cast<uint8_t *>(platform_json.data()), platform_json.size(), reinterpret_cast<uint8_t *>(map_json.data()), map_json.size());
	}
	std::map<std::string, std::string> states_were;
	std::vector<std::vector<uint8_t>> memory_were(memory_reads.size());
	double next_states = 0.0;

	if (g_window) {
		lpview::options view;
		view.set = set;
		view.cab = cab;
		view.get_switch = reinterpret_cast<int (*)(int)>(reinterpret_cast<void *>(GetProcAddress(dll, "PinmameGetSwitch"))); // H on a typed number
		view.set_switch = set_switch;
		view.sound = !mute;
		view.background = background;
		view.pulse_ms = pulse_ms;
		if (!lpview::open(view)) { std::fprintf(stderr, "cannot open the window\n"); return 1; }
	}

	g_t0 = clock_type::now();
	const PINMAME_STATUS status = run(set.c_str());
	std::printf("[%7.3f] PinmameRun(%s) = %d\n", now_s(), set.c_str(), status);
	if (status != PINMAME_STATUS_OK) { if (g_window) lpview::close(); return 1; }

	std::vector<PinmameLampState> lamps(size_t(std::max(1, max_lamps())));
	unsigned lamp_changes = 0;
	int coins_done = 0;
	bool started = false;
	double next_report = 1.0, run_at = -1.0;
	for (;;) {
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
		host::pump();
		if (lpview::closing()) break; // the window closed, or Ctrl+C
		if (run_at < 0.0) {
			if (g_state != 1) { if (now_s() > 600.0) break; continue; }
			run_at = now_s();
			std::printf("[%7.3f] running: hardware gen 0x%llx\n", run_at, (unsigned long long)hardware_gen());
		}
		const double t = now_s() - run_at;
		if (t >= seconds) break;
		{
			const int n = changed_lamps(lamps.data());
			lamp_changes += unsigned(std::max(0, n));
			for (int k = 0; k < n; k++)
				if (std::find(watched_lamps.begin(), watched_lamps.end(), lamps[size_t(k)].lampNo) != watched_lamps.end())
					std::printf("[%7.3f] lamp %d = %d\n", t, lamps[size_t(k)].lampNo, lamps[size_t(k)].state);
		}
		if (mechs > 0) {
			static std::vector<int> was;
			std::vector<int> now(static_cast<size_t>(mechs));
			for (int i = 0; i < mechs; i++) now[size_t(i)] = get_mech(i);
			if (now != was) {
				std::printf("[%7.3f] mechs", now_s());
				for (int v : now) std::printf(" %d", v);
				std::printf("\n");
				was = now;
			}
		}
		if (g_tilt.mech >= 0) {
			tilt &h = g_tilt;
			const int v = get_mech(h.mech), drive = v > 0 ? 1 : v < 0 ? -1 : 0;
			if (h.last_t >= 0.0 && h.drive) h.pos = std::clamp(h.pos + h.drive * (t - h.last_t) * 1000.0 / h.ms, 0.0, 1.0);
			h.last_t = t;
			if (drive != h.drive) { std::printf("[%7.3f] head drive %d at %.2f\n", now_s(), drive, h.pos); h.drive = drive; }
			const int closed = (h.pos <= 0.01 ? 1 : 0) | (std::abs(h.pos - h.mid_at) <= h.half ? 2 : 0) | (h.pos >= 0.99 ? 4 : 0);
			if (closed != h.closed) {
				set_switch(h.up, closed & 1);
				if (h.mid) set_switch(h.mid, (closed >> 1) & 1); // 0: none (Dungeons & Dragons 1.01's chest)
				set_switch(h.down, (closed >> 2) & 1);
				std::printf("[%7.3f] head at %.2f: up %d mid %d down %d\n", now_s(), h.pos, closed & 1, (closed >> 1) & 1, (closed >> 2) & 1);
				h.closed = closed;
			}
		}
		for (auto &x : g_axes) {
			const int v = get_mech(x.mech), drive = v > 0 ? 1 : v < 0 ? -1 : 0;
			if (x.last_t >= 0.0 && x.drive) x.pos = std::clamp(x.pos + x.drive * (t - x.last_t) * 1000.0 / x.ms, 0.0, 1.0);
			x.last_t = t;
			if (drive != x.drive) { std::printf("[%7.3f] axis %d drive %d at %.3f\n", now_s(), x.mech, drive, x.pos); x.drive = drive; }
			std::map<int, int> now;
			for (const auto &s : x.sw) now[s.first] |= std::abs(x.pos - s.second) <= x.half ? 1 : 0;
			for (const auto &s : now) {
				auto was = x.closed.find(s.first);
				if (was != x.closed.end() && was->second == s.second) continue;
				set_switch(s.first, s.second);
				std::printf("[%7.3f] axis %d at %.3f: switch %d %s\n", now_s(), x.mech, x.pos, s.first, s.second ? "closed" : "open");
				x.closed[s.first] = s.second;
			}
		}
		for (auto &c : g_cams) {
			const bool on = g_sol_level[size_t(c.sol) % g_sol_level.size()] > 0;
			if (c.last_t >= 0.0 && c.on) { c.pos += (t - c.last_t) * 1000.0 / c.ms; c.pos -= std::floor(c.pos); }
			c.last_t = t;
			if (on != c.on) { std::printf("[%7.3f] cam on solenoid %d %s at %.3f\n", now_s(), c.sol, on ? "turns" : "stops", c.pos); c.on = on; }
			std::map<int, int> now;
			for (const auto &s : c.sw) {
				double d = std::abs(c.pos - s.second);
				d = std::min(d, 1.0 - d);
				now[s.first] |= d <= c.half ? 1 : 0;
			}
			for (const auto &s : now) {
				auto was = c.closed.find(s.first);
				if (was != c.closed.end() && was->second == s.second) continue;
				set_switch(s.first, s.second);
				std::printf("[%7.3f] cam on solenoid %d at %.3f: switch %d %s\n", now_s(), c.sol, c.pos, s.first, s.second ? "closed" : "open");
				c.closed[s.first] = s.second;
			}
		}
		// a coin each 0.6 s from coin_at, closed for 0.15 s
		if (coins_done < coins && t >= coin_at + 0.6 * coins_done) {
			set_switch(coin, 1);
			std::this_thread::sleep_for(std::chrono::milliseconds(150));
			set_switch(coin, 0);
			std::printf("[%7.3f] coin %d (switch %d)\n", now_s(), ++coins_done, coin);
		}
		if (!started && t >= start_at) {
			started = true;
			set_switch(start, 1);
			std::this_thread::sleep_for(std::chrono::milliseconds(200));
			set_switch(start, 0);
			std::printf("[%7.3f] START (switch %d)\n", now_s(), start);
		}
		for (auto &st : settings) {
			if (st.done || t < st.at) continue;
			st.done = true;
			set_switch(st.sw, st.level);
			std::printf("[%7.3f] switch %d set %d\n", now_s(), st.sw, st.level);
		}
		{
			std::vector<std::pair<int, int>> pending;
			{ std::lock_guard<std::mutex> lock(g_react_lock); pending.swap(g_react_pending); }
			for (const auto &sl : pending) { set_switch(sl.first, sl.second); std::printf("[%7.3f] switch %d set %d (reaction)\n", now_s(), sl.first, sl.second); }
		}
		{
			static bool banks_rest = false;
			if (!banks_rest) { banks_rest = true; for (const bank &b : g_banks) set_switch(b.up, 1); }
			std::vector<int> started;
			{ std::lock_guard<std::mutex> lock(g_react_lock); started.swap(g_bank_pending); }
			for (int sol : started)
				for (bank &b : g_banks) {
					if (b.sol != sol || b.moving) continue;
					b.moving = true;
					b.target = 1 - b.pos;
					b.arrive = t + b.ms / 1000.0;
					set_switch(b.down, 0);
					set_switch(b.up, 0);
					std::printf("[%7.3f] bank on solenoid %d leaves %s\n", now_s(), b.sol, b.pos ? "down" : "up");
				}
			for (bank &b : g_banks) {
				if (!b.moving || t < b.arrive) continue;
				b.moving = false;
				b.pos = b.target;
				set_switch(b.pos ? b.down : b.up, 1);
				std::printf("[%7.3f] bank on solenoid %d %s: switch %d closed\n", now_s(), b.sol, b.pos ? "down" : "up", b.pos ? b.down : b.up);
			}
		}
		for (auto &p : presses) { // a negative switch is one that is closed at rest, opened for the time
			if (p.done || t < p.at) continue;
			const int sw = p.sw < 0 ? -p.sw : p.sw, pressed = p.sw < 0 ? 0 : 1;
			if (!p.down && p.ms < 20) {
				p.down = p.done = true;
				set_switch(sw, pressed);
				const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(p.ms * 1000);
				while (std::chrono::steady_clock::now() < until) {}
				set_switch(sw, !pressed);
				std::printf("[%7.3f] switch %d %s for %d ms\n", now_s(), sw, pressed ? "pressed" : "opened", p.ms);
			} else if (!p.down) {
				p.down = true;
				set_switch(sw, pressed);
			} else if (t >= p.at + p.ms / 1000.0) {
				p.done = true;
				set_switch(sw, !pressed);
				std::printf("[%7.3f] switch %d %s for %d ms\n", now_s(), sw, pressed ? "pressed" : "opened", p.ms);
			}
		}
		if (!memmap_game.empty() && t >= next_states) {
			next_states += states_every;
			const auto states = host::game_states();
			if (states.empty()) std::printf("[%7.3f] no game states yet\n", now_s());
			for (const auto &s : states)
				if (states_were[s.first] != s.second) std::printf("[%7.3f] state %s = %s\n", t, s.first.c_str(), s.second.c_str());
			states_were = states;
		}
		for (size_t k = 0; k < memory_reads.size(); k++) {
			std::vector<uint8_t> bytes(size_t(memory_reads[k].second));
			bytes.resize(size_t(std::max(0, read_memory(memory_reads[k].first, bytes.data(), int(bytes.size())))));
			if (bytes == memory_were[k]) continue;
			memory_were[k] = bytes;
			std::printf("[%7.3f] memory %08x:", t, memory_reads[k].first);
			for (uint8_t b : bytes) std::printf(" %02x", b);
			std::printf("%s\n", bytes.empty() ? " not readable" : "");
		}
		if (t >= next_report) {
			next_report += report_every;
			float peak;
			{
				std::lock_guard<std::mutex> lock(g_peak_lock);
				peak = g_peak;
				g_peak = 0.0f;
			}
			std::printf("[%7.3f] running %d: %u display updates (%u changed), %u pictures, %u solenoid changes, %u lamp changes, %lld audio samples, peak %.3f\n",
				t, is_running(), g_display_updates.load(), g_display_changes.load(), g_saved.load(), g_solenoid_changes.load(), lamp_changes, g_audio_samples.load(), peak);
		}
	}
	std::printf("[%7.3f] stopping\n", now_s());
	stop();
	for (int i = 0; i < 500 && is_running(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(20));
	std::printf("[%7.3f] stopped (running %d)\n", now_s(), is_running());
	if (g_window) lpview::close();
	return 0;
}
