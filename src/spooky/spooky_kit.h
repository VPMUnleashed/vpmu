// license:BSD-3-Clause

// PinMAME Spooky subsystem - a machine's light kit: the RGB LEDs of its topper, speaker panel and buttons, on an Arduino
// Nano the game talks to over a serial line of its own. The kit's firmware, which the game's update brings along, runs on
// the chip's model (avr328p.h) in a thread of its own, at the chip's speed; the LEDs it lights are read off its pins.
// Looney Tunes' update has none: what the game tells its kit is read here instead (start_commands).

#pragma once

#include "avr328p.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class spooky_kit
{
public:
	spooky_kit() = default;
	~spooky_kit() { stop(); }
	spooky_kit(const spooky_kit &) = delete;
	spooky_kit &operator=(const spooky_kit &) = delete;

	// Powers the kit. hex: its firmware. chains: the pins its LEDs hang on, in the order PinMAME numbers them, each with
	// its LEDs and the order of a LED's three bytes on the wire: "6:84:grb 5:26:grb", space-separated. False with why
	bool start(const std::string &hex, const std::string &chains, std::string &error);
	// Powers a kit whose firmware is not in the set. The game's commands, as it sends them (the sister games' firmwares
	// have the same ones): 10 n a light show, 11 r g b all LEDs, 12 the topper's, 13 the speakers', 14 the cabinet's
	// buttons, 17 n r g b one of those, 18 n the topper's type. zones: the LEDs of the three, "1 1 12". The shows'
	// pictures are the firmware's: show() says which one was asked for last, and the LEDs keep their colours meanwhile
	bool start_commands(const std::string &zones, std::string &error);
	void stop();
	bool running() const { return m_run; }

	void receive(const uint8_t *data, size_t size);   // from the game
	void take_sent(std::vector<uint8_t> &out);        // to the game
	void pause(bool on) { m_paused = on; }            // its clock stands with the machine's

	int leds() const { return m_leds; }
	void led(int index, uint8_t rgb[3]);              // black past the last one
	int show();                                       // start_commands: the show asked for last, 0 once a colour was
	// a line for the log: its clock, the pictures shown, the time it takes
	std::string counters();

private:
	struct chain { int pin, first, count, r, g, b; };
	void work();
	void command_byte(uint8_t b);

	std::vector<chain> m_chains;
	int m_leds = 0;
	std::thread m_thread;
	std::atomic<bool> m_run { false }, m_paused { false };
	avr328p m_chip;                      // the thread's alone while it runs
	std::mutex m_mu;                     // all below
	std::vector<uint8_t> m_rgb;          // three a LED, as last shown
	std::vector<uint8_t> m_in, m_out;
	uint32_t m_pictures = 0;             // shown, all chains
	uint32_t m_stopped = 0;              // where the chip met an instruction it does not have
	double m_clock = 0;                  // seconds the chip has run
	uint64_t m_bytes_in = 0;
	double m_busy = 0;                   // seconds spent in the chip
	bool m_commands = false;             // start_commands: no chip runs
	int m_zone[4] = { 0, 0, 0, 0 };      // where the topper's, speakers' and buttons' LEDs begin, and the end
	std::vector<uint8_t> m_command;      // one not whole yet
	int m_show = 0;
	uint32_t m_unknown = 0;              // bytes that begin no command
};
