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

// Two buses of the machines MPF 0.57 runs (Haggis's Fathom Revisited), each its own serial port, lines ending '\r':
//
//   RGB  the legacy RGB processor (MPF 0.57's "rgb:" port, an FP-EXP-0800). ID: identity, answered "ID:RGB <model>
//        <firmware>"; RS: LEDs, items NNRRGGBB (two hex digits the LED, then its colour); RA: every LED. An empty
//        line is answered XX:F (the machine's own boot log: four XX:F for MPF's four empty lines)
//   SEG  a segment display board (FP-DSP-0007, at 230400). ID: identity ("ID:SEG <model> <firmware>"); PA:<id>,<text>
//        a display's characters (up to 7; a '.' or ',' after one lights its point), PC:<id>,<RRGGBB>,... its
//        digits' colours. A display's id is its first digit's, two hex digits: 00, 07, 0E ... (MPF's index x 7).
//        An empty line is not answered (the boot log has no XX: on this port)
//
// Written from MPF 0.57.1's own communicators (mpf/platforms/fast/communicators/rgb.py, seg.py) and the boot log of
// a Fathom cabinet: FAST's documents describe neither bus.
struct rgb_board {
	std::string model;     // empty: the machine has no such port
	std::string firmware;
	int leds = 0;
};

struct seg_board {
	std::string model;     // empty: the machine has no such port
	std::string firmware;
	std::vector<int> digits;   // a display each, in id order: its digit count
};

// a segment display's digit as the game last wrote it
struct seg_digit {
	char c = ' ';
	bool dot = false, comma = false;
	uint32_t colour = 0;   // 0xRRGGBB
};

struct machine {
	std::string controller = "FP-CPU-2000";
	std::string firmware;          // the NET firmware ID: reports
	std::vector<io_board> loop;
	std::vector<exp_board> exp;    // the Neuron's own (48) first
	rgb_board rgb;
	seg_board seg;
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
	void rgb_write(const uint8_t *data, size_t size, double now_ms);
	void seg_write(const uint8_t *data, size_t size, double now_ms);
	std::string net_take();   // everything the board has said on NET since the last call
	std::string exp_take();
	std::string rgb_take();
	std::string seg_take();
	bool has_rgb() const { return !m_machine.rgb.model.empty(); }
	bool has_seg() const { return !m_machine.seg.model.empty(); }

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
	// the legacy RGB processor's LEDs (0xRRGGBB); the segment displays, a digit at a time
	int rgb_leds() const { return int(m_rgb_led.size()); }
	uint32_t rgb_led(int index) const { return index >= 0 && index < rgb_leds() ? m_rgb_led[size_t(index)] : 0; }
	int seg_displays() const { return int(m_seg.size()); }
	int seg_digits(int display) const { return display >= 0 && display < seg_displays() ? int(m_seg[size_t(display)].size()) : 0; }
	seg_digit seg(int display, int digit) const;
	uint64_t seg_changes() const { return m_seg_changes; }   // PA:/PC: taken, all displays

	// ---- telemetry
	std::function<void (const std::string &)> log;
	std::string summary() const;
	const std::map<std::string, uint64_t> &net_verbs() const { return m_net_verbs; }
	const std::map<std::string, uint64_t> &exp_verbs() const { return m_exp_verbs; }
	const std::map<std::string, uint64_t> &rgb_verbs() const { return m_rgb_verbs; }
	const std::map<std::string, uint64_t> &seg_verbs() const { return m_seg_verbs; }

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
	void rgb_line(const std::string &line);
	void seg_line(const std::string &line);
	void fire(int n, double now_ms, bool by_switch);
	void change(int id, bool closed, double now_ms);   // a switch's line, its report and the rules it fires
	void report(int id);
	bool active(int id) const { return m_sw[id].closed != (m_sw[id].mode == 2); }
	void say_net(const std::string &s) { m_net_out += s; m_net_out += '\r'; }
	void say_exp(const std::string &s) { m_exp_out += s; m_exp_out += '\r'; }
	void say_rgb(const std::string &s) { m_rgb_out += s; m_rgb_out += '\r'; }
	void say_seg(const std::string &s) { m_seg_out += s; m_seg_out += '\r'; }

	machine m_machine;
	int m_switches = 0, m_drivers = 0;
	sw_state m_sw[MAX_SWITCHES];
	driver m_drv[MAX_DRIVERS];
	std::vector<exp_state> m_exp;

	std::string m_net_line, m_net_out, m_exp_out;
	std::vector<uint8_t> m_exp_in;   // EXP bytes not yet a whole command (binary RD/RL have no end mark)
	std::string m_rgb_line, m_rgb_out, m_seg_line, m_seg_out;
	std::vector<uint32_t> m_rgb_led;
	std::vector<std::vector<seg_digit>> m_seg;
	uint64_t m_seg_changes = 0;

	bool m_configured = false;       // CH: accepted
	uint32_t m_platform = 0, m_ch_flags = 0;
	bool m_wd_disabled = true;
	double m_wd_until = 0;
	std::string m_active_exp;        // EA: (a command without @ goes there)

	std::map<std::string, uint64_t> m_net_verbs, m_exp_verbs, m_rgb_verbs, m_seg_verbs;
	uint64_t m_unknown = 0;
};

// Barrels of Fun's Labyrinth (2026-01-30): Neuron firmware 02.25 (the game checks it), the I/O loop the game
// asks CN: for (0024, 0804, 3208, 1616 = 80 switches, 36 drivers), the Neuron's own EXP processor (48: 56 LEDs, on
// 0-27 and 32-59) and the playfield's LED and servo board (b4: 128 LEDs, servos). The topper's board answers at b5
// (the game asks ac, then b5): its 27 LEDs (0, 32, 64, 96-119) and two servos (the game's 4 and 5). Without the
// topper (topper false) neither answers, and the game plays without it.
machine labyrinth_machine(bool topper = true);

// Haggis's Fathom Revisited (MPF 0.57.1), as the machine's own boot log reports it: Neuron firmware 02.06, the I/O
// loop 1604, 0804, 1616, 3208 at firmware 01.09 (72 switches, 32 drivers), the legacy RGB processor FP-EXP-0800
// 02.05, and the segment display board FP-DSP-0007 0.10 with five displays (four of 7 digits, one of 6). No EXP
// boards: the game's config names no exp: port
machine fathom_machine();

} // namespace fast

#endif
