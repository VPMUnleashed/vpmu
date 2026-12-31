// license:BSD-3-Clause

// PinMAME Spooky subsystem - a machine's light kit: see spooky_kit.h

#include "spooky_kit.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using steady = std::chrono::steady_clock;

bool spooky_kit::start(const std::string &hex, const std::string &chains, std::string &error)
{
	stop();
	m_commands = false;
	m_show = 0;
	m_chains.clear();
	m_leds = 0;
	for (size_t at = 0; at < chains.size();) {
		size_t end = chains.find(' ', at);
		if (end == std::string::npos) end = chains.size();
		const std::string one = chains.substr(at, end - at);
		at = end + 1;
		if (one.empty()) continue;
		int pin = -1, count = 0;
		char order[4] = "";
		if (sscanf(one.c_str(), "%d:%d:%3[rgb]", &pin, &count, order) != 3 || pin < 0 || pin >= avr328p::PINS || count <= 0) {
			error = "the driver's light kit is not pin:LEDs:order: " + one;
			return false;
		}
		const char *const r = strchr(order, 'r'), *const g = strchr(order, 'g'), *const b = strchr(order, 'b');
		if (!r || !g || !b) { error = "the driver's light kit has no such order: " + one; return false; }
		m_chains.push_back({ pin, m_leds, count, int(r - order), int(g - order), int(b - order) });
		m_leds += count;
	}
	if (!m_chip.load_hex(hex.data(), hex.size(), error)) return false;
	m_rgb.assign(size_t(m_leds) * 3, 0);
	m_in.clear();
	m_out.clear();
	m_bytes_in = 0;
	m_busy = m_clock = 0;
	m_pictures = m_stopped = 0;
	m_paused = false;
	m_run = true;
	m_thread = std::thread(&spooky_kit::work, this);
	return true;
}

bool spooky_kit::start_commands(const std::string &zones, std::string &error)
{
	stop();
	int n[3];
	if (sscanf(zones.c_str(), "%d %d %d", &n[0], &n[1], &n[2]) != 3 || n[0] < 0 || n[1] < 0 || n[2] < 0) {
		error = "the driver's light kit is not topper, speaker and button LEDs: " + zones;
		return false;
	}
	std::lock_guard<std::mutex> lk(m_mu);
	m_commands = true;
	for (int i = 0; i < 3; i++) m_zone[i + 1] = m_zone[i] + n[i];
	m_leds = m_zone[3];
	m_rgb.assign(size_t(m_leds) * 3, 0);
	m_command.clear();
	m_out.clear();
	m_bytes_in = 0;
	m_unknown = 0;
	m_show = 0;
	m_run = true;
	return true;
}

// a byte of the game's, with the lock held
void spooky_kit::command_byte(uint8_t b)
{
	m_command.push_back(b);
	const int op = m_command[0];
	const size_t whole = op == 0x10 || op == 0x18 ? 2 : op >= 0x11 && op <= 0x14 ? 4 : op == 0x17 ? 5 : 0;
	if (!whole) {
		m_unknown++;
		m_command.clear();
		return;
	}
	if (m_command.size() < whole) return;
	int from = 0, to = 0;
	switch (op) {
	case 0x10: m_show = m_command[1]; break;
	case 0x11: to = m_leds; break;
	case 0x12: case 0x13: case 0x14: from = m_zone[op - 0x12]; to = m_zone[op - 0x11]; break;
	case 0x17: from = m_zone[2] + m_command[1]; to = std::min(from + 1, m_zone[3]); break;
	default: break;
	}
	for (int i = from; i < to; i++) std::memcpy(&m_rgb[size_t(i) * 3], &m_command[whole - 3], 3);
	if (op >= 0x11 && op <= 0x13) m_show = 0;   // the buttons' colours leave a show running: the game sends them on their own
	m_command.clear();
}

void spooky_kit::stop()
{
	m_run = false;
	if (m_thread.joinable()) m_thread.join();
}

// the chip in step with the wall clock, a few milliseconds at a time
void spooky_kit::work()
{
	const uint64_t most = avr328p::HZ / 10;   // held up for longer (a busy PC), it goes on from there rather than race
	steady::time_point last = steady::now();
	uint64_t until = 0;
	std::vector<uint8_t> in;
	while (m_run) {
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
		const steady::time_point now = steady::now();
		const uint64_t passed = uint64_t(std::chrono::duration<double>(now - last).count() * double(avr328p::HZ));
		last = now;
		if (m_paused) continue;
		until += std::min(passed, most);
		{
			std::lock_guard<std::mutex> lk(m_mu);
			in.swap(m_in);
		}
		if (!in.empty()) m_chip.receive(in.data(), in.size());
		in.clear();
		m_chip.run(until);   // the chip is this thread's alone: only what it shows is under the lock
		std::lock_guard<std::mutex> lk(m_mu);
		m_chip.take_sent(m_out);
		m_pictures = 0;
		for (const chain &c : m_chains) {
			const std::vector<uint8_t> &wire = m_chip.led_bytes(c.pin);
			const int n = std::min(c.count, int(wire.size() / 3));
			m_pictures += m_chip.led_pictures(c.pin);
			for (int i = 0; i < n; i++) {
				uint8_t *const to = &m_rgb[size_t(c.first + i) * 3];
				const uint8_t *const from = &wire[size_t(i) * 3];
				to[0] = from[c.r];
				to[1] = from[c.g];
				to[2] = from[c.b];
			}
		}
		m_stopped = m_chip.stopped() ? m_chip.stopped_at() : 0;
		m_clock = double(m_chip.cycles()) / double(avr328p::HZ);
		m_busy += std::chrono::duration<double>(steady::now() - now).count();
	}
}

void spooky_kit::receive(const uint8_t *data, size_t size)
{
	std::lock_guard<std::mutex> lk(m_mu);
	m_bytes_in += size;
	if (m_commands) for (size_t i = 0; i < size; i++) command_byte(data[i]);
	else m_in.insert(m_in.end(), data, data + size);
}

void spooky_kit::take_sent(std::vector<uint8_t> &out)
{
	std::lock_guard<std::mutex> lk(m_mu);
	out.insert(out.end(), m_out.begin(), m_out.end());
	m_out.clear();
}

void spooky_kit::led(int index, uint8_t rgb[3])
{
	std::lock_guard<std::mutex> lk(m_mu);
	const size_t at = size_t(index) * 3;
	if (index >= 0 && at + 3 <= m_rgb.size()) std::memcpy(rgb, &m_rgb[at], 3);
	else std::memset(rgb, 0, 3);
}

int spooky_kit::show()
{
	std::lock_guard<std::mutex> lk(m_mu);
	return m_run && m_commands ? m_show : 0;
}

std::string spooky_kit::counters()
{
	std::lock_guard<std::mutex> lk(m_mu);
	char line[200];
	if (m_commands) {
		snprintf(line, sizeof line, "light kit: %llu bytes to it, %u of them no command, show %02X", (unsigned long long)m_bytes_in, m_unknown, unsigned(m_show));
		return line;
	}
	snprintf(line, sizeof line, "light kit: %llu bytes to it, %u pictures shown, %.0f s of its clock in %.2f s", (unsigned long long)m_bytes_in,
		m_pictures, m_clock, m_busy);
	std::string s = line;
	if (m_stopped) {
		snprintf(line, sizeof line, "; STOPPED at %04X, an instruction the chip does not have", (m_stopped & 0xFFFF) * 2);
		s += line;
	}
	return s;
}
