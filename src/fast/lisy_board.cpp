// license:BSD-3-Clause

// PinMAME FAST subsystem - an I/O board that speaks LISY (see lisy_board.h).

#include "lisy_board.h"

#include <algorithm>
#include <cstdio>

namespace fast {

namespace {

// a command's operands: how many bytes, -1 for a command that is not one; the four whose size is in them are size_of's
int operands(int c)
{
	switch (c) {
	case 0: case 1: case 2: case 3: case 4: case 5: case 6: case 8: case 9: case 19: case 41: case 100: case 101: case 102:
		return 0;
	case 7: case 10: case 11: case 12: case 20: case 21: case 22: case 23: case 40: case 51:
		return 1;
	case 24: case 25: case 37: case 50: case 54: case 64:
		return 2;
	case 65:
		return 3;
	case 26:
		return 4;
	case 60:
		return 10;
	default:
		return -1;
	}
}

constexpr int k_max_changes = 1024;   // a game that does not ask: the oldest are dropped

} // namespace

lisy_board::lisy_board(const lisy_machine &m) : m_machine(m)
{
	m_inverted.assign(size_t(m.switches), 0);
	for (const int n : m.inverted)
		if (n >= 0 && n < m.switches) m_inverted[size_t(n)] = 1;
	m_line = m_inverted;   // every switch inactive
	m_channel.resize(size_t(m.lights));
	for (int n = 0; n < m.lights; n++) {
		const int led = n - n % 3;
		int c = n;
		for (const auto &g : m.grb)
			if (led >= g.first && led + 2 <= g.second) c = led + (n % 3 == 0 ? 1 : n % 3 == 1 ? 0 : 2);
		m_channel[size_t(n)] = c;
	}
	reset();
}

void lisy_board::reset()
{
	m_solenoid.assign(size_t(m_machine.solenoids), solenoid());
	m_rule.assign(size_t(m_machine.solenoids), rule());
	m_light.assign(size_t(m_machine.lights), light());
	m_changed.clear();
	m_fed_ms = -1;
	m_gap_ms = 0;
}

// ---------------------------------------------------------------------------------------------------- the game's side

int lisy_board::size_of(size_t at) const
{
	const size_t have = m_in.size() - at;
	const int c = m_in[at];
	size_t size;
	if (c == 13) {
		if (have < 6) return 0;
		size = 6 + size_t(m_in[at + 5]);
	} else if (c >= 30 && c <= 36) {
		if (have < 2) return 0;
		size = 2 + size_t(m_in[at + 1]);
	} else if (c == 52 || c == 53) {
		// the track and the option first, either of which may be 0
		size_t end = at + 3;
		while (end < m_in.size() && m_in[end]) end++;
		if (end >= m_in.size()) return 0;
		size = end + 1 - at;
	} else {
		size = 1 + size_t(std::max(operands(c), 0));
	}
	return have >= size ? int(size) : 0;
}

void lisy_board::write(const uint8_t *data, size_t size, double now_ms)
{
	m_in.insert(m_in.end(), data, data + size);
	size_t at = 0;
	while (at < m_in.size()) {
		const int n = size_of(at);
		if (!n) break;
		command(m_in[at], m_in.data() + at + 1, size_t(n) - 1, now_ms);
		at += size_t(n);
	}
	m_in.erase(m_in.begin(), m_in.begin() + std::ptrdiff_t(at));
}

std::string lisy_board::take()
{
	std::string s;
	s.swap(m_out);
	return s;
}

void lisy_board::command(int c, const uint8_t *d, size_t n, double now_ms)
{
	m_commands[c]++;
	const int s = n ? d[0] : -1;
	switch (c) {
	case 0: say("APC"); break;
	case 1: say("1.00"); break;
	case 2: say("0.12"); break;
	case 3: case 5: case 6: say(0); break;
	case 4: say(m_machine.solenoids); break;
	case 7: say(0); say(0); break;
	case 8: say(""); break;
	case 9: say(m_machine.switches); break;
	case 10: say(2); break;
	case 11: case 12: case 30: case 31: case 32: case 33: case 34: case 35: case 36: case 37: break;
	case 50: case 51: case 52: case 53: case 54: case 65: break;
	case 13: {
		const int first = d[0] << 8 | d[1], count = d[4];
		// MPF sends the time's high byte as the time / 255, not / 256: 255 ms comes as 1, 255
		int fade = d[2] << 8 | d[3];
		if (fade / 255 != d[2]) fade -= 256;
		m_light_batches++;
		for (int i = 0; i < count; i++) {
			if (first + i >= m_machine.lights) { m_bad++; break; }
			light &l = m_light[size_t(first + i)];
			l.from = light_at(l, now_ms);
			l.to = d[5 + i] / 255.0;
			l.start_ms = now_ms;
			l.fade_ms = std::max(fade, 0);
		}
		break;
	}
	case 19: say(m_machine.lights >> 8); say(m_machine.lights & 0xff); break;
	case 20: say(!valid(s) ? 2 : level(s, now_ms) > 0 ? 1 : 0); break;
	case 21:
		if (!valid(s)) { m_bad++; break; }
		fire(m_solenoid[size_t(s)], 0, 0, 1, now_ms);
		break;
	case 22:
		if (!valid(s)) { m_bad++; break; }
		off(m_solenoid[size_t(s)], now_ms);
		m_rule[size_t(s)].on = false;
		break;
	case 23:
		if (!valid(s)) { m_bad++; break; }
		fire(m_solenoid[size_t(s)], m_solenoid[size_t(s)].pulse_ms, 1, 0, now_ms);
		break;
	case 24: case 25:
		if (!valid(s)) { m_bad++; break; }
		(c == 24 ? m_solenoid[size_t(s)].pulse_ms : m_solenoid[size_t(s)].rest_ms) = d[1];
		break;
	case 26:
		if (!valid(s)) { m_bad++; break; }
		fire(m_solenoid[size_t(s)], d[1], d[2] / 255.0, d[3] / 255.0, now_ms);
		break;
	case 40: {
		if (s >= m_machine.switches) { say(2); break; }
		// told here: its changes so far are no news
		m_changed.erase(std::remove_if(m_changed.begin(), m_changed.end(), [s](const std::pair<int, bool> &x) { return x.first == s; }), m_changed.end());
		say(m_line[size_t(s)]);
		break;
	}
	case 41:
		if (m_changed.empty()) { say(127); break; }
		say(m_changed.front().first | (m_changed.front().second ? 0x80 : 0));
		m_changed.pop_front();
		break;
	case 60: {
		if (!valid(s)) { m_bad++; break; }
		rule &r = m_rule[size_t(s)];
		if (r.on) off(m_solenoid[size_t(s)], now_ms);   // the old rule's end is its solenoid's
		r = rule();
		for (int i = 0; i < 3; i++) { r.sw[i] = d[1 + i]; r.flags[i] = d[7 + i] & 3; }
		r.pulse_ms = d[4];
		r.pulse_level = d[5];
		r.hold_level = d[6];
		break;
	}
	case 64: say(0); break;
	case 100:
		reset();
		if (log) log("the game reset the board");
		say(0);
		break;
	case 101:
		if (m_fed_ms >= 0) m_gap_ms = std::max(m_gap_ms, now_ms - m_fed_ms);
		m_fed_ms = now_ms;
		say(0);
		break;
	case 102: say(0); break;
	default:
		if (!m_unknown++ && log) log("a command the board does not know: " + std::to_string(c));
		break;
	}
}

// ---------------------------------------------------------------------------------------------------- the playfield

bool lisy_board::fire(solenoid &s, double ms, double pulse_level, double hold_level, double now_ms)
{
	if (s.rest_ms && now_ms < s.ready_ms) { m_rested++; return false; }
	s.until_ms = now_ms + ms;
	s.pulse_level = pulse_level;
	s.hold_level = hold_level;
	s.ready_ms = s.until_ms + s.rest_ms;
	s.pulses++;
	return true;
}

void lisy_board::off(solenoid &s, double now_ms)
{
	if (s.hold_level > 0 || now_ms < s.until_ms) s.ready_ms = now_ms + s.rest_ms;
	s.until_ms = std::min(s.until_ms, now_ms);
	s.hold_level = 0;
}

void lisy_board::set_active(int id, bool active, double now_ms)
{
	if (id < 0 || id >= m_machine.switches || switch_active(id) == active) return;
	const bool line = active != (m_inverted[size_t(id)] != 0);
	m_line[size_t(id)] = line;
	if (int(m_changed.size()) >= k_max_changes) m_changed.pop_front();
	m_changed.emplace_back(id, line);
	for (int n = 0; n < m_machine.solenoids; n++) {
		rule &r = m_rule[size_t(n)];
		for (int i = 0; i < 3; i++) {
			if (!r.flags[i] || (r.sw[i] & 0x7f) != id) continue;
			const bool now_active = line != ((r.sw[i] & 0x80) != 0);
			solenoid &s = m_solenoid[size_t(n)];
			if (now_active && (r.flags[i] & 1)) {
				if (!fire(s, r.pulse_ms, r.pulse_level / 255.0, r.hold_level / 255.0, now_ms)) continue;
				r.on = true;
				m_rule_fires++;
			} else if (!now_active && (r.flags[i] & 2) && r.on) {
				off(s, now_ms);
				r.on = false;
			}
		}
	}
}

bool lisy_board::switch_active(int id) const
{
	return id >= 0 && id < m_machine.switches && (m_line[size_t(id)] != 0) != (m_inverted[size_t(id)] != 0);
}

double lisy_board::level(int n, double now_ms) const
{
	if (!valid(n) || !watchdog_running(now_ms)) return 0;
	const solenoid &s = m_solenoid[size_t(n)];
	return now_ms < s.until_ms ? s.pulse_level : s.hold_level;
}

uint32_t lisy_board::take_pulses(int n)
{
	if (!valid(n)) return 0;
	const uint32_t p = m_solenoid[size_t(n)].pulses;
	m_solenoid[size_t(n)].pulses = 0;
	return p;
}

double lisy_board::light_at(const light &l, double now_ms)
{
	const double t = now_ms - l.start_ms;
	return t >= l.fade_ms ? l.to : t <= 0 ? l.from : l.from + (l.to - l.from) * t / l.fade_ms;
}

double lisy_board::lamp(int n, double now_ms) const
{
	return n >= 0 && n < m_machine.lights && watchdog_running(now_ms) ? light_at(m_light[size_t(m_channel[size_t(n)])], now_ms) : 0;
}

std::vector<int> lisy_board::ruled() const
{
	std::vector<int> v;
	for (int n = 0; n < m_machine.solenoids; n++)
		if (m_rule[size_t(n)].flags[0] | m_rule[size_t(n)].flags[1] | m_rule[size_t(n)].flags[2]) v.push_back(n);
	return v;
}

std::string lisy_board::summary() const
{
	uint64_t all = 0;
	for (const auto &c : m_commands) all += c.second;
	const auto polls = m_commands.find(41);
	char b[320];
	std::snprintf(b, sizeof b, "%llu commands (%llu switch polls, %llu light batches), %d rules, %llu fired by the board, %llu unknown, "
		"%llu out of range, %llu held back by a rest, longest without the watchdog %.0f ms", (unsigned long long)all, (unsigned long long)(polls == m_commands.end() ? 0 : polls->second),
		(unsigned long long)m_light_batches, int(ruled().size()), (unsigned long long)m_rule_fires, (unsigned long long)m_unknown, (unsigned long long)m_bad, (unsigned long long)m_rested, m_gap_ms);
	return b;
}

// ---------------------------------------------------------------------------------------------------- the machines

lisy_machine t3m_machine()
{
	lisy_machine m;
	m.switches = 96;
	m.solenoids = 48;
	m.lights = 1389;   // 433 LEDs: channels 0-509 and 600-1388
	m.inverted = { 1, 2, 9, 10, 18, 19, 20, 21, 32, 33, 35, 38, 39, 44, 47, 51, 56, 57, 59, 60, 61, 63 };
	m.grb = { { 0, 1388 } };
	return m;
}

lisy_machine spacehunt_machine()
{
	lisy_machine m;
	m.switches = 96;
	m.solenoids = 48;
	m.lights = 399;    // 127 LEDs: channels 0-221 and 240-398
	m.inverted = { 0, 1, 2, 7, 8, 9, 10, 15 };
	m.grb = { { 33, 35 }, { 42, 44 }, { 117, 221 }, { 240, 254 }, { 261, 326 }, { 339, 380 }, { 393, 398 } };
	return m;
}

bool lisy_machine_named(const std::string &name, lisy_machine &out)
{
	if (name == "t3m") out = t3m_machine();
	else if (name == "spacehunt") out = spacehunt_machine();
	else return false;
	return true;
}

} // namespace fast
