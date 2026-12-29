// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - the standalone bring-up harness
//
//     spike2boot --root <extracted root, with the title's folder under games/> --game /games/<name>/game
//                [--seconds <s>] [--slice <ms>] [--trace] [--trace-hle]
//                [--gl <ANGLE directory> [--frames <directory>] [--frame-ms <ms>]]
//
// Runs the game program for the given emulated time and reports where its threads stand. With
// --gl the LCD is drawn (ANGLE's libEGL and libGLESv2 from that directory), and --frames saves
// what it shows as PNG files, one every --frame-ms of emulated time (1000 by default).

#include "spike2_cpu.h"
#include "spike2_linux.h"
#include "spike2_memory.h"
#include "spike2_video.h"
#include "spike2_set.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <filesystem>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace {

// A PNG of an RGBA picture, its colour only, stored without compression (deflate's stored blocks)
bool write_png(const std::string &path, const uint8_t *rgba, uint32_t w, uint32_t h)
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
		const uint8_t *r = rgba + size_t(y) * w * 4;
		for (uint32_t x = 0; x < w; x++) { raw.push_back(r[4 * x]); raw.push_back(r[4 * x + 1]); raw.push_back(r[4 * x + 2]); }
	}
	std::vector<uint8_t> z = { 0x78, 0x01 };
	uint32_t a = 1, b2 = 0;
	for (uint8_t v : raw) { a = (a + v) % 65521; b2 = (b2 + a) % 65521; }
	for (size_t at = 0; at < raw.size() || raw.empty(); ) {
		const size_t n = std::min<size_t>(65535, raw.size() - at);
		z.push_back(at + n == raw.size() ? 1 : 0);
		z.push_back(uint8_t(n)); z.push_back(uint8_t(n >> 8)); z.push_back(uint8_t(~n)); z.push_back(uint8_t(~n >> 8));
		z.insert(z.end(), raw.begin() + ptrdiff_t(at), raw.begin() + ptrdiff_t(at + n));
		at += n;
		if (raw.empty()) break;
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
		uint8_t t[4];
		be32(c, t);
		std::fwrite(t, 1, 4, fp);
	};
	static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
	std::fwrite(sig, 1, 8, fp);
	uint8_t ihdr[13];
	be32(w, ihdr); be32(h, ihdr + 4);
	ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0; // 8-bit RGB
	chunk("IHDR", ihdr, 13);
	chunk("IDAT", z.data(), z.size());
	chunk("IEND", nullptr, 0);
	return std::fclose(fp) == 0;
}

} // anonymous namespace

// The ball keeper (--keeper): the harness has no playfield, so it moves the balls a game needs to
// get past ball 1, by the title's own switch and coil names (any case). A fire of the trough's coil
// (TROUGH, TROUGH EJECT; 10 ms or more, as the power-on driver check's 1 ms pulses move no ball) puts
// the next ball in the shooter lane: the eject's opto opens for a moment as the ball leaves (then the
// trough's last closed opto instead, as the rest roll down) and SHOOTER LANE closes.
// The game re-fires the trough until SHOOTER LANE closes, so a fire with a ball already there does
// nothing. A fire of the auto plunger launches the ball, or a player's plunge does after 1.5 s:
// SHOOTER LANE opens, and SHOOTER LANE EXIT closes for a moment as the ball passes, where the title
// has one. The ball drains `drain_s` after its launch, through CENTER DRAIN where there is one, into
// the trough's next opto. While a ball is in play, the `hit` switch closes for a moment every
// `every_s` (a target: the game scores and runs no ball search). Spike 1's harness has the same
// (spike1boot --balls); the idea of a ball keeper in an emulator's harness comes from PAD (Pinball
// Asset Decryptor, https://github.com/davidvanderburgh/pinball-asset-decryptor, MIT, (c) 2026 David
// Vanderburgh)
class ball_keeper
{
public:
	bool setup(spike2_devices &dev, double drain_s, const std::string &hit, double every_s, std::string &error)
	{
		m_drain_ns = uint64_t(drain_s * 1e9);
		m_every_ns = uint64_t(every_s * 1e9);
		auto up = [](std::string v) { for (auto &c : v) c = char(std::toupper(uint8_t(c))); return v; };
		// the trough's optos in ball order (TROUGH 1 at the eject), or a single one (TROUGH OPTO)
		std::vector<std::pair<int, const spike2_devices::switch_info *>> numbered;
		for (const auto &sw : dev.switches()) {
			const std::string n = up(sw.name);
			if (n.rfind("TROUGH ", 0) == 0 && n.size() > 7 && std::isdigit(uint8_t(n[7])) && n.find_first_not_of("0123456789", 7) == std::string::npos)
				numbered.emplace_back(std::atoi(n.c_str() + 7), &sw);
		}
		std::sort(numbered.begin(), numbered.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
		for (const auto &n : numbered) m_trough.push_back(n.second);
		if (m_trough.empty())
			if (const auto *sw = dev.find_switch("TROUGH OPTO")) m_trough.push_back(sw);
		m_shooter = dev.find_switch("SHOOTER LANE");
		m_exit = dev.find_switch("SHOOTER LANE EXIT");
		m_drain = dev.find_switch("CENTER DRAIN");
		m_hit = hit.empty() ? nullptr : dev.find_switch(hit);
		for (const auto &c : dev.coils()) {
			const std::string n = up(c.name);
			if (n == "TROUGH" || n == "TROUGH EJECT") m_eject = &c;
			if (n == "AUTO PLUNGER" || n == "AUTO LAUNCH") m_launcher = &c;
		}
		if (m_trough.empty() || !m_shooter || !m_eject) { error = "--keeper: the title has no trough optos, SHOOTER LANE or trough coil by those names"; return false; }
		if (!hit.empty() && !m_hit) { error = "--keeper: no switch named \"" + hit + "\""; return false; }
		// the balls in the trough: its closed optos from the eject on (--balls leaves the rest open)
		while (m_in_trough < m_trough.size() && dev.switch_closed(m_trough[m_in_trough]->node, m_trough[m_in_trough]->position)) m_in_trough++;
		std::printf("balls: %u in the trough (%zu optos), eject %s, launch %s%s%s\n", m_in_trough, m_trough.size(), m_eject->name.c_str(),
			m_launcher ? m_launcher->name.c_str() : "by plunge", m_exit ? ", SHOOTER LANE EXIT" : "", m_drain ? ", CENTER DRAIN" : "");
		return true;
	}

	void run(spike2_devices &dev, uint64_t now)
	{
		const double t = double(now) / 1e9;
		auto set = [&](const spike2_devices::switch_info *sw, bool closed) { if (sw) dev.set_switch(sw->node, sw->position, closed, now); };
		// a fire: the coil on for 10 ms - the power-on driver check's 1 ms pulses move no ball
		auto fired = [&](const spike2_devices::output_info *c, uint64_t &on_since, bool &counted) {
			if (!c || !dev.coil_level(c->node, uint8_t(c->position), now)) { on_since = 0; counted = false; return false; }
			if (!on_since) on_since = now;
			if (counted || now - on_since < 10000000ull) return false;
			return counted = true;
		};
		if (fired(m_eject, m_eject_since, m_eject_counted)) {
			if (m_in_lane) std::printf("[%10.6f] balls: trough fired with a ball in the shooter lane\n", t);
			else if (m_serve_at) std::printf("[%10.6f] balls: trough fired again before the ball reached the lane\n", t);
			else if (!m_in_trough) std::printf("[%10.6f] balls: trough fired, empty\n", t);
			else {
				// the ball leaves the eject: its opto opens, and closes again as the next ball rolls
				// down (when there is one), the trough's last opto opening instead - some games (Bond
				// 60th) take the eject opto's flicker as the ball gone, others the count
				m_serve_at = now + 300000000ull; // the ball's way up to the lane
				m_roll_at = now + 150000000ull;
				set(m_trough[0], false);
			}
		}
		if (m_roll_at && now >= m_roll_at) {
			m_roll_at = 0;
			if (m_in_trough > 1) { set(m_trough[0], true); set(m_trough[m_in_trough - 1], false); }
			m_in_trough--;
		}
		if (m_serve_at && now >= m_serve_at) {
			m_serve_at = 0;
			set(m_shooter, true);
			m_in_lane = true;
			m_lane_since = now;
			std::printf("[%10.6f] balls: one to the shooter lane, %u left in the trough\n", t, m_in_trough);
		}
		const bool launched = fired(m_launcher, m_launcher_since, m_launcher_counted);
		if (m_in_lane && (launched || now - m_lane_since >= 1500000000ull)) {
			m_in_lane = false;
			set(m_shooter, false);
			if (m_exit) m_exit_at = now + 100000000ull;
			m_drains.push_back(now + m_drain_ns);
			if (!m_next_hit) m_next_hit = now + m_every_ns;
			std::printf("[%10.6f] balls: launched (%s), %zu in play\n", t, launched ? m_launcher->name.c_str() : "plunged", m_drains.size());
		}
		if (m_exit_at && now >= m_exit_at) { set(m_exit, true); m_exit_at = 0; m_exit_open_at = now + 30000000ull; }
		if (m_exit_open_at && now >= m_exit_open_at) { set(m_exit, false); m_exit_open_at = 0; }
		if (!m_drains.empty() && now >= m_drains.front()) {
			m_drains.erase(m_drains.begin());
			if (m_in_trough < m_trough.size()) set(m_trough[m_in_trough++], true);
			if (m_drain) { set(m_drain, true); m_drain_open_at = now + 50000000ull; }
			std::printf("[%10.6f] balls: drained, %u in the trough, %zu in play\n", t, m_in_trough, m_drains.size());
		}
		if (m_drain_open_at && now >= m_drain_open_at) { set(m_drain, false); m_drain_open_at = 0; }
		if (m_drains.empty()) m_next_hit = 0;
		else if (m_hit && m_every_ns && m_next_hit && now >= m_next_hit) {
			set(m_hit, true);
			m_hit_open_at = now + 30000000ull;
			m_next_hit = now + m_every_ns;
		}
		if (m_hit_open_at && now >= m_hit_open_at) { set(m_hit, false); m_hit_open_at = 0; }
	}

private:
	std::vector<const spike2_devices::switch_info *> m_trough;
	const spike2_devices::switch_info *m_shooter = nullptr, *m_exit = nullptr, *m_drain = nullptr, *m_hit = nullptr;
	const spike2_devices::output_info *m_eject = nullptr, *m_launcher = nullptr;
	uint64_t m_drain_ns = 0, m_every_ns = 0;
	unsigned m_in_trough = 0;
	uint64_t m_eject_since = 0, m_launcher_since = 0;
	bool m_eject_counted = false, m_launcher_counted = false, m_in_lane = false;
	uint64_t m_serve_at = 0, m_roll_at = 0, m_lane_since = 0, m_exit_at = 0, m_exit_open_at = 0, m_drain_open_at = 0, m_next_hit = 0, m_hit_open_at = 0;
	std::vector<uint64_t> m_drains; // when each ball in play drains
};

int main(int argc, char **argv)
{
	spike2_linux::config cfg;
	double seconds = 10, slice_ms = 1;
	std::string dump; // writable guest memory at the end (before the power-down), for offline study
	std::vector<std::pair<double, std::string>> dumps_at; // --dump-at <s>:<file>: the same at a time of the run
	uint32_t dump_lo = 0, dump_hi = 0; // --dump-range <lo>:<hi> (hex): only those addresses in each dump
	std::string written; // a host directory for the files the game wrote
	struct press { double at_s; std::string name; double ms; bool open = false, done = false, released = false; };
	std::vector<press> presses; // --switch <s>:[!]<name>[:<ms>] closes a switch by name for a while (! opens it)
	bool outputs = false;      // print coil changes as they happen
	bool tv = false;           // print the lcdnode's (Villain Vision's) still as it changes
	uint32_t tv_still = ~0u;
	uint8_t tv_level = 0;
	std::vector<std::string> watch_leds; // --led <name>: print that LED's changes too
	bool list = false;         // print the title's switches, coils and LED channels at the start
	bool mechs = false;        // print where each mech starts and stops moving
	struct encoder_link { unsigned node, channel; int low, high; unsigned counts_per_s; };
	std::vector<encoder_link> encoder_links; // --encoder-motor: an encoder motor's mechanism
	std::string decode;        // a clip to decode on its own (a check of the video path)
	bool decode_sums = false;  // ... and each picture's time and a checksum of its bytes
	// --keeper <drain after s>[:<switch>[:<every s>]]: the ball keeper above
	double keeper_drain_s = 0.0, keeper_every_s = 0.0;
	std::string keeper_hit;
	std::string nvram_file;    // the machine's NVRAM: read at the start when there, written at the end
	std::string set_path, set_folder; // a ROM set - its zip or its folder - and the game folder's name
	std::string frames;        // a directory for what the LCD shows
	double frame_ms = 1000;    // ... one picture this often
	for (int i = 1; i < argc; i++) {
		const std::string a = argv[i];
		auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
		if (a == "--root") cfg.root = next();
		else if (a == "--game") cfg.executable = next();
		else if (a == "--tables") cfg.tables_program = next(); // --game is another program (one that chooses the code): the boards are this game's
		else if (a == "--seconds") seconds = std::atof(next().c_str());
		else if (a == "--slice") slice_ms = std::atof(next().c_str());
		else if (a == "--trace") cfg.trace = true;
		else if (a == "--trace-hle") cfg.trace_hle = true;
		else if (a == "--dump") dump = next();
		else if (a == "--dump-at") {
			const std::string v = next();
			const size_t c = v.find(':');
			if (c == std::string::npos) { std::fprintf(stderr, "--dump-at takes <s>:<file>\n"); return 2; }
			dumps_at.emplace_back(std::atof(v.substr(0, c).c_str()), v.substr(c + 1));
		}
		else if (a == "--dump-range") {
			const std::string v = next();
			const size_t c = v.find(':');
			if (c == std::string::npos) { std::fprintf(stderr, "--dump-range takes <lo>:<hi> (hex)\n"); return 2; }
			dump_lo = uint32_t(std::strtoul(v.substr(0, c).c_str(), nullptr, 16));
			dump_hi = uint32_t(std::strtoul(v.substr(c + 1).c_str(), nullptr, 16));
		}
		else if (a == "--backtrace") cfg.backtrace_device = next();
		else if (a == "--hook") {
			const std::string v = next();
			for (size_t p = 0; p < v.size(); ) {
				size_t q = v.find(',', p);
				if (q == std::string::npos) q = v.size();
				cfg.hooks.push_back(uint32_t(std::strtoul(v.substr(p, q - p).c_str(), nullptr, 16)));
				p = q + 1;
			}
		}
		else if (a == "--poke") { // --poke <addr>=<word>, hex
			const std::string v = next();
			const uint32_t at = uint32_t(std::strtoul(v.c_str(), nullptr, 16)), word = uint32_t(std::strtoul(v.c_str() + v.find('=') + 1, nullptr, 16));
			cfg.pokes.push_back({ at, word });
		}
		else if (a == "--balls") cfg.balls = uint32_t(std::atoi(next().c_str()));
		else if (a == "--optional-boards") cfg.optional_boards = true;
		else if (a == "--date") { // tests only: the guest's clock starts here (UTC), not at the host's
			const std::string d = next();
			if (!spike2_linux::parse_utc(d, cfg.wall_start_ns)) { std::fprintf(stderr, "--date wants YYYY-MM-DD[THH:MM[:SS]] (UTC), not '%s'\n", d.c_str()); return 2; }
		}
		else if (a == "--lvds") cfg.lvds_panel = true;
		else if (a == "--board") cfg.fitted_boards |= 1u << (std::atoi(next().c_str()) & 31);
		else if (a == "--model") cfg.cabinet_model = next(); // a blank cabinet record names this model ("I0")
		else if (a == "--written") written = next();
		else if (a == "--outputs") outputs = true;
		else if (a == "--tv") tv = true;
		else if (a == "--led") watch_leds.push_back(next());
		else if (a == "--list") list = true;
		else if (a == "--mechs") mechs = true;
		else if (a == "--encoder-motor") { // <node>:<channel>:<low stop>:<high stop>:<counts a second at full duty>
			const std::string v = next();
			encoder_link l{};
			if (std::sscanf(v.c_str(), "%u:%u:%d:%d:%u", &l.node, &l.channel, &l.low, &l.high, &l.counts_per_s) != 5) {
				std::fprintf(stderr, "--encoder-motor takes <node>:<channel>:<low stop>:<high stop>:<counts a second>\n"); return 2;
			}
			encoder_links.push_back(l);
		}
		else if (a == "--keeper") {
			const std::string v = next();
			const size_t c1 = v.find(':');
			keeper_drain_s = std::atof(v.c_str());
			if (c1 != std::string::npos) {
				const size_t c2 = v.find(':', c1 + 1);
				keeper_hit = v.substr(c1 + 1, c2 == std::string::npos ? std::string::npos : c2 - c1 - 1);
				keeper_every_s = c2 == std::string::npos ? 5.0 : std::atof(v.c_str() + c2 + 1);
			}
			if (keeper_drain_s <= 0) { std::fprintf(stderr, "--keeper takes <drain after s>[:<switch>[:<every s>]]\n"); return 2; }
		}
		else if (a == "--decode") decode = next();
		else if (a == "--sums") decode_sums = true;
		else if (a == "--gl") cfg.display.gl_dir = next();
		else if (a == "--lcd") { const std::string v = next(); cfg.display.width = uint32_t(std::atoi(v.c_str())); cfg.display.height = uint32_t(std::atoi(v.c_str() + v.find('x') + 1)); }
		else if (a == "--zip" || a == "--set") set_path = next();
		else if (a == "--folder") set_folder = next();
		else if (a == "--nvram") nvram_file = next();
		else if (a == "--frames") frames = next();
		else if (a == "--frame-ms") frame_ms = std::atof(next().c_str());
		else if (a == "--switch") {
			const std::string v = next();
			const size_t c1 = v.find(':'), c2 = v.rfind(':');
			press p;
			p.at_s = std::atof(v.substr(0, c1).c_str());
			const bool has_ms = c2 != c1 && std::isdigit(static_cast<unsigned char>(v[c2 + 1]));
			p.name = v.substr(c1 + 1, has_ms ? c2 - c1 - 1 : std::string::npos);
			p.ms = has_ms ? std::atof(v.c_str() + c2 + 1) : 150;
			if (!p.name.empty() && p.name[0] == '!') { p.open = true; p.name.erase(0, 1); }
			presses.push_back(p);
		}
		else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 2; }
	}
	if (!decode.empty()) {
		// --decode <clip>[@<n>]: every picture of one clip, timed; the one in the middle (or picture n,
		// from 0, in the order shown) as <clip>.ppm (<clip>@<n>.ppm)
		long pick = -1;
		std::string saved_as = decode + ".ppm";
		if (const size_t at = decode.rfind('@'); at != std::string::npos && at + 1 < decode.size() && std::isdigit(uint8_t(decode[at + 1]))) {
			pick = std::atol(decode.c_str() + at + 1);
			decode.resize(at);
		}
		std::FILE *fp = std::fopen(decode.c_str(), "rb");
		if (!fp) { std::fprintf(stderr, "cannot open %s\n", decode.c_str()); return 1; }
		std::vector<uint8_t> bytes;
		uint8_t buf[65536];
		for (size_t n; (n = std::fread(buf, 1, sizeof(buf), fp)) > 0; ) bytes.insert(bytes.end(), buf, buf + n);
		std::fclose(fp);
		spike2_clip clip;
		std::string error, decoder;
		if (!clip.open(std::move(bytes), error)) { std::fprintf(stderr, "%s: %s\n", decode.c_str(), error.c_str()); return 1; }
		const bool can_decode = spike2_clip::can_decode(decoder);
		std::fprintf(stderr, "%s: %s\n", can_decode ? "decoder" : "no decoder", decoder.c_str());
		std::printf("%s: %ux%u, %zu pictures, %.3f s\n", decode.c_str(), clip.width(), clip.height(), clip.frames(), double(clip.duration_ns()) / 1e9);
		std::vector<uint8_t> pic(clip.picture_bytes());
		const auto t0 = std::chrono::steady_clock::now();
		size_t n = 0, backwards = 0;
		uint64_t pts = 0, last_pts = 0;
		bool saved = false;
		while (clip.decode_next(pic.data(), pts)) {
			if (n && pts < last_pts) backwards++; // a picture timed before the one shown before it
			last_pts = pts;
			if (decode_sums) { // --sums: "pic <n> <time ns> <FNV-1a 64 of the I420 bytes>", to compare decoders
				uint64_t h = 0xcbf29ce484222325ull;
				for (const uint8_t b : pic) h = (h ^ b) * 0x100000001b3ull;
				std::printf("pic %zu %llu %016llx\n", n, static_cast<unsigned long long>(pts), static_cast<unsigned long long>(h));
			}
			if ((pick < 0 ? ++n == clip.frames() / 2 : long(n++) == pick) && !saved) {
				// I420 to RGB (BT.601, studio range) for a look
				const uint32_t w = clip.width(), h = clip.height();
				std::FILE *out = std::fopen(saved_as.c_str(), "wb");
				if (out) {
					std::fprintf(out, "P6\n%u %u\n255\n", w, h);
					const uint8_t *Y = pic.data(), *U = Y + size_t(w) * h, *V = U + size_t(w / 2) * (h / 2);
					std::vector<uint8_t> row(size_t(w) * 3);
					for (uint32_t y = 0; y < h; y++) {
						for (uint32_t x = 0; x < w; x++) {
							const int c = Y[size_t(y) * w + x] - 16, d = U[size_t(y / 2) * (w / 2) + x / 2] - 128, e = V[size_t(y / 2) * (w / 2) + x / 2] - 128;
							auto clamp = [](int v) { return uint8_t(v < 0 ? 0 : v > 255 ? 255 : v); };
							row[3 * x] = clamp((298 * c + 409 * e + 128) >> 8);
							row[3 * x + 1] = clamp((298 * c - 100 * d - 208 * e + 128) >> 8);
							row[3 * x + 2] = clamp((298 * c + 516 * d + 128) >> 8);
						}
						std::fwrite(row.data(), 1, row.size(), out);
					}
					std::fclose(out);
					saved = true;
				}
			}
		}
		const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
		std::printf("decoded %zu pictures in %.3f s (%.0f per second), last at %.3f s, %zu out of time order%s\n", n, s, s > 0 ? n / s : 0.0,
			double(pts) / 1e9, backwards, saved ? (", saved " + saved_as).c_str() : "");
		return n ? 0 : 1;
	}
	spike2_set set; // the machine's files, mapped, as PinMAME's half gives them
	if (!set_path.empty() && !set_folder.empty()) {
		std::string error;
		if (!set.open(set_path, error)) { std::fprintf(stderr, "%s\n", error.c_str()); return 1; }
		for (const auto &e : set.entries()) cfg.files.push_back({ spike2_set::guest_path(e.name, set_folder), e.data, e.size, e.resolve });
		cfg.executable = "/games/" + set_folder + "/game";
		std::printf("harness: %zu files of the set %s, %.2f GB\n", cfg.files.size(), set_path.c_str(), double(set.total()) / (1u << 30));
	}
	if ((cfg.root.empty() && cfg.files.empty()) || cfg.executable.empty()) {
		std::fprintf(stderr, "usage: spike2boot --root <dir> --game /games/<name>/game [--seconds s] [--slice ms] [--trace] [--trace-hle]\n");
		return 2;
	}
	cfg.environment = { "HOME=/home/root", "PATH=/usr/local/bin:/usr/bin:/bin:/usr/local/sbin:/usr/sbin:/sbin", "TERM=linux", "SHELL=/bin/sh", "USER=root" };
	cfg.log = [](const std::string &line) { std::fprintf(stdout, "%s\n", line.c_str()); std::fflush(stdout); };
	spike2_linux *running = nullptr;
	uint64_t next_frame_ns = 0;
	if (!frames.empty()) {
		cfg.display.want_frame = [&](uint64_t, uint64_t now_ns) { return now_ns >= next_frame_ns; };
		cfg.display.on_frame = [&](const uint8_t *rgba, uint32_t w, uint32_t h, uint64_t frame, uint64_t now_ns) {
			const uint64_t every = uint64_t(frame_ms * 1e6);
			next_frame_ns = now_ns - now_ns % every + every;
			char name[64];
			std::snprintf(name, sizeof(name), "/lcd_%07.3f.png", double(now_ns) / 1e9);
			const std::string path = frames + name;
			std::vector<uint8_t> shown(rgba, rgba + size_t(w) * h * 4); // with what PinMAME adds to the LCD
			if (write_png(path, shown.data(), w, h)) std::printf("harness: frame %llu saved as %s\n", static_cast<unsigned long long>(frame), path.c_str());
		};
		// the other display (a playfield mini LCD), as often
		cfg.display.on_second_frame = [&, next_ns = uint64_t(0)](const uint8_t *rgba, uint32_t w, uint32_t h, uint64_t, uint64_t now_ns) mutable {
			if (now_ns < next_ns) return;
			const uint64_t every = uint64_t(frame_ms * 1e6);
			next_ns = now_ns - now_ns % every + every;
			char name[64];
			std::snprintf(name, sizeof(name), "/mini_%07.3f.png", double(now_ns) / 1e9);
			write_png(frames + name, rgba, w, h);
		};
	}

	spike2_memory mem;
	spike2_cpu cpu(mem);
	spike2_linux machine(cpu, mem);
	running = &machine;
	std::string error;
	if (!nvram_file.empty()) {
		if (std::FILE *fp = std::fopen(nvram_file.c_str(), "rb")) {
			uint8_t buf[65536];
			for (size_t n; (n = std::fread(buf, 1, sizeof(buf), fp)) > 0; ) cfg.nvram.insert(cfg.nvram.end(), buf, buf + n);
			std::fclose(fp);
			std::printf("harness: NVRAM from %s, %zu bytes\n", nvram_file.c_str(), cfg.nvram.size());
		}
	}
	if (!machine.start(cfg, error)) { std::fprintf(stderr, "start failed: %s\n", error.c_str()); return 1; }
	for (const auto &l : encoder_links)
		machine.devices().link_encoder_motor(uint8_t(l.node), uint8_t(l.channel), int16_t(l.low), int16_t(l.high), uint16_t(l.counts_per_s));

	const auto t0 = std::chrono::steady_clock::now();
	const int slice = int(slice_ms * 1e-3 * cfg.clock_hz);
	ball_keeper keeper;
	if (keeper_drain_s > 0 && !keeper.setup(machine.devices(), keeper_drain_s, keeper_hit, keeper_every_s, error)) { std::fprintf(stderr, "%s\n", error.c_str()); return 2; }
	if (list) {
		// the title's devices by the manual's numbers, as PinMAME and a table see them
		const auto &dev = machine.devices();
		for (const auto &sw : dev.switches())
			std::printf("switch %3u  %-32s node %u input %u%s%s\n", sw.number, sw.name.c_str(), sw.node, sw.position,
				sw.active_high ? "  (active high)" : "", dev.switch_closed(sw.node, sw.position) ? "  (closed at rest)" : "");
		for (const auto &c : dev.coils())
			std::printf("coil   %3u  %-32s node %u output %u\n", c.number, c.name.c_str(), c.node, c.position);
		for (const auto &l : dev.leds())
			std::printf("led    %3u  %-32s node %u channel %u kind 0x%x\n", l.number, l.name.c_str(), l.node, l.position, l.kind);
	}
	// [address, u32][length, u32][bytes] per run of writable pages (within --dump-range where given)
	auto write_dump = [&](const std::string &path) {
		std::FILE *fp = std::fopen(path.c_str(), "wb");
		uint64_t total = 0;
		if (fp) {
			auto put = [&](uint32_t addr, uint32_t len, const uint8_t *p) {
				std::fwrite(&addr, 4, 1, fp); std::fwrite(&len, 4, 1, fp); std::fwrite(p, 1, len, fp); total += len;
			};
			mem.for_each_range(spike2_memory::PROT_WRITE, [&](uint32_t addr, uint32_t len, const uint8_t *p) {
				if (dump_hi <= dump_lo) { put(addr, len, p); return; }
				const uint64_t s = std::max<uint64_t>(addr, dump_lo), e = std::min<uint64_t>(uint64_t(addr) + len, dump_hi);
				if (s >= e) return;
				p += s - addr; addr = uint32_t(s); len = uint32_t(e - s);
				// with a range, runs of 4 KB that hold only zeros are left out (a reader takes what is
				// missing as zeros): a program's bss is mostly zeros
				uint32_t run = 0, at = 0;
				for (uint32_t o = 0; o < len; o += 4096) {
					const uint32_t n = std::min<uint32_t>(4096, len - o);
					const bool zero = std::all_of(p + o, p + o + n, [](uint8_t v) { return v == 0; });
					if (zero) { if (run) put(addr + at, run, p + at); run = 0; continue; }
					if (!run) at = o;
					run += n;
				}
				if (run) put(addr + at, run, p + at);
			});
			std::fclose(fp);
		}
		std::printf("[%10.6f] dumped %.1f MB of writable guest memory to %s\n", double(machine.now_ns()) / 1e9, double(total) / 1048576.0, path.c_str());
	};
	const uint64_t end_ns = uint64_t(seconds * 1e9);
	std::vector<uint8_t> coil_was(machine.devices().coils().size(), 0);
	std::vector<int> led_was(machine.devices().leds().size(), -1);
	std::vector<std::pair<int16_t, bool>> mech_was;
	while (machine.state() == spike2_linux::status::running && machine.now_ns() < end_ns) {
		const uint64_t now = machine.now_ns();
		auto &dev = machine.devices();
		for (press &p : presses) {
			const auto *sw = dev.find_switch(p.name);
			if (!p.done && now >= uint64_t(p.at_s * 1e9)) {
				p.done = true;
				if (!sw) { std::printf("[%10.6f] harness: no switch named \"%s\"\n", double(now) / 1e9, p.name.c_str()); p.released = true; continue; }
				dev.set_switch(sw->node, sw->position, !p.open, now);
				std::printf("[%10.6f] harness: switch %u %s %s (node %u input %u)\n", double(now) / 1e9, sw->number, sw->name.c_str(),
					p.open ? "opened" : "closed", sw->node, sw->position);
			}
			if (p.done && !p.released && now >= uint64_t((p.at_s + p.ms / 1000) * 1e9)) {
				p.released = true;
				if (sw) dev.set_switch(sw->node, sw->position, p.open, now);
			}
		}
		machine.run(slice);
		if (keeper_drain_s > 0) keeper.run(dev, machine.now_ns());
		for (auto &d : dumps_at)
			if (!d.second.empty() && machine.now_ns() >= uint64_t(d.first * 1e9)) { write_dump(d.second); d.second.clear(); }
		if (outputs) {
			const auto &coils = dev.coils();
			for (size_t i = 0; i < coils.size(); i++) {
				const uint8_t v = dev.coil_level(coils[i].node, coils[i].position, machine.now_ns());
				if ((v != 0) != (coil_was[i] != 0))
					std::printf("[%10.6f] harness: coil %u %s %s (%u)\n", double(machine.now_ns()) / 1e9, coils[i].number, coils[i].name.c_str(), v ? "on" : "off", v);
				else if (v != coil_was[i]) // a pulse turning into its hold
					std::printf("[%10.6f] harness: coil %u %s at %u\n", double(machine.now_ns()) / 1e9, coils[i].number, coils[i].name.c_str(), v);
				coil_was[i] = v;
			}
			const auto &leds = dev.leds();
			for (size_t i = 0; i < leds.size(); i++) {
				bool watched = false;
				for (const auto &w : watch_leds)
					watched |= w.size() == leds[i].name.size() && std::equal(w.begin(), w.end(), leds[i].name.begin(),
						[](char x, char y) { return std::toupper(static_cast<unsigned char>(x)) == std::toupper(static_cast<unsigned char>(y)); });
				if (!watched) continue;
				const int v = dev.led_level(leds[i].node, leds[i].position, machine.now_ns());
				if (v != led_was[i])
					std::printf("[%10.6f] harness: led %u %s %d\n", double(machine.now_ns()) / 1e9, leds[i].number, leds[i].name.c_str(), v);
				led_was[i] = v;
			}
		}
		if (mechs) { // each mech as it starts and stops moving
			int16_t position = 0;
			bool moving = false;
			for (size_t i = 0; dev.motor_at(i, position, moving, machine.now_ns()); i++) {
				if (i >= mech_was.size()) mech_was.resize(i + 1, { int16_t(0x7fff), false });
				if (moving != mech_was[i].second || (!moving && position != mech_was[i].first))
					std::printf("[%10.6f] harness: mech %zu %s at %d\n", double(machine.now_ns()) / 1e9, i, moving ? "moving" : "stopped", position);
				mech_was[i] = { position, moving };
			}
		}
		if (tv) { // the lcdnode's still as it changes, and its brightness once a fade has ended
			uint32_t still = 0;
			uint8_t level = 0;
			if (dev.tv_at(machine.now_ns(), still, level) && (still != tv_still || (level != tv_level && (level == 0 || level == 255)))) {
				std::printf("[%10.6f] harness: tv still %u level %u\n", double(machine.now_ns()) / 1e9, still, level);
				tv_still = still;
				tv_level = level;
			}
		}
	}
	const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

	std::printf("\n--- %s after %.3f s emulated (%.3f s on the host, %.2fx real time)\n",
		machine.state() == spike2_linux::status::running ? "running" : machine.state() == spike2_linux::status::exited ? "exited" : "stopped",
		double(machine.now_ns()) / 1e9, wall, wall > 0 ? double(machine.now_ns()) / 1e9 / wall : 0.0);
	if (!machine.stop_reason().empty()) std::printf("reason: %s\n", machine.stop_reason().c_str());
	std::printf("cycles %llu (idle %llu), system calls %llu, library calls %llu, guest memory %.1f MB (%.1f MB held, %.1f MB of it copied from files), node bus bytes out %llu\n",
		(unsigned long long)machine.cycles(), (unsigned long long)machine.idle_cycles(), (unsigned long long)machine.syscall_count(),
		(unsigned long long)machine.hle_count(), double(mem.mapped_bytes()) / 1048576.0, double(mem.committed_bytes()) / 1048576.0,
		double(mem.lazy_bytes_read()) / 1048576.0, (unsigned long long)machine.devices().node_bytes_written());
	std::printf("threads:\n%s", machine.thread_summary().c_str());
	{
		// what the game sent its boards, and what its lamps and coils show now
		const auto &dev = machine.devices();
		std::string counts;
		for (const auto &c : dev.node_bus_counts()) {
			char b[48];
			std::snprintf(b, sizeof(b), " %02x@%u:%llu", unsigned(c.first >> 8), unsigned(c.first & 0xff), (unsigned long long)c.second);
			counts += b;
		}
		std::printf("node bus frames (command@board:count):%s\n", counts.c_str());
		std::string lit;
		unsigned n = 0;
		for (const auto &l : dev.leds()) {
			const uint8_t v = dev.led_level(l.node, l.position, machine.now_ns());
			if (!v) continue;
			n++;
			if (lit.size() < 1500) lit += " " + std::to_string(l.number) + ":" + l.name + "=" + std::to_string(v) + ",";
		}
		std::printf("lamps lit: %u of %zu%s\n", n, dev.leds().size(), lit.c_str());
		std::string on;
		for (const auto &c : dev.coils())
			if (dev.coil_level(c.node, c.position, machine.now_ns())) on += " " + std::to_string(c.number) + ":" + c.name;
		std::printf("coils on:%s\n", on.empty() ? " none" : on.c_str());
	}
	// the running machine's, before the power-down below (the game's power-loss handler changes some
	// of its state)
	if (!dump.empty()) write_dump(dump);
	if (!nvram_file.empty()) {
		// as PinMAME's machine stop does: switched off like the mains, so the game commits first
		machine.power_down(5000000000ull, 1000000);
		const std::vector<uint8_t> block = machine.nvram();
		std::FILE *fp = std::fopen(nvram_file.c_str(), "wb");
		if (fp) { std::fwrite(block.data(), 1, block.size(), fp); std::fclose(fp); }
		std::printf("harness: NVRAM to %s, %zu bytes\n", nvram_file.c_str(), block.size());
	}
	if (!written.empty()) {
		for (const auto &f : machine.written_files()) {
			std::string name = f.first;
			for (auto &c : name) if (c == '/') c = '_';
			std::FILE *fp = std::fopen((written + "/" + name).c_str(), "wb");
			if (fp) { std::fwrite(f.second.data(), 1, f.second.size(), fp); std::fclose(fp); }
		}
		std::printf("wrote the %zu files the game wrote to %s\n", machine.written_files().size(), written.c_str());
	}
	return machine.state() == spike2_linux::status::stopped ? 1 : 0;
}
