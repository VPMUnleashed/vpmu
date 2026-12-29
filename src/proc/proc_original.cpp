// license:BSD-3-Clause

// VPMU's P-ROC subsystem - the original game that a game's menu offers, on VPX's own PinMAME (proc_original.h)

#include "proc_original.h"
#include "proc_public.h"

#include "../libpinmame/plugins/ControllerPlugin.h"

#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <sstream>
#include <string>
#include <system_error>
#include <unordered_map>
#include <vector>

extern "C" MsgPluginAPI *vpmu_msg_api(unsigned int *endpointId);   // libpinmame.cpp

namespace {

// the PinMAME plugin's state groups (PMPI_GROUP_..., PinMAMEPlugin.h, which needs more of the plugin than this file)
constexpr uint32_t k_solenoids = 1, k_gi = 2, k_lamps = 3, k_switches = 5, k_vpm_gi = 9;

constexpr double k_start_press_ms = 100.0;   // how long the game sees a press of Start
constexpr double k_segments_ms = 16.0;       // its display goes to the menu at most once a frame

enum class phase { idle, starting, running, stopping };
enum class start_button { up, down, ignored };   // ignored: still down from the menu, until it is let go

using state_map = std::unordered_map<uint32_t, StateDef>;

std::mutex g_mu;   // all below, up to the main thread's own
phase g_phase = phase::idle;
proc_original_log_fn g_log = nullptr;
proc_original_switch_fn g_get_switch = nullptr;
int g_start = -1, g_flip[2] = { -1, -1 };
std::string g_rom, g_zip;
int g_hold_ms = 0;
// Start reaches the game when it is let go, for k_start_press_ms: held to quit, the game never sees it, where a press
// would have started a game on a credit
start_button g_button = start_button::up;
double g_button_at = 0, g_press_until = -1;
bool g_synced = false;                    // it has had the switches as they were when it came up
state_map g_switches, g_solenoids, g_lamps, g_gis, g_vpm_gis;   // its states by number (a lamp's: <column><row>)
std::vector<SegSrcId> g_segs;             // its displays, top first
std::string g_segs_sent;
double g_segs_at = -1e9;

// the host's main thread's own
MsgPluginAPI *g_api = nullptr;
unsigned int g_endpoint = 0, g_pinmame = 0, g_src_changed = 0;
bool g_started = false;                   // the plugin plays the ROM because we asked

void logf(const char *fmt, ...)
{
	const proc_original_log_fn log = g_log;   // set at the machine's start, before anything here runs
	if (!log) return;
	char line[600];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof line, fmt, ap);
	va_end(ap);
	log(line);
}

bool on_main_thread(msgpi_timer_callback fn, void *data)
{
	unsigned int endpoint = 0;
	MsgPluginAPI *api = vpmu_msg_api(&endpoint);
	if (!api) return false;
	api->RunOnMainThread(endpoint, 0, fn, data);
	return true;
}

// The ask comes from the game's process, which is sandboxed on Linux: what it names must not reach further than the
// ROM of its own set. A ROM's name is letters, digits and _; its zip a file below the set, by plain names
bool plain_rom(const std::string &rom)
{
	return !rom.empty() && rom.size() <= 32
		&& std::all_of(rom.begin(), rom.end(), [](unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; });
}

bool plain_path(const std::string &zip)
{
	if (zip.empty() || zip[0] == '/' || zip.find('\\') != std::string::npos || zip.find(':') != std::string::npos) return false;
	std::istringstream in(zip);
	for (std::string part; std::getline(in, part, '/');)
		if (part.empty() || part == "." || part == "..") return false;
	return true;
}

// one of the plugin messages that list sources: asked how many there are, then for them
template <class Msg, class Src> std::vector<Src> sources_of(const char *name)
{
	const unsigned int id = g_api->GetMsgID(CTLPI_NAMESPACE, name);
	Msg count { 0, 0, nullptr };
	g_api->BroadcastMsg(g_endpoint, id, &count);
	std::vector<Src> all(count.count);
	if (!all.empty()) {
		Msg msg { static_cast<unsigned int>(all.size()), 0, all.data() };
		g_api->BroadcastMsg(g_endpoint, id, &msg);
		all.resize(std::min<size_t>(msg.count, all.size()));
	}
	g_api->ReleaseMsgID(id);
	return all;
}

// what the PinMAME plugin shows of the game it plays (main thread)
void take_states()
{
	const std::vector<StateSrcId> groups = sources_of<GetStateSrcMsg, StateSrcId>(CTLPI_STATE_GET_SRC_MSG);
	std::vector<SegSrcId> segs = sources_of<GetSegSrcMsg, SegSrcId>(CTLPI_SEG_GET_SRC_MSG);
	segs.erase(std::remove_if(segs.begin(), segs.end(), [](const SegSrcId &s) { return s.id.endpointId != g_pinmame || !s.GetState; }), segs.end());
	std::sort(segs.begin(), segs.end(), [](const SegSrcId &a, const SegSrcId &b) { return a.id.resId < b.id.resId; });

	std::lock_guard<std::mutex> lk(g_mu);
	g_segs = std::move(segs);
	g_segs_sent.clear();
	for (state_map *m : { &g_switches, &g_solenoids, &g_lamps, &g_gis, &g_vpm_gis }) m->clear();
	for (const StateSrcId &group : groups) {
		if (group.id.endpointId != g_pinmame || !group.stateDefs) continue;
		state_map *to = nullptr;
		int format = CTLPI_STATE_FORMAT_FLOAT;
		switch (group.id.resId) {
		case k_switches: to = &g_switches; format = CTLPI_STATE_FORMAT_UINT8; break;
		case k_solenoids: to = &g_solenoids; break;
		case k_lamps: to = &g_lamps; break;
		case k_gi: to = &g_gis; break;
		case k_vpm_gi: to = &g_vpm_gis; format = CTLPI_STATE_FORMAT_UINT8; break;
		default: continue;
		}
		for (unsigned int i = 0; i < group.nStates; i++) {
			const StateDef &d = group.stateDefs[i];
			if (d.GetState && d.dataFormat == format && (to != &g_switches || d.SetState)) (*to)[d.mappingId] = d;
		}
	}
	g_synced = false;
}

void forget_states()
{
	std::lock_guard<std::mutex> lk(g_mu);
	for (state_map *m : { &g_switches, &g_solenoids, &g_lamps, &g_gis, &g_vpm_gis }) m->clear();
	g_segs.clear();
}

void MSGPIAPI sources_changed(const unsigned int, void *, void *);

// the plugin stops the ROM, and the game's process gets its answer (main thread)
void end_game(int code)
{
	forget_states();
	if (g_api && g_src_changed) {
		g_api->UnsubscribeMsg(g_src_changed, sources_changed, nullptr);
		g_api->ReleaseMsgID(g_src_changed);
	}
	g_src_changed = 0;
	if (g_api && g_started) {
		const unsigned int stop = g_api->GetMsgID(CTLPI_NAMESPACE, CTLPI_RUN_STOP);
		g_api->SendMsg(g_endpoint, stop, g_pinmame, nullptr);
		g_api->ReleaseMsgID(stop);
	}
	g_started = false;
	proc_pinmame_original_end(code);
	std::lock_guard<std::mutex> lk(g_mu);
	g_phase = phase::idle;
}

void MSGPIAPI sources_changed(const unsigned int, void *, void *)
{
	if (!g_started) return;
	take_states();
	bool gone;
	{
		std::lock_guard<std::mutex> lk(g_mu);
		gone = g_switches.empty() && g_solenoids.empty() && g_phase == phase::running;
	}
	if (!gone) return;
	logf("original game: VPX's PinMAME plugin no longer plays it; the menu is back");
	end_game(0);
}

std::filesystem::path utf8_path(const std::string &s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }

// VPX's PinMAME finds its ROMs in the folder the set is in: the set's own copy goes there, unless one is there already
void place_rom(const std::string &rom, const std::string &zip)
{
	char set[2048];
	if (zip == "-" || !proc_pinmame_set_folder(set, sizeof set)) return;
	namespace fs = std::filesystem;
	std::error_code ec;
	const fs::path from = utf8_path(set) / utf8_path(zip);
	const fs::path to = utf8_path(set).parent_path() / utf8_path(rom + ".zip");
	if (fs::exists(to, ec)) return;
	if (!fs::is_regular_file(from, ec))
		logf("original game: the set has no %s", zip.c_str());
	else if (fs::copy_file(from, to, ec))
		logf("original game: the set's %s copied to the ROMs folder, for VPX's PinMAME", zip.c_str());
	else
		logf("original game: the set's %s could not be copied to the ROMs folder: %s", zip.c_str(), ec.message().c_str());
}

const char *why_not(int status)
{
	switch (status) {
	case CTLPI_RUN_STATUS_UNSUPPORTED: return "this VPX's PinMAME plugin cannot be asked to run a ROM (a newer VPX can)";
	case CTLPI_RUN_STATUS_RUNNING: return "VPX's PinMAME plugin already plays a game";
	case CTLPI_RUN_STATUS_UNKNOWN_GAME: return "VPX's PinMAME plugin does not know the ROM or does not find it";
	default: return "VPX's PinMAME plugin did not start it";
	}
}

void MSGPIAPI start_game(void *)
{
	std::string rom, zip;
	int hold;
	{
		std::lock_guard<std::mutex> lk(g_mu);
		if (g_phase != phase::starting) return;   // the machine stopped meanwhile
		rom = g_rom;
		zip = g_zip;
		hold = g_hold_ms;
	}
	g_api = vpmu_msg_api(&g_endpoint);
	g_pinmame = g_api ? g_api->GetPluginEndpoint("PinMAME") : 0;
	if (!g_pinmame) {
		logf("original game %s: not played, VPX's PinMAME plugin is off ([Plugin.PinMAME] Enable = 1 turns it on)", rom.c_str());
		end_game(1);
		return;
	}
	place_rom(rom, zip);
	RunCmdMsg msg { rom.c_str(), CTLPI_RUN_STATUS_UNSUPPORTED };
	const unsigned int run = g_api->GetMsgID(CTLPI_NAMESPACE, CTLPI_RUN_CMD);
	g_api->SendMsg(g_endpoint, run, g_pinmame, &msg);
	g_api->ReleaseMsgID(run);
	if (msg.status != CTLPI_RUN_STATUS_OK) {
		logf("original game %s: not played, %s", rom.c_str(), why_not(msg.status));
		end_game(1);
		return;
	}
	g_started = true;
	g_src_changed = g_api->GetMsgID(CTLPI_NAMESPACE, CTLPI_STATE_ON_SRC_CHG_MSG);
	g_api->SubscribeMsg(g_endpoint, g_src_changed, sources_changed, nullptr);
	take_states();   // they may be there already; else sources_changed takes them
	{
		std::lock_guard<std::mutex> lk(g_mu);
		if (g_phase == phase::starting) g_phase = phase::running;
		g_button = start_button::ignored;
		g_press_until = -1;
	}
	logf("original game %s: VPX's PinMAME plugin plays it. Start held for %d ms, or Start with both flipper buttons, ends it", rom.c_str(), hold);
}

void MSGPIAPI stop_game(void *data)
{
	{
		std::lock_guard<std::mutex> lk(g_mu);
		if (g_phase != phase::stopping) return;
	}
	end_game(static_cast<int>(reinterpret_cast<intptr_t>(data)));
	logf("original game: ended; the menu is back");
}

// g_mu held in all below
void ask_to_stop(int code)
{
	g_phase = phase::stopping;
	if (!on_main_thread(stop_game, reinterpret_cast<void *>(static_cast<intptr_t>(code)))) g_phase = phase::idle;
}

void set_switch(int number, bool active)
{
	const auto it = g_switches.find(static_cast<uint32_t>(number));
	if (number < 0 || it == g_switches.end()) return;
	const uint8_t v = active ? 1 : 0;
	it->second.SetState(it->second.callContext, &v);
}

bool pressed(int number) { return number >= 0 && g_get_switch && g_get_switch(number); }

float level_of(const state_map &m, uint32_t id)
{
	const auto it = m.find(id);
	if (it == m.end()) return 0.0f;
	float v = 0.0f;
	it->second.GetState(it->second.callContext, &v);
	return std::clamp(v, 0.0f, 1.0f);
}

// "seg", then each character's 16 segments, 4 hex digits (PinMAME's order; lit: at half its brightness or more)
void send_segments(double now_ms)
{
	if (g_segs.empty() || now_ms - g_segs_at < k_segments_ms) return;
	g_segs_at = now_ms;
	std::string line = "seg";
	for (const SegSrcId &s : g_segs) {
		const SegDisplayFrame f = s.GetState(s.callContext);
		for (unsigned int e = 0; e < s.nElements && e < CTLPI_SEG_MAX_DISP_ELEMENTS; e++) {
			unsigned int bits = 0;
			for (unsigned int k = 0; f.frame && k < 16; k++)
				if (f.frame[e * 16 + k] >= 0.5f) bits |= 1u << k;
			char hex[8];
			snprintf(hex, sizeof hex, " %04x", bits);
			line += hex;
		}
	}
	if (line == g_segs_sent) return;
	g_segs_sent = line;
	proc_pinmame_original_send(line.c_str());
}

// the game's ask, "<rom> <its zip in the set, or -> <ms Start is held to end it>"
void take_ask()
{
	char ask[1024];
	if (!proc_pinmame_original_take(ask, sizeof ask)) return;
	std::istringstream in(ask);
	std::string rom, zip;
	int hold = 0;
	in >> rom >> zip >> hold;
	if (!plain_rom(rom) || (zip != "-" && !plain_path(zip))) {
		logf("original game: the game asks for something that is no ROM of its set; not played");
		proc_pinmame_original_end(1);
		return;
	}
	if (g_phase != phase::idle) {
		logf("original game: asked for %s while one is there already; not played", rom.c_str());
		proc_pinmame_original_end(1);
		return;
	}
	g_rom = rom;
	g_zip = zip;
	g_hold_ms = hold;
	g_phase = phase::starting;
	if (on_main_thread(start_game, nullptr)) return;
	logf("original game %s: not played, there is no VPX with a PinMAME plugin here", rom.c_str());
	g_phase = phase::idle;
	proc_pinmame_original_end(1);
}

} // namespace

extern "C" {

void proc_original_setup(proc_original_log_fn log, proc_original_switch_fn get_switch, int start, int flip_l, int flip_r)
{
	std::lock_guard<std::mutex> lk(g_mu);
	g_log = log;
	g_get_switch = get_switch;
	g_start = start;
	g_flip[0] = flip_l;
	g_flip[1] = flip_r;
}

int proc_original_poll(double now_ms)
{
	std::lock_guard<std::mutex> lk(g_mu);
	take_ask();
	if (g_phase != phase::running || g_switches.empty()) return 0;
	if (!g_synced) {
		for (const auto &s : g_switches)
			if (static_cast<int>(s.first) != g_start) set_switch(static_cast<int>(s.first), pressed(static_cast<int>(s.first)));
		g_synced = true;
	}
	send_segments(now_ms);

	if (g_press_until >= 0 && now_ms >= g_press_until) {
		set_switch(g_start, false);
		g_press_until = -1;
	}
	if (!pressed(g_start)) {
		if (g_button == start_button::down) {
			set_switch(g_start, true);
			g_press_until = now_ms + k_start_press_ms;
		}
		g_button = start_button::up;
	}
	else if (g_button == start_button::up) {
		g_button = start_button::down;
		g_button_at = now_ms;
	}
	const char *why = nullptr;
	if (!proc_pinmame_original_waiting()) why = "the game's process no longer waits for it";
	else if (g_button == start_button::down) {
		if (pressed(g_flip[0]) && pressed(g_flip[1])) why = "Start with both flipper buttons";
		else if (g_hold_ms > 0 && now_ms - g_button_at >= g_hold_ms) why = "Start held";
	}
	if (!why) return 1;
	logf("original game: %s, so it ends", why);
	ask_to_stop(0);
	return 0;
}

void proc_original_switch(int number, int active)
{
	std::lock_guard<std::mutex> lk(g_mu);
	if (g_phase == phase::running && g_synced && number != g_start) set_switch(number, active != 0);   // Start: proc_original_poll
}

float proc_original_solenoid(int number)
{
	std::lock_guard<std::mutex> lk(g_mu);
	return level_of(g_solenoids, static_cast<uint32_t>(number));
}

float proc_original_lamp(int entry)
{
	std::lock_guard<std::mutex> lk(g_mu);
	return level_of(g_lamps, static_cast<uint32_t>((entry / 8 + 1) * 10 + entry % 8 + 1));
}

float proc_original_gi(int string)
{
	std::lock_guard<std::mutex> lk(g_mu);
	return level_of(g_gis, static_cast<uint32_t>(string));
}

int proc_original_gi_wpc(int string)
{
	std::lock_guard<std::mutex> lk(g_mu);
	const auto it = g_vpm_gis.find(static_cast<uint32_t>(string));
	if (it == g_vpm_gis.end()) return 0;
	uint8_t v = 0;
	it->second.GetState(it->second.callContext, &v);
	return std::min<int>(v, 8);
}

void proc_original_stop(void)
{
	std::lock_guard<std::mutex> lk(g_mu);
	if (g_phase == phase::starting || g_phase == phase::running) ask_to_stop(-1);
}

void proc_original_detach(void)
{
	if (g_started || g_src_changed) end_game(-1);
	std::lock_guard<std::mutex> lk(g_mu);
	g_phase = phase::idle;
}

}
