// license:BSD-3-Clause

// VPMU's Heighway Pinball boards (Alien, 2016-2017), at the level of the four USB serial lines (/dev/ttyUSB0-3,
// 115200) the game's program (pinprog) opens, one to each of its four I/O boards.
//
// The wire is text, a line at a time, each ended by LF. Read from pinprog 1.4's and 1.8's code (the same in both):
// it sends RST and waits for a line that begins "Initial"; after that every command gets data, if it asks for any,
// and then "OK" (it keeps at most 72 bytes of commands waiting for their OK). A board says a switch changed with
// "SWV 0:" and its 24 switches (1 open, 0 closed: its inputs are high at rest), once the game has asked for it
// (SSN ON). Any later "Initial" line is a board that restarted: the game sets it up again. The game asks VER every 3
// ticks (48 ms) and takes a board that says nothing for 10 ticks for a lost one. It sends a question first and then
// says where the answer goes: one that comes sooner than a serial line's could is lost, and the board with it, so the
// line waits before it answers (pb_pinmame.cpp).
//
//   VER            its versions, four digits: hardware h.h, firmware s.s. Firmware 0.8 brought the short LED
//                  commands (LU), a later one SCH; the model reports 1.0 and 1.0
//   LOC            where in the cabinet it is, a digit: 1 is the game's board 0, 2 its 1, 3 its 2, 0 its 3
//   RDG 0          its 24 switches: "0:" and a 0 or 1 each. The game's switch number is 24 x board + place
//   SSN ON|OFF     tell of switch changes; SLE ON|OFF (not known: acknowledged)
//   ECO, DCO       its coils' power on, off
//   STC n ms d     coil n (1-8) on for ms at d % (the game holds one by sending 999 ms again and again); SPC n, off;
//                  PWM n ON|OFF and SCH n+|- set a coil's drive up. The game's coil number is 8 x board + n - 1
//   SOS xx         its outputs, 16 bits in hex: board 3's lamps (START and the like), board 0's jaw and tongue motor
//   LU<bank><nn><r><g><b>   an RGB LED's colour, each '0' + 0-63; LU<bank><nn>+ or -: on (its colour kept) or off.
//                  Before firmware 0.8: SLC nn rrggbb and SLM nn ON|OFF, bank 1; SLCC and SLMC, the bank first
//   RVI n, RCS     voltages and currents for the game's own test page
//   RBT n          restart (its firmware's update)
//
// The boards fire nothing themselves: the game fires its flippers, slings and jets when it hears of their switches.
//
// The model keeps no clock and does no I/O. The game's lines are answered on the thread they come on, at once (a
// machine that looks once a frame would hold the game's LED traffic, OK by OK, to a tenth of the line's speed);
// what they do waits until the machine's next tick, which gives it the time. So every call may come from any thread

#pragma once

#include "pb_board.h"

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace vpmu_pb {

constexpr unsigned k_hw_boards = 4, k_hw_board_switches = 24, k_hw_board_coils = 8;

struct heighway_counts {
	uint64_t lines = 0, unknown = 0, resets = 0, notices = 0, fires = 0, stops = 0, leds = 0, outputs = 0, steps = 0;
};

class heighway : public io_outputs {
public:
	// the LEDs are numbered through the banks of board 0, 1, 2, 3: banks holds each board's three sizes. An output
	// (gpio) is 0-7: board 0's, 8-15: board 3's, 16-23: board 1's, 24-31: board 2's
	heighway(const int (&banks)[k_hw_boards][3], std::vector<stepper_mech> steppers);

	// the game's bytes on a line: every one is taken (a line not yet whole waits here), the answers appended
	void receive(unsigned line, const uint8_t *bytes, size_t n, std::vector<uint8_t> &answers);
	// the line dropped and came back
	void restart_link(unsigned line);
	// what the game's commands did since the last tick, now; and time passing (a coil's end)
	void tick(double now_ms);
	// a switch the machine moved; the line its board is on and what it says there (nothing: not asked for)
	void set_switch(unsigned number, bool closed);
	// what the boards say of their own accord on a line: switch changes, a restart
	void take_notices(unsigned line, std::vector<uint8_t> &notices);

	bool switch_closed(unsigned number) const override;
	unsigned coil_percent(unsigned coil, double now_ms) const override;
	bool coil_used(unsigned coil) const override;
	rgb_led led(unsigned index) const override;
	bool gpio_on(unsigned output, double now_ms) const override;
	int servo_position(unsigned) const override { return -1; }
	int stepper_position(unsigned i) const override;
	uint64_t stepper_lost(unsigned i) const override;
	size_t steppers() const override { return m_steppers.size(); }
	// the coils' power is on on every board
	bool play_enabled() const override;
	unsigned boards_up() const;    // how many boards the game has set up (it asked them for their switch changes)
	heighway_counts counts() const;

	// told from tick
	std::function<void(unsigned coil, bool on, bool from_rule)> on_coil;
	// told once per command word the model does not know, on the thread the line came on
	std::function<void(unsigned board, const std::string &line)> on_unknown;

private:
	enum class what { reset, power, fire, stop, outputs, colour, light };
	struct op { what w; unsigned board; int a, b, c, d; };
	struct coil { double end = -1; unsigned percent = 0; bool on = false, used = false; };
	struct io_board { std::string in; std::vector<uint8_t> out; bool notify = false, power = false; uint32_t outputs = 0; };

	void command(unsigned b, const std::string &line, std::vector<uint8_t> &answers);
	void apply(const op &o, double now_ms);
	void set_outputs(unsigned b, uint32_t v);
	void move_switch(unsigned number, bool closed);
	void led_op(unsigned b, unsigned bank, unsigned index, what w, int value);
	std::string switches(unsigned b) const;

	mutable std::mutex m_mu;
	io_board m_board[k_hw_boards];
	std::vector<op> m_ops, m_doing;
	bool m_switch[k_switches] = {}, m_mech[k_switches] = {};
	coil m_coil[k_coils];
	std::vector<rgb_led> m_led;       // the colour kept
	std::vector<bool> m_lit;
	int m_bank_first[k_hw_boards][3], m_bank_size[k_hw_boards][3];
	std::vector<stepper_mech> m_steppers;
	std::vector<int> m_pos;
	std::vector<uint64_t> m_lost;
	std::vector<std::string> m_told;
	heighway_counts m_counts;
};

// Alien's LEDs on its boards (pinprog's table): board 0 30 + 20, 1 25 + 15 + 20, 2 20 + 20, 3 50 - the game's own
// light numbers 0-199
extern const int heighway_alien_banks[k_hw_boards][3];
// Alien's xenomorph's tongue (pinprog's TONGUE MOTOR): board 0's outputs 3 (enable), 5 (direction) and 4 (step),
// both of the first low for running and for out; 450 steps, TONGUE MARK (switch 0) closed within 5 of either end
std::vector<stepper_mech> heighway_alien_steppers();

} // namespace vpmu_pb
