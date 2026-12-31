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
//   0xBD s v         a switch line as an output; with the snake topper on, its loop line's change comes back as
//                    any switch's does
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
	case 0x91:                                  // all coils off
	case 0xC9:                                  // the number sign off (Beetlejuice's, Looney Tunes' turn-o-matic)
	case 0x96: case 0x97:                       // firmware info, hardware info
	case 0xD3: case 0xD4: case 0xD5: case 0xD6: // stepper: home, status, error, I2C polling
	case 0xD7: case 0xD8: case 0xD9:            // stepper: stop, disable, enable
		return 0;
	case 0x81: case 0x82:                       // coil c on, off
	case 0x85:                                  // pulse c
	case 0x88: case 0x9C:                       // set at start-up (88 10, 9C 00)
	case 0xC8:                                  // the number sign shows n
	case 0x98:                                  // switch state s
	case 0x9B: case 0xAE:                       // all LEDs colour (the second of each LED pair: on the overlay)
	case 0xA8:                                  // coil configuration c
	case 0xA9:                                  // report the coils' pulses: on or off
	case 0xAA: case 0xAC:                       // rainbow LED which
	case 0xBA: case 0xBB:                       // pulse and hold c, pulse and hold indefinitely c
	case 0xBC:                                  // cabinet lights
	case 0xBE:                                  // flipper high time
	case 0xCD: case 0xCE: case 0xCF:            // stepper current, decay, step mode
		return 1;
	case 0x80: case 0xB5:                       // LED which colour
	case 0x83:                                  // PWM c level
	case 0x84:                                  // pulse c ms
	case 0x99:                                  // servo s degrees
	case 0x9A:                                  // LED chain bank length
	case 0x9F: case 0xB0:                       // breathe LED which colour
	case 0xA3: case 0xB3:                       // chirp LED which colour
	case 0xA4: case 0xB2:                       // palette chirp LED which palette(2 x 4 bits)
	case 0xA1:                                  // invert switch s flag
	case 0xA5:                                  // debounce s ms
	case 0xBD:                                  // switch line as an output s level
		return 2;
	case 0x92:                                  // auto-action sw coil delay
	case 0x94: case 0x95:                       // pulse c ms pwm
	case 0x9D: case 0xAF:                       // blink LED which colour speed
	case 0xA0: case 0xB1:                       // palette blink LED which palette(2 x 4 bits) speed
	case 0xA6:                                  // pulse c ms(16, big-endian)
	case 0xA7: case 0xB4:                       // LED which r(4 bits) g b(4 bits each)
	case 0xB8: case 0xB9:                       // crossfade LED which colour colour
	case 0xBF:                                  // pulse and hold c ms(16) / a 360 servo's value(16)
	case 0xC0: case 0xC1:                       // LEDs which count colour
	case 0xC4: case 0xC5:                       // breathe LEDs which count colour (0xC5 on the overlay)
		return 3;
	case 0x90:                                  // flipper rule button high low eos
	case 0xAB: case 0xAD:                       // LED which r g b
	case 0xB6: case 0xB7:                       // breathe LED which r g b (0xB6 the overlay's)
	case 0xC2: case 0xC3:                       // blink LEDs which count colour speed
	case 0xD0: case 0xD1: case 0xD2:            // stepper accel, speed, move to: 32 bits big-endian
		return 4;
	case 0x8F:                                  // configure coil c pulse_ms pulse_pwm hold_ms hold_pwm
	case 0xC6: case 0xC7:                       // LEDs which count r g b (0xC7 on the overlay)
	case 0xDA: case 0xDB:                       // blink LED which r g b speed (0xDB on the overlay)
		return 5;
	default:
		return -1;
	}
}

uint32_t be32(const uint8_t *p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }

// the outputs that drive nothing but servos: a 0xBF on one of them is a continuous servo's value
bool is_servo_output(int n) { return n >= 32 && n < 48; }

// The lights' clock, from the board's firmware: every effect moves together, a step each 64 x 16384 cycles of its
// 24 MHz clock, 16 steps round (0.7 s); the rainbow has 24
constexpr double k_led_step_ms = 64.0 * 16384.0 / 24000.0;

} // namespace

spooky_warden::spooky_warden()
{
	std::memset(m_switch, 0, sizeof(m_switch));
	reset();
}

void spooky_warden::reset()
{
	std::memset(m_inverted, 0, sizeof(m_inverted));
	std::memset(m_wired, 0, sizeof(m_wired));
	std::memset(m_inversion_known, 0, sizeof(m_inversion_known));
	std::memset(m_debounce, 0, sizeof(m_debounce));
	std::memset(m_configured, 0, sizeof(m_configured));
	for (output &o : m_out) o = output();
	for (int &s : m_servo) s = -1;
	for (int &s : m_servo360) s = -1;
	for (auto &layer : m_led) for (led_state &l : layer) l = led_state();
	m_chain[0] = m_chain[1] = 0;
	m_cabinet = 0;
	std::memset(m_line, 1, sizeof(m_line));
	m_loop_inverted = false;
	m_sign = -1;
	m_pwm_enabled = m_hv_enabled = false;
	m_flip_high_ms = 100;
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
	// the game's 2-3-3 colour: r in bits 7-6, g in 5-3, b in 2-0 - the top bits of what the board gives the LED
	rgb[0] = uint8_t(packed & 0xC0);
	rgb[1] = uint8_t((packed & 0x38) << 2);
	rgb[2] = uint8_t((packed & 0x07) << 5);
}

void spooky_warden::palette(uint8_t index, uint8_t rgb[3])
{
	// the board's own colours: black, blue, green, orange, red, purple, yellow, white, light blue, Cutler's green, (none), cyan
	static const uint8_t colours[16][3] = {
		{ 0, 0, 0 }, { 0, 0, 255 }, { 48, 255, 16 }, { 255, 63, 0 }, { 255, 0, 0 }, { 192, 0, 255 }, { 255, 255, 0 }, { 255, 255, 255 },
		{ 32, 192, 255 }, { 75, 255, 0 }, { 0, 0, 0 }, { 0, 255, 255 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 } };
	std::memcpy(rgb, colours[index & 15], 3);
}

void spooky_warden::set_leds(bool overlay, int index, int count, led_state::mode_t mode, const uint8_t rgb[3], const uint8_t *rgb2, uint8_t speed)
{
	if (mode == led_state::SOLID && !rgb[0] && !rgb[1] && !rgb[2]) mode = led_state::NONE;
	for (int i = std::max(index, 0); i < std::min(index + count, int(LEDS)); i++) {
		led_state &l = m_led[overlay ? 1 : 0][i];
		l.mode = mode;
		std::memcpy(l.rgb, rgb, 3);
		if (rgb2) std::memcpy(l.rgb2, rgb2, 3);
		else std::memset(l.rgb2, 0, 3);
		l.speed = speed;
	}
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
			send({ 0x98, p[0], uint8_t(active(p[0]) ? 1 : 0) });
		} else if (m_snake && p[0] == SNAKE_LOOP) send({ 0x98, p[0], uint8_t((m_line[SNAKE_LOOP - SNAKE_LINES] != 0) != m_loop_inverted) });
		break;
	case 0xA1: // the board only notes it: it reports nothing and moves no coil until the switch does (its firmware)
		if (p[0] < SWITCHES) {
			m_inverted[p[0]] = p[1] ? 1 : 0;
			if (!m_inversion_known[p[0]]) m_wired[p[0]] = m_inverted[p[0]];
			m_inversion_known[p[0]] = m_configured[p[0]] = 1;
		} else if (p[0] == SNAKE_LOOP) m_loop_inverted = p[1] != 0;
		break;
	case 0xA5: if (p[0] < SWITCHES) { m_debounce[p[0]] = p[1]; m_configured[p[0]] = 1; } break;
	case 0xBD: // a switch line driven as an output: the snake's, else nothing a table sees
		if (m_snake && p[0] >= SNAKE_LINES && p[0] <= SNAKE_LOOP) {
			uint8_t &line = m_line[p[0] - SNAKE_LINES];
			const bool changed = (line != 0) != (p[1] != 0);
			line = p[1] ? 1 : 0;
			if (changed && p[0] == SNAKE_LOOP) send({ uint8_t((line != 0) != m_loop_inverted ? 1 : 0), p[0] });
		}
		break;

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
			if (!p[1]) m_servo[p[0]] = m_servo360[p[0]] = -1; // a servo off
		}
		break;
	case 0x85: if (p[0] < OUTPUTS) pulse(p[0], m_out[p[0]].pulse_ms, m_out[p[0]].pulse_pwm, false, 0, now); break;
	case 0x84: if (p[0] < OUTPUTS) pulse(p[0], p[1], m_out[p[0]].pulse_pwm, false, 0, now); break;
	case 0xA6: if (p[0] < OUTPUTS) pulse(p[0], (unsigned(p[1]) << 8) | p[2], m_out[p[0]].pulse_pwm, false, 0, now); break;
	case 0x94: case 0x95: if (p[0] < OUTPUTS) pulse(p[0], p[1], p[2], false, 0, now); break;
	case 0x81: if (p[0] < OUTPUTS) steady(p[0], 255); break;
	case 0x82: if (p[0] < OUTPUTS) steady(p[0], 0); break;
	case 0x91: for (int n = 0; n < OUTPUTS; n++) if (!is_servo_output(n) && m_out[n].used) steady(n, 0); break;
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
		f.pressed = f.button >= 0 && active(f.button);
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
	// each LED command has two opcodes, for the base layer and for the overlay on top of it
	case 0x80: case 0xB5: { uint8_t a[3]; unpack(p[1], a); set_leds(op == 0xB5, p[0], 1, led_state::SOLID, a); break; }
	case 0xC0: case 0xC1: { uint8_t a[3]; unpack(p[2], a); set_leds(op == 0xC1, p[0], p[1], led_state::SOLID, a); break; }
	case 0x9B: case 0xAE: { uint8_t a[3]; unpack(p[0], a); set_leds(op == 0xAE, 0, LEDS, led_state::SOLID, a); break; }
	case 0xA7: case 0xB4: {
		const uint8_t a[3] = { uint8_t(p[1] << 4), uint8_t(p[2] & 0xF0), uint8_t(p[2] << 4) };
		set_leds(op == 0xB4, p[0], 1, led_state::SOLID, a);
		break;
	}
	case 0xAB: case 0xAD: set_leds(op == 0xAD, p[0], 1, led_state::SOLID, p + 1); break;
	case 0x9D: case 0xAF: { uint8_t a[3]; unpack(p[1], a); set_leds(op == 0xAF, p[0], 1, led_state::BLINK, a, nullptr, p[2]); break; }
	case 0xC2: case 0xC3: { uint8_t a[3]; unpack(p[2], a); set_leds(op == 0xC3, p[0], p[1], led_state::BLINK, a, nullptr, p[3]); break; }
	case 0xA0: case 0xB1: {
		uint8_t a[3], b[3];
		palette(p[1] & 15, a);
		palette(p[1] >> 4, b);
		set_leds(op == 0xB1, p[0], 1, led_state::PALETTE_BLINK, a, b, p[2]);
		break;
	}
	case 0x9F: case 0xB0: { uint8_t a[3]; unpack(p[1], a); set_leds(op == 0xB0, p[0], 1, led_state::BREATHE, a); break; }
	case 0xC4: case 0xC5: { uint8_t a[3]; unpack(p[2], a); set_leds(op == 0xC5, p[0], p[1], led_state::BREATHE, a); break; }
	case 0xC6: case 0xC7: set_leds(op == 0xC7, p[0], p[1], led_state::SOLID, p + 2); break;
	case 0xDA: case 0xDB: set_leds(op == 0xDB, p[0], 1, led_state::BLINK, p + 1, nullptr, p[4]); break;
	case 0xB7: case 0xB6: set_leds(op == 0xB6, p[0], 1, led_state::BREATHE, p + 1); break;
	case 0xB8: case 0xB9: {
		uint8_t a[3], b[3];
		unpack(p[1], a);
		unpack(p[2], b);
		set_leds(op == 0xB9, p[0], 1, led_state::CROSSFADE, a, b);
		break;
	}
	case 0xA3: case 0xB3: { uint8_t a[3]; unpack(p[1], a); set_leds(op == 0xB3, p[0], 1, led_state::CHIRP, a); break; }
	case 0xA4: case 0xB2: {
		uint8_t a[3], b[3];
		palette(p[1] >> 4, a);
		palette(p[1] & 15, b);
		set_leds(op == 0xB2, p[0], 1, led_state::CHIRP, a, b);
		break;
	}
	case 0xAA: case 0xAC: { const uint8_t none[3] = { 0, 0, 0 }; set_leds(op == 0xAC, p[0], 1, led_state::RAINBOW, none); break; }

	case 0xA9: break; // report the coils' pulses: the games never turn it on

	// --- cabinet lights: bits 0 and 1 clear = the start and launch buttons' lights on (Scooby-Doo: the other way round)
	case 0xBC: m_cabinet = p[0]; break;
	// --- the number sign (Beetlejuice's "Now Serving", Looney Tunes' turn-o-matic): two digits, and Beetlejuice sends 0-99
	case 0xC8: m_sign = p[0]; break;
	case 0xC9: m_sign = -1; break;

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

void spooky_warden::set_switch(int number, bool level, double now)
{
	if (number < 0 || number >= SWITCHES) return;
	tick(now);
	if (bool(m_switch[number]) == level) return;
	m_switch[number] = level ? 1 : 0;
	const bool on = active(number);
	send({ uint8_t(on ? 0x01 : 0x00), uint8_t(number) });
	m_stats.switch_events++;
	for (flipper &f : m_flip)
		if (f.button == number) {
			f.pressed = on;
			// a new stroke, also of a flipper already up: its button was turned round while it was held
			if (on) f.engaged = f.holding = false;
		}
	if (on)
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
		const bool pressed = f.pressed;
		if (pressed && !f.engaged && !f.holding) {
			// the power winding up to the high time or the end-of-stroke switch, the hold winding with it
			f.engaged = true;
			f.since = now;
			if (f.high >= 0) steady(f.high, m_out[f.high].pulse_pwm ? m_out[f.high].pulse_pwm : 255);
			if (f.low >= 0) steady(f.low, m_out[f.low].pulse_pwm ? m_out[f.low].pulse_pwm : 255);
		}
		if (pressed && f.engaged) {
			const bool eos = f.eos >= 0 && active(f.eos);
			if (eos || now - f.since >= m_flip_high_ms) {
				f.engaged = false;
				f.holding = true;
				// each coil drops to its own hold level: Evil Dead's high windings to none, Scooby-Doo's stay on a little,
				// which is all that holds its upper flippers (one winding each; the low coil in their rules is on nothing)
				if (f.high >= 0 && f.high != f.low) steady(f.high, m_out[f.high].hold_pwm);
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

bool spooky_warden::autoactions_on() const
{
	for (const autoaction &a : m_auto) if (a.sw >= 0) return true;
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
	const led_state &l = m_led[1][index].mode != led_state::NONE ? m_led[1][index] : m_led[0][index];
	const int64_t steps = int64_t(std::max(0.0, now) / k_led_step_ms);
	const int step = int(steps & 15);
	switch (l.mode) {
	case led_state::NONE: break;
	case led_state::SOLID: std::memcpy(rgb, l.rgb, 3); break;
	case led_state::BLINK:
	case led_state::PALETTE_BLINK: {
		// the first half of 16, 8 or 2 steps for the speeds 0, 1, 2; a higher speed does not blink
		const bool first = l.speed == 0 ? step < 8 : l.speed == 1 ? (step & 7) < 4 : l.speed == 2 ? !(step & 1) : true;
		if (l.mode == led_state::PALETTE_BLINK) std::memcpy(rgb, first ? l.rgb : l.rgb2, 3);
		else if (first != (l.speed == 1)) std::memcpy(rgb, l.rgb, 3); // the medium blink is lit in its second half
		break;
	}
	case led_state::BREATHE: {
		// the LED's own brightness, 0-31: up in 8 steps and down in 8
		const int bright = step < 8 ? 4 * step : 31 - 4 * (step - 8);
		for (int c = 0; c < 3; c++) rgb[c] = uint8_t(l.rgb[c] * bright / 31);
		break;
	}
	case led_state::CROSSFADE: {
		const int k = step < 8 ? step : 16 - step; // eighths of the second colour
		for (int c = 0; c < 3; c++) rgb[c] = uint8_t((l.rgb[c] * (8 - k) + l.rgb2[c] * k) / 8);
		break;
	}
	case led_state::CHIRP: std::memcpy(rgb, step == 0 ? l.rgb : l.rgb2, 3); break;
	case led_state::RAINBOW: {
		// blue, green and red a third of the round apart, each up to 0x80 and down over 16 steps, dark for 8
		const int at = int(steps % 24);
		for (int c = 0; c < 3; c++) {
			const int k = (at + 8 * (2 - c)) % 24;
			rgb[c] = uint8_t(16 * (k <= 8 ? k : k < 16 ? 16 - k : 0));
		}
		break;
	}
	}
}
