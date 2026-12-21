// license:BSD-3-Clause

// PinMAME Spooky subsystem - the Warden board (see spooky_warden.h)
//
// The game's commands are 0x3E, an opcode and a fixed number of bytes for it; the board's messages
// are 0x3C, an opcode and its bytes. The lengths and meanings below are the game's own: what it
// sends each command with, and the answers its reader takes (any other opcode it counts as a bad
// message). It never asks for more than these:
//   0x98 s           a switch's state        -> 3C 98 s v
//   0x97             the hardware's name     -> 3C 97 "WARDEN" 00 (the game's watchdog, every 100 ticks:
//                                               no answer and it reconnects)
//   0xA8 c           a coil's configuration  -> 3C A8 c pulse_ms pulse_pwm hold_ms hold_pwm
//   0xD4             the stepper's status    -> 3C D4 status
// and the board sends 3C 01 s / 3C 00 s when a switch goes active / inactive. The firmware
// information (0x96) has no answer the game can read, so it gets none.

#include "spooky_warden.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

// the bytes after the opcode, -1 for an opcode the game never sends
int payload_length(uint8_t op)
{
	switch (op) {
	case 0x89: case 0x8A: case 0x8B: case 0x8C: // PWM on/off, 48 V on/off
	case 0x8E: case 0x93:                       // flipper rules off, auto-actions off
	case 0x96: case 0x97:                       // firmware info, hardware info
	case 0xD3: case 0xD4: case 0xD5: case 0xD6: // stepper: home, status, error, I2C polling
	case 0xD7: case 0xD8: case 0xD9:            // stepper: stop, disable, enable
		return 0;
	case 0x85:                                  // pulse c
	case 0x88: case 0x9C:                       // set at start-up (88 10, 9C 00)
	case 0x98:                                  // switch state s
	case 0xA8:                                  // coil configuration c
	case 0xAE:                                  // all LEDs one packed colour
	case 0xBA: case 0xBB:                       // pulse and hold c, pulse and hold indefinitely c
	case 0xBC:                                  // cabinet lights
	case 0xBE:                                  // flipper high time
	case 0xCD: case 0xCE: case 0xCF:            // stepper current, decay, step mode
		return 1;
	case 0x83:                                  // PWM c level
	case 0x84:                                  // pulse c ms
	case 0x99:                                  // servo s degrees
	case 0x9A:                                  // LED chain bank length
	case 0xA1:                                  // invert switch s flag
	case 0xA5:                                  // debounce s ms
	case 0xBD:                                  // switch line as an output s level
		return 2;
	case 0x92:                                  // auto-action sw coil delay
	case 0x95:                                  // pulse c ms pwm
	case 0xA6:                                  // pulse c ms(16, big-endian)
	case 0xBF:                                  // pulse and hold c ms(16) / a 360 servo's value(16)
	case 0xC5:                                  // pulse LED which count colour
		return 3;
	case 0x90:                                  // flipper rule button high low eos
	case 0xAD:                                  // LED which r g b
	case 0xC3:                                  // blink LED which 1 colour speed
	case 0xD0: case 0xD1: case 0xD2:            // stepper accel, speed, move to: 32 bits big-endian
		return 4;
	case 0x8F:                                  // configure coil c pulse_ms pulse_pwm hold_ms hold_pwm
		return 5;
	default:
		return -1;
	}
}

uint32_t be32(const uint8_t *p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }

// the servo outputs: a 0x99 or 0xBF on one of them drives a servo
bool is_servo_output(int n) { return n >= 32 && n < 48; }

} // namespace

spooky_warden::spooky_warden()
{
	std::memset(m_switch, 0, sizeof(m_switch));
	reset();
}

void spooky_warden::reset()
{
	std::memset(m_inverted, 0, sizeof(m_inverted));
	std::memset(m_debounce, 0, sizeof(m_debounce));
	std::memset(m_configured, 0, sizeof(m_configured));
	for (output &o : m_out) o = output();
	for (int &s : m_servo) s = -1;
	for (int &s : m_servo360) s = -1;
	for (auto &layer : m_led) for (led_state &l : layer) l = led_state();
	m_chain[0] = m_chain[1] = 0;
	m_cabinet = 0;
	m_pwm_enabled = m_hv_enabled = false;
	m_flip_high_ms = 40;
	for (flipper &f : m_flip) f = flipper();
	for (autoaction &a : m_auto) a = autoaction();
	m_stepper = stepper();
	m_in.clear();
	m_outgoing.clear();
	m_unknown_opcode = 0;
}

void spooky_warden::send(std::initializer_list<uint8_t> bytes)
{
	m_outgoing.push_back(0x3C);
	m_outgoing.insert(m_outgoing.end(), bytes.begin(), bytes.end());
	m_stats.replies++;
}

void spooky_warden::take_outgoing(std::vector<uint8_t> &out)
{
	out.insert(out.end(), m_outgoing.begin(), m_outgoing.end());
	m_outgoing.clear();
}

int spooky_warden::take_unknown_opcode()
{
	const int op = m_unknown_opcode;
	m_unknown_opcode = 0;
	return op;
}

void spooky_warden::receive(const uint8_t *data, size_t size, double now)
{
	m_in.insert(m_in.end(), data, data + size);
	size_t at = 0;
	while (at < m_in.size()) {
		if (m_in[at] != 0x3E) { // not a command's start: dropped until one
			m_stats.unknown++;
			at++;
			continue;
		}
		if (at + 1 >= m_in.size()) break;
		const int n = payload_length(m_in[at + 1]);
		if (n < 0) { // an opcode the game never sends: the 0x3E was no command's start
			m_unknown_opcode = 0x100 | m_in[at + 1];
			m_stats.unknown++;
			at++;
			continue;
		}
		if (at + 2 + size_t(n) > m_in.size()) break; // the rest is still to come
		command(&m_in[at + 1], size_t(n) + 1, now);
		m_stats.commands++;
		at += 2 + size_t(n);
	}
	m_in.erase(m_in.begin(), m_in.begin() + ptrdiff_t(at));
	tick(now);
}

void spooky_warden::pulse(int n, unsigned ms, uint8_t pwm, bool then_hold, double hold_ms, double now)
{
	if (n < 0 || n >= OUTPUTS) return;
	output &o = m_out[n];
	o.used = true;
	if (!ms && !then_hold) { off(n); return; }
	o.mode = output::PULSE;
	o.level = pwm;
	o.pulse_end = now + ms;
	o.next_level = then_hold ? o.hold_pwm : 0;
	o.hold_end = then_hold ? (hold_ms < 0 ? -1.0 : o.pulse_end + hold_ms) : 0;
	if (then_hold && !o.hold_pwm) o.hold_end = 0; // no hold level configured: a plain pulse
	m_stats.pulses++;
}

void spooky_warden::steady(int n, uint8_t pwm)
{
	if (n < 0 || n >= OUTPUTS) return;
	output &o = m_out[n];
	o.used = true;
	o.mode = pwm ? output::STEADY : output::OFF;
	o.level = pwm;
}

void spooky_warden::off(int n)
{
	if (n < 0 || n >= OUTPUTS) return;
	m_out[n].mode = output::OFF;
	m_out[n].level = 0;
}

void spooky_warden::unpack(uint8_t packed, uint8_t rgb[3])
{
	// the game's 2-3-3 colour: r in bits 7-6, g in 5-3, b in 2-0 - each brought back to 0-255
	const unsigned r = (packed >> 6) & 3, g = (packed >> 3) & 7, b = packed & 7;
	rgb[0] = uint8_t(r * 255 / 3);
	rgb[1] = uint8_t(g * 255 / 7);
	rgb[2] = uint8_t(b * 255 / 7);
}

void spooky_warden::set_led(int layer, int index, led_state::mode_t mode, const uint8_t rgb[3], uint8_t speed, double now)
{
	if (index < 0 || index >= LEDS) return;
	led_state &l = m_led[layer][index];
	l.mode = mode;
	std::memcpy(l.rgb, rgb, 3);
	l.speed = speed;
	l.since = now;
	m_stats.led_commands++;
}

void spooky_warden::command(const uint8_t *c, size_t n, double now)
{
	(void)n;
	const uint8_t op = c[0];
	const uint8_t *p = c + 1;
	switch (op) {
	// --- the board
	case 0x96: break; // firmware info: nothing the game can read
	case 0x97: send({ 0x97, 'W', 'A', 'R', 'D', 'E', 'N', 0x00 }); break;
	case 0x88: case 0x9C: break;
	case 0x89: m_pwm_enabled = true; break;
	case 0x8A: m_pwm_enabled = false; break;
	case 0x8B: m_hv_enabled = true; break;
	case 0x8C: m_hv_enabled = false; break;

	// --- switches
	case 0x98:
		if (p[0] < SWITCHES) {
			m_configured[p[0]] = 1;
			send({ 0x98, p[0], uint8_t(m_switch[p[0]] ? 1 : 0) });
		}
		break;
	case 0xA1: if (p[0] < SWITCHES) { m_inverted[p[0]] = p[1] ? 1 : 0; m_configured[p[0]] = 1; } break;
	case 0xA5: if (p[0] < SWITCHES) { m_debounce[p[0]] = p[1]; m_configured[p[0]] = 1; } break;
	case 0xBD: break; // a switch line driven as an output: nothing a table sees

	// --- coils and PWM outputs
	case 0x8F:
		if (p[0] < OUTPUTS) {
			output &o = m_out[p[0]];
			o.pulse_ms = p[1]; o.pulse_pwm = p[2]; o.hold_ms = p[3]; o.hold_pwm = p[4];
			o.used = true;
		}
		break;
	case 0xA8:
		if (p[0] < OUTPUTS) {
			const output &o = m_out[p[0]];
			send({ 0xA8, p[0], o.pulse_ms, o.pulse_pwm, o.hold_ms, o.hold_pwm });
		}
		break;
	case 0x83:
		if (p[0] < OUTPUTS) {
			steady(p[0], p[1]);
			if (is_servo_output(p[0]) && !p[1]) m_servo[p[0]] = m_servo360[p[0]] = -1; // a servo off
		}
		break;
	case 0x85: if (p[0] < OUTPUTS) pulse(p[0], m_out[p[0]].pulse_ms, m_out[p[0]].pulse_pwm, false, 0, now); break;
	case 0x84: if (p[0] < OUTPUTS) pulse(p[0], p[1], m_out[p[0]].pulse_pwm, false, 0, now); break;
	case 0xA6: if (p[0] < OUTPUTS) pulse(p[0], (unsigned(p[1]) << 8) | p[2], m_out[p[0]].pulse_pwm, false, 0, now); break;
	case 0x95: if (p[0] < OUTPUTS) pulse(p[0], p[1], p[2], false, 0, now); break;
	case 0xBA: if (p[0] < OUTPUTS) pulse(p[0], m_out[p[0]].pulse_ms, m_out[p[0]].pulse_pwm, true, m_out[p[0]].hold_ms, now); break;
	case 0xBB: if (p[0] < OUTPUTS) pulse(p[0], m_out[p[0]].pulse_ms, m_out[p[0]].pulse_pwm, true, -1, now); break;
	case 0xBF:
		if (p[0] < OUTPUTS) {
			const unsigned v = (unsigned(p[1]) << 8) | p[2];
			if (is_servo_output(p[0])) { m_servo360[p[0]] = int(v); m_out[p[0]].used = true; }
			else pulse(p[0], m_out[p[0]].pulse_ms, m_out[p[0]].pulse_pwm, true, v, now);
		}
		break;

	// --- servos
	case 0x99:
		if (p[0] < OUTPUTS) { m_servo[p[0]] = p[1]; m_out[p[0]].used = true; }
		break;

	// --- flipper rules and auto-actions
	case 0x90: {
		const int button = p[0], high = p[1], low = p[2], eos = p[3];
		int slot = -1;
		for (int k = 0; k < FLIPPERS; k++) if (m_flip[k].button >= 0 && m_flip[k].high == high) slot = k;
		for (int k = 0; k < FLIPPERS && slot < 0; k++) if (m_flip[k].button < 0) slot = k;
		if (slot < 0) break;
		flipper &f = m_flip[slot];
		if (f.button >= 0 && (f.engaged || f.holding)) { off(f.high); off(f.low); }
		f = flipper();
		f.button = button < SWITCHES ? button : -1;
		f.high = high < OUTPUTS ? high : -1;
		f.low = low < OUTPUTS ? low : -1;
		f.eos = eos < SWITCHES ? eos : -1;
		if (f.high >= 0) m_out[f.high].used = true;
		if (f.low >= 0) m_out[f.low].used = true;
		break;
	}
	case 0x8E:
		for (flipper &f : m_flip) {
			if (f.button >= 0) { off(f.high); off(f.low); }
			f = flipper();
		}
		break;
	case 0xBE: m_flip_high_ms = p[0]; break;
	case 0x92:
		for (autoaction &a : m_auto)
			if (a.sw < 0 || (a.sw == p[0] && a.coil == p[1])) {
				a.sw = p[0] < SWITCHES ? p[0] : -1;
				a.coil = p[1] < OUTPUTS ? p[1] : -1;
				a.delay = p[2];
				a.due = -1;
				if (a.coil >= 0) m_out[a.coil].used = true;
				break;
			}
		break;
	case 0x93: for (autoaction &a : m_auto) a = autoaction(); break;

	// --- LEDs (the chains together: bank 0's LEDs, then bank 1's)
	case 0x9A: if (p[0] < 2) m_chain[p[0]] = std::min<int>(p[1], LEDS / 2); break;
	case 0xAD: {
		const uint8_t rgb[3] = { p[1], p[2], p[3] };
		set_led(0, p[0], led_state::SOLID, rgb, 0, now);
		m_led[1][p[0]].mode = led_state::NONE; // a colour ends a blink or a pulse
		break;
	}
	case 0xAE: {
		uint8_t rgb[3];
		unpack(p[0], rgb);
		for (int i = 0; i < LEDS; i++) { set_led(0, i, led_state::SOLID, rgb, 0, now); m_led[1][i].mode = led_state::NONE; }
		break;
	}
	case 0xC3: { // which, 1, colour, speed (0 the fastest, 2 the slowest)
		uint8_t rgb[3];
		unpack(p[2], rgb);
		set_led(1, p[0], led_state::BLINK, rgb, p[3], now);
		break;
	}
	case 0xC5: { // which, how many, colour
		uint8_t rgb[3];
		unpack(p[2], rgb);
		set_led(1, p[0], led_state::BREATHE, rgb, p[1], now);
		break;
	}

	// --- cabinet lights: bit 0 clear = the start button's light on, bit 1 clear = the launch button's
	case 0xBC: m_cabinet = p[0]; break;

	// --- the stepper (Evil Dead's hand)
	case 0xCD: case 0xCE: case 0xCF: break; // current, decay, step mode
	case 0xD0: m_stepper.accel = std::max(1.0, double(be32(p))); break;
	case 0xD1: m_stepper.speed = std::max(1.0, double(be32(p))); break;
	case 0xD2:
		run_stepper(now);
		m_stepper.target = double(be32(p));
		m_stepper.moving = m_stepper.enabled;
		m_stepper.homing = false;
		break;
	case 0xD3:
		run_stepper(now);
		m_stepper.target = 0;
		m_stepper.homing = m_stepper.moving = m_stepper.enabled;
		m_stepper.homed = false;
		m_stepper.home_from = now;
		break;
	case 0xD4: run_stepper(now); send({ 0xD4, stepper_status() }); break;
	case 0xD5: case 0xD6: break; // error (the game only logs an answer), I2C polling
	case 0xD7: run_stepper(now); m_stepper.moving = m_stepper.homing = false; m_stepper.velocity = 0; break;
	case 0xD8: run_stepper(now); m_stepper.enabled = m_stepper.moving = m_stepper.homing = false; m_stepper.velocity = 0; break;
	case 0xD9: m_stepper.enabled = true; break;
	}
}

void spooky_warden::set_switch(int number, bool active, double now)
{
	if (number < 0 || number >= SWITCHES) return;
	tick(now);
	if (bool(m_switch[number]) == active) return;
	m_switch[number] = active ? 1 : 0;
	send({ uint8_t(active ? 0x01 : 0x00), uint8_t(number) });
	m_stats.switch_events++;
	if (active)
		for (autoaction &a : m_auto)
			if (a.sw == number && a.coil >= 0) {
				if (a.delay) a.due = now + a.delay;
				else pulse(a.coil, m_out[a.coil].pulse_ms, m_out[a.coil].pulse_pwm, false, 0, now);
			}
	run_flippers(now);
}

void spooky_warden::run_flippers(double now)
{
	for (flipper &f : m_flip) {
		if (f.button < 0) continue;
		const bool pressed = m_switch[f.button] != 0;
		if (pressed && !f.engaged && !f.holding) {
			// the power winding up to the high time or the end-of-stroke switch, the hold winding with it
			f.engaged = true;
			f.since = now;
			if (f.high >= 0) steady(f.high, m_out[f.high].pulse_pwm ? m_out[f.high].pulse_pwm : 255);
			if (f.low >= 0) steady(f.low, m_out[f.low].pulse_pwm ? m_out[f.low].pulse_pwm : 255);
		}
		if (pressed && f.engaged) {
			const bool eos = f.eos >= 0 && m_switch[f.eos];
			if (eos || now - f.since >= m_flip_high_ms) {
				f.engaged = false;
				f.holding = true;
				if (f.high >= 0 && f.high != f.low) off(f.high);
				if (f.low >= 0) {
					const output &o = m_out[f.low];
					steady(f.low, o.hold_pwm ? o.hold_pwm : (o.pulse_pwm ? o.pulse_pwm : 255));
				}
			}
		}
		if (!pressed && (f.engaged || f.holding)) {
			f.engaged = f.holding = false;
			off(f.high);
			off(f.low);
		}
	}
}

void spooky_warden::run_stepper(double now)
{
	stepper &s = m_stepper;
	if (s.last < 0) s.last = now;
	double dt = (now - s.last) / 1000.0;
	s.last = now;
	if (dt <= 0) return;
	if (!s.moving) { s.velocity = 0; return; }
	// a trapezoid at the game's speed. The firmware's own units for the acceleration are not known:
	// it is taken as mm/s^2, but never below what reaches the speed in a quarter second
	const double accel = std::max(s.accel, s.speed * 4.0);
	while (dt > 0 && s.moving) {
		const double step = std::min(dt, 0.001);
		dt -= step;
		const double to_go = s.target - s.position;
		const double dir = to_go < 0 ? -1.0 : 1.0;
		const double dist = std::fabs(to_go);
		if (dist < 0.01) {
			s.position = s.target;
			s.velocity = 0;
			if (s.homing && now - s.home_from < 300.0) continue; // homing takes its time even from home
			s.moving = false;
			if (s.homing) { s.homing = false; s.homed = true; s.position = 0; }
			break;
		}
		const double stop_dist = s.velocity * s.velocity / (2.0 * accel);
		if (stop_dist >= dist) s.velocity = std::max(0.5, s.velocity - accel * step);
		else s.velocity = std::min(s.speed, s.velocity + accel * step);
		s.position += dir * std::min(dist, s.velocity * step);
	}
}

uint8_t spooky_warden::stepper_status() const
{
	const stepper &s = m_stepper;
	uint8_t st;
	if (!s.enabled) st = ST_DISABLED;
	else if (s.homing) st = ST_HOMING;
	else if (!s.moving) st = ST_IDLE;
	else {
		const double dist = std::fabs(s.target - s.position);
		const double accel = std::max(s.accel, s.speed * 4.0);
		if (s.velocity * s.velocity / (2.0 * accel) >= dist) st = ST_DECEL;
		else if (s.velocity < s.speed) st = ST_ACCEL;
		else st = ST_MAX_VELOCITY;
	}
	if (s.position <= 0.01 && (s.homed || !s.homing)) st |= ST_HOME_LIMIT;
	return st;
}

void spooky_warden::tick(double now)
{
	for (int n = 0; n < OUTPUTS; n++) {
		output &o = m_out[n];
		if (o.mode == output::PULSE && now >= o.pulse_end) {
			if (o.hold_end != 0 && o.next_level) { o.mode = output::HOLD; o.level = o.next_level; }
			else { o.mode = output::OFF; o.level = 0; }
		}
		if (o.mode == output::HOLD && o.hold_end > 0 && now >= o.hold_end) { o.mode = output::OFF; o.level = 0; }
	}
	for (autoaction &a : m_auto)
		if (a.due >= 0 && now >= a.due) {
			a.due = -1;
			if (a.coil >= 0) pulse(a.coil, m_out[a.coil].pulse_ms, m_out[a.coil].pulse_pwm, false, 0, now);
		}
	run_flippers(now);
	run_stepper(now);
}

uint8_t spooky_warden::output_level(int number) const
{
	return number >= 0 && number < OUTPUTS ? m_out[number].level : 0;
}

bool spooky_warden::output_used(int number) const
{
	return number >= 0 && number < OUTPUTS && m_out[number].used;
}

int spooky_warden::servo(int number) const
{
	return number >= 0 && number < OUTPUTS ? m_servo[number] : -1;
}

int spooky_warden::servo360(int number) const
{
	return number >= 0 && number < OUTPUTS ? m_servo360[number] : -1;
}

bool spooky_warden::flippers_enabled() const
{
	for (const flipper &f : m_flip) if (f.button >= 0) return true;
	return false;
}

int spooky_warden::flipper_rule(int k, int *button, int *high, int *low, int *eos) const
{
	if (k < 0 || k >= FLIPPERS || m_flip[k].button < 0) return 0;
	*button = m_flip[k].button; *high = m_flip[k].high; *low = m_flip[k].low; *eos = m_flip[k].eos;
	return 1;
}

void spooky_warden::led(int index, uint8_t rgb[3], double now) const
{
	rgb[0] = rgb[1] = rgb[2] = 0;
	if (index < 0 || index >= LEDS) return;
	const led_state &top = m_led[1][index];
	const led_state &base = m_led[0][index];
	if (top.mode == led_state::BLINK) {
		// half a period of 125, 250 or 375 ms for the speeds 0, 1, 2
		const double half = 125.0 * (std::min<int>(top.speed, 7) + 1);
		const bool on = std::fmod(std::max(0.0, now - top.since), 2.0 * half) < half;
		if (on) std::memcpy(rgb, top.rgb, 3);
		return;
	}
	if (top.mode == led_state::BREATHE) {
		// up and down once a second
		const double t = std::fmod(std::max(0.0, now - top.since), 1000.0) / 1000.0;
		const double k = t < 0.5 ? t * 2.0 : (1.0 - t) * 2.0;
		for (int c = 0; c < 3; c++) rgb[c] = uint8_t(top.rgb[c] * k + 0.5);
		return;
	}
	if (base.mode == led_state::SOLID) std::memcpy(rgb, base.rgb, 3);
}
