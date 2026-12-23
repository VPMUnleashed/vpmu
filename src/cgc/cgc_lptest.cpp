// Runs a set through libpinmame (pinmame64.dll) the way a VPX table does, without VPX: the
// library is loaded at run time, the game started by its set name, coins dropped and START pressed
// on a timetable (seconds from when the machine runs), the alphanumeric displays printed as they
// change (--alpha), a video display saved as PNG pictures once a second (--frames), with the coils,
// lamps and sound the library hands out reported along the way.
//
//    cgc_lptest <pinmame64.dll> <vpm path> <set> [--seconds N] [--frames <dir>] [--alpha]
//                  [--coin <switch>] [--coins N] [--coin-at <s>] [--start <switch>] [--start-at <s>]
//                  [--press <s>:<switch>[:<ms>]]... [--on <coil>:<switch>[:<ms>]]... [--lamps] [--gi] [--solenoids]
//                  [--wav <file>] [--mech <no>:<type>:<sol1>:<sol2>:<length>:<steps>:<sw>,<start>,<end>,<pulse>[/...]]...
//                  [--handle-mechs <bits>] [--watch-mech <no>]...
//                  [--memmap <platform.json> <map.json> [--states <s>]] [--read-memory <address>:<bytes>]...
//                  [--dump-memory <s>:<address>:<bytes>:<file>]... [--devices <dir>]
//
// --press's switch is opened for the time if negative (one closed at rest); "=-7" is the switch numbered
// -7 (System 11's Advance). --on sets a switch each time a coil turns on, ms later: closed, or opened if the switch is negative.
// --lamps prints each change of the lamps as <lamp>:<level>, as a table with UseVPMModSol = 2 gets them;
// --gi each change of the GI strings as <string>:<level>. --wav writes the sound the library hands out
// as a 16-bit stereo WAV file. --mech sets up a mech as a table's cvpmMech does (core.vbs: Mech(1-7),
// then a switch each 10, AddPulseSw n, i, l giving n,-i,l,0), once the machine runs, and prints its
// position as it changes. --handle-mechs is a table's HandleMechanics (default 0: the table simulates
// its mechs): with bit n set, the driver's own mech n runs, and --watch-mech prints what GetMech(n) gives
// as it changes.
// The vpm path holds roms/<set>/ and nvram/<set>.nv as PinMAME has them; CGC_LOG passes the
// subsystem's log on. --memmap hands the library a memory map (PinmameSetMemMap, the files VPX's
// PinMAME plugin loads from its memmaps folder) and reads the states it makes of it, the plugin bus
// group "Game States", every --states seconds (default 1) as a plugin does, printing each one that
// changed; the tool is the plugin host for that (MsgPlugin.h). --read-memory prints those bytes of
// the game's memory (PinmameReadMainCPUMemory) as they change, and --dump-memory writes a range of
// it to a file at a time. --devices has the set write its device list, <dir>/<set>.csv (every switch,
// coil, servo, motor, lamp and GI string with its PinMAME number and name: src/cgc/README.md), by setting
// PINMAME_DEVICES before the library is loaded (the folder is made if it is not there).

#include "../libpinmame/libpinmame.h"
#include "../libpinmame/PinMAMEPlugin.h"
#include "../libpinmame/plugins/MsgPlugin.h"
#include "../libpinmame/plugins/ControllerPlugin.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace {

using clock_type = std::chrono::steady_clock;
clock_type::time_point g_t0 = clock_type::now();
double now_s() { return std::chrono::duration<double>(clock_type::now() - g_t0).count(); }

std::string g_frames;
bool g_alpha = false; // --alpha: alphanumeric displays as text when they change
bool g_lamps = false; // --lamps: each lamp change
bool g_gi = false;    // --gi: each GI string change
bool g_all_solenoids = false; // --solenoids: every solenoid change, not the first 200
std::mutex g_alpha_lock;
std::vector<std::string> g_alpha_text;
std::atomic<unsigned> g_alpha_lines{0};

// PinMAME's 16-segment patterns (core_ascii2seg16, src/wpc/core.c) read back into characters, the
// comma (bit 7) as a ',' after its digit
std::string seg16_text(const uint16_t *seg, int n, bool split)
{
	// core_ascii2seg16s: split top and bottom bars, no comma
	static const uint16_t font_s[0x40] = {
		0x0000, 0x0321, 0x0280, 0xaa3c, 0xaabb, 0xee99, 0x9379, 0x0400, 0x1400, 0x4100, 0xff00, 0xaa00, 0x4000, 0x8800, 0x0020, 0x4400,
		0x44ff, 0x2200, 0x8877, 0x883f, 0x888c, 0x88bb, 0x88fb, 0x000f, 0x88ff, 0x88bf, 0x0021, 0x4001, 0x4430, 0x8830, 0x1130, 0x2807,
		0xa07f, 0x88cf, 0x2a3f, 0x00f3, 0x223f, 0x80f3, 0x80c3, 0x08fb, 0x88cc, 0x2233, 0x007c, 0x94c0, 0x00f0, 0x05cc, 0x11cc, 0x00ff,
		0x88c7, 0x10ff, 0x98c7, 0x88bb, 0x2203, 0x00fc, 0x44c0, 0x50cc, 0x5500, 0x2500, 0x4433, 0x00e1, 0x1100, 0x001e, 0x5000, 0x0030 };
	if (split) {
		std::string t;
		for (int i = 0; i < n; i++) {
			char c = '?';
			for (int k = 0; k < 0x40 && c == '?'; k++) if (font_s[k] == seg[i]) c = char(0x20 + k);
			if (seg[i] == 0x00ff) c = 'O'; // a 0 without a slash
			if (seg[i] == 0x000c) c = '1'; // a 1 on the right
			t += c;
		}
		return t;
	}
	static const uint16_t font[0x40] = {
		0x0000, 0x0309, 0x0220, 0x2A4E, 0x2A6D, 0x6E65, 0x135D, 0x0400, 0x1400, 0x4100, 0x7F40, 0x2A40, 0x0080, 0x0840, 0x0008, 0x4400,
		0x443F, 0x2200, 0x085B, 0x084F, 0x0866, 0x086D, 0x087D, 0x0007, 0x087F, 0x086F, 0x0009, 0x4001, 0x4408, 0x0848, 0x1108, 0x2803,
		0x205F, 0x0877, 0x2A0F, 0x0039, 0x220F, 0x0079, 0x0071, 0x083D, 0x0876, 0x2209, 0x001E, 0x1470, 0x0038, 0x0536, 0x1136, 0x003F,
		0x0873, 0x103F, 0x1873, 0x086D, 0x2201, 0x003E, 0x4430, 0x5036, 0x5500, 0x2500, 0x4409, 0x0039, 0x1100, 0x000F, 0x5000, 0x0008 };
	std::string t;
	for (int i = 0; i < n; i++) {
		const uint16_t w = seg[i] & 0x7f7f; // without comma and dot
		char c = '?';
		for (int k = 0; k < 0x40 && c == '?'; k++) if (font[k] == w) c = char(0x20 + k);
		t += c;
		if (seg[i] & 0x0080) t += ',';
	}
	return t;
}
std::atomic<int> g_state{0};
std::atomic<unsigned> g_display_updates{0}, g_display_changes{0}, g_saved{0}, g_solenoid_changes{0};
std::atomic<long long> g_audio_samples{0};
std::mutex g_peak_lock;
float g_peak = 0.0f;
FILE *g_wav = nullptr;      // --wav: the sound, 16-bit stereo, its header written at the end
int g_wav_rate = 44100, g_wav_channels = 2;
long long g_wav_bytes = 0;

void wav_header(FILE *f, int rate, int channels, long long bytes)
{
	auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
	auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
	std::fseek(f, 0, SEEK_SET);
	std::fwrite("RIFF", 1, 4, f); u32(uint32_t(36 + bytes)); std::fwrite("WAVEfmt ", 1, 8, f);
	u32(16); u16(1); u16(uint16_t(channels)); u32(uint32_t(rate)); u32(uint32_t(rate * channels * 2)); u16(uint16_t(channels * 2)); u16(16);
	std::fwrite("data", 1, 4, f); u32(uint32_t(bytes));
}
int g_frames_ms = 0;  // --frames-ms: a picture every this many ms instead of once a second
double g_frames_from = 0.0; // --frames-from: no pictures before this second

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
	// the library passes the frame only when it changed: the last one stands for the screen until then,
	// each display's its own (FunHouse 2.0 has two video displays of different sizes)
	static std::map<int, std::vector<uint8_t>> lasts;
	static std::map<int, int> next_save;
	static std::map<int, long long> next_save_ms;
	std::vector<uint8_t> &last = lasts[index];
	g_display_updates++;
	if (data) {
		g_display_changes++;
		const uint8_t *p = static_cast<const uint8_t *>(data);
		last.assign(p, p + size_t(l->width) * l->height * (l->depth == 16 ? 2 : l->depth == 32 ? 4 : 3));
	}
	if (g_alpha && data && (l->type & PINMAME_DISPLAY_TYPE_VIDEO) != PINMAME_DISPLAY_TYPE_VIDEO) {
		const std::string text = seg16_text(static_cast<const uint16_t *>(data), l->length, (l->type & 0xff) == PINMAME_DISPLAY_TYPE_SEG16S);
		std::lock_guard<std::mutex> lock(g_alpha_lock);
		if (g_alpha_text.size() <= size_t(index)) g_alpha_text.resize(size_t(index) + 1);
		if (text != g_alpha_text[size_t(index)]) {
			g_alpha_text[size_t(index)] = text;
			if (g_alpha_lines++ < 4000) {
				std::string all;
				for (const auto &d : g_alpha_text) all += "[" + d + "]";
				std::printf("[%7.3f] displays %s\n", now_s(), all.c_str());
			}
		}
	}
	if (last.empty() || g_frames.empty() || (l->type & PINMAME_DISPLAY_TYPE_VIDEO) != PINMAME_DISPLAY_TYPE_VIDEO) return;
	if (now_s() < g_frames_from) return;
	const int second = int(now_s());
	const long long ms = (long long)(now_s() * 1000.0);
	if (g_frames_ms > 0) {
		if (ms < next_save_ms[index]) return;
		next_save_ms[index] = ms + g_frames_ms;
	} else {
		if (second < next_save[index]) return;
		next_save[index] = second + 1;
	}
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
	if (g_frames_ms > 0) std::snprintf(name, sizeof(name), "/lcd%d_%07lld.png", index, ms);
	else std::snprintf(name, sizeof(name), "/lcd%d_%03d.png", index, second);
	if (write_png(g_frames + name, rgb, w, h)) g_saved++;
}

int PINMAMECALLBACK on_audio_available(PinmameAudioInfo *a, void *)
{
	std::printf("[%7.3f] audio: format %d, %d channels, %.0f Hz, %.2f fps, %d samples a frame, buffer %d\n", now_s(),
		a->format, a->channels, a->sampleRate, a->framesPerSecond, a->samplesPerFrame, a->bufferSize);
	g_wav_rate = int(a->sampleRate);
	g_wav_channels = a->channels;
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
	if (g_wav) {
		std::vector<int16_t> pcm(size_t(samples) * size_t(g_wav_channels));
		for (size_t i = 0; i < pcm.size(); i++) pcm[i] = int16_t(std::clamp(f[i], -1.0f, 1.0f) * 32767.0f);
		std::fwrite(pcm.data(), 2, pcm.size(), g_wav);
		g_wav_bytes += (long long)(pcm.size() * 2);
	}
	return samples;
}

void PINMAMECALLBACK on_mech_available(int, PinmameMechInfo *, void *) {}
void PINMAMECALLBACK on_mech_updated(int, PinmameMechInfo *, void *) {}

// --on: a switch set some time after a coil turns on, as a ball would (the trough's kick empties
// its last switch and fills the shooter lane's)
struct on_rule { int sol = 0, sw = 0, ms = 0; };
struct due_switch { double at = 0.0; int sw = 0; };
std::vector<on_rule> g_on_rules;
std::mutex g_due_lock;
std::vector<due_switch> g_due;
bool g_sol_on[256];

void PINMAMECALLBACK on_solenoid(PinmameSolenoidState *s, void *)
{
	if (g_solenoid_changes++ < 200 || g_all_solenoids) std::printf("[%7.3f] solenoid %d %s\n", now_s(), s->solNo, s->state ? "on" : "off");
	if (s->solNo < 0 || s->solNo >= 256) return;
	const bool on = s->state != 0, was = g_sol_on[s->solNo];
	g_sol_on[s->solNo] = on;
	if (!on || was) return;
	std::lock_guard<std::mutex> lock(g_due_lock);
	for (const on_rule &r : g_on_rules)
		if (r.sol == s->solNo) g_due.push_back({now_s() + r.ms / 1000.0, r.sw});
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
void MSGPIAPI get_endpoint_info(const uint32_t, MsgEndpointInfo *info) { *info = { "lptest", "cgc_lptest", "", "", "", "" }; }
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

} // namespace

int main(int argc, char **argv)
{
	if (argc < 4) {
		std::fprintf(stderr, "usage: cgc_lptest <pinmame64.dll> <vpm path> <set> [--seconds N] [--frames <dir>]\n"
		                     "       [--coin <switch>] [--coins N] [--coin-at <s>] [--start <switch>] [--start-at <s>]\n"
		                     "       [--press <s>:<switch>[:<ms>]]... [--on <coil>:<switch>[:<ms>]]... [--alpha] [--lamps]\n"
		                     "       [--memmap <platform.json> <map.json> [--states <s>]] [--read-memory <address>:<bytes>]...\n"
		                     "       [--dump-memory <s>:<address>:<bytes>:<file>]... [--devices <dir>]\n");
		return 2;
	}
	const std::string dll_path = argv[1], vpm = argv[2], set = argv[3];
	double seconds = 30.0, coin_at = 8.0, start_at = 12.0; // seconds of a running machine
	struct press { double at = 0.0; int sw = 0, ms = 200; bool down = false, done = false, exact = false; };
	double report_every = 5.0;
	std::vector<press> presses;
	int coin = 76, coins = 4, start = 73;
	std::string memmap_platform, memmap_game;
	double states_every = 1.0;
	std::vector<std::pair<uint32_t, int>> memory_reads;
	struct dump { double at = 0.0; uint32_t address = 0, bytes = 0; std::string file; bool done = false; };
	struct mech { int no = 0; PinmameMechConfig cfg{}; int last = -2; };
	std::vector<mech> mechs;
	int handle_mechs = 0;
	std::vector<std::pair<int, int>> watched; // --watch-mech: the mech, its last position
	std::vector<dump> dumps;
	for (int i = 4; i < argc; i++) {
		const std::string a = argv[i];
		auto next = [&]() -> const char * { return i + 1 < argc ? argv[++i] : ""; };
		if (a == "--seconds") seconds = std::atof(next());
		else if (a == "--frames") g_frames = next();
		else if (a == "--frames-ms") g_frames_ms = std::atoi(next());
		else if (a == "--handle-mechs") handle_mechs = int(std::strtol(next(), nullptr, 0));
		else if (a == "--watch-mech") watched.emplace_back(std::atoi(next()), -2);
		else if (a == "--mech") { // <no>:<type>:<sol1>:<sol2>:<length>:<steps>:<sw>,<start>,<end>,<pulse>[/...]
			mech m;
			const std::string v = next();
			const size_t sws = [&] { size_t at = 0; for (int k = 0; k < 6 && at != std::string::npos; k++) at = v.find(':', at + 1); return at; }();
			if (std::sscanf(v.c_str(), "%d:%i:%d:%d:%d:%d", &m.no, &m.cfg.type, &m.cfg.sol1, &m.cfg.sol2, &m.cfg.length, &m.cfg.steps) == 6) {
				int k = 0;
				for (size_t at = sws == std::string::npos ? v.size() : sws + 1; at < v.size() && k < PINMAME_MAX_MECHSW; k++) {
					PinmameMechSwitchConfig &w = m.cfg.sw[k];
					std::sscanf(v.c_str() + at, "%d,%d,%d,%d", &w.swNo, &w.startPos, &w.endPos, &w.pulse);
					const size_t slash = v.find('/', at);
					at = slash == std::string::npos ? v.size() : slash + 1;
				}
				mechs.push_back(m);
			}
		}
		else if (a == "--frames-from") g_frames_from = std::atof(next());
		else if (a == "--alpha") g_alpha = true;
		else if (a == "--lamps") g_lamps = true;
		else if (a == "--gi") g_gi = true;
		else if (a == "--wav") { g_wav = std::fopen(next(), "wb"); if (g_wav) wav_header(g_wav, 44100, 2, 0); }
		else if (a == "--solenoids") g_all_solenoids = true;
		else if (a == "--coin") coin = std::atoi(next());
		else if (a == "--coins") coins = std::atoi(next());
		else if (a == "--coin-at") coin_at = std::atof(next());
		else if (a == "--start") start = std::atoi(next());
		else if (a == "--start-at") start_at = std::atof(next());
		else if (a == "--report") report_every = std::atof(next());
		else if (a == "--memmap") { memmap_platform = next(); memmap_game = next(); }
		else if (a == "--states") states_every = std::atof(next());
		else if (a == "--devices") { // set before the load, for the library's CRT whether static or shared
			std::error_code none;
			const std::filesystem::path dir = std::filesystem::absolute(next(), none);
			std::filesystem::create_directories(dir, none);
			SetEnvironmentVariableA("PINMAME_DEVICES", dir.string().c_str());
			_putenv_s("PINMAME_DEVICES", dir.string().c_str());
		}
		else if (a == "--read-memory") { // <address>:<bytes>
			const std::string v = next();
			memory_reads.emplace_back(uint32_t(std::strtoul(v.c_str(), nullptr, 0)), std::atoi(v.substr(v.find(':') + 1).c_str()));
		} else if (a == "--dump-memory") { // <s>:<address>:<bytes>:<file>
			dump d;
			char file[512] = "";
			unsigned address = 0, bytes = 0;
			if (std::sscanf(next(), "%lf:%i:%i:%511s", &d.at, reinterpret_cast<int *>(&address), reinterpret_cast<int *>(&bytes), file) == 4) {
				d.address = address;
				d.bytes = bytes;
				d.file = file;
				dumps.push_back(d);
			}
		}
		else if (a == "--press") { // <s>:<switch>[:<ms>]; a negative switch is opened (one closed at rest)
			press p;
			const char *text = next();
			if (std::sscanf(text, "%lf:=%d:%d", &p.at, &p.sw, &p.ms) >= 2) { p.exact = true; presses.push_back(p); } // =-7: the switch numbered -7
			else if (std::sscanf(text, "%lf:%d:%d", &p.at, &p.sw, &p.ms) >= 2) presses.push_back(p);
		} else if (a == "--on") { // <coil>:<switch>[:<ms>]; the switch closed, or opened if negative, ms after the coil turns on
			on_rule r;
			if (std::sscanf(next(), "%d:%d:%d", &r.sol, &r.sw, &r.ms) >= 2) g_on_rules.push_back(r);
		}
	}

	HMODULE dll = LoadLibraryExA(dll_path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
	if (!dll) { std::fprintf(stderr, "cannot load %s (%lu)\n", dll_path.c_str(), GetLastError()); return 1; }
	decltype(&PinmameSetConfig) set_config;
	decltype(&PinmameSetHandleKeyboard) set_keyboard;
	decltype(&PinmameSetHandleMechanics) set_mechanics;
	decltype(&PinmameSetSolenoidMask) set_solenoid_mask;
	decltype(&PinmameRun) run;
	decltype(&PinmameIsRunning) is_running;
	decltype(&PinmameStop) stop;
	decltype(&PinmameSetSwitch) set_switch;
	decltype(&PinmameGetHardwareGen) hardware_gen;
	decltype(&PinmameGetMaxLamps) max_lamps;
	decltype(&PinmameGetChangedLamps) changed_lamps;
	decltype(&PinmameGetChangedGIs) changed_gis;
	if (!bind(dll, set_config, "PinmameSetConfig") || !bind(dll, set_keyboard, "PinmameSetHandleKeyboard")
		|| !bind(dll, set_mechanics, "PinmameSetHandleMechanics") || !bind(dll, set_solenoid_mask, "PinmameSetSolenoidMask")
		|| !bind(dll, run, "PinmameRun") || !bind(dll, is_running, "PinmameIsRunning") || !bind(dll, stop, "PinmameStop")
		|| !bind(dll, set_switch, "PinmameSetSwitch") || !bind(dll, hardware_gen, "PinmameGetHardwareGen")
		|| !bind(dll, max_lamps, "PinmameGetMaxLamps") || !bind(dll, changed_lamps, "PinmameGetChangedLamps")
		|| !bind(dll, changed_gis, "PinmameGetChangedGIs"))
		return 1;

	PinmameConfig config = {
		PINMAME_AUDIO_FORMAT_FLOAT, 44100, "",
		&on_state, &on_display_available, &on_display_updated, &on_audio_available, &on_audio_updated,
		&on_mech_available, &on_mech_updated, &on_solenoid, &on_console, &is_key_pressed, &on_log, &on_sound_command,
	};
	std::snprintf(const_cast<char *>(config.vpmPath), PINMAME_MAX_PATH, "%s", vpm.c_str());
	set_config(&config);
	set_keyboard(0);
	set_mechanics(handle_mechs);
	set_solenoid_mask(2, 2); // the lamps and coils as levels, as VPX tables ask

	decltype(&PinmameSetMech) set_mech = nullptr;
	decltype(&PinmameGetMech) get_mech = nullptr;
	if (!mechs.empty() && !bind(dll, set_mech, "PinmameSetMech")) return 1;
	if ((!mechs.empty() || !watched.empty()) && !bind(dll, get_mech, "PinmameGetMech")) return 1;
	decltype(&PinmameReadMainCPUMemory) read_memory = nullptr;
	if ((!memory_reads.empty() || !dumps.empty()) && !bind(dll, read_memory, "PinmameReadMainCPUMemory")) return 1;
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

	g_t0 = clock_type::now();
	const PINMAME_STATUS status = run(set.c_str());
	std::printf("[%7.3f] PinmameRun(%s) = %d\n", now_s(), set.c_str(), status);
	if (status != PINMAME_STATUS_OK) return 1;

	std::vector<PinmameLampState> lamps(size_t(std::max(1, max_lamps())));
	unsigned lamp_changes = 0;
	int coins_done = 0;
	bool started = false;
	double next_report = 1.0, run_at = -1.0;
	for (;;) {
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
		host::pump();
		if (run_at < 0.0) {
			if (g_state != 1) { if (now_s() > 600.0) break; continue; }
			run_at = now_s();
			std::printf("[%7.3f] running: hardware gen 0x%llx\n", run_at, (unsigned long long)hardware_gen());
			for (const mech &m : mechs)
				std::printf("[%7.3f] mech %d set up: status %d\n", now_s(), m.no, int(set_mech(m.no, &m.cfg)));
		}
		const double t = now_s() - run_at;
		if (t >= seconds) break;
		for (auto &w : watched) {
			const int pos = get_mech(w.first);
			if (pos != w.second) { std::printf("[%7.3f] GetMech(%d) = %d\n", now_s(), w.first, pos); w.second = pos; }
		}
		for (mech &m : mechs) {
			const int pos = get_mech(m.no);
			if (pos != m.last) { std::printf("[%7.3f] mech %d at %d\n", now_s(), m.no, pos); m.last = pos; }
		}
		const int changed = std::max(0, changed_lamps(lamps.data()));
		lamp_changes += unsigned(changed);
		if (g_lamps && changed) {
			std::string line;
			for (int i = 0; i < changed; i++) line += " " + std::to_string(lamps[size_t(i)].lampNo) + ":" + std::to_string(lamps[size_t(i)].state);
			std::printf("[%7.3f] lamps%s\n", now_s(), line.c_str());
		}
		if (g_gi) {
			PinmameGIState gis[16];
			const int n = changed_gis(gis);
			if (n > 0) {
				std::string line;
				for (int i = 0; i < n && i < 16; i++) line += " " + std::to_string(gis[i].giNo) + ":" + std::to_string(gis[i].state);
				std::printf("[%7.3f] gi%s\n", now_s(), line.c_str());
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
		{
			std::lock_guard<std::mutex> lock(g_due_lock);
			for (size_t i = 0; i < g_due.size();) {
				if (now_s() < g_due[i].at) { i++; continue; }
				const int sw = g_due[i].sw;
				set_switch(sw < 0 ? -sw : sw, sw < 0 ? 0 : 1);
				std::printf("[%7.3f] switch %d %s (--on)\n", now_s(), sw < 0 ? -sw : sw, sw < 0 ? "opened" : "closed");
				g_due.erase(g_due.begin() + long(i));
			}
		}
		for (auto &p : presses) { // a negative switch is one that is closed at rest, opened for the time
			if (p.done || t < p.at) continue;
			const int sw = p.sw < 0 && !p.exact ? -p.sw : p.sw, pressed = p.sw < 0 && !p.exact ? 0 : 1;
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
		for (dump &d : dumps) { // page by page: a page that cannot be read is left as zeros
			if (d.done || t < d.at) continue;
			d.done = true;
			std::vector<uint8_t> bytes(d.bytes);
			unsigned got = 0;
			for (uint32_t off = 0; off < d.bytes; off += 0x1000) {
				const int n = int(std::min<uint32_t>(0x1000, d.bytes - off));
				got += unsigned(std::max(0, read_memory(d.address + off, bytes.data() + off, n)));
			}
			std::ofstream(d.file, std::ios::binary).write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
			std::printf("[%7.3f] memory %08x: %u of %u bytes to %s\n", t, d.address, got, d.bytes, d.file.c_str());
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
	if (g_wav) { wav_header(g_wav, g_wav_rate, g_wav_channels, g_wav_bytes); std::fclose(g_wav); g_wav = nullptr; }
	return 0;
}
