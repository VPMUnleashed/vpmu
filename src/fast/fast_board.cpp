// license:BSD-3-Clause

// PinMAME FAST subsystem - a FAST Neuron controller and the boards on it (see fast_board.h).

#include "fast_board.h"

#include <algorithm>
#include <cctype>
#include <cmath>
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

machine dune_machine()
{
	machine m;
	m.firmware = "2.26";
	// the games' node_boards order: the cabinet board first, then "3208-A", "1616-", "3208-B" (the game tells the
	// two 3208s apart by their place in the loop)
	m.loop = {
		{ "FP-I/O-0024-1", 24, 8, "01.10" },
		{ "FP-I/O-3208-3", 32, 8, "01.10" },
		{ "FP-I/O-1616-2", 16, 16, "01.10" },
		{ "FP-I/O-3208-3", 32, 8, "01.10" },
	};
	m.exp = {
		{ "48", "FP-EXP-2000", "0.44", 128, 0 },
		{ "b4", "FP-EXP-0071", "0.44", 128, 8 },
		{ "84", "FP-EXP-0071", "0.44", 128, 8 },
		{ "841", "", "", 128, 0 },
		{ "86", "FP-EXP-0071", "0.44", 128, 8 },
		{ "861", "", "", 128, 0 },
	};
	m.mech.id = "Shai-Crab,Barrel_of_Interactive_Control_Systems_(BICS),WORM_WRANGLER,v1.1.0";
	m.mech.steppers = { { "WORM", { 5, 0, 3.5, 87 } }, { "MOUTH", { -5, 0, 42.5, 125 } } };
	m.mech.switches = { { 0, 49, true }, { 1, 50, true }, { 2, 51, true }, { 3, 52, true } };
	return m;
}

machine winchester_machine()
{
	machine m;
	m.firmware = "2.26";
	m.loop = {
		{ "FP-I/O-0024-1", 24, 8, "01.10" },
		{ "FP-I/O-3208-3", 32, 8, "01.10" },
		{ "FP-I/O-3208-3", 32, 8, "01.10" },
		{ "FP-I/O-0804-1", 8, 4, "01.10" },
	};
	m.exp = {
		{ "48", "FP-EXP-2000", "0.44", 128, 0 },
		{ "b4", "FP-EXP-0081", "0.44", 128, 8 },
		{ "84", "FP-EXP-0081", "0.48", 128, 8 },
		{ "841", "", "", 128, 0 },
		{ "86", "FP-EXP-0081", "0.44", 128, 8 },
		{ "861", "", "", 128, 0 },
	};
	// the game's ID: check wants its own type in the answer and firmware 0.7.1 or later
	m.mech.id = "Ghost-Crab,Barrel_of_Interactive_Control_Systems_(BICS),HAUNT_HANDLER,v0.7.1";
	m.mech.steppers = { { "HALL", { 0, 0, 0, 0 } } };   // a turntable: it is sent degrees only
	// its switch 6 is wired to one the game has no use for (its placebo, 19), which it asks as its watchdog
	m.mech.switches = { { 0, 98, true }, { 1, 97, true }, { 2, 99, true }, { 3, 100, false }, { 4, 101, true }, { 5, 102, true },
		{ 7, 96, true } };
	// the board can answer before the game has its power state from NET; it then waits for the board to say the
	// power is on before it homes the turntable
	m.mech.after_id = "ERROR:HIGHPOWER ON";
	m.mech.after_id_ms = 1500;
	return m;
}

machine predator_machine()
{
	machine m;
	m.firmware = "2.26";
	m.loop = {
		{ "FP-I/O-0024-1", 24, 8, "01.10" },
		{ "FP-I/O-3208-3", 32, 8, "01.10" },
		{ "FP-I/O-1616-2", 16, 16, "01.10" },
		{ "FP-I/O-3208-3", 32, 8, "01.10" },
	};
	m.exp = {
		{ "48", "FP-EXP-2000", "0.48", 128, 0 },
		{ "b4", "FP-EXP-0071", "0.48", 128, 4 },
		{ "d0", "FP-EXP-0051", "0.48", 128, 2 },
		{ "30", "FP-EXP-1313", "0.48", 0, 1 },
	};
	// the program's own mach_opto_mask
	m.optos = { 24, 25, 26, 27, 28, 29, 30, 41, 42, 48, 49, 52, 53, 65, 66, 73, 80, 81, 83, 84, 85, 86, 87, 88, 89, 90, 91, 96, 97, 98 };
	m.exp_confirms = true;
	// the figure: pulses of drivers 32-36 (up, down, right, centre, left), 37 its option; its optos 87, 83, 85, 86, 84.
	// The game's test gives it two seconds to get there; it asks for the next move a third of a second after a stop
	positioner figure;
	figure.places = { { 33, 83 }, { 32, 87 }, { 34, 85 }, { 35, 86 }, { 36, 84 } };
	figure.option = 37;
	figure.busy_sw = 80;
	m.positioners.push_back(figure);
	return m;
}

bool machine_named(const std::string &name, machine &out)
{
	if (name == "labyrinth") out = labyrinth_machine();
	else if (name == "fathom") out = fathom_machine();
	else if (name == "dune") out = dune_machine();
	else if (name == "winchester") out = winchester_machine();
	else if (name == "predator") out = predator_machine();
	else return false;
	return true;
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
		s.run.resize(s.motor.size());
		m_exp.push_back(s);
	}
	if (has_rgb()) m_rgb_led.assign(size_t(std::max(m.rgb.leds, 0)), 0);
	m_mech_steppers = m.mech.steppers;
	m_mech_pos.assign(m_mech_steppers.size(), 0.0);
	for (const mech_switch &w : m.mech.switches) m_mech_closed.push_back(w.opto ? 1 : 0);   // at rest: a lit beam, an open leaf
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
	for (int id : m_machine.optos) {      // but for these: closed is a lit beam
		if (id < 0 || id >= m_switches) continue;
		sw_state &s = m_sw[id];
		s.mode = 2;
		if (s.logical < 0) s.logical = 0;
		s.closed = s.logical == 0;
	}
	for (driver &d : m_drv) d = driver();
	for (exp_state &e : m_exp) {
		std::fill(e.led.begin(), e.led.end(), 0u);
		std::fill(e.motor.begin(), e.motor.end(), -1);
		std::fill(e.run.begin(), e.run.end(), exp_state::running());
		e.group.clear();
		e.fade_ms = 0;
	}
	m_net_line.clear(); m_net_out.clear(); m_exp_out.clear(); m_exp_in.clear();
	m_rgb_line.clear(); m_rgb_out.clear(); m_seg_line.clear(); m_seg_out.clear();
	std::fill(m_rgb_led.begin(), m_rgb_led.end(), 0u);
	for (std::vector<seg_digit> &d : m_seg) std::fill(d.begin(), d.end(), seg_digit());
	m_mech_line.clear(); m_mech_out.clear(); m_mech_outs.clear();
	for (size_t i = 0; i < m_mech_steppers.size(); i++) m_mech_pos[i] = m_mech_steppers[i].place[0];
	m_mech_after_at = -1; m_mech_after_done = false;
	m_configured = false; m_platform = 0; m_ch_flags = 0;
	m_wd_disabled = true; m_wd_until = 0;
	m_active_exp.clear();
	m_pos.assign(m_machine.positioners.size(), pos_state());
}

int board::exp_index(const std::string &address) const
{
	const std::string a = upper(address);
	for (size_t i = 0; i < m_exp.size(); i++)
		if (upper(m_exp[i].info.address) == a) return int(i);
	// breakout 0 is the board itself (ra.md: "breakout 0 (address 880)")
	if (a.size() == 3 && a[2] == '0') return exp_index(a.substr(0, 2));
	return -1;
}

// an LED, or every LED of a group (lm.md: LM:'s groups have the indexes from 80 on)
void board::exp_state::set_led(unsigned index, uint32_t rgb)
{
	if (index < led.size()) { led[index] = rgb; return; }
	const auto g = group.find(index);
	if (g == group.end()) return;
	for (unsigned k : g->second) if (k < led.size()) led[k] = rgb;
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

int board::motor_run(int b, int index, double now_ms) const
{
	if (b < 0 || b >= int(m_exp.size()) || index < 0 || index >= int(m_exp[size_t(b)].run.size())) return 0;
	const exp_state::running &r = m_exp[size_t(b)].run[size_t(index)];
	return now_ms < r.until_ms ? r.way : 0;
}

std::string board::net_take() { std::string s; s.swap(m_net_out); return s; }
std::string board::exp_take() { std::string s; s.swap(m_exp_out); return s; }
std::string board::rgb_take() { std::string s; s.swap(m_rgb_out); return s; }
std::string board::seg_take() { std::string s; s.swap(m_seg_out); return s; }

std::string board::mech_take(double now_ms)
{
	if (m_mech_after_at >= 0 && now_ms >= m_mech_after_at) {
		m_mech_after_at = -1;
		say_mech(m_machine.mech.after_id);
	}
	std::string s;
	s.swap(m_mech_out);
	return s;
}

bool board::watchdog_running(double now_ms) const { return m_configured && !m_wd_disabled && now_ms < m_wd_until; }

// ---------------------------------------------------------------------------------------------------- switches

void board::report(int id)
{
	// -L:/L: only with CH:'s verbose bit and a switch mode that reports (sl.md: 0 = muted)
	if (!(m_ch_flags & 1) || m_sw[id].mode == 0) return;
	say_net(std::string(active(id) ? "-L:" : "/L:") + hex2(unsigned(id)));
}

int board::mech_switch_index(int id) const
{
	for (size_t i = 0; i < m_machine.mech.switches.size(); i++)
		if (m_machine.mech.switches[i].id == id) return int(i);
	return -1;
}

void board::set_switch(int id, bool closed, double now_ms)
{
	const int m = mech_switch_index(id);
	if (m >= 0) { mech_change(size_t(m), closed, now_ms); return; }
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
			else if (d.held || d.mode == 0x5E) { d.held = false; d.until_ms = std::min(d.until_ms, now_ms); }
		}
		// the switch that ends it: trigger bit 5 inverts it (dl.md)
		if (d.off_sw == id && closed != (d.mode != 0x56 && (d.trigger & 0x20) != 0)) { d.held = false; d.until_ms = std::min(d.until_ms, now_ms); }
	}
}

bool board::switch_closed(int id) const
{
	const int m = mech_switch_index(id);
	return m >= 0 ? m_mech_closed[size_t(m)] != 0 : loop_closed(id);
}

bool board::switch_active(int id) const
{
	const int m = mech_switch_index(id);
	if (m >= 0) return (m_mech_closed[size_t(m)] != 0) != m_machine.mech.switches[size_t(m)].opto;
	return id >= 0 && id < m_switches && active(id);
}

void board::set_active(int id, bool active_now, double now_ms)
{
	const int m = mech_switch_index(id);
	if (m >= 0) { mech_change(size_t(m), active_now != m_machine.mech.switches[size_t(m)].opto, now_ms); return; }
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
		// Pinball Brothers' flippers, beside a 5D hold winding: the EOS switch, two powers, the longest the power
		// winding waits for the EOS (ms), the rest before the next flip. The button's release ends it too
		case 0x5E: ms = d.p[3] ? d.p[3] : kBareTapMs; break;
		case 0x30: delay_ms = double(d.p[0]) * 10; ms = d.p[1] + d.p[2]; break; // delayed pulse
		case 0x70: ms = d.p[0] + double(d.p[2]) * 100; break;              // long pulse
		case 0x75: ms = d.p[1] + double(d.p[2]) * 100; break;              // pulse with cancel
		default: ms = d.p[0] ? d.p[0] : kBareTapMs; break;
		}
	d.from_ms = now_ms + delay_ms;
	d.until_ms = d.from_ms + ms;
	d.held = hold;
	d.pulses++;
	if (!m_pos.empty()) position_command(n, now_ms);
}

// a pulse to a mechanism with a controller of its own: go there, or stop
void board::position_command(int n, double now_ms)
{
	for (size_t i = 0; i < m_pos.size(); i++) {
		const positioner &p = m_machine.positioners[i];
		pos_state &s = m_pos[i];
		if (n == p.option) { s.option_ms = now_ms; s.to = -1; if (p.busy_sw >= 0) set_active(p.busy_sw, false, now_ms); continue; }
		for (size_t k = 0; k < p.places.size(); k++) {
			if (p.places[k].driver != n || s.to == int(k) || (s.at == int(k) && s.to < 0)) continue;
			if (s.at >= 0) set_active(p.places[size_t(s.at)].sw, false, now_ms);
			s.at = -1;
			s.to = int(k);
			s.due_ms = now_ms + (now_ms - s.option_ms < 200 ? p.slow_ms : p.move_ms);
			if (p.busy_sw >= 0) set_active(p.busy_sw, true, now_ms);
		}
	}
}

int board::own_switch(int i) const
{
	for (const positioner &p : m_machine.positioners) {
		if (i < int(p.places.size())) return i < 0 ? -1 : p.places[size_t(i)].sw;
		i -= int(p.places.size());
		if (p.busy_sw >= 0 && i-- == 0) return p.busy_sw;
	}
	return -1;
}

void board::tick(double now_ms)
{
	for (size_t i = 0; i < m_pos.size(); i++) {
		const positioner &p = m_machine.positioners[i];
		pos_state &s = m_pos[i];
		if (s.to >= 0 && now_ms >= s.due_ms) {
			s.at = s.to;
			s.to = -1;
			s.told = false;
			if (p.busy_sw >= 0) set_active(p.busy_sw, false, now_ms);
		}
		if (s.at >= 0 && !s.told) { s.told = true; set_active(p.places[size_t(s.at)].sw, true, now_ms); }
	}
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
			for (int bit = 0; bit < 8; bit++) if (loop_closed(byte * 8 + bit)) v |= 1u << bit;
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
		if (f.size() >= 2 && f.size() < 4 && hex_number(f[0], a) && hex_number(f[1], b) && int(a) < MAX_DRIVERS) {
			// a short line changes only what it has (dl.md: "DL:01,81"); the driver stops as with a whole rule
			driver &d = m_drv[a];
			uint32_t sw = 0;
			d.trigger = uint8_t(b);
			if (f.size() >= 3 && hex_number(f[2], sw)) d.sw = int(sw);
			d.control = 0; d.held = false; d.from_ms = d.until_ms = 0;
			say_net("DL:P");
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
			if (mode == 0x20 || mode == 0x75 || mode == 0x56 || mode == 0x5E) d.off_sw = int(d.p[0]);
			say_net("DL:P");
			if (int(a) >= m_drivers) return;          // no driver there
			if ((b & 0xC1) == 0xC1) { d.control = 3; d.pulses++; return; }   // held on by hand
			if (!(b & 0x01) || (b & 0x80)) return;   // disabled, or deaf to its switch
			if (b & 0x08) fire(int(a), now_ms, false);
			else if (d.sw < m_switches && loop_closed(d.sw) != ((b & 0x10) != 0)) fire(int(a), now_ms, true);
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
					&& loop_closed(d.sw) != ((d.trigger & 0x10) != 0))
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
					e.set_led(p[0], (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]);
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

void board::exp_command(const std::string &verb, const std::string &address, const std::string &args, double now_ms)
{
	m_exp_verbs[verb]++;
	const std::string target = address.empty() ? m_active_exp : address;
	const int bi = exp_index(target);
	uint32_t a = 0, b = 0;
	if (verb == "ID") {
		// exp/id.md: a board that is there answers; one that is not says nothing (the game times out on it)
		if (bi >= 0 && !m_exp[size_t(bi)].info.model.empty()) say_exp("ID:EXP " + m_exp[size_t(bi)].info.model + "  " + m_exp[size_t(bi)].info.firmware);
		return;
	}
	if (verb == "EA") { m_active_exp = args; return; }
	if (bi < 0) return;
	exp_state &e = m_exp[size_t(bi)];
	if (verb == "RA") { if (hex_number(args, b)) std::fill(e.led.begin(), e.led.end(), b & 0xffffff); return; }
	if (verb == "RS") {
		for (const std::string &item : fields(args))
			if (item.size() == 8 && hex_number(item.substr(0, 2), a) && hex_number(item.substr(2), b)) e.set_led(a, b);
		return;
	}
	if (verb == "LM") {
		// a group of LEDs (lm.md): its index, then its LEDs. The games write the index as the LED commands do, 80 on
		std::vector<unsigned> leds;
		const std::vector<std::string> f = fields(args);
		if (f.empty() || !hex_number(f[0], a)) return;
		for (size_t k = 1; k < f.size(); k++) if (hex_number(f[k], b)) leds.push_back(b);
		e.group[a | 0x80] = leds;
		return;
	}
	if (verb == "ER") {   // an LED port's kind of LED, first index and count (er.md); every index is kept whatever they are
		say_exp("ER:P");
		return;
	}
	if (verb == "RF") { if (hex_number(args, b)) e.fade_ms = b; return; }
	if (verb == "BR" && m_machine.exp_confirms) {   // the board and all on it as at power-on
		std::fill(e.led.begin(), e.led.end(), 0u);
		std::fill(e.motor.begin(), e.motor.end(), -1);
		std::fill(e.run.begin(), e.run.end(), exp_state::running());
		e.group.clear();
		e.fade_ms = 0;
		say_exp("BR:P");
		return;
	}
	if (verb == "EM") { if (m_machine.exp_confirms) say_exp("EM:P"); return; }   // motor setup: type, time, pulse widths (em.md); positions come with MP:
	if (verb == "MF" || verb == "MR" || verb == "MC" || verb == "MB") {   // run so many ms, coast, brake
		const std::vector<std::string> f = fields(args);
		if (!f.empty() && hex_number(f[0], a) && a < e.run.size()) {
			const bool runs = verb == "MF" || verb == "MR";
			e.run[a].way = !runs ? 0 : verb == "MF" ? 1 : -1;
			e.run[a].until_ms = runs && f.size() >= 2 && hex_number(f[1], b) ? now_ms + b : 0;
		}
		if (verb == "MF" && m_machine.exp_confirms) say_exp("MF:P");
		return;
	}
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

// ---------------------------------------------------------------------------------------------------- the mech board

void board::mech_write(const uint8_t *data, size_t size, double now_ms)
{
	if (!has_mech()) return;
	for (size_t i = 0; i < size; i++) {
		const char c = char(data[i]);
		if (c == '\r') { mech_line(m_mech_line, now_ms); m_mech_line.clear(); }
		else if (c != '\n' && c != '\0') m_mech_line += c;
	}
}

namespace {

// a coil, magnet or flasher's id: "3" -> 3, "B" -> 1; -1 for neither
int mech_id(const std::string &s)
{
	if (s.empty()) return -1;
	const unsigned char c = static_cast<unsigned char>(s[0]);
	if (std::isdigit(c)) return std::atoi(s.c_str());
	return s.size() == 1 && std::isalpha(c) ? std::toupper(c) - 'A' : -1;
}

// what follows the first space: "COIL 3,250" -> "3", "250"
std::vector<std::string> operands(const std::string &s)
{
	size_t a = s.find(' ');
	if (a == std::string::npos) return {};
	while (a < s.size() && s[a] == ' ') a++;
	return a < s.size() ? fields(s.substr(a)) : std::vector<std::string>();
}

// a stepper's named place, its index in mech_stepper::place; -1 for none of them
int mech_place_index(const std::string &s)
{
	static const char *const names[] = { "HOME", "DOWN", "FLUSH", "UP" };
	for (int i = 0; i < 4; i++) if (upper(s) == names[i]) return i;
	return -1;
}

bool number(const std::string &s, double &v)
{
	if (s.empty()) return false;
	char *end = nullptr;
	v = std::strtod(s.c_str(), &end);
	return end && *end == '\0';
}

} // namespace

void board::mech_line(const std::string &raw, double now_ms)
{
	std::string line = raw;
	while (!line.empty() && line.back() == ' ') line.pop_back();
	if (line.empty()) return;
	const size_t colon = line.find(':');
	const std::string verb = upper(line.substr(0, colon));
	const std::string rest = colon == std::string::npos ? std::string() : line.substr(colon + 1);
	const std::string what = upper(rest.substr(0, rest.find_first_of(" ,?:")));
	m_mech_verbs[verb + (what.empty() ? "" : ":" + what)]++;
	const auto stepper = [&](const std::string &name) {
		for (size_t i = 0; i < m_mech_steppers.size(); i++)
			if (upper(m_mech_steppers[i].name) == upper(name)) return int(i);
		return -1;
	};
	const auto where = [](double v) { char s[32]; std::snprintf(s, sizeof(s), "%.2f", v); return std::string(s); };
	if (verb == "ID") {
		say_mech("ID:" + m_machine.mech.id);
		if (!m_machine.mech.after_id.empty() && !m_mech_after_done) {
			m_mech_after_done = true;
			m_mech_after_at = now_ms + m_machine.mech.after_id_ms;
		}
		return;
	}
	if (verb == "HOME") {
		if (what == "EDGES") { say_mech("HOME:EDGES ACK"); return; }
		if (what == "BALLSEARCH") { say_mech("HOME:BALLSEARCH ACK"); return; }
		// HOME:STEPPER, HOME:STEPPER?, HOME:STEPPER ALL, HOME:STEPPER:FAST, HOME:FAST <m>
		const size_t sp = rest.find(' ');
		const int one = what == "FAST" && sp != std::string::npos ? stepper(rest.substr(sp + 1)) : -1;
		if (rest.find('?') == std::string::npos)
			for (int i = 0; i < mech_steppers(); i++)
				if (one < 0 || i == one) m_mech_pos[size_t(i)] = m_mech_steppers[size_t(i)].place[0];
		// each game looks for its own words back: Dune "HOME:STEPPER ALL,ACK" and "HOME:FAST <m>,ACK" (which take it on to
		// the next step of its start), Winchester "HOME:STEPPER:FAST ACK"
		if (upper(rest) == "STEPPER ALL" || what == "FAST") say_mech("HOME:" + rest + ",ACK");
		else if (upper(rest) == "STEPPER:FAST") say_mech("HOME:STEPPER:FAST ACK");
		else say_mech("HOME:STEPPER ACK");
		return;
	}
	if (verb == "MOVE") {
		// MOVE:STEPPER <m|ALL>,<to>[,...]: where it goes is a number or a place (UP, DOWN, FLUSH)
		// (ALL,<place>: all of them there; ALL,<first's>,<second's>[,...]: each its own; a board of one stepper is sent
		// just <to>)
		if (what == "STEPPER") {
			const size_t sp = rest.find(' ');
			const std::vector<std::string> f = fields(sp == std::string::npos ? std::string() : rest.substr(sp + 1));
			const auto put = [&](int i, const std::string &to) {
				double v = 0;
				if (number(to, v)) m_mech_pos[size_t(i)] = v;
				else if (mech_place_index(to) >= 0) m_mech_pos[size_t(i)] = m_mech_steppers[size_t(i)].place[mech_place_index(to)];
			};
			if (!f.empty()) {
				const int one = stepper(f[0]);
				if (upper(f[0]) == "ALL") {
					const bool all = f.size() >= 2 && mech_place_index(f[1]) >= 0 && (f.size() == 2 || (f.size() == 3 && mech_place_index(f[2]) < 0));
					for (int i = 0; i < mech_steppers() && size_t(i) + 1 < f.size(); i++) put(i, f[all ? 1 : size_t(i) + 1]);
				}
				else if (one >= 0) { if (f.size() >= 2) put(one, f[1]); }
				else if (mech_steppers() == 1) put(0, f[0]);
			}
		}
		say_mech(line + ",ACK");
		return;
	}
	if (verb == "POSITION") {
		// POSITION:STEPPER? <m>: "POSITION:STEPPER <m>,<where>"
		std::string head = line.substr(0, line.find('?'));
		std::string name = line.find('?') == std::string::npos ? std::string() : line.substr(line.find('?') + 1);
		while (!name.empty() && name.front() == ' ') name.erase(0, 1);
		const int i = stepper(name);
		say_mech(head + " " + name + "," + where(i >= 0 ? m_mech_pos[size_t(i)] : 0.0));
		return;
	}
	const char kind = what == "COIL" ? 'C' : what == "MAGNET" ? 'M' : what == "FLASHER" ? 'F' : 0;
	const std::vector<std::string> ops = operands(rest);
	const int id = ops.empty() ? -1 : mech_id(ops[0]);
	double ms = 0;
	if (verb == "FIRE") {
		if (kind && id >= 0) mech_fire(m_mech_outs[{ kind, id }], now_ms, ops.size() > 1 && number(ops[1], ms) && ms > 0 ? ms : 0);
		say_mech(line + ",ACK");
		return;
	}
	if (verb == "STOP") {
		const auto it = m_mech_outs.find({ kind, id });
		if (it != m_mech_outs.end()) it->second.until_ms = 0;
		return;
	}
	if (verb == "ARM") {
		// ARM:COIL <id>,<switch>,R|F,<delay ms>,<times>: the board fires it itself, so many times (0: disarmed)
		if (kind && id >= 0 && ops.size() >= 5) {
			mech_out &o = m_mech_outs[{ kind, id }];
			o.arm_switch = std::atoi(ops[1].c_str());
			o.arm_rise = upper(ops[2]) != "F";
			o.arm_delay_ms = number(ops[3], ms) && ms > 0 ? ms : 0;
			o.arm_times = std::atoi(ops[4].c_str());
		}
		return;
	}
	if (verb == "SET") {
		if (what == "OFFSETS" && rest.find('?') != std::string::npos) {
			std::string name = rest.substr(rest.find('?') + 1);
			while (!name.empty() && name.front() == ' ') name.erase(0, 1);
			const int i = stepper(name);
			std::string said = "SET:OFFSETS " + name;
			for (int k = 0; k < 4; k++) said += "," + where(i >= 0 ? m_mech_steppers[size_t(i)].place[k] : 0.0);
			say_mech(said);
			return;
		}
		if (what == "OFFSET") {
			const int i = ops.empty() ? -1 : stepper(ops[0]), k = ops.size() < 2 ? -1 : mech_place_index(ops[1]);
			if (i >= 0 && k >= 0) m_mech_steppers[size_t(i)].place[k] = m_mech_pos[size_t(i)];
			say_mech(line + " ACK");
			return;
		}
		if (what == "DEFAULTS")
			for (size_t i = 0; i < m_mech_steppers.size(); i++)
				if (ops.empty() || upper(ops[0]) == "ALL" || stepper(ops[0]) == int(i)) m_mech_steppers[i] = m_machine.mech.steppers[i];
		if (what == "SWITCH" && rest.find('?') != std::string::npos) { say_mech(line + ",0"); return; }
		if ((kind == 'C' || kind == 'M') && id >= 0 && ops.size() == 4 && upper(ops[2]) == "TIME" && number(ops[3], ms) && ms >= 0 && ms < 60000) {
			// SET:COIL <id>,FIRE|HOLD,TIME,<ms>: how long FIRE: has it on, then holds it (DUTY: its power, not kept)
			mech_out &o = m_mech_outs[{ kind, id }];
			if (upper(ops[1]) == "FIRE") o.fire_ms = ms;
			else if (upper(ops[1]) == "HOLD") o.hold_ms = ms;
		}
		if (kind == 'F' && id >= 0 && ops.size() >= 4) {
			// SET:FLASHER <id>,<ms>,<Hz>,<duty %>
			mech_out &o = m_mech_outs[{ kind, id }];
			if (number(ops[1], ms) && ms >= 0 && ms < 60000) o.fire_ms = ms;
			if (number(ops[2], ms) && ms >= 0) o.hz = ms;
			if (number(ops[3], ms)) o.duty = std::min(std::max(ms / 100.0, 0.0), 1.0);
		}
		return;   // SET:FLASHER, SWITCH, PROFILE, DEFAULTS, DEMO: kept quiet, as the board is
	}
	if (verb == "SYS" || verb == "FLASH?" || verb == "FLASH" || verb == "RESET?" || verb == "RESET") return;
	if (m_unknown++ < 40 && log) log("fast: mech board line not modelled: \"" + line + "\"");
}

void board::mech_fire(mech_out &o, double now_ms, double delay_ms)
{
	const double ms = o.fire_ms + o.hold_ms;
	o.from_ms = now_ms + delay_ms;
	o.until_ms = o.from_ms + (ms > 0 ? ms : kBareTapMs);
	o.fires++;
}

// one of the mech board's own switches: its line, what the board says of it, and what it fires by itself (ARM:)
void board::mech_change(size_t i, bool closed, double now_ms)
{
	if ((m_mech_closed[i] != 0) == closed) return;
	m_mech_closed[i] = closed ? 1 : 0;
	const int n = m_machine.mech.switches[i].number;
	say_mech((closed ? "-L:" : "/L:") + std::to_string(n));
	for (auto &e : m_mech_outs) {
		mech_out &o = e.second;
		if (o.arm_switch != n || !o.arm_times || o.arm_rise == closed) continue;
		if (o.arm_times > 0) o.arm_times--;
		mech_fire(o, now_ms, o.arm_delay_ms);
	}
}

double board::mech_position(int i) const { return i >= 0 && i < mech_steppers() ? m_mech_pos[size_t(i)] : 0; }

bool board::mech_on(char kind, int id, double now_ms) const
{
	const auto it = m_mech_outs.find({ kind, id });
	if (it == m_mech_outs.end()) return false;
	const mech_out &o = it->second;
	if (now_ms < o.from_ms || now_ms >= o.until_ms) return false;
	if (o.hz <= 0 || o.duty >= 1) return true;
	const double period = 1000.0 / o.hz;   // a flasher blinks, lit first
	return std::fmod(now_ms - o.from_ms, period) < period * o.duty;
}

uint32_t board::mech_take_fires(char kind, int id)
{
	const auto it = m_mech_outs.find({ kind, id });
	if (it == m_mech_outs.end()) return 0;
	const uint32_t n = it->second.fires;
	it->second.fires = 0;
	return n;
}

std::string board::summary() const
{
	std::string s = "NET";
	for (const auto &v : m_net_verbs) s += " " + v.first + "=" + std::to_string(v.second);
	s += " | EXP";
	for (const auto &v : m_exp_verbs) s += " " + v.first + "=" + std::to_string(v.second);
	if (has_rgb()) { s += " | RGB"; for (const auto &v : m_rgb_verbs) s += " " + v.first + "=" + std::to_string(v.second); }
	if (has_seg()) { s += " | SEG"; for (const auto &v : m_seg_verbs) s += " " + v.first + "=" + std::to_string(v.second); }
	if (has_mech()) { s += " | MECH"; for (const auto &v : m_mech_verbs) s += " " + v.first + "=" + std::to_string(v.second); }
	s += " | not modelled " + std::to_string(m_unknown);
	return s;
}

} // namespace fast
