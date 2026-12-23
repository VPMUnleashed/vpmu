// license:BSD-3-Clause

// PinMAME Spooky subsystem - the PinHeck board (see spooky_pinheck.h)

#include "spooky_pinheck.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint8_t HOST_SYNC = 0x3C, BOARD_SYNC = 0x3E;
// The board's answers to the game's first three questions, as its firmware has them: its name (9 bytes), the
// firmware's version and the interface's (5 bytes each)
constexpr uint8_t NAME[9] = { 'P', 'i', 'n', 'o', 't', 'a', 'u', 'r', 0 };
constexpr uint8_t FIRMWARE[5] = { '0', '0', '.', '0', '1' };
constexpr uint8_t API[5] = { '0', '.', '0', '8', 0 };
// a coil the game pulses before it set its time (it sets every coil's at start)
constexpr unsigned DEFAULT_PULSE_MS = 30;
constexpr uint8_t TRIGGER_CLOSE = 64, TRIGGER_OPEN = 32;
// the flipper buttons the firmware takes
constexpr int FIRST_BUTTON = 80, LAST_BUTTON = 83;
// How the board animates its lamps: estimates, until its firmware is read. A blink of speed s is on s steps and off
// as long; a pulse of speed s rises and falls in the cycle / s; a fade moves its step (of 255) every step
constexpr double BLINK_STEP_MS = 50;
constexpr double PULSE_CYCLE_MS = 2048;
constexpr double FADE_STEP_MS = 10;
// the most changes the board gives in answer to the one question for them, before the mark of their end
constexpr int DRAIN_MAX = 20;

uint32_t be32(const uint8_t *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

} // namespace

spooky_pinheck::spooky_pinheck(int title) : m_title(title), m_nvm(NVM_SIZE, 0xFF)
{
	std::memset(m_switch, 0, sizeof(m_switch));
	// the board's flash names the game it is set up for, as Spooky sets it up: 00 00 Halloween, 00 01 Ultraman
	m_nvm[GAME_ROW] = 0;
	m_nvm[GAME_ROW + 1] = uint8_t(title);
	reset();
}

void spooky_pinheck::reset()
{
	m_in.clear();
	m_outgoing.clear();
	std::memset(m_owed, 0, sizeof(m_owed));
	m_report = 0;
	m_seen = false;
	for (coil &c : m_coil) c = coil();
	std::memset(m_bank, 0, sizeof(m_bank));
	std::memset(m_bank_used, 0, sizeof(m_bank_used));
	m_power = m_flippers = false;
	std::memset(m_buttons, -1, sizeof(m_buttons));
	std::memset(m_held, -1, sizeof(m_held));
	for (autoaction &a : m_auto) a = autoaction();
	for (servo_state &s : m_servo) s = servo_state();
	for (lamp &l : m_lamp) l = lamp();
	std::memset(m_show, 0, sizeof(m_show));
	m_show_mode = 0;
	m_light_count = LIGHTS;
	m_start = m_launch = button_light();
	m_nvm_at = 0;
	m_half = 0;
	m_stats = counters();
	m_unknown_opcode = 0;
}

void spooky_pinheck::send(const uint8_t *bytes, size_t n)
{
	m_outgoing.insert(m_outgoing.end(), bytes, bytes + n);
	m_stats.replies++;
}

// a change, as the board tells it: 3E 59 <level << 7 | switch>
void spooky_pinheck::push_switch(int number)
{
	const uint8_t r[3] = { BOARD_SYNC, 89, uint8_t(m_switch[number] << 7 | (number & 0x7F)) };
	send(r, 3);
	m_stats.switch_events++;
	m_owed[number] = 0;
}

void spooky_pinheck::take_outgoing(std::vector<uint8_t> &out)
{
	out.insert(out.end(), m_outgoing.begin(), m_outgoing.end());
	m_outgoing.clear();
}

int spooky_pinheck::take_unknown_opcode()
{
	const int op = m_unknown_opcode;
	m_unknown_opcode = 0;
	return op;
}

void spooky_pinheck::receive(const uint8_t *data, size_t size, double now)
{
	update(now);
	m_in.insert(m_in.end(), data, data + size);
	size_t at = 0;
	while (at < m_in.size()) {
		if (m_in[at] != HOST_SYNC) {
			m_stats.unknown++;
			at++;
			continue;
		}
		if (at + 3 > m_in.size()) break;
		const uint8_t op = m_in[at + 1], mark = m_in[at + 2];
		int n;
		if (op == 25) n = 2;   // sent with the mark for one byte, two bytes after it
		else if ((mark & 0x80) && (mark & 1)) n = ((mark & 0x7F) - 1) / 2;
		else {
			m_stats.unknown++;   // not a command's start after all
			at++;
			continue;
		}
		if (at + 3 + size_t(n) > m_in.size()) break;
		m_seen = true;
		m_stats.commands++;
		command(op, m_in.data() + at + 3, n, now);
		at += 3 + size_t(n);
	}
	m_in.erase(m_in.begin(), m_in.begin() + ptrdiff_t(at));
}

void spooky_pinheck::tick(double now)
{
	update(now);
}

// ------------------------------------------------------------------------------------------------ coils
uint8_t spooky_pinheck::hold_level(const coil &c) const
{
	return c.hold_period && c.hold_on <= c.hold_period ? uint8_t(255u * c.hold_on / c.hold_period) : 0;
}

int spooky_pinheck::hold_coil(int high) const
{
	const int next = m_coil[high].next >= 0 ? m_coil[high].next : high + 1;
	return next < COILS ? next : -1;
}

void spooky_pinheck::pulse(int n, unsigned ms, double now)
{
	if (n < 0 || n >= COILS || !m_power) return;
	coil &c = m_coil[n];
	if (c.flipping) return;   // its button holds it
	c.used = true;
	c.mode = coil::PULSE;
	c.level = 255;
	c.pulse_end = now + (ms ? ms : c.pulse_ms ? c.pulse_ms : DEFAULT_PULSE_MS);
	m_stats.pulses++;
}

// after a pulse: its hold, when the game gave it one, else off
void spooky_pinheck::hold_or_off(coil &c, double from)
{
	if (c.hold_ms && hold_level(c)) {
		c.mode = coil::HOLD;
		c.level = hold_level(c);
		c.hold_end = c.hold_ms == 65535 ? -1 : from + c.hold_ms;
	} else {
		c.mode = coil::OFF;
		c.level = 0;
	}
}

void spooky_pinheck::coil_off(int n)
{
	if (n < 0 || n >= COILS) return;
	m_coil[n].mode = coil::OFF;
	m_coil[n].level = 0;
}

// a flipper button closes: each power coil it drives (and that coil's hold coil) is pulsed, then held while it is in
void spooky_pinheck::press(int button, double now)
{
	if (!m_power || !m_flippers) return;
	for (int i = 0; i < 4; i++) {
		const int n = m_buttons[button][i];
		if (n < 0 || !m_coil[n].flip_type || m_held[button][i] >= 0) continue;
		m_held[button][i] = int8_t(n);
		if (m_coil[n].holds++) continue;   // held by another button already
		const int low = hold_coil(n);
		for (const int k : { n, low }) {
			if (k < 0) continue;
			coil &c = m_coil[k];
			c.used = c.flipping = true;
			c.mode = coil::PULSE;
			c.level = 255;
			c.pulse_end = now + (c.pulse_ms ? c.pulse_ms : DEFAULT_PULSE_MS);
			m_stats.pulses++;
		}
	}
}

void spooky_pinheck::release(int button)
{
	for (int i = 0; i < 4; i++) {
		const int n = m_held[button][i];
		if (n < 0) continue;
		m_held[button][i] = -1;
		coil &c = m_coil[n];
		if (c.holds && --c.holds == 0) {
			const int low = hold_coil(n);
			c.flipping = false;
			coil_off(n);
			if (low >= 0 && m_coil[low].flipping) {
				m_coil[low].flipping = false;
				coil_off(low);
			}
		}
	}
}

void spooky_pinheck::release_all()
{
	for (int b = 0; b < SWITCHES; b++) release(b);
}

// ------------------------------------------------------------------------------------------------ lamps
void spooky_pinheck::set_lamps(int which, int count, lamp::mode_t mode, const uint8_t rgb[3], uint8_t speed, double now)
{
	m_stats.led_commands++;
	for (int i = 0; i < std::max(count, 1); i++) {
		const int k = which + i;
		if (k < 0 || k >= LIGHTS) break;
		lamp &l = m_lamp[k];
		if (mode == lamp::FADE) base_colour(k, now, l.from);
		l.mode = mode;
		std::memcpy(l.rgb, rgb, 3);
		l.speed = speed;
		l.since = now;
	}
}

void spooky_pinheck::base_colour(int index, double now, uint8_t rgb[3]) const
{
	const lamp &l = m_lamp[index];
	double k = 1;
	switch (l.mode) {
	case lamp::SOLID:
		break;
	case lamp::BLINK: {
		// one counter for every lamp: lamps blinking at one speed blink together
		const double half = l.speed * BLINK_STEP_MS;
		k = std::fmod(std::max(now, 0.0), 2 * half) < half ? 1 : 0;
		break;
	}
	case lamp::PULSE: {
		const double cycle = PULSE_CYCLE_MS / l.speed, at = std::fmod(std::max(now, 0.0), cycle) / cycle;
		k = at < 0.5 ? 2 * at : 2 - 2 * at;
		break;
	}
	case lamp::FADE: {
		const double t = std::min(1.0, std::max(0.0, (now - l.since) / FADE_STEP_MS * l.speed / 255.0));
		for (int c = 0; c < 3; c++) rgb[c] = uint8_t(std::lround(l.from[c] + (l.rgb[c] - l.from[c]) * t));
		return;
	}
	}
	for (int c = 0; c < 3; c++) rgb[c] = uint8_t(std::lround(l.rgb[c] * k));
}

void spooky_pinheck::led(int index, uint8_t rgb[3], double now) const
{
	if (index < 0 || index >= LIGHTS) {
		rgb[0] = rgb[1] = rgb[2] = 0;
		return;
	}
	const uint8_t *show = m_show[index];
	if (m_show_mode == 1 || (m_show_mode == 2 && (show[0] | show[1] | show[2]))) std::memcpy(rgb, show, 3);
	else base_colour(index, now, rgb);
}

uint8_t spooky_pinheck::cabinet_lights() const
{
	// on when the bit is clear, as the Warden reports its own
	const auto lit = [this](const button_light &b) {
		if (b.mode == 1) return true;
		if (b.mode != 2) return false;
		const double cycle = double(b.off_ms) + b.on_ms;
		return cycle > 0 && std::fmod(std::max(m_now, 0.0), cycle) >= b.off_ms;
	};
	return uint8_t((lit(m_start) ? 0 : 1) | (lit(m_launch) ? 0 : 2));
}

// ------------------------------------------------------------------------------------------------ the game's commands
void spooky_pinheck::command(uint8_t op, const uint8_t *p, int n, double now)
{
	const auto b = [p, n](int i) -> uint8_t { return i < n ? p[i] : 0; };
	const auto colour = [p, n](int i, uint8_t rgb[3]) {
		for (int c = 0; c < 3; c++) rgb[c] = i + c < n ? p[i + c] : 0;
	};
	const int which = b(0);
	uint8_t rgb[3];
	switch (op) {
	// ---- what the game asks
	case 0: {
		uint8_t r[2 + sizeof(NAME)] = { BOARD_SYNC, 0 };
		std::memcpy(r + 2, NAME, sizeof(NAME));
		send(r, sizeof(r));
		break;
	}
	case 1:
	case 2: {
		uint8_t r[7] = { BOARD_SYNC, op };
		std::memcpy(r + 2, op == 1 ? FIRMWARE : API, 5);
		send(r, sizeof(r));
		break;
	}
	case 111: {   // the coil fault the board started with: FF FF FF for none
		const uint8_t r[5] = { BOARD_SYNC, 111, 0xFF, 0xFF, 0xFF };
		send(r, sizeof(r));
		break;
	}
	case 32: {    // its banks' voltages, for a log line
		const uint8_t r[7] = { BOARD_SYNC, 32, 0, 0, 0, 0, 0 };
		send(r, sizeof(r));
		break;
	}
	case 88: {    // a switch's level
		const uint8_t r[4] = { BOARD_SYNC, 88, uint8_t(which), uint8_t(which < SWITCHES ? m_switch[which] : 0) };
		send(r, sizeof(r));
		if (which < SWITCHES) m_owed[which] = 0;
		break;
	}
	case 89: {    // the changes since the game last heard, then the mark of their end
		int sent = 0;
		for (int i = 0; i < SWITCHES && sent < DRAIN_MAX; i++)
			if (m_owed[i]) {
				push_switch(i);
				sent++;
			}
		const uint8_t end[3] = { BOARD_SYNC, 89, 0x7F };
		send(end, sizeof(end));
		break;
	}
	case 87:      // 0: the game asks for the switches; 1: the board tells it each change
		m_report = b(0) ? 1 : 0;
		if (m_report)
			for (int i = 0; i < SWITCHES; i++)
				if (m_owed[i]) push_switch(i);
		break;

	// ---- the board's flash
	case 42:
		m_nvm_at = be32(p);
		m_half = 0;
		break;
	case 43: {    // half a page; the board answers once the page's two halves are written
		const uint32_t at = m_nvm_at + 32u * uint32_t(m_half);
		for (int i = 0; i < n && at + uint32_t(i) < NVM_SIZE; i++) m_nvm[at + uint32_t(i)] = p[i];
		if (++m_half == 2) {
			m_half = 0;
			const uint8_t r[2] = { BOARD_SYNC, 43 };
			send(r, sizeof(r));
		}
		break;
	}
	case 37: {    // a row of 64 bytes erased
		const uint32_t at = n >= 4 ? be32(p) : 0;
		for (uint32_t i = 0; i < 64 && at + i < NVM_SIZE; i++) m_nvm[at + i] = 0xFF;
		const uint8_t r[2] = { BOARD_SYNC, 37 };
		send(r, sizeof(r));
		break;
	}
	case 40: {    // 32 bytes read
		const uint32_t at = n >= 4 ? be32(p) : 0;
		uint8_t r[2 + 32] = { BOARD_SYNC, 40 };
		for (uint32_t i = 0; i < 32; i++) r[2 + i] = at + i < NVM_SIZE ? m_nvm[at + i] : 0xFF;
		send(r, sizeof(r));
		break;
	}

	// ---- coils
	case 24:      // its pulse time
		if (which < COILS) {
			m_coil[which].pulse_ms = b(1);
			m_coil[which].used = true;
		}
		break;
	case 17:      // its hold time after a pulse (65535: until it is turned off)
		if (which < COILS) {
			m_coil[which].hold_ms = uint16_t(b(1) << 8 | b(2));
			m_coil[which].used = true;
		}
		break;
	case 19:      // its hold PWM: on for so many of each period's ticks. The board refuses on more than the period
		if (which < COILS && b(1) <= b(2)) {
			m_coil[which].hold_on = b(1);
			m_coil[which].hold_period = b(2);
			m_coil[which].used = true;
		}
		break;
	case 23:
		if (which < COILS) pulse(which, b(1), now);
		break;
	case 18:      // on and off by itself, so many ms each, until it is turned off
		if (which < COILS && m_power && !m_coil[which].flipping) {
			coil &c = m_coil[which];
			const unsigned on = b(1), off = b(2);
			c.used = true;
			c.mode = coil::STEADY;
			c.level = on + off ? uint8_t(255u * on / (on + off)) : 0;
		}
		break;
	case 22:
		if (which < COILS && !m_coil[which].flipping) coil_off(which);
		break;
	case 96:      // the coils' power
		m_power = b(0) != 0;
		if (!m_power) {
			release_all();
			for (int i = 0; i < COILS; i++) {
				m_coil[i].flipping = false;
				m_coil[i].holds = 0;
				coil_off(i);
			}
			for (autoaction &a : m_auto) a.due = -1;
		}
		break;

	// ---- the board's own rules: flippers, and coils fired from a switch
	case 30:      // a flipper button and the coils it drives (FF: none)
		if (which >= FIRST_BUTTON && which <= LAST_BUTTON) {
			release(which);
			for (int i = 0; i < 4; i++) m_buttons[which][i] = int8_t(b(1 + i) < COILS ? b(1 + i) : -1);
		}
		break;
	case 31:      // a flipper's hold coil, when not the one after its power coil
		if (which < COILS) m_coil[which].next = b(1) < COILS ? b(1) : -1;
		break;
	case 93:      // a power coil armed as a flipper (not 0), or taken back (0)
		if (which < COILS) {
			m_coil[which].flip_type = b(1);
			if (!b(1))
				for (int s = 0; s < SWITCHES; s++)
					for (int i = 0; i < 4; i++)
						if (m_held[s][i] == which) {
							m_held[s][i] = int8_t(-1);
							if (m_coil[which].holds) m_coil[which].holds--;
						}
			if (!b(1) && !m_coil[which].holds && m_coil[which].flipping) {
				const int low = hold_coil(which);
				m_coil[which].flipping = false;
				coil_off(which);
				if (low >= 0) {
					m_coil[low].flipping = false;
					coil_off(low);
				}
			}
		}
		break;
	case 94:      // its end-of-stroke switch, which ends the pulse
		if (b(1) < COILS) m_coil[b(1)].eos = which < SWITCHES ? which : -1;
		break;
	case 97:      // the flipper rules on or off
		m_flippers = b(0) != 0;
		if (!m_flippers) release_all();
		break;
	case 91:      // a coil fired as a switch closes (64) or opens (32), after a delay
		if (which < SWITCHES) {
			autoaction &a = m_auto[which];
			a.coil = b(1) < COILS ? b(1) : -1;
			a.delay_ms = uint16_t(b(2) << 8 | b(3));
			a.trigger = b(4) == TRIGGER_CLOSE || b(4) == TRIGGER_OPEN ? b(4) : 0;
			a.due = -1;
		}
		break;
	case 92:
		if (which < SWITCHES) m_auto[which] = autoaction();
		break;

	// ---- the lamp and flasher bank
	case 11:
	case 12:
		if (which < BANK) {
			m_bank[which] = op == 11 ? 255 : 0;
			m_bank_used[which] = 1;
		}
		break;

	// ---- the RGB lamps: R, G, B
	case 48:      // a colour on so many lamps from one (black: off)
		colour(1, rgb);
		set_lamps(which, b(4), lamp::SOLID, rgb, 1, now);
		break;
	case 49:      // blinking, or pulsing; the board refuses a speed of 0
	case 50:
		if (b(4)) {
			colour(1, rgb);
			set_lamps(which, b(5), op == 49 ? lamp::BLINK : lamp::PULSE, rgb, b(4), now);
		}
		break;
	case 51:      // a chase: the colour on so many lamps
		colour(1, rgb);
		set_lamps(which, b(4), lamp::SOLID, rgb, 1, now);
		break;
	case 55:      // a fade: in from dark (six bytes, the speed last), or from its colour now (five, the step last)
		colour(1, rgb);
		if (n >= 6) {
			if (b(5) && which < LIGHTS) {
				set_lamps(which, 1, lamp::FADE, rgb, b(5), now);
				std::memset(m_lamp[which].from, 0, 3);
			}
		} else if (b(4)) set_lamps(which, 1, lamp::FADE, rgb, b(4), now);
		else set_lamps(which, 1, lamp::SOLID, rgb, 1, now);
		break;
	case 58:      // the lamps' two chains: where each ends
		m_light_count = std::min(int(b(1)) + 1, int(LIGHTS));
		break;
	case 60:
		m_light_count = std::min(int(b(0)), int(LIGHTS));
		break;

	// ---- a light show the game streams: 20 lamps a frame, B, G, R (the other way round from the lamps' own colours)
	case 62:
		for (int i = 0; i < 20; i++) {
			const int k = which + i, at = 1 + 3 * i;
			if (k >= LIGHTS || at + 2 >= n) break;
			m_show[k][0] = p[at + 2];
			m_show[k][1] = p[at + 1];
			m_show[k][2] = p[at];
		}
		break;
	case 63:      // the show over every lamp (1), over those it does not leave dark (2), or off (0)
		m_show_mode = b(0) == 1 ? 1 : b(0) ? 2 : 0;
		if (!m_show_mode) std::memset(m_show, 0, sizeof(m_show));
		break;
	case 61:      // a show's frame complete: its parts are already on the lamps
		break;

	// ---- the start and launch buttons' lights: off, on, blinking (off for so long, then on)
	case 106:
	case 108:
		(op == 106 ? m_start : m_launch).mode = b(0) <= 2 ? b(0) : 0;
		break;
	case 107:
	case 109: {
		button_light &l = op == 107 ? m_start : m_launch;
		l.off_ms = uint16_t(b(0) << 8 | b(1));
		l.on_ms = uint16_t(b(2) << 8 | b(3));
		break;
	}

	// ---- servos: an angle, reached over so many ms
	case 123:
		if (which < SERVOS) {
			servo_state &s = m_servo[which];
			const int at = servo(which);
			s.from = at >= 0 ? at : b(1);
			s.to = b(1);
			s.start = now;
			s.ms = double(b(2) << 8 | b(3));
			s.set = s.on = true;
		}
		break;
	case 126:
		if (which < SERVOS) m_servo[which].on = false;
		break;

	// ---- settings with no effect here: currents, ramps, debounce, the watchdog, motors' setup, chases' speed
	case 15: case 16: case 25: case 26: case 28: case 29: case 33: case 53: case 54: case 56: case 64: case 66: case 68:
	case 75: case 79: case 80: case 81: case 82: case 98: case 101: case 102: case 104: case 105: case 112: case 127:
		break;
	default:
		m_unknown_opcode = 0x100 | op;
		break;
	}
}

// ------------------------------------------------------------------------------------------------ switches, time
void spooky_pinheck::set_switch(int number, bool closed, double now)
{
	if (number < 0 || number >= SWITCHES) return;
	update(now);
	const uint8_t v = closed ? 1 : 0;
	if (m_switch[number] == v) return;
	m_switch[number] = v;
	// the game hears of it: at once once it asked to be told, else when it asks. Before it has spoken it reads every
	// switch at its start
	if (m_seen) {
		if (m_report) push_switch(number);
		else m_owed[number] = 1;
	}
	// the board's own rules
	if (v) {
		press(number, now);
		for (coil &c : m_coil)
			if (c.flipping && c.mode == coil::PULSE && c.flip_type && c.eos == number) {
				c.mode = coil::HOLD;
				c.level = hold_level(c);
				c.hold_end = -1;
			}
	} else release(number);
	autoaction &a = m_auto[number];
	if (a.trigger && a.coil >= 0 && m_power && (a.trigger == TRIGGER_CLOSE) == (v != 0)) a.due = now + a.delay_ms;
	update(now);
}

void spooky_pinheck::update(double now)
{
	m_now = now;
	for (autoaction &a : m_auto)
		if (a.due >= 0 && now >= a.due) {
			a.due = -1;
			pulse(a.coil, 0, now);
		}
	for (coil &c : m_coil) {
		if (c.mode == coil::PULSE && now >= c.pulse_end) {
			if (c.flipping) {   // held at its PWM while its button is in
				c.mode = coil::HOLD;
				c.level = hold_level(c);
				c.hold_end = -1;
			} else hold_or_off(c, c.pulse_end);
		}
		if (c.mode == coil::HOLD && c.hold_end >= 0 && now >= c.hold_end) {
			c.mode = coil::OFF;
			c.level = 0;
		}
	}
}

// ------------------------------------------------------------------------------------------------ outputs
uint8_t spooky_pinheck::output_level(int number) const
{
	if (number >= 0 && number < COILS) return m_coil[number].level;
	if (number >= BANK_OUTPUT && number < BANK_OUTPUT + BANK) return m_bank[number - BANK_OUTPUT];
	return 0;
}

bool spooky_pinheck::output_used(int number) const
{
	if (number >= 0 && number < COILS) return m_coil[number].used || m_coil[number].flip_type;
	if (number >= BANK_OUTPUT && number < BANK_OUTPUT + BANK) return m_bank_used[number - BANK_OUTPUT] != 0;
	return false;
}

int spooky_pinheck::servo(int number) const
{
	if (number < 0 || number >= SERVOS || !m_servo[number].set || !m_servo[number].on) return -1;
	const servo_state &s = m_servo[number];
	const double t = s.ms > 0 ? std::min(1.0, std::max(0.0, (m_now - s.start) / s.ms)) : 1.0;
	return int(std::lround(s.from + (s.to - s.from) * t));
}

bool spooky_pinheck::autoactions_on() const
{
	if (!m_power) return false;
	for (const autoaction &a : m_auto)
		if (a.trigger && a.coil >= 0) return true;
	return false;
}

int spooky_pinheck::flipper_rule(int k, int *button, int *high, int *low, int *eos) const
{
	for (int s = FIRST_BUTTON; s <= LAST_BUTTON; s++)
		for (int i = 0; i < 4; i++) {
			const int n = m_buttons[s][i];
			if (n < 0 || !m_coil[n].flip_type) continue;
			if (k-- > 0) break;
			*button = s;
			*high = n;
			*low = hold_coil(n);
			*eos = m_coil[n].eos;
			return 1;
		}
	return 0;
}
