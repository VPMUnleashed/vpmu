// license:BSD-3-Clause

// Spooky Pinball's Warden board: see spooky_warden.h. Ported from Pinball Asset Decryptor's spkwarden.py,
// Copyright (c) 2026 David Vanderburgh, MIT License (THIRD_PARTY_NOTICES.md).

#include "spooky_warden.h"

#include <algorithm>

namespace {

constexpr uint8_t FROM_HOST = 0x3e, TO_HOST = 0x3c;

// Argument bytes after each opcode, from 128; -1: none of the board's
constexpr int8_t ARGUMENTS[] = {
	/* 128 */ 2, 1, 1, 2, 2, 1, -1, -1, 1, 0, 0, 0, 0, -1, 0, 5,
	/* 144 */ 4, 0, 3, 0, 2, 3, 0, 0, 1, 2, 2, 1, 1, 3, -1, 2,
	/* 160 */ 3, 2, -1, 2, 2, 2, 3, 3, 1, 1, 1, 4, 1, 4, 1, 3,
	/* 176 */ 2, 3, 2, 2, 3, 2, 4, 4, 3, 3, 1, 1, 1, 2, 1, 3,
	/* 192 */ 3, 3, 4, 4, 3, 3, 5, 5, 1, 0, -1, -1, -1, 1, 1, 1,
	/* 208 */ 4, 4, 4, 0, 0, 0, 0, 0, 0, 0, 5, 5, -1, -1, -1, -1,
	/* 224 */ 6,
};

uint32_t rgb(int r, int g, int b) { return uint32_t(r) << 16 | uint32_t(g) << 8 | uint32_t(b); }
uint32_t rgb8(uint8_t v) { return rgb((v >> 6) * 85, ((v >> 3) & 7) * 255 / 7, (v & 7) * 255 / 7); } // RRGGGBBB
uint32_t be32(const uint8_t *a) { return uint32_t(a[0]) << 24 | uint32_t(a[1]) << 16 | uint32_t(a[2]) << 8 | a[3]; }

uint32_t palette(uint8_t v) // the high nibble is the colour
{
	switch (v >> 4) {
	case 0: return 0;
	case 1: return 0x0000ff;
	case 2: return 0x00ff00;
	case 3: return 0xff8000;
	case 4: return 0xff0000;
	case 5: return 0x8000ff;
	case 6: return 0xffff00;
	case 8: return 0x00a0ff;
	case 9: return 0x60ff00;
	case 11: return 0x00ffff;
	}
	return 0xffffff;
}

} // namespace

int spooky_warden::argument_count(int op)
{
	return op >= 128 && op < 128 + int(sizeof(ARGUMENTS)) ? ARGUMENTS[op - 128] : -1;
}

// ---- the game's messages

void spooky_warden::host_bytes(const uint8_t *data, size_t size, uint64_t now)
{
	m_in.insert(m_in.end(), data, data + size);
	const size_t n = m_in.size();
	size_t i = 0;
	const auto next = [&](size_t from) { return size_t(std::find(m_in.begin() + ptrdiff_t(from), m_in.end(), FROM_HOST) - m_in.begin()); };
	while (i < n) {
		if (m_in[i] != FROM_HOST) { i = next(i); continue; }
		if (i + 1 >= n) break;
		const int op = m_in[i + 1], count = argument_count(op);
		if (count < 0) {
			if (m_unknown[op]++ == 0) log("unknown opcode " + std::to_string(op));
			i = next(i + 1);
			continue;
		}
		if (i + 2 + size_t(count) > n) break;
		m_messages++;
		message(op, m_in.data() + i + 2, now);
		i += 2 + size_t(count);
	}
	m_in.erase(m_in.begin(), m_in.begin() + ptrdiff_t(std::min(i, n)));
}

void spooky_warden::message(int op, const uint8_t *a, uint64_t now)
{
	switch (op) {
	case 152: send({ TO_HOST, 152, a[0], m_switch[a[0]] }); return;
	case 151: send({ TO_HOST, 151, 'W', 'A', 'R', 'D', 'E', 'N', 0 }); return; // the game's ping
	case 150: send({ TO_HOST, 150, 'V', 'P', 'M', 'U', ' ', 'W', 'a', 'r', 'd', 'e', 'n', 0 }); return;
	case 168: { // zeros from a board that was reset: the game configures every coil again
		const auto c = m_coilConfig.find(a[0]);
		const std::array<uint8_t, 4> v = c == m_coilConfig.end() ? std::array<uint8_t, 4>{} : c->second;
		send({ TO_HOST, 168, a[0], v[0], v[1], v[2], v[3] });
		return;
	}
	case 143: m_coilConfig[a[0]] = { a[1], a[2], a[3], a[4] }; return;
	case 145: m_coilConfig.clear(); return;
	case 132: case 133: case 148: case 149: case 166: fire(a[0], now); return;
	case 129: case 186: case 187: fire(a[0], now); hold(a[0], true); return;
	case 191: // pulse and hold for a time
		fire(a[0], now);
		hold(a[0], true);
		later(now + (uint64_t(a[1]) << 8 | a[2]), DUE_HOLD_END, a[0], m_holdGen[a[0]]);
		return;
	case 130: hold(a[0], false); return;
	case 131: // PWM: GI, flashers, holds
		if (!a[1]) hold(a[0], false);
		else if (!m_held[a[0]]) { fire(a[0], now); hold(a[0], true); }
		return;
	case 139: m_48v = true; return;
	case 140: m_48v = false; return;
	case 144: m_flippers[a[0]] = { a[1], a[2], a[3] }; return;
	case 142: m_flippers.clear(); return;
	case 146: m_actions[a[0]] = { a[1], a[2] }; return;
	case 147: m_actions.clear(); return;
	case 161: m_inverted[a[0]] = a[1] ? 1 : 0; return;
	case 188: m_startLamp = !(a[0] & 1); m_launchLamp = !(a[0] & 2); return; // a clear bit lights it
	case 153: m_servo[a[0]] = a[1]; return;
	case 154: return; // how many LEDs are on each bank
	}
	if (op >= 205 && op <= 217) stepper_message(op, a, now);
	else led_message(op, a);
}

void spooky_warden::led_message(int op, const uint8_t *a)
{
	bool overlay = false;
	mode how = mode::SOLID;
	uint32_t colour = 0;
	int first = a[0], count = 1;
	uint8_t speed = 0;
	switch (op) {
	case 172: case 173: case 174: case 175: case 176: case 177: case 178: case 179: case 180:
	case 181: case 182: case 185: case 193: case 195: case 197: case 199: case 219: overlay = true;
	}
	switch (op) {
	case 157: case 175: case 194: case 195: case 160: case 177: case 218: case 219: how = mode::BLINK; break;
	case 159: case 176: case 182: case 183: case 196: case 197: how = mode::BREATHE; break;
	case 163: case 164: case 178: case 179: how = mode::CHIRP; break;
	case 170: case 172: how = mode::RAINBOW; break;
	case 184: case 185: how = mode::CROSSFADE; break;
	}
	switch (op) {
	case 155: case 174: first = 0; count = LEDS; colour = rgb8(a[0]); break;
	case 157: case 175: speed = a[2]; colour = rgb8(a[1]); break;
	case 128: case 181: case 159: case 176: case 163: case 179: case 184: case 185: colour = rgb8(a[1]); break;
	case 160: case 177: speed = a[2]; colour = palette(a[1]); break;
	case 164: case 178: colour = palette(a[1]); break;
	case 167: case 180: colour = rgb((a[1] & 15) * 17, (a[2] >> 4) * 17, (a[2] & 15) * 17); break; // 12 bits
	case 170: case 172: colour = 0xffffff; break;
	case 218: case 219: speed = a[4]; colour = rgb(a[1], a[2], a[3]); break;
	case 171: case 173: case 182: case 183: colour = rgb(a[1], a[2], a[3]); break;
	case 194: case 195: speed = a[3]; count = a[1]; colour = rgb8(a[2]); break;
	case 192: case 193: case 196: case 197: count = a[1]; colour = rgb8(a[2]); break;
	case 198: case 199: count = a[1]; colour = rgb(a[2], a[3], a[4]); break;
	default: return; // the status LEDs, timeouts and the like: nothing a table shows
	}
	auto &layer = overlay ? m_overlay : m_led;
	for (int n = first; n < first + count && n < LEDS; n++)
		layer[size_t(n)] = colour ? light{ colour, how, speed } : light{};
}

uint32_t spooky_warden::shown(const light &l, uint64_t now)
{
	// The firmware's blink times are not known: half a period of 20 ms x speed is an estimate (the game's
	// default speed is 7). The other effects show their colour steadily
	if (l.how == mode::BLINK && l.speed && (now / (20u * l.speed)) & 1) return 0;
	return l.rgb;
}

uint32_t spooky_warden::led(int n, uint64_t now) const
{
	if (!valid(n)) return 0;
	const light &over = m_overlay[size_t(n)];
	return shown(over.rgb ? over : m_led[size_t(n)], now);
}

void spooky_warden::stepper_message(int op, const uint8_t *a, uint64_t now)
{
	switch (op) {
	case 209: m_stepSpeed = be32(a); break;
	case 210:
		m_stepTarget = be32(a);
		if (m_stepState != STEPPER_DISABLED) {
			const int64_t way = int64_t(m_stepTarget) - int64_t(m_stepMm);
			const int64_t ms = (way < 0 ? -way : way) * 1000 / int64_t(m_stepSpeed ? m_stepSpeed : 100);
			m_stepState = STEPPER_MOVING;
			later(now + uint64_t(std::clamp<int64_t>(ms, 200, 3000)), DUE_STEPPER, 0, m_stepTarget);
		}
		break;
	case 211:
		m_stepState = STEPPER_HOMING;
		m_stepTarget = 0;
		later(now + 1000, DUE_STEPPER, 0, m_stepTarget);
		break;
	case 212: send({ TO_HOST, 212, uint8_t(m_stepState) }); break;
	case 215: case 217: m_stepState = STEPPER_IDLE; break;
	case 216: m_stepState = STEPPER_DISABLED; break;
	}
}

// ---- coils

void spooky_warden::fire(int coil, uint64_t now)
{
	if (!valid(coil)) return;
	m_pulses[size_t(coil)]++;
	m_pulsedAt[size_t(coil)] = now + 1; // 0: never
}

void spooky_warden::hold(int coil, bool on)
{
	if (on) m_holdGen[size_t(coil)]++;
	m_held[size_t(coil)] = on;
}

bool spooky_warden::coil_on(int n, uint64_t now) const
{
	if (!valid(n)) return false;
	if (m_held[size_t(n)]) return true;
	if (m_pulsedAt[size_t(n)] && now + 1 - m_pulsedAt[size_t(n)] < PULSE_MS) return true;
	for (const auto &f : m_flippers)
		if (m_switch[size_t(f.first)] && n != 255 && (n == f.second.high || n == f.second.low)) return true;
	return false;
}

// ---- switches

void spooky_warden::put_switch(int n, bool on, uint64_t now)
{
	if (m_switch[size_t(n)] == uint8_t(on)) return;
	m_switch[size_t(n)] = on;
	send({ TO_HOST, uint8_t(on), uint8_t(n) });
	const auto flip = m_flippers.find(n);
	if (flip != m_flippers.end() && flip->second.eos != n && flip->second.eos < 96) // its end of stroke follows
		later(now + EOS_MS, on ? DUE_EOS_ON : DUE_EOS_OFF, flip->second.eos, 0);
	if (!on) return;
	m_madeAt[size_t(n)] = now;
	const auto act = m_actions.find(n); // slings and pops: the board fires them itself
	if (act != m_actions.end()) later(now + act->second.delay, DUE_FIRE, act->second.coil, 0);
	if (flip != m_flippers.end()) fire(flip->second.high, now);
}

void spooky_warden::set_switch(int n, bool on, uint64_t now)
{
	if (!valid(n) || m_wanted[size_t(n)] == uint8_t(on)) return;
	m_wanted[size_t(n)] = on;
	const uint32_t gen = ++m_pressGen[size_t(n)];
	// a cabinet button stays made for MIN_PRESS_MS; the flippers' and the playfield's open at once
	if (!on && n >= FIRST_CABINET && !m_flippers.count(n) && now - m_madeAt[size_t(n)] < MIN_PRESS_MS) {
		later(m_madeAt[size_t(n)] + MIN_PRESS_MS, DUE_RELEASE, n, gen);
		return;
	}
	put_switch(n, on, now);
}

void spooky_warden::tick(uint64_t now)
{
	for (size_t i = 0; i < m_due.size();) {
		if (m_due[i].at > now) { i++; continue; }
		const due d = m_due[i];
		m_due.erase(m_due.begin() + ptrdiff_t(i));
		switch (d.kind) {
		case DUE_RELEASE: if (d.gen == m_pressGen[size_t(d.n)]) put_switch(d.n, false, now); break;
		case DUE_EOS_ON: case DUE_EOS_OFF: m_wanted[size_t(d.n)] = d.kind == DUE_EOS_ON; put_switch(d.n, d.kind == DUE_EOS_ON, now); break;
		case DUE_FIRE: fire(d.n, now); break;
		case DUE_HOLD_END: if (d.gen == m_holdGen[size_t(d.n)]) hold(d.n, false); break;
		case DUE_STEPPER: if ((m_stepState == STEPPER_MOVING || m_stepState == STEPPER_HOMING) && d.gen == m_stepTarget) { m_stepMm = m_stepTarget; m_stepState = STEPPER_IDLE; } break;
		}
	}
}
