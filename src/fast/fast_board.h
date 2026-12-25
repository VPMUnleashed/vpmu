// license:BSD-3-Clause

// PinMAME FAST subsystem - a FAST Neuron controller (FP-CPU-2000) and the boards on it.
//
// The Neuron has two buses a game talks to, each its own serial port (USB 2E8A:103B, interfaces NET, EXP, DSP):
//
//   NET  the NET processor and its I/O loop (FP-I/O-0024, -0804, -1616, -3208 ...): lines ending in '\r', hex
//        operands. ID: identity, CH: platform, CN:/NN: the loop, WD: watchdog, SL: switch modes, SA: switch
//        image, DL: driver rules, TL: driver control; the board reports switches as -L:xx (active) and /L:xx
//   EXP  the expansion processors: the Neuron's own (address 48) and expansion boards (FP-EXP-0071 ...), each
//        addressed as XX@<address>:. ID@ identity; LEDs RD (binary), RL (binary, fading), RS, RA, RF; motors and
//        servos EM, MP. Only ID@ answers
//
// Written from FAST's own documents (fastpinball.com/fast-serial-protocol); the driver rules follow
// docs/net/dl.md, tl.md and driver-mode.md as Chicago Gaming's FunHouse 2.0 model (src/cgc/cgc_fh2.cpp) keeps
// them. What a machine has - its loop, its expansion boards, the firmware it reports - is the driver's to say
// (fast_machine), since games check it: Barrels of Fun's Labyrinth wants controller firmware 02.25 exactly and
// flashes the board with its own firmware otherwise.
//
// Switch numbers are FAST's: 0-based in loop order, each I/O board's switches after the one before it. Drivers
// likewise. Time is milliseconds on the caller's clock.

#ifndef INC_FAST_BOARD
#define INC_FAST_BOARD

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace fast {

struct io_board {
	std::string model;   // as NN: reports it, e.g. "FP-I/O-3208-3"
	int switches;
	int drivers;
	std::string firmware;
};

struct exp_board {
	std::string address;   // two hex digits as the game writes them, e.g. "48", "b4" (case is not significant)
	std::string model;     // e.g. "FP-EXP-0071"
	std::string firmware;
	int leds;              // LED indexes 0..leds-1 kept
	int motors;
};

struct machine {
	std::string controller = "FP-CPU-2000";
	std::string firmware;          // the NET firmware ID: reports
	std::vector<io_board> loop;
	std::vector<exp_board> exp;    // the Neuron's own (48) first
};

class board {
public:
	static constexpr int MAX_SWITCHES = 104;   // the I/O loop's most (SA: still reports 14 bytes, 112)
	static constexpr int MAX_DRIVERS = 64;

	explicit board(const machine &m);
	void reset();

	// ---- the game's side: bytes it wrote on a bus, and what the board says back
	void net_write(const uint8_t *data, size_t size, double now_ms);
	void exp_write(const uint8_t *data, size_t size, double now_ms);
	std::string net_take();   // everything the board has said on NET since the last call
	std::string exp_take();

	// ---- the playfield
	int switches() const { return m_switches; }
	int drivers() const { return m_drivers; }
	// a switch's physical state (closed = current flows; an opto's beam reaching its receiver). The board
	// reports it after its SL: mode (2 = inverted) and fires the rules that name it
	void set_switch(int id, bool closed, double now_ms);
	bool switch_closed(int id) const;
	// a switch as the game sees it (active: a ball on it, a button in), whatever its SL: mode: the board keeps it
	// so when the game sets the mode (an opto the game inverts is closed while no ball is on it). Once set so, a
	// switch stays the game's way round until set_switch sets it again
	void set_active(int id, bool active, double now_ms);
	bool switch_active(int id) const { return id >= 0 && id < m_switches && active(id); }
	int switch_mode(int id) const { return id >= 0 && id < MAX_SWITCHES ? m_sw[id].mode : -1; }
	// a driver: on now (held, or a pulse not over); pulses since the last call
	bool driver_on(int n, double now_ms) const;
	uint32_t take_pulses(int n);
	// the watchdog: the board drives nothing once it has run out (or before the first WD:)
	bool watchdog_running(double now_ms) const;
	// LEDs and motors on the EXP boards, by board index in machine::exp (0 = the Neuron's own)
	int exp_boards() const { return int(m_exp.size()); }
	int exp_leds(int board) const { return board >= 0 && board < exp_boards() ? int(m_exp[size_t(board)].led.size()) : 0; }
	int exp_motors(int board) const { return board >= 0 && board < exp_boards() ? int(m_exp[size_t(board)].motor.size()) : 0; }
	uint32_t led(int board, int index) const;           // 0xRRGGBB, the colour it is fading to
	int motor(int board, int index) const;               // the last MP: position 0-255, -1 before any
	int exp_index(const std::string &address) const;     // machine::exp index of an address, -1 if none

	// ---- telemetry
	std::function<void (const std::string &)> log;
	std::string summary() const;
	const std::map<std::string, uint64_t> &net_verbs() const { return m_net_verbs; }
	const std::map<std::string, uint64_t> &exp_verbs() const { return m_exp_verbs; }

private:
	struct sw_state {
		bool closed = false;
		int logical = -1;          // set_active's: 0 or 1, the closed state follows the mode; -1: set_switch's
		int mode = 1;              // power-on: report normally (sl.md)
		int close_ms = 2, open_ms = 20;
	};
	// a driver (dl.md, tl.md, driver-mode.md): DL: makes its rule - trigger bits (0 enabled, 3 one shot, 4 the
	// switch inverted, 7 its switch ignored), a switch, a mode and up to five times; a new rule fires at once
	// when one shot or when its switch is already active, after that the switch fires it. TL: sets automatic
	// (0), taps (1), turns off (2) or holds on (3)
	struct driver {
		bool ruled = false;
		uint8_t trigger = 0;
		int sw = -1, off_sw = -1;
		uint32_t mode = 0;
		uint32_t p[5] = {};
		uint8_t control = 0;
		double from_ms = 0, until_ms = 0;
		bool held = false;
		uint32_t pulses = 0;
	};
	struct exp_state {
		exp_board info;
		std::vector<uint32_t> led;
		std::vector<int> motor;
		uint32_t fade_ms = 0;
	};

	void net_line(const std::string &line, double now_ms);
	void exp_command(const std::string &verb, const std::string &address, const std::string &args, double now_ms);
	void fire(int n, double now_ms, bool by_switch);
	void change(int id, bool closed, double now_ms);   // a switch's line, its report and the rules it fires
	void report(int id);
	bool active(int id) const { return m_sw[id].closed != (m_sw[id].mode == 2); }
	void say_net(const std::string &s) { m_net_out += s; m_net_out += '\r'; }
	void say_exp(const std::string &s) { m_exp_out += s; m_exp_out += '\r'; }

	machine m_machine;
	int m_switches = 0, m_drivers = 0;
	sw_state m_sw[MAX_SWITCHES];
	driver m_drv[MAX_DRIVERS];
	std::vector<exp_state> m_exp;

	std::string m_net_line, m_net_out, m_exp_out;
	std::vector<uint8_t> m_exp_in;   // EXP bytes not yet a whole command (binary RD/RL have no end mark)

	bool m_configured = false;       // CH: accepted
	uint32_t m_platform = 0, m_ch_flags = 0;
	bool m_wd_disabled = true;
	double m_wd_until = 0;
	std::string m_active_exp;        // EA: (a command without @ goes there)

	std::map<std::string, uint64_t> m_net_verbs, m_exp_verbs;
	uint64_t m_unknown = 0;
};

// Barrels of Fun's Labyrinth (2026-01-30): Neuron firmware 02.25 (the game checks it), the I/O loop the game
// asks CN: for (0024, 0804, 3208, 1616 = 80 switches, 36 drivers), the Neuron's own EXP processor (48: 56 LEDs, on
// 0-27 and 32-59) and the playfield's LED and servo board (b4: 128 LEDs, servos). The topper's board answers at b5
// (the game asks ac, then b5): its 27 LEDs (0, 32, 64, 96-119) and two servos (the game's 4 and 5). Without the
// topper (topper false) neither answers, and the game plays without it.
machine labyrinth_machine(bool topper = true);

} // namespace fast

#endif
