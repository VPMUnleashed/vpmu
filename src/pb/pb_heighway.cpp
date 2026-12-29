// license:BSD-3-Clause

// VPMU's Heighway Pinball boards (see pb_heighway.h)

#include "pb_heighway.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace vpmu_pb {

namespace {

// the game's board (0-3) of each line, and the digit that says so. The lines are given to the boards in order
const char k_location[k_hw_boards] = { '1', '2', '3', '0' };
// where a board's 8 outputs start in the outputs' numbers
const unsigned k_first_output[k_hw_boards] = { 0, 16, 24, 8 };

void say(std::vector<uint8_t> &out, const std::string &line)
{
	out.insert(out.end(), line.begin(), line.end());
	out.push_back('\n');
}

bool starts(const std::string &s, const char *word) { return !s.compare(0, strlen(word), word); }

} // namespace

const int heighway_alien_banks[k_hw_boards][3] = { { 30, 20, 0 }, { 25, 15, 20 }, { 20, 20, 0 }, { 50, 0, 0 } };

std::vector<stepper_mech> heighway_alien_steppers() { return { { 3, 5, 4, 450, 0, 5, 5, 0 } }; }

heighway::heighway(const int (&banks)[k_hw_boards][3], std::vector<stepper_mech> steppers) : m_steppers(std::move(steppers))
{
	int at = 0;
	for (unsigned b = 0; b < k_hw_boards; b++)
		for (unsigned k = 0; k < 3; k++) { m_bank_first[b][k] = at; m_bank_size[b][k] = banks[b][k]; at += banks[b][k]; }
	m_led.resize(size_t(at));
	m_lit.resize(size_t(at));
	for (const stepper_mech &m : m_steppers) {
		m_pos.push_back(m.start);
		m_lost.push_back(0);
		if (m.sw < k_switches) {
			m_mech[m.sw] = true;
			m_switch[m.sw] = m.start <= m.in_zone || m.start >= m.travel - m.out_zone;
		}
	}
}

std::string heighway::switches(unsigned b) const
{
	std::string s = "0:";
	for (unsigned i = 0; i < k_hw_board_switches; i++) s += m_switch[b * k_hw_board_switches + i] ? '0' : '1'; // an input is high until its switch pulls it down
	return s;
}

void heighway::restart_link(unsigned line)
{
	std::lock_guard<std::mutex> l(m_mu);
	if (line >= k_hw_boards) return;
	m_board[line].in.clear();
	m_board[line].out.clear();
	m_board[line].notify = false;
}

void heighway::receive(unsigned line, const uint8_t *bytes, size_t n, std::vector<uint8_t> &answers)
{
	if (line >= k_hw_boards) return;
	std::lock_guard<std::mutex> l(m_mu);
	std::string &in = m_board[line].in;
	for (size_t i = 0; i < n; i++) {
		if (bytes[i] != '\n') { if (bytes[i] != '\r' && in.size() < 128) in += char(bytes[i]); continue; }
		if (!in.empty()) command(line, in, answers);
		in.clear();
	}
}

void heighway::command(unsigned b, const std::string &line, std::vector<uint8_t> &answers)
{
	io_board &board = m_board[b];
	m_counts.lines++;
	int x = 0, y = 0, z = 0;
	if (line == "RST" || starts(line, "RBT")) {
		board.notify = board.power = false;
		m_ops.push_back({ what::reset, b, 0, 0, 0, 0 });
		m_counts.resets++;
		if (line != "RST") say(answers, "OK");
		say(answers, "Initialized");
		return;
	}
	bool known = true;
	if (starts(line, "LU") && line.size() >= 6) {
		const unsigned bank = unsigned(line[2] - '0'), index = unsigned((line[3] - '0') * 10 + line[4] - '0');
		if (line.size() >= 8) {
			auto part = [&](size_t i) { const int v = (line[i] - '0') & 63; return v << 2 | v >> 4; };
			led_op(b, bank, index, what::colour, part(5) << 16 | part(6) << 8 | part(7));
		} else led_op(b, bank, index, what::light, line[5] == '+');
	}
	else if (line == "VER") say(answers, "1010");
	else if (line == "LOC") say(answers, std::string(1, k_location[b]));
	else if (starts(line, "RDG")) say(answers, switches(b));
	else if (sscanf(line.c_str(), "STC %d %d %d", &x, &y, &z) == 3) m_ops.push_back({ what::fire, b, x, y, z, 0 });
	else if (sscanf(line.c_str(), "SPC %d", &x) == 1) m_ops.push_back({ what::stop, b, x, 0, 0, 0 });
	else if (starts(line, "SOS ")) m_ops.push_back({ what::outputs, b, int(strtoul(line.c_str() + 4, nullptr, 16) & 0xffff), 0, 0, 0 });
	else if (sscanf(line.c_str(), "SLCC %d %d %x", &x, &y, reinterpret_cast<unsigned *>(&z)) == 3) led_op(b, unsigned(x), unsigned(y), what::colour, z);
	else if (sscanf(line.c_str(), "SLC %d %x", &y, reinterpret_cast<unsigned *>(&z)) == 2) led_op(b, 1, unsigned(y), what::colour, z);
	else if (sscanf(line.c_str(), "SLMC %d %d O%c", &x, &y, reinterpret_cast<char *>(&z)) == 3) led_op(b, unsigned(x), unsigned(y), what::light, char(z) == 'N');
	else if (sscanf(line.c_str(), "SLM %d O%c", &y, reinterpret_cast<char *>(&z)) == 2) led_op(b, 1, unsigned(y), what::light, char(z) == 'N');
	else if (line == "ECO" || line == "DCO") {
		board.power = line[0] == 'E';
		m_ops.push_back({ what::power, b, board.power, 0, 0, 0 });
	}
	else if (starts(line, "SSN ")) board.notify = line == "SSN ON";
	else if (starts(line, "RVI")) {
		// the inputs its test page shows (70 V twice, 12 V twice, the LEDs' and the logic's 5 V), as a cabinet has them
		static const char *const volts[] = { "70.0V", "70.0V", "12.0V", "12.0V", "5.0V", "5.0V" };
		const int i = atoi(line.c_str() + 3);
		say(answers, i >= 1 && i <= 6 ? volts[i - 1] : "0.0V");
	}
	else if (line == "RCS") say(answers, "0");
	else known = starts(line, "SLE") || starts(line, "PWM") || starts(line, "SCH") || starts(line, "SLL") || starts(line, "RFU") || starts(line, "BTL");
	if (!known) {
		m_counts.unknown++;
		const std::string word = line.substr(0, 3);
		if (std::find(m_told.begin(), m_told.end(), word) == m_told.end()) {
			m_told.push_back(word);
			if (on_unknown) on_unknown(b, line);
		}
	}
	say(answers, "OK");
}

void heighway::led_op(unsigned b, unsigned bank, unsigned index, what w, int value)
{
	if (bank < 1 || bank > 3 || index < 1 || int(index) > m_bank_size[b][bank - 1]) return;
	m_counts.leds++;
	m_ops.push_back({ w, b, m_bank_first[b][bank - 1] + int(index) - 1, value, 0, 0 });
}

void heighway::tick(double now_ms)
{
	std::vector<std::pair<unsigned, bool>> coils;
	{
		std::lock_guard<std::mutex> l(m_mu);
		m_doing.swap(m_ops);
		// a coil that ran out is off, before the commands that came meanwhile
		auto off = [&](unsigned c) { if (m_coil[c].on) { m_coil[c].on = false; coils.push_back({ c, false }); } };
		for (unsigned c = 0; c < k_coils; c++) if (m_coil[c].on && now_ms >= m_coil[c].end) off(c);
		for (const op &o : m_doing) {
			if (o.w == what::fire || o.w == what::stop) {
				if (o.a < 1 || o.a > int(k_hw_board_coils)) continue;
				const unsigned c = o.board * k_hw_board_coils + unsigned(o.a) - 1;
				if (o.w == what::stop) { m_counts.stops++; off(c); continue; }
				coil &k = m_coil[c];
				k.used = true;
				if (!m_board[o.board].power) continue;
				m_counts.fires++;
				k.percent = unsigned(std::clamp(o.c, 0, 100));
				k.end = now_ms + o.b;
				if (k.percent == 0 || o.b <= 0) off(c);
				else if (!k.on) { k.on = true; coils.push_back({ c, true }); }
			} else if (o.w == what::reset || (o.w == what::power && !o.a)) {
				for (unsigned c = o.board * k_hw_board_coils; c < (o.board + 1) * k_hw_board_coils; c++) off(c);
				if (o.w == what::reset) apply(o, now_ms);
			} else apply(o, now_ms);
		}
		m_doing.clear();
	}
	if (on_coil) for (const auto &c : coils) on_coil(c.first, c.second, false);
}

void heighway::apply(const op &o, double)
{
	switch (o.w) {
	case what::reset:
		m_board[o.board].outputs = 0;   // not a step: the driver loses its power with the board
		for (int i = m_bank_first[o.board][0]; i < m_bank_first[o.board][2] + m_bank_size[o.board][2]; i++) { m_led[size_t(i)] = rgb_led(); m_lit[size_t(i)] = false; }
		break;
	case what::outputs: set_outputs(o.board, uint32_t(o.a)); break;
	case what::colour: {
		rgb_led &l = m_led[size_t(o.a)];
		l.r = uint8_t(o.b >> 16); l.g = uint8_t(o.b >> 8); l.b = uint8_t(o.b);
		l.used = true;
		m_lit[size_t(o.a)] = true;
		break;
	}
	case what::light:
		if (o.b && !m_led[size_t(o.a)].used) { rgb_led &l = m_led[size_t(o.a)]; l.r = l.g = l.b = 255; }
		m_led[size_t(o.a)].used = true;
		m_lit[size_t(o.a)] = o.b != 0;
		break;
	default: break;
	}
}

void heighway::set_outputs(unsigned b, uint32_t v)
{
	m_counts.outputs++;
	const uint32_t was = m_board[b].outputs;
	m_board[b].outputs = v;
	for (size_t i = 0; i < m_steppers.size(); i++) {
		const stepper_mech &m = m_steppers[i];
		if (m.gpio_step / 8 != k_first_output[b] / 8) continue;
		const uint32_t step = 1u << m.gpio_step % 8, enable = 1u << m.gpio_enable % 8, dir = 1u << m.gpio_dir % 8;
		if (!(was & step) || (v & step) || (v & enable)) continue;   // a step: its output falls while the driver runs
		m_counts.steps++;
		const int to = m_pos[i] + (v & dir ? -1 : 1);
		if (to < 0 || to > m.travel) { m_lost[i]++; continue; }
		m_pos[i] = to;
		if (m.sw < k_switches) move_switch(m.sw, to <= m.in_zone || to >= m.travel - m.out_zone);
	}
}

void heighway::move_switch(unsigned number, bool closed)
{
	if (m_switch[number] == closed) return;
	m_switch[number] = closed;
	const unsigned b = number / k_hw_board_switches;
	if (!m_board[b].notify) return;
	say(m_board[b].out, "SWV " + switches(b));
	m_counts.notices++;
}

void heighway::set_switch(unsigned number, bool closed)
{
	std::lock_guard<std::mutex> l(m_mu);
	if (number < k_switches && !m_mech[number]) move_switch(number, closed);
}

void heighway::take_notices(unsigned line, std::vector<uint8_t> &notices)
{
	std::lock_guard<std::mutex> l(m_mu);
	if (line >= k_hw_boards || m_board[line].out.empty()) return;
	notices.insert(notices.end(), m_board[line].out.begin(), m_board[line].out.end());
	m_board[line].out.clear();
}

bool heighway::switch_closed(unsigned number) const { std::lock_guard<std::mutex> l(m_mu); return number < k_switches && m_switch[number]; }

unsigned heighway::coil_percent(unsigned c, double now_ms) const
{
	std::lock_guard<std::mutex> l(m_mu);
	return c < k_coils && m_coil[c].on && now_ms < m_coil[c].end ? m_coil[c].percent : 0;
}

bool heighway::coil_used(unsigned c) const { std::lock_guard<std::mutex> l(m_mu); return c < k_coils && m_coil[c].used; }

rgb_led heighway::led(unsigned i) const
{
	std::lock_guard<std::mutex> l(m_mu);
	rgb_led r;
	if (i >= m_led.size() || !m_led[i].used) return r;
	if (m_lit[i]) r = m_led[i];
	r.used = true;
	return r;
}

bool heighway::gpio_on(unsigned o, double) const
{
	std::lock_guard<std::mutex> l(m_mu);
	for (unsigned b = 0; b < k_hw_boards; b++)
		if (o >= k_first_output[b] && o < k_first_output[b] + 8) return m_board[b].outputs >> (o - k_first_output[b]) & 1;
	return false;
}

int heighway::stepper_position(unsigned i) const { std::lock_guard<std::mutex> l(m_mu); return i < m_pos.size() ? m_pos[i] : -1; }
uint64_t heighway::stepper_lost(unsigned i) const { std::lock_guard<std::mutex> l(m_mu); return i < m_lost.size() ? m_lost[i] : 0; }

bool heighway::play_enabled() const
{
	std::lock_guard<std::mutex> l(m_mu);
	return std::all_of(std::begin(m_board), std::end(m_board), [](const io_board &b) { return b.power; });
}

unsigned heighway::boards_up() const
{
	std::lock_guard<std::mutex> l(m_mu);
	return unsigned(std::count_if(std::begin(m_board), std::end(m_board), [](const io_board &b) { return b.notify; }));
}

heighway_counts heighway::counts() const { std::lock_guard<std::mutex> l(m_mu); return m_counts; }

} // namespace vpmu_pb
