// Runs a Spike 2 set through libpinmame (pinmame64.dll) the way a VPX table does, without VPX: the
// library is loaded at run time, the game started by its set name, coins dropped and START pressed
// on a timetable (seconds from when the machine runs: loading gigabytes of set takes a while), and
// the LCD saved as PNG pictures once a second, with the coils, lamps and sound the library hands
// out reported along the way.
//
//    spike2_lptest <pinmame64.dll> <vpm path> <set> [--seconds N] [--frames <dir>]
//                  [--coin <switch>] [--coins N] [--coin-at <s>] [--start <switch>] [--start-at <s>]
//                  [--press <s>:<switch>[:<ms>]]... [--lamp <n>]...
//                  [--axis <mech>:<ms>:<half>:<start>:<switch>@<place>[,...]]...
//                  [--memmap <platform.json> <map.json> [--states <s>]] [--read-memory <address>:<bytes>]...
//
// The vpm path holds roms/<set>/ and nvram/<set>.nv as PinMAME has them. The LCD needs ANGLE beside
// the library or in the directory SPIKE2_ANGLE names; SPIKE2_LOG passes the subsystem's log on.
// --memmap hands the library a memory map (PinmameSetMemMap, the files VPX's PinMAME plugin loads
// from its memmaps folder) and reads the states it makes of it, the plugin bus group "Game States",
// every --states seconds (default 1) as a plugin does, printing each one that changed; the tool is
// the plugin host for that (MsgPlugin.h). --read-memory prints those bytes of the game's memory
// (PinmameReadMainCPUMemory) as they change. (Both as spike1_lptest has them.)

#include "../libpinmame/libpinmame.h"
#include "../libpinmame/PinMAMEPlugin.h"
#include "../libpinmame/plugins/MsgPlugin.h"
#include "../libpinmame/plugins/ControllerPlugin.h"

#include <array>
#include <atomic>
#include <chrono>
#include <algorithm>
#include <cmath>
#include <condition_variable>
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
#include <windows.h>

namespace {

using clock_type = std::chrono::steady_clock;
clock_type::time_point g_t0 = clock_type::now();
double now_s() { return std::chrono::duration<double>(clock_type::now() - g_t0).count(); }

std::string g_frames;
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
	static std::map<int, std::vector<uint8_t>> frames;
	static std::map<int, int> next_save;
	std::vector<uint8_t> &last = frames[index];
	int &g_next_save = next_save[index];
	g_display_updates++;
	if (data) {
		g_display_changes++;
		const uint8_t *p = static_cast<const uint8_t *>(data);
		// only video is saved, and only a video frame has 2 or 3 bytes a pixel: a DMD's (Spike 1) is
		// one byte a dot, whatever its depth says
		if ((l->type & PINMAME_DISPLAY_TYPE_VIDEO) == PINMAME_DISPLAY_TYPE_VIDEO)
			last.assign(p, p + size_t(l->width) * l->height * (l->depth == 16 ? 2 : 3));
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

} // namespace

int main(int argc, char **argv)
{
	setvbuf(stdout, nullptr, _IONBF, 0); // a crash loses nothing logged before it (Windows has no line buffering)
	if (argc < 4) {
		std::fprintf(stderr, "usage: spike2_lptest <pinmame64.dll> <vpm path> <set> [--seconds N] [--frames <dir>]\n"
		                     "       [--coin <switch>] [--coins N] [--coin-at <s>] [--start <switch>] [--start-at <s>]\n"
		                     "       [--press <s>:<switch>[:<ms>]]...\n");
		return 2;
	}
	const std::string dll_path = argv[1], vpm = argv[2], set = argv[3];
	double seconds = 30.0, coin_at = 8.0, start_at = 12.0; // seconds of a running machine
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
	for (int i = 4; i < argc; i++) {
		const std::string a = argv[i];
		auto next = [&]() -> const char * { return i + 1 < argc ? argv[++i] : ""; };
		if (a == "--seconds") seconds = std::atof(next());
		else if (a == "--frames") g_frames = next();
		else if (a == "--coin") coin = std::atoi(next());
		else if (a == "--coins") coins = std::atoi(next());
		else if (a == "--coin-at") coin_at = std::atof(next());
		else if (a == "--start") start = std::atoi(next());
		else if (a == "--start-at") start_at = std::atof(next());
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
		else if (a == "--press") { // <s>:<switch>[:<ms>]; a negative switch is opened (one closed at rest)
			press p;
			if (std::sscanf(next(), "%lf:%d:%d", &p.at, &p.sw, &p.ms) >= 2) presses.push_back(p);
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
	return 0;
}
