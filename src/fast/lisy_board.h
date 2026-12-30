// license:BSD-3-Clause

// PinMAME FAST subsystem - an I/O board that speaks LISY (HEXA's machines; no FAST board).
//
// One serial line, binary: a command byte, its operands, and an answer only where one is named below. The game is MPF
// with its own "lisy" platform. Numbers are the game's own, from 0.
//
//   0, 1, 2           what the board is, its version, its API's version: strings ending in a zero
//   3, 4, 5, 6, 9     how many lamps, solenoids, sounds, displays, switches: a byte
//   19                how many lights (LEDs' channels): two bytes, high first (API 0.10 on; one byte before)
//   13 <first:2> <fade ms:2> <n> <n levels>   lights from the first on fade to these levels
//   20 <s>            is a solenoid on: a byte
//   21 <s>, 22 <s>    a solenoid on, off
//   23 <s>            pulsed, for the time 24 gave it
//   24 <s> <ms>, 25 <s> <ms>   its pulse's time; its rest after a pulse or a hold, in which nothing fires it again
//   26 <s> <ms> <pulse level> <hold level>    pulsed at a level, then held at another (0: not held)
//   40 <w>            a switch's line: 0 or 1, 2 for none such
//   41                the next change of a switch: its number, bit 7 its line; 127 for none
//   60 <s> <w1> <w2> <w3> <ms> <pulse level> <hold level> <f1> <f2> <f3>   a rule, which the board works by itself: when
//                     a switch whose flag has bit 0 becomes active the solenoid is pulsed, then held; when one whose
//                     flag has bit 1 becomes inactive it is off. Bit 7 of a switch: active is its line low. One rule a
//                     solenoid; all flags 0: none any more
//   100               reset: rules, solenoids and lights off; a byte, 0
//   101               the watchdog, every 500 ms; a byte, 0. Without it for a second the board drives nothing
//   10-12 lamps, 7, 30-37 displays, 50-54 sounds, 64, 65 settings: taken (these machines have none)
//
// Written from MPF 0.55's lisy platform, MPF's page on the protocol and PinMAME's src/lisy/lisy_api.h (API 0.12). What
// none of them says is ours: a rule fires at its switch's change, never at its state when the rule is made; a solenoid
// without a rest starts its pulse again; what the board calls itself (MPF only looks for "LISY80").
//
// Time is milliseconds on the caller's clock.

#ifndef INC_LISY_BOARD
#define INC_LISY_BOARD

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace fast {

struct lisy_machine {
	int switches = 0;                          // 0: a machine without such a board
	int solenoids = 0;
	int lights = 0;                            // channels: three an LED, from a multiple of 3
	std::vector<int> inverted;                 // the switches active (a ball there, a button in) while their line is low
	std::vector<std::pair<int, int>> grb;      // the channels, first to last, of LEDs wired green, red, blue (the others red first)
	double watchdog_ms = 1000;
};

class lisy_board {
public:
	explicit lisy_board(const lisy_machine &m);
	void reset();

	const lisy_machine &machine() const { return m_machine; }

	// ---- the game's side: bytes it wrote, and what the board says back
	void write(const uint8_t *data, size_t size, double now_ms);
	std::string take();   // everything the board has said since the last call

	// ---- the playfield
	int switches() const { return m_machine.switches; }
	void set_active(int id, bool active, double now_ms);   // as the game sees it, whichever way its line is
	bool switch_active(int id) const;
	int solenoids() const { return m_machine.solenoids; }
	double level(int solenoid, double now_ms) const;        // 0-1; 0 without the watchdog
	uint32_t take_pulses(int solenoid);                     // times it was fired, by the game or a rule, since the last call
	int lamps() const { return m_machine.lights; }
	double lamp(int n, double now_ms) const;                // 0-1, in its fade: LED k's red, green, blue are 3k, 3k+1, 3k+2
	bool watchdog_running(double now_ms) const { return m_fed_ms >= 0 && now_ms - m_fed_ms < m_machine.watchdog_ms; }

	// ---- telemetry
	std::function<void (const std::string &)> log;
	std::string summary() const;
	const std::map<int, uint64_t> &commands() const { return m_commands; }
	std::vector<int> ruled() const;                         // the solenoids that have a rule
	uint64_t rule_fires() const { return m_rule_fires; }
	double watchdog_gap() const { return m_gap_ms; }        // the longest between two, since the last reset or clear_gap
	void clear_gap() { m_gap_ms = 0; }

private:
	struct solenoid {
		uint8_t pulse_ms = 0, rest_ms = 0;
		double until_ms = 0, ready_ms = 0;     // its pulse's end; its rest's
		double pulse_level = 0, hold_level = 0;
		uint32_t pulses = 0;
	};
	struct rule {
		uint8_t sw[3] = {}, flags[3] = {};
		uint8_t pulse_ms = 0, pulse_level = 0, hold_level = 0;
		bool on = false;
	};
	struct light { double from = 0, to = 0, start_ms = 0, fade_ms = 0; };

	int size_of(size_t at) const;       // the whole command there, its byte and operands; 0: not all here yet
	void command(int c, const uint8_t *d, size_t n, double now_ms);
	bool fire(solenoid &s, double ms, double pulse_level, double hold_level, double now_ms);   // false: it rests
	void off(solenoid &s, double now_ms);
	static double light_at(const light &l, double now_ms);
	bool valid(int s) const { return s >= 0 && s < m_machine.solenoids; }
	void say(int b) { m_out += char(b); }
	void say(const char *s) { m_out += s; m_out += '\0'; }

	lisy_machine m_machine;
	std::vector<char> m_inverted, m_line;      // a switch's line, high or low
	std::deque<std::pair<int, bool>> m_changed;
	std::vector<solenoid> m_solenoid;
	std::vector<rule> m_rule;
	std::vector<light> m_light;
	std::vector<int> m_channel;                // lamp n's channel
	std::vector<uint8_t> m_in;                 // bytes not yet a whole command
	std::string m_out;
	double m_fed_ms = -1, m_gap_ms = 0;
	std::map<int, uint64_t> m_commands;
	uint64_t m_unknown = 0, m_bad = 0, m_rested = 0, m_rule_fires = 0, m_light_batches = 0;
};

// HEXA's machines, as their games' configs have them (The 3 Musketeers 1.002, Space Hunt 0.998)
lisy_machine t3m_machine();
lisy_machine spacehunt_machine();
// a machine by the name its driver gives ("t3m", "spacehunt"); false for one that is not here
bool lisy_machine_named(const std::string &name, lisy_machine &out);

} // namespace fast

#endif
