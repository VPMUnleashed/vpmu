// license:BSD-3-Clause

// PinMAME FAST subsystem - a FAST Neuron controller and the boards on it (see fast_board.h).

#include "fast_board.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>

namespace fast {

namespace {

std::vector<std::string> fields(const std::string &s)
{
	std::vector<std::string> out;
	size_t a = 0;
	while (true) {
		const size_t b = s.find(',', a);
		out.push_back(s.substr(a, b == std::string::npos ? std::string::npos : b - a));
		if (b == std::string::npos) break;
		a = b + 1;
	}
	return out;
}

bool hex_number(const std::string &s, uint32_t &v)
{
	if (s.empty() || s.size() > 8) return false;
	uint32_t r = 0;
	for (char c : s) {
		int d;
		if (c >= '0' && c <= '9') d = c - '0';
		else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
		else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
		else return false;
		r = (r << 4) | uint32_t(d);
	}
	v = r;
	return true;
}

std::string upper(std::string s)
{
	for (char &c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
	return s;
}

std::string hex2(unsigned v)
{
	char b[8];
	std::snprintf(b, sizeof(b), "%02X", v & 0xff);
	return b;
}

// a tap of a driver with no rule of its own: FAST's default pulse is the rule's; without one, a short kick
constexpr double kBareTapMs = 30;

} // namespace

machine labyrinth_machine(bool topper)
{
	machine m;
	m.firmware = "02.25";
	// the loop in its wiring order: the cabinet board (switches 0-23: coin door, buttons), then the playfield
	m.loop = {
		{ "FP-I/O-0024-1", 24, 8, "01.10" },
		{ "FP-I/O-0804-1", 8, 4, "01.10" },
		{ "FP-I/O-3208-3", 32, 8, "01.10" },
		{ "FP-I/O-1616-2", 16, 16, "01.10" },
	};
	m.exp = {
		{ "48", "FP-EXP-2000", "0.8", 128, 0 },
		{ "b4", "FP-EXP-0071", "0.11", 128, 8 },
	};
	if (topper) m.exp.push_back({ "b5", "FP-EXP-0071", "0.11", 128, 8 });
	return m;
}

machine fathom_machine()
{
	machine m;
	m.firmware = "02.06";
	// the loop in its wiring order. The log names each board without its revision (MPF 0.57.1 drops it); a
	// revision is given here because 0.57.1 keeps NN:'s padding when there is none, and then the board's name is
	// not the config's. Which revision each board was is not known
	m.loop = {
		{ "FP-I/O-1604-1", 16, 4, "01.09" },
		{ "FP-I/O-0804-1", 8, 4, "01.09" },
		{ "FP-I/O-1616-1", 16, 16, "01.09" },
		{ "FP-I/O-3208-1", 32, 8, "01.09" },
	};
	// the game's LEDs are 0-248 (two hex digits on RS:)
	m.rgb = { "FP-EXP-0800", "02.05", 256 };
	m.seg = { "FP-DSP-0007", "0.10", { 7, 7, 7, 7, 6 } };
	return m;
}

board::board(const machine &m) : m_machine(m)
{
	for (const io_board &b : m.loop) { m_switches += b.switches; m_drivers += b.drivers; }
	m_switches = std::min(m_switches, MAX_SWITCHES);
	m_drivers = std::min(m_drivers, MAX_DRIVERS);
	for (const exp_board &e : m.exp) {
		exp_state s;
		s.info = e;
		s.led.assign(size_t(std::max(e.leds, 0)), 0);
		s.motor.assign(size_t(std::max(e.motors, 0)), -1);
		m_exp.push_back(s);
	}
	if (has_rgb()) m_rgb_led.assign(size_t(std::max(m.rgb.leds, 0)), 0);
	if (has_seg())
		for (int n : m.seg.digits) m_seg.push_back(std::vector<seg_digit>(size_t(std::max(n, 0))));
	reset();
}

seg_digit board::seg(int display, int digit) const
{
	if (display < 0 || display >= seg_displays() || digit < 0 || digit >= seg_digits(display)) return seg_digit();
	return m_seg[size_t(display)][size_t(digit)];
}

void board::reset()
{
	for (sw_state &s : m_sw) {
		const bool c = s.closed;
		const int l = s.logical;
		s = sw_state();
		s.logical = l;
		s.closed = l >= 0 ? l != 0 : c;   // power-on mode: closed is active
	}
	for (driver &d : m_drv) d = driver();
	for (exp_state &e : m_exp) { std::fill(e.led.begin(), e.led.end(), 0u); std::fill(e.motor.begin(), e.motor.end(), -1); e.fade_ms = 0; }
	m_net_line.clear(); m_net_out.clear(); m_exp_out.clear(); m_exp_in.clear();
	m_rgb_line.clear(); m_rgb_out.clear(); m_seg_line.clear(); m_seg_out.clear();
	std::fill(m_rgb_led.begin(), m_rgb_led.end(), 0u);
	for (std::vector<seg_digit> &d : m_seg) std::fill(d.begin(), d.end(), seg_digit());
	m_configured = false; m_platform = 0; m_ch_flags = 0;
	m_wd_disabled = true; m_wd_until = 0;
	m_active_exp.clear();
}

int board::exp_index(const std::string &address) const
{
	const std::string a = upper(address);
	for (size_t i = 0; i < m_exp.size(); i++)
		if (upper(m_exp[i].info.address) == a) return int(i);
	return -1;
}

uint32_t board::led(int b, int index) const
{
	if (b < 0 || b >= int(m_exp.size()) || index < 0 || index >= int(m_exp[size_t(b)].led.size())) return 0;
	return m_exp[size_t(b)].led[size_t(index)];
}

int board::motor(int b, int index) const
{
	if (b < 0 || b >= int(m_exp.size()) || index < 0 || index >= int(m_exp[size_t(b)].motor.size())) return -1;
	return m_exp[size_t(b)].motor[size_t(index)];
}

std::string board::net_take() { std::string s; s.swap(m_net_out); return s; }
std::string board::exp_take() { std::string s; s.swap(m_exp_out); return s; }
std::string board::rgb_take() { std::string s; s.swap(m_rgb_out); return s; }
std::string board::seg_take() { std::string s; s.swap(m_seg_out); return s; }

bool board::watchdog_running(double now_ms) const { return m_configured && !m_wd_disabled && now_ms < m_wd_until; }

// ---------------------------------------------------------------------------------------------------- switches

void board::report(int id)
{
	// -L:/L: only with CH:'s verbose bit and a switch mode that reports (sl.md: 0 = muted)
	if (!(m_ch_flags & 1) || m_sw[id].mode == 0) return;
	say_net(std::string(active(id) ? "-L:" : "/L:") + hex2(unsigned(id)));
}

void board::set_switch(int id, bool closed, double now_ms)
{
	if (id < 0 || id >= m_switches) return;
	m_sw[id].logical = -1;
	change(id, closed, now_ms);
}

void board::change(int id, bool closed, double now_ms)
{
	if (m_sw[id].closed == closed) return;
	m_sw[id].closed = closed;
	report(id);
	// what the board does on its own: the rules this switch fires, holds, releases or cancels. A rule reads
	// the switch's physical state, its own trigger bit 4 inverting it (dl.md), as cgc_fh2 does
	for (int n = 0; n < m_drivers; n++) {
		driver &d = m_drv[n];
		if (!d.ruled || d.control == 2 || !(d.trigger & 0x01) || (d.trigger & 0x80)) continue;
		if (d.sw == id) {
			const bool on = closed != ((d.trigger & 0x10) != 0);
			if (on) fire(n, now_ms, true);
			else if (d.held) { d.held = false; d.until_ms = std::min(d.until_ms, now_ms); }
		}
		if (d.off_sw == id && closed) { d.held = false; d.until_ms = std::min(d.until_ms, now_ms); }
	}
}

bool board::switch_closed(int id) const { return id >= 0 && id < m_switches && m_sw[id].closed; }

void board::set_active(int id, bool active_now, double now_ms)
{
	if (id < 0 || id >= m_switches) return;
	m_sw[id].logical = active_now ? 1 : 0;   // kept for the next SL:
	change(id, active_now != (m_sw[id].mode == 2), now_ms);
}

// ---------------------------------------------------------------------------------------------------- drivers

bool board::driver_on(int n, double now_ms) const
{
	if (n < 0 || n >= m_drivers || !watchdog_running(now_ms)) return false;
	const driver &d = m_drv[n];
	return d.control == 3 || d.held || (now_ms >= d.from_ms && now_ms < d.until_ms);
}

uint32_t board::take_pulses(int n)
{
	if (n < 0 || n >= m_drivers) return 0;
	const uint32_t p = m_drv[n].pulses;
	m_drv[n].pulses = 0;
	return p;
}

void board::fire(int n, double now_ms, bool by_switch)
{
	driver &d = m_drv[n];
	double ms = kBareTapMs, delay_ms = 0;
	bool hold = false;
	if (d.ruled)
		switch (d.mode) {
		case 0x10: ms = d.p[0] + d.p[2]; break;                            // pulse: two PWM times
		case 0x12: ms = d.p[0] + d.p[2] + d.p[4]; break;                   // pulse + kick
		case 0x18: ms = d.p[0]; hold = by_switch; break;                   // pulse + hold, while the switch
		case 0x20: ms = d.p[1]; hold = by_switch; break;                   // pulse + hold, until the off switch
		// Barrels of Fun's flippers (no page in the protocol's docs): 56 the power winding (param 1 its EOS
		// switch, then the full-power ms), 5D the hold winding. Both stay on while the button is in; the EOS
		// closing lets the power winding go (off_sw)
		case 0x56: ms = d.p[1] ? d.p[1] : kBareTapMs; hold = by_switch; break;
		case 0x5D: hold = by_switch; break;
		case 0x30: delay_ms = double(d.p[0]) * 10; ms = d.p[1] + d.p[2]; break; // delayed pulse
		case 0x70: ms = d.p[0] + double(d.p[2]) * 100; break;              // long pulse
		case 0x75: ms = d.p[1] + double(d.p[2]) * 100; break;              // pulse with cancel
		default: ms = d.p[0] ? d.p[0] : kBareTapMs; break;
		}
	d.from_ms = now_ms + delay_ms;
	d.until_ms = d.from_ms + ms;
	d.held = hold;
	d.pulses++;
}

// ---------------------------------------------------------------------------------------------------- NET

void board::net_write(const uint8_t *data, size_t size, double now_ms)
{
	for (size_t i = 0; i < size; i++) {
		const char c = char(data[i]);
		if (c == '\r') { net_line(m_net_line, now_ms); m_net_line.clear(); }
		else if (c != '\n') m_net_line += c;
	}
}

void board::net_line(const std::string &line, double now_ms)
{
	if (line.empty()) { say_net("XX:F"); return; }   // the Neuron's answer to an empty line (firmware/net.md)
	const size_t colon = line.find(':');
	if (colon == std::string::npos) { say_net("XX:F"); return; }
	const std::string verb = upper(line.substr(0, colon));
	const std::string args = line.substr(colon + 1);
	m_net_verbs[verb]++;
	const std::vector<std::string> f = fields(args);
	uint32_t a = 0, b = 0;

	if (verb == "ID") { say_net("ID:NET " + m_machine.controller + "  " + m_machine.firmware); return; }
	if (verb == "CH") {
		if (args.empty()) { if (!m_configured) say_net("CH:F"); else { char t[24]; std::snprintf(t, sizeof(t), "CH:%04X,%02X", m_platform, m_ch_flags); say_net(t); } return; }
		if (f.size() >= 1 && hex_number(f[0], a) && (a == 0x2000)) {
			m_platform = a; m_ch_flags = 0;
			if (f.size() >= 2) hex_number(f[1], m_ch_flags);
			m_configured = true;
			say_net("CH:P");
		} else say_net("CH:F");
		return;
	}
	if (verb == "WD") {
		if (!m_configured) { say_net("WD:F"); return; }
		if (args.empty()) {
			char t[24];
			if (m_wd_disabled) std::snprintf(t, sizeof(t), "WD:FFFFFFFF");
			else std::snprintf(t, sizeof(t), "WD:%08X", unsigned(std::max(0.0, m_wd_until - now_ms)));
			say_net(t);
			return;
		}
		if (!hex_number(args, a)) { say_net("WD:F"); return; }
		if (a == 0) { m_wd_disabled = true; say_net("WX:FFFFFFFF"); return; }
		m_wd_disabled = false;
		m_wd_until = now_ms + a;
		say_net("WD:P");
		return;
	}
	if (verb == "CN") {
		// cn.md / firmware/net.md: a table, one NN: row a node
		say_net("");
		say_net("Nodes Configuration:");
		say_net("    ID Health   = FFFF");
		say_net("  Packet Health = FFFF");
		say_net("Node  Name             Ver   SW DR Node Serial Number");
		for (size_t i = 0; i < m_machine.loop.size(); i++) {
			const io_board &n = m_machine.loop[i];
			char t[160];
			std::snprintf(t, sizeof(t), "NN:%02X %-17s%-6s%02X %02X 5650%04X%024X", unsigned(i), n.model.c_str(), n.firmware.c_str(),
				unsigned(n.switches), unsigned(n.drivers), unsigned(0x4d55 + i), 0u);
			say_net(t);
		}
		return;
	}
	if (verb == "NN") {
		uint32_t i = 0;
		if (!args.empty() && !hex_number(args, i)) { say_net("NN:F"); return; }
		char t[160];
		if (i < m_machine.loop.size()) {
			const io_board &n = m_machine.loop[i];
			std::snprintf(t, sizeof(t), "NN:%02X,%-16s,%s,%02X,%02X,00,00,00,00,00,00", unsigned(i), n.model.c_str(), n.firmware.c_str(),
				unsigned(n.drivers), unsigned(n.switches));
		} else std::snprintf(t, sizeof(t), "NN:%02X,!Node Not Found!,00.00,00,00,00,00,00,00,00,00", unsigned(i));
		say_net(t);
		return;
	}
	if (verb == "SA") {
		std::string r = "SA:0E,";   // a Neuron's 14 bytes (112 switches), each LSB first
		for (int byte = 0; byte < 14; byte++) {
			unsigned v = 0;
			for (int bit = 0; bit < 8; bit++) if (switch_closed(byte * 8 + bit)) v |= 1u << bit;
			r += hex2(v);
		}
		say_net(r);
		return;
	}
	// SL: and DL: take every switch and driver the Neuron keeps (104 and 64), not only the loop's: MPF 0.57.1 reads
	// back each of the 104 switches and 48 drivers at start and sets those that differ, and takes an F as a
	// readback (it fails parsing it). One past the loop has no line: it is kept, and never changes or drives
	if (verb == "SL") {
		if (f.size() == 1 && hex_number(f[0], a)) {
			if (int(a) >= MAX_SWITCHES) { say_net("SL:F"); return; }
			char t[32];
			std::snprintf(t, sizeof(t), "SL:%02X,%02X,%02X,%02X", a, unsigned(m_sw[a].mode), unsigned(m_sw[a].close_ms), unsigned(m_sw[a].open_ms));
			say_net(t);
			return;
		}
		uint32_t mode = 0, c = 0, o = 0;
		if (f.size() >= 2 && hex_number(f[0], a) && hex_number(f[1], mode) && int(a) < MAX_SWITCHES) {
			m_sw[a].mode = int(mode);
			// a switch set the game's way round stays so: its line now as the new mode reads it (no report:
			// the game reads SA: after its SL:s)
			if (m_sw[a].logical >= 0) m_sw[a].closed = (m_sw[a].logical != 0) != (m_sw[a].mode == 2);
			if (f.size() >= 3 && hex_number(f[2], c)) m_sw[a].close_ms = int(c);
			if (f.size() >= 4 && hex_number(f[3], o)) m_sw[a].open_ms = int(o);
			say_net("SL:P");
		} else say_net("SL:F");
		return;
	}
	if (verb == "DL") {
		if (f.size() == 1 && hex_number(f[0], a)) {
			// a rule read back (dl.md): driver, trigger, switch, mode and the five times
			if (int(a) >= MAX_DRIVERS) { say_net("DL:F"); return; }
			const driver &d = m_drv[a];
			char t[64];
			std::snprintf(t, sizeof(t), "DL:%02X,%02X,%02X,%02X,%02X,%02X,%02X,%02X,%02X", a, unsigned(d.trigger), unsigned(d.sw < 0 ? 0 : d.sw) & 0xff,
				unsigned(d.mode) & 0xff, unsigned(d.p[0]) & 0xff, unsigned(d.p[1]) & 0xff, unsigned(d.p[2]) & 0xff, unsigned(d.p[3]) & 0xff, unsigned(d.p[4]) & 0xff);
			say_net(t);
			return;
		}
		if (f.size() >= 4 && hex_number(f[0], a) && hex_number(f[1], b) && int(a) < MAX_DRIVERS) {
			// a new rule replaces the driver: whatever it was doing stops (tl.md)
			driver &d = m_drv[a];
			uint32_t sw = 0, mode = 0;
			hex_number(f[2], sw);
			hex_number(f[3], mode);
			const uint32_t pulses = d.pulses;
			d = driver();
			d.ruled = true; d.trigger = uint8_t(b); d.sw = int(sw); d.mode = mode; d.pulses = pulses;
			for (size_t k = 0; k < 5 && 4 + k < f.size(); k++) hex_number(f[4 + k], d.p[k]);
			if (mode == 0x20 || mode == 0x75 || mode == 0x56) d.off_sw = int(d.p[0]);
			say_net("DL:P");
			if (int(a) >= m_drivers) return;          // no driver there
			if (!(b & 0x01) || (b & 0x80)) return;   // disabled, or deaf to its switch
			if (b & 0x08) fire(int(a), now_ms, false);
			else if (d.sw < m_switches && switch_closed(d.sw) != ((b & 0x10) != 0)) fire(int(a), now_ms, true);
		} else say_net("DL:F");
		return;
	}
	if (verb == "TL") {
		if (f.size() >= 2 && hex_number(f[0], a) && hex_number(f[1], b) && int(a) < m_drivers) {
			driver &d = m_drv[a];
			uint32_t sw = 0;
			if (f.size() >= 3 && hex_number(f[2], sw)) d.sw = int(sw);
			// the control rewrites the rule's trigger bits (tl.md): 0 clears MANUAL (6) and DISABLE_SW (7), so a
			// rule set up deaf (trigger 81, as MPF and Barrels of Fun's games send) starts to follow its switch;
			// 2 sets DISABLE_SW and clears MANUAL; 3 sets both
			switch (b) {
			case 0: {
				const bool was_deaf = (d.trigger & 0x80) != 0;
				d.trigger = uint8_t(d.trigger & ~0xC0);
				d.control = 0;
				// a flipper's button already in when the game arms it: the hold rules take it as the board would
				const bool holds = d.mode == 0x18 || d.mode == 0x20 || d.mode == 0x56 || d.mode == 0x5D;
				if (was_deaf && d.ruled && (d.trigger & 0x01) && holds && d.sw >= 0 && d.sw < m_switches
					&& switch_closed(d.sw) != ((d.trigger & 0x10) != 0))
					fire(int(a), now_ms, true);
				break;
			}
			case 1: fire(int(a), now_ms, false); break;
			case 2: d.trigger = uint8_t((d.trigger | 0x80) & ~0x40); d.control = 2; d.held = false; d.from_ms = d.until_ms = 0; break;
			case 3: d.trigger = uint8_t(d.trigger | 0xC0); d.control = 3; d.pulses++; break;
			default: say_net("TL:F"); return;
			}
			say_net("TL:P");
		} else say_net("TL:F");
		return;
	}
	if (m_unknown++ < 40 && log) log("fast: NET line not modelled: \"" + line + "\"");
	say_net(verb + ":F");
}

// ---------------------------------------------------------------------------------------------------- EXP

void board::exp_write(const uint8_t *data, size_t size, double now_ms)
{
	m_exp_in.insert(m_exp_in.end(), data, data + size);
	size_t pos = 0;
	while (pos < m_exp_in.size()) {
		const uint8_t c = m_exp_in[pos];
		if (c == '\r' || c == '\n') {   // an empty line (the game sends six before each ID@)
			pos++;
			continue;
		}
		// a command: VV[@address]:args. RD/RL are binary after the colon: a count, then 4 or 5 bytes an LED
		size_t colon = pos;
		while (colon < m_exp_in.size() && m_exp_in[colon] != ':' && m_exp_in[colon] != '\r' && colon - pos < 12) colon++;
		if (colon >= m_exp_in.size()) break;   // not all here yet
		if (m_exp_in[colon] != ':') {          // no command: drop up to the end of the line
			size_t e = colon;
			while (e < m_exp_in.size() && m_exp_in[e] != '\r') e++;
			if (e >= m_exp_in.size()) break;
			if (m_unknown++ < 40 && log) log("fast: EXP bytes not a command: \"" + std::string(m_exp_in.begin() + long(pos), m_exp_in.begin() + long(e)) + "\"");
			pos = e + 1;
			continue;
		}
		std::string head(m_exp_in.begin() + long(pos), m_exp_in.begin() + long(colon));
		std::string verb = upper(head.substr(0, 2)), address;
		const size_t at = head.find('@');
		if (at != std::string::npos) address = head.substr(at + 1);
		if (verb == "RD" || verb == "RL") {
			const size_t stride = verb == "RD" ? 4 : 5;
			if (colon + 1 >= m_exp_in.size()) break;
			const size_t count = m_exp_in[colon + 1];
			const size_t end = colon + 2 + count * stride;
			if (end > m_exp_in.size()) break;
			m_exp_verbs[verb]++;
			const int bi = exp_index(address.empty() ? m_active_exp : address);
			if (bi >= 0) {
				exp_state &e = m_exp[size_t(bi)];
				for (size_t k = 0; k < count; k++) {
					const uint8_t *p = &m_exp_in[colon + 2 + k * stride];
					if (p[0] < e.led.size()) e.led[p[0]] = (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
				}
			}
			pos = end;
			continue;
		}
		size_t e = colon + 1;
		while (e < m_exp_in.size() && m_exp_in[e] != '\r') e++;
		if (e >= m_exp_in.size()) break;
		exp_command(verb, address, std::string(m_exp_in.begin() + long(colon + 1), m_exp_in.begin() + long(e)), now_ms);
		pos = e + 1;
	}
	m_exp_in.erase(m_exp_in.begin(), m_exp_in.begin() + long(pos));
}

void board::exp_command(const std::string &verb, const std::string &address, const std::string &args, double)
{
	m_exp_verbs[verb]++;
	const std::string target = address.empty() ? m_active_exp : address;
	const int bi = exp_index(target);
	uint32_t a = 0, b = 0;
	if (verb == "ID") {
		// exp/id.md: a board that is there answers; one that is not says nothing (the game times out on it)
		if (bi >= 0) say_exp("ID:EXP " + m_exp[size_t(bi)].info.model + "  " + m_exp[size_t(bi)].info.firmware);
		return;
	}
	if (verb == "EA") { m_active_exp = args; return; }
	if (bi < 0) return;
	exp_state &e = m_exp[size_t(bi)];
	if (verb == "RA") { if (hex_number(args, b)) std::fill(e.led.begin(), e.led.end(), b & 0xffffff); return; }
	if (verb == "RS") {
		for (const std::string &item : fields(args))
			if (item.size() == 8 && hex_number(item.substr(0, 2), a) && hex_number(item.substr(2), b) && a < e.led.size()) e.led[a] = b;
		return;
	}
	if (verb == "RF") { if (hex_number(args, b)) e.fade_ms = b; return; }
	if (verb == "EM") return;   // motor setup: type, time, pulse widths (em.md); positions come with MP:
	if (verb == "MP") {
		const std::vector<std::string> f = fields(args);
		if (f.size() >= 2 && hex_number(f[0], a) && hex_number(f[1], b) && a < e.motor.size()) e.motor[a] = int(b & 0xff);
		return;
	}
	if (m_unknown++ < 40 && log) log("fast: EXP command not modelled: \"" + verb + "@" + target + ":" + args + "\"");
}

// ---------------------------------------------------------------------------------------------------- RGB (legacy)

void board::rgb_write(const uint8_t *data, size_t size, double)
{
	if (!has_rgb()) return;
	for (size_t i = 0; i < size; i++) {
		const char c = char(data[i]);
		if (c == '\r') { rgb_line(m_rgb_line); m_rgb_line.clear(); }
		else if (c != '\n') m_rgb_line += c;
	}
}

void board::rgb_line(const std::string &line)
{
	const size_t colon = line.find(':');
	if (line.empty() || colon == std::string::npos) { say_rgb("XX:F"); return; }
	const std::string verb = upper(line.substr(0, colon));
	const std::string args = line.substr(colon + 1);
	m_rgb_verbs[verb]++;
	uint32_t a = 0, b = 0;
	if (verb == "ID") { say_rgb("ID:RGB " + m_machine.rgb.model + " " + m_machine.rgb.firmware); return; }
	// RS:/RA: are not answered: MPF 0.57.1 writes them without waiting, and drops an RX:P if one comes
	if (verb == "RS") {
		for (const std::string &item : fields(args))
			if (item.size() == 8 && hex_number(item.substr(0, 2), a) && hex_number(item.substr(2), b) && a < m_rgb_led.size()) m_rgb_led[a] = b;
		return;
	}
	if (verb == "RA") { if (hex_number(args, b)) std::fill(m_rgb_led.begin(), m_rgb_led.end(), b & 0xffffff); return; }
	if (verb == "RF") return;   // a fade time: the colours kept are those it fades to
	if (m_unknown++ < 40 && log) log("fast: RGB line not modelled: \"" + line + "\"");
}

// ---------------------------------------------------------------------------------------------------- SEG

void board::seg_write(const uint8_t *data, size_t size, double)
{
	if (!has_seg()) return;
	for (size_t i = 0; i < size; i++) {
		const char c = char(data[i]);
		if (c == '\r') { seg_line(m_seg_line); m_seg_line.clear(); }
		else if (c != '\n') m_seg_line += c;
	}
}

void board::seg_line(const std::string &line)
{
	if (line.empty()) return;
	const size_t colon = line.find(':');
	if (colon == std::string::npos) { if (m_unknown++ < 40 && log) log("fast: SEG bytes not a command: \"" + line + "\""); return; }
	const std::string verb = upper(line.substr(0, colon));
	const std::string args = line.substr(colon + 1);
	m_seg_verbs[verb]++;
	if (verb == "ID") { say_seg("ID:SEG " + m_machine.seg.model + " " + m_machine.seg.firmware); return; }
	if (verb == "PA" || verb == "PC") {
		// <id>,<rest>: the display whose first digit is id
		const size_t comma = args.find(',');
		uint32_t id = 0;
		int display = -1;
		if (comma != std::string::npos && hex_number(args.substr(0, comma), id))
			for (int d = 0; d < seg_displays(); d++)
				if (uint32_t(d * 7) == id) { display = d; break; }
		if (display < 0) { if (m_unknown++ < 40 && log) log("fast: SEG display not on this board: \"" + line + "\""); return; }
		std::vector<seg_digit> &digits = m_seg[size_t(display)];
		const std::string rest = args.substr(comma + 1);
		if (verb == "PA") {
			// the text a character a digit, from the left; a '.' or ',' lights the point of the character before it
			// (only after a character: as the first, it is one). The text is the whole display: digits past it blank
			std::vector<seg_digit> out;
			for (char c : rest) {
				if ((c == '.' || c == ',') && !out.empty() && !out.back().dot && !out.back().comma) {
					if (c == '.') out.back().dot = true; else out.back().comma = true;
					continue;
				}
				seg_digit g;
				g.c = c;
				out.push_back(g);
			}
			for (size_t k = 0; k < digits.size(); k++) {
				const uint32_t colour = digits[k].colour;
				digits[k] = k < out.size() ? out[k] : seg_digit();
				digits[k].colour = colour;
			}
		} else {
			// a colour a digit, from the left (MPF writes seven and a trailing comma); a display's last colour fills
			// any digits past them
			const std::vector<std::string> c = fields(rest);
			uint32_t v = 0, last = 0;
			size_t k = 0;
			for (const std::string &item : c) {
				if (item.empty()) continue;
				if (!hex_number(item, v)) break;
				last = v & 0xffffff;
				if (k < digits.size()) digits[k++].colour = last;
			}
			for (; k < digits.size() && last; k++) digits[k].colour = last;
		}
		m_seg_changes++;
		return;
	}
	if (m_unknown++ < 40 && log) log("fast: SEG line not modelled: \"" + line + "\"");
}

std::string board::summary() const
{
	std::string s = "NET";
	for (const auto &v : m_net_verbs) s += " " + v.first + "=" + std::to_string(v.second);
	s += " | EXP";
	for (const auto &v : m_exp_verbs) s += " " + v.first + "=" + std::to_string(v.second);
	if (has_rgb()) { s += " | RGB"; for (const auto &v : m_rgb_verbs) s += " " + v.first + "=" + std::to_string(v.second); }
	if (has_seg()) { s += " | SEG"; for (const auto &v : m_seg_verbs) s += " " + v.first + "=" + std::to_string(v.second); }
	s += " | not modelled " + std::to_string(m_unknown);
	return s;
}

} // namespace fast
