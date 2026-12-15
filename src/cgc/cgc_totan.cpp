// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - Tales of the Arabian Nights' devices. See cgc_totan.h

#include "cgc_totan.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

namespace {
constexpr int64_t E_NODEV = 19, E_NOTTY = 25;
constexpr uint32_t PANEL_WIDTH = 1920, PANEL_HEIGHT = 445, PANEL_HZ = 60; // the backbox's bar panel: the program's own layout size
const char *const CARD = "/dev/dri/card1";

// What each port's boards call themselves: "ID:" + type and name, two spaces, the firmware's version
const char *identity(int port, const std::string &address)
{
	switch (port) {
	case 0: return "ID:NET FP-CPU-2000  02.28";
	case 1: return "ID:EXP FP-EXP-2000  00.48";
	case 2: return address.compare(0, 2, "30") == 0 ? "ID:EXP FP-EXP-1313  00.10" : "ID:EXP FP-EXP-0081  00.48";
	default: return "ID:AUD FP-AUD-0001  00.10";
	}
}
}

void cgc_totan::start()
{
	for (auto &l : m_line) l = line();
	std::memset(m_switches, 0, sizeof(m_switches));
	for (auto &d : m_drivers) d = 0;
	for (auto &l : m_leds) l = 0;
	m_shaker = 0;
	m_dd = m_dd_ns = m_rd = 0;
	m_verbs.clear();
	m_drm.start(PANEL_WIDTH, PANEL_HEIGHT, PANEL_HZ);
}

void cgc_totan::configure(cgc_a64_linux::config &cfg)
{
	const std::string lib = "/lib/aarch64-linux-gnu/";
	cfg.executable = "/home/pi/pp/pp";
	cfg.directory = "/home/pi/pp";
	cfg.environment = { "PATH=/usr/sbin:/usr/bin:/sbin:/bin", "HOME=/home/pi", "USER=pi", "TERM=linux", "LANG=C", "TZ=UTC0" };
	cfg.directories = { "/tmp", "/run", "/dev/shm", "/home/pi/pp/log" };
	cfg.devices = this;
	cfg.stand_ins.clear();
	cfg.stand_ins.push_back(m_sdl.library(lib + "libSDL2-2.0.so.0", lib + "libc.so.6"));

	cgc_a64_hle::stand_in scorbit;
	scorbit.soname = "libscorbit_sdk.so.2";
	scorbit.path = lib + scorbit.soname;
	for (const char *f : { "sb_add_game_event", "sb_add_logger_callback", "sb_add_mode", "sb_commit", "sb_config_create",
		"sb_config_destroy", "sb_config_set_auto_download_player_pics", "sb_config_set_encrypted_key",
		"sb_config_set_event_callback", "sb_config_set_game_code_version", "sb_config_set_load_key_callback",
		"sb_config_set_machine_id", "sb_config_set_provider", "sb_config_set_save_key_callback", "sb_create_game_state",
		"sb_destroy_game_state", "sb_event_config_received", "sb_event_credits_add_requested",
		"sb_event_pricing_payments_enabled", "sb_event_type", "sb_get_pair_deeplink", "sb_get_status", "sb_remove_mode",
		"sb_request_pair_code", "sb_request_unpair", "sb_set_active_player", "sb_set_capabilities",
		"sb_set_credits_dropped", "sb_set_credits_status", "sb_set_current_ball", "sb_set_game_finished",
		"sb_set_game_started", "sb_set_score" })
		scorbit.functions.push_back({ f, cgc_a64_hle::handler() });
	cfg.stand_ins.push_back(scorbit);
}

int cgc_totan::port_of(const std::string &path)
{
	if (path == "/dev/ttyAMA2") return NET;
	if (path == "/dev/ttyAMA3") return EXP_NEURON;
	if (path == "/dev/ttyAMA4") return EXP_BOARDS;
	if (path == "/dev/ttyACM0") return AUDIO;
	return -1;
}

bool cgc_totan::claims(const std::string &path) const { return path == CARD || port_of(path) >= 0; }

// Everything else under /dev: no keyboard, no second card, no sound card (SDL stands in for it)
bool cgc_totan::absent(const std::string &path) const { return !claims(path) && path.compare(0, 8, "/dev/shm") != 0; }

void cgc_totan::opened(const std::string &path)
{
	const int p = port_of(path);
	if (p >= 0) m_line[p] = line();
}

bool cgc_totan::readable(const std::string &path, uint64_t now_ns) const
{
	(void)now_ns;
	const int p = port_of(path);
	return p >= 0 && !m_line[p].out.empty();
}

int64_t cgc_totan::read(const std::string &path, uint8_t *dst, uint64_t len, uint64_t now_ns)
{
	(void)now_ns;
	const int p = port_of(path);
	if (p < 0) return -E_NODEV;
	auto &q = m_line[p].out;
	if (q.empty()) return EMPTY; // raw, with VMIN and VTIME 0: what is there, if anything
	const size_t n = std::min<size_t>(size_t(len), q.size());
	std::copy_n(q.begin(), n, dst);
	q.erase(q.begin(), q.begin() + std::ptrdiff_t(n));
	return int64_t(n);
}

int64_t cgc_totan::ioctl(const std::string &path, uint32_t req, uint64_t arg, uint64_t now_ns, std::string &note)
{
	if (path == CARD) return m_drm.ioctl(req, arg, now_ns, note);
	const int p = port_of(path);
	if (p >= 0 && req == 0x540b) { // TCFLSH: 0 what came in, 1 what goes out, 2 both
		if (arg != 1) m_line[p].out.clear();
		if (arg != 0) m_line[p].in.clear();
		return 0;
	}
	return -E_NOTTY;
}

uint64_t cgc_totan::memory(const std::string &path, uint64_t offset, uint64_t len)
{
	return path == CARD ? m_drm.memory(offset, len) : 0;
}

// The first message's length once it is all there, else 0
size_t cgc_totan::packet_size(int port) const
{
	const auto &in = m_line[port].in;
	if (in.size() < 3) return 0;
	if (port == NET && !std::memcmp(in.data(), "DD:", 3)) return in.size() >= 9 ? 9 : 0;
	if (port != NET && !std::memcmp(in.data(), "RD:", 3)) {
		const size_t n = in.size() < 4 ? 0 : 4 + 4 * size_t(in[3]);
		return n && in.size() >= n ? n : 0;
	}
	const auto cr = std::find(in.begin(), in.end(), '\r');
	return cr == in.end() ? 0 : size_t(cr - in.begin()) + 1;
}

int64_t cgc_totan::write(const std::string &path, const uint8_t *src, uint64_t len, uint64_t now_ns)
{
	const int p = port_of(path);
	if (p < 0) return -E_NODEV;
	auto &in = m_line[p].in;
	in.insert(in.end(), src, src + len);
	while (size_t n = packet_size(p)) {
		packet(p, now_ns);
		in.erase(in.begin(), in.begin() + std::ptrdiff_t(n));
	}
	if (in.size() > 4096) in.clear();
	return int64_t(len);
}

void cgc_totan::packet(int port, uint64_t now_ns)
{
	const auto &in = m_line[port].in;
	if (port == NET && in[0] == 'D' && in[1] == 'D') {
		m_dd++;
		m_dd_ns = now_ns;
		for (int n = 0; n < DRIVERS; n++)
			m_drivers[size_t(n)].store(m_drivers[size_t(n)].load(std::memory_order_relaxed) << 1 | ((in[size_t(3 + n / 8)] >> (n % 8)) & 1), std::memory_order_relaxed);
		std::string answer = "SD:";
		answer.append(reinterpret_cast<const char *>(m_switches), sizeof(m_switches));
		// the program reads up to 128 bytes a pass: one that is not reading finds the latest only
		if (m_line[port].out.size() > 256) m_line[port].out.clear();
		m_line[port].out.insert(m_line[port].out.end(), answer.begin(), answer.end());
		return;
	}
	if (port != NET && in[0] == 'R' && in[1] == 'D') {
		leds(port, &in[4], in[3]);
		return;
	}
	const auto cr = std::find(in.begin(), in.end(), '\r');
	const std::string text(in.begin(), cr);
	if (!text.empty()) command(port, text);
}

void cgc_totan::reply(int port, const std::string &text)
{
	auto &q = m_line[port].out;
	q.insert(q.end(), text.begin(), text.end());
	q.push_back('\r');
}

// A text line: two letters, an optional @address, a colon, the operands. The board takes either case
// and answers in capitals; "XX:P" is its "done"
void cgc_totan::command(int port, const std::string &text)
{
	const size_t colon = text.find(':');
	std::string verb = text.substr(0, colon == std::string::npos ? text.size() : colon);
	for (char &c : verb) c = char(std::toupper((unsigned char)c));
	const std::string args = colon == std::string::npos ? std::string() : text.substr(colon + 1);
	if (!m_verbs[verb]++) log("fast: " + std::string(port == NET ? "net" : port == AUDIO ? "audio" : port == EXP_NEURON ? "exp 1" : "exp 2") + " first " + text);
	if (verb == "ID") { reply(port, identity(port, m_line[port].address)); return; }
	if (verb == "SD") { // asked for by name once, at power-up
		std::string answer = "SD:";
		answer.append(reinterpret_cast<const char *>(m_switches), sizeof(m_switches));
		m_line[port].out.insert(m_line[port].out.end(), answer.begin(), answer.end());
		return;
	}
	if (verb == "EA") { m_line[port].address = args; return; }  // no answer, nor to the next two
	if (verb == "RF") return;                                  // the LEDs' fade time
	if (verb.compare(0, 2, "MF") == 0) {                       // mf@30:<motor>,<ms>,<speed>
		const size_t comma = args.rfind(',');
		m_shaker = comma == std::string::npos ? 0 : int(std::strtoul(args.c_str() + comma + 1, nullptr, 16) & 0xff);
		return;
	}
	if (port == AUDIO) { reply(port, verb + ":" + args); return; }
	reply(port, verb.substr(0, 2) + ":P");
}

void cgc_totan::leds(int port, const uint8_t *entries, unsigned count)
{
	m_rd++;
	const std::string &a = m_line[port].address;
	const int bank = port == EXP_NEURON ? 4 : a == "840" ? 0 : a == "841" ? 1 : a == "860" ? 2 : a == "861" ? 3 : -1;
	if (bank < 0) return;
	for (unsigned i = 0; i < count; i++, entries += 4)
		if (entries[0] < 128)
			m_leds[size_t(bank) * 128 + entries[0]].store(uint32_t(entries[1]) << 16 | uint32_t(entries[2]) << 8 | entries[3], std::memory_order_relaxed);
}

void cgc_totan::set_switch(int id, bool closed)
{
	if (id < 0 || id >= SWITCHES) return;
	if (closed) m_switches[id / 8] |= uint8_t(1u << (id % 8)); else m_switches[id / 8] &= uint8_t(~(1u << (id % 8)));
}

std::string cgc_totan::summary() const
{
	std::string s = std::to_string(m_dd) + " driver packets, " + std::to_string(m_rd) + " LED packets, " + std::to_string(m_drm.shown()) + " pictures; commands:";
	for (const auto &v : m_verbs) s += " " + v.first + " " + std::to_string(v.second);
	return s;
}
