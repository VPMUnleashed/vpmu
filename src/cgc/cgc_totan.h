// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - Tales of the Arabian Nights (Pedretti's remake, 2026): its devices
//
// The program (`pp`, on CGC's Z5 engine) runs on a Raspberry Pi against a FAST Neuron controller and
// its expansion boards (fastpinball.com's serial protocols), each on a serial port of its own at
// 921600 baud:
//
//   /dev/ttyAMA2   NET: the Neuron's switches and drivers. Set up once with text lines (id:, ch:, sl:
//                  a switch, dl: a driver, em:, wd:); from then on, every millisecond, the program
//                  sends "DD:" and 6 bytes - the 48 drivers, on or off, which it switches and pulses
//                  itself - and the board answers "SD:" and 16 bytes, its 128 switches (1 = closed).
//                  Neither has an end of line
//   /dev/ttyAMA3   EXP: the Neuron's own LED ports (address 480)
//   /dev/ttyAMA4   EXP: the playfield's and the cabinet's LED boards, EXP-0081 (addresses 84 and 86),
//                  and the shaker motor (mf@30:)
//   /dev/ttyACM0   AUD: the amplifier's volumes (av: main, as: sub, ah: headphones, am: mutes)
//
// On the EXP ports "ea:" picks the board a command is for - with a third digit, a half of its 256
// LEDs - and "RD:" carries LED colours: a count, then index, red, green, blue for each, as bytes.
//
// The display is cgc_a64_drm's.

#pragma once

#include "cgc_a64_drm.h"
#include "cgc_a64_linux.h"
#include "cgc_a64_sdl.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <vector>

class cgc_totan final : public cgc_a64_devices
{
public:
	static constexpr int SWITCHES = 128;  // FAST switch ids
	static constexpr int DRIVERS = 48;
	static constexpr int LED_BANKS = 5;   // 840, 841 the playfield's, 860, 861 the cabinet's, 480 the Neuron's
	static constexpr int LEDS = LED_BANKS * 128;

	explicit cgc_totan(cgc_a64_memory &mem) : m_drm(mem) {}

	void set_log(std::function<void (const std::string &)> log) { m_log = std::move(log); }
	void start();
	// How the program is started: its folder, environment and devices (this), and the libraries the host
	// stands in for - SDL (sound), and Scorbit's SDK, whose online service the machine is not connected to
	void configure(cgc_a64_linux::config &cfg);

	// cgc_a64_devices
	bool claims(const std::string &path) const override;
	bool absent(const std::string &path) const override;
	void opened(const std::string &path) override;
	int64_t read(const std::string &path, uint8_t *dst, uint64_t len, uint64_t now_ns) override;
	int64_t write(const std::string &path, const uint8_t *src, uint64_t len, uint64_t now_ns) override;
	int64_t ioctl(const std::string &path, uint32_t req, uint64_t arg, uint64_t now_ns, std::string &note) override;
	bool readable(const std::string &path, uint64_t now_ns) const override;
	uint64_t memory(const std::string &path, uint64_t offset, uint64_t len) override;

	// ---- the machine, as the host sees it
	void set_switch(int id, bool closed);
	bool switch_closed(int id) const { return id >= 0 && id < SWITCHES && ((m_switches[id / 8] >> (id % 8)) & 1); }
	// A driver's last 32 states, one a DD: packet (about a millisecond each), the newest in bit 0
	uint32_t driver_history(int n) const { return n >= 0 && n < DRIVERS ? m_drivers[size_t(n)].load(std::memory_order_relaxed) : 0; }
	// An LED's colour, 0xRRGGBB
	uint32_t led(int n) const { return n >= 0 && n < LEDS ? m_leds[size_t(n)].load(std::memory_order_relaxed) : 0; }
	int shaker() const { return m_shaker; }        // the speed the last mf@30: gave, 0-255
	cgc_a64_drm &display() { return m_drm; }
	cgc_a64_sdl &sound() { return m_sdl; }

	// ---- telemetry
	uint64_t packets() const { return m_dd; }
	uint64_t last_packet_ns() const { return m_dd_ns; }
	uint64_t led_packets() const { return m_rd; }
	const std::map<std::string, uint64_t> &verbs() const { return m_verbs; }
	std::string summary() const;

private:
	enum port { NET, EXP_NEURON, EXP_BOARDS, AUDIO, PORTS };
	struct line { std::vector<uint8_t> in; std::deque<uint8_t> out; std::string address; };

	std::function<void (const std::string &)> m_log;
	cgc_a64_drm m_drm;
	cgc_a64_sdl m_sdl;
	line m_line[PORTS];
	uint8_t m_switches[SWITCHES / 8] = {};
	std::array<std::atomic<uint32_t>, DRIVERS> m_drivers{};
	std::array<std::atomic<uint32_t>, LEDS> m_leds{};
	int m_shaker = 0;
	uint64_t m_dd = 0, m_dd_ns = 0, m_rd = 0;
	std::map<std::string, uint64_t> m_verbs;

	static int port_of(const std::string &path);
	void packet(int port, uint64_t now_ns);
	size_t packet_size(int port) const;
	void command(int port, const std::string &text);
	void reply(int port, const std::string &text);
	void leds(int port, const uint8_t *entries, unsigned count);
	void log(const std::string &text) const { if (m_log) m_log(text); }
};
