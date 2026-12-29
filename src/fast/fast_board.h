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
//        servos EM, MP. A breakout board on one has its own three-digit address (841: board 84's breakout 1; 840 is the
//        board itself). LM groups LEDs under an index of 80 on: a write to it is a write to each. ID@ and ER: answer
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
	std::string address;   // two hex digits as the game writes them, e.g. "48", "b4" (case is not significant); a
	                       // breakout board's three, e.g. "841"
	std::string model;     // e.g. "FP-EXP-0071"; empty: it does not answer ID@ (a breakout no game asks)
	std::string firmware;
	int leds;              // LED indexes 0..leds-1 kept (128 at most: 80 on are LM:'s groups)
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

// Barrels of Fun's mech board (Dune's worm controller, Winchester's Haunt Handler): an Arduino on a serial port of its
// own (USB 2341), not a FAST board. Text lines from the game end '\r'; its own end "\r\n" (the game drops any other).
//
//   ID:                       identity: "ID:<type>,<board>,...,v<major>.<minor>.<patch>" (a game wants its own type and
//                             at least its firmware, else it runs its flasher to update the board)
//   HOME:STEPPER[?]           home the steppers (or are they?): "HOME:STEPPER ACK"; HOME:STEPPER ALL (Dune):
//                             "HOME:STEPPER ALL,ACK"; HOME:FAST <m> (Dune): "HOME:FAST <m>,ACK"; HOME:STEPPER:FAST
//                             (Winchester): "HOME:STEPPER:FAST ACK"; HOME:EDGES[?] (Dune): "HOME:EDGES ACK";
//                             HOME:BALLSEARCH: "HOME:BALLSEARCH ACK"
//   MOVE:ENABLE ON|OFF, MOVE:STEPPER <m|ALL>,<to>[,...], MOVE:SERVO ...   answered with the line and ",ACK"
//                             <to> is a number or one of the stepper's named places, HOME, DOWN, FLUSH, UP; ALL,<place>
//                             sends them all there, ALL,<a>,<b> each its own
//   POSITION:STEPPER? <m>     "POSITION:STEPPER <m>,<where it was sent>" (never HOME_INVALID: that forces a home)
//   SET:OFFSETS? <m>          "SET:OFFSETS <m>,<home>,<down>,<flush>,<up>", where its named places are (the game compares
//                             them with POSITION:'s as text: both have two decimals); SET:OFFSET <m>,<place>: that place is
//                             where the stepper is now, the line and " ACK"; SET:DEFAULTS <m>: the places as they shipped
//   SET:SWITCH? <n>           the line and ",0" (Winchester's watchdog: the answer must hold "SWITCH? 6")
//   FIRE:COIL|MAGNET|FLASHER <id>[,<delay ms>]   fires it: the line and ",ACK" (Dune's watchdog fires flasher 3 and
//                             wants "...3,ACK"). A coil or magnet is on for SET:COIL|MAGNET <id>,FIRE,TIME,<ms>, then
//                             held for its HOLD,TIME,<ms>; a flasher blinks as SET:FLASHER <id>,<ms>,<Hz>,<duty %> says.
//                             Ids are digits, or letters from A (Dune's magnets), which are 0 on here
//   ARM:COIL|MAGNET <id>,<switch>,R|F,<delay ms>,<times>   the board fires it by itself at the edges of one of its own
//                             switches (R the line rising, F falling), so many times (0: disarmed)
//   STOP:COIL|MAGNET <id>     off
//   -L:<n> / /L:<n>           from the board: its switch n's line fell (closed, a lit opto) or rose
//   SET:SWITCH|PROFILE|DEFAULTS|DEMO, SYS:ERR?, FLASH?, RESET?   not answered
//
// Written from the games' own scripts (the words they send and the answers they look for); the answers are the
// ones the games were seen to boot on.
struct mech_switch {
	int number;      // the board's own number, as -L: says it
	int id;          // the game's switch number (some lie past the I/O loop's, some within it, where the loop's is not wired)
	bool opto;       // active (a ball in the beam) is the line up: /L
};

struct mech_stepper {
	std::string name;                      // the game's: Dune WORM, MOUTH; Winchester HALL
	double place[4];                       // where HOME, DOWN, FLUSH and UP are, as the board ships (the games' defaults)
};

struct mech_board {
	std::vector<mech_switch> switches;
	std::string id;                        // what ID: answers after "ID:"; empty: the machine has no mech board
	std::vector<mech_stepper> steppers;
	std::string after_id;                  // a line the board says once, after_id_ms after its first ID: answer
	double after_id_ms = 0;
};

// A mechanism with a controller of its own between the FAST board and its motor: the game pulses the driver of the
// place it wants, and a switch says the mechanism is there (Predator's figure). A pulse of its option driver stops it
// where it is, and makes a move asked for right after a slow one. The table shows it (it has the drivers); the model
// answers for its switches, so a table need not. How long a move takes is ours: no document of the maker's says
struct positioner {
	struct place { int driver, sw; };
	std::vector<place> places;     // the first is where it is at power-on
	int option = -1;               // the stop / slow driver
	int busy_sw = -1;              // active while it moves
	double move_ms = 600, slow_ms = 1500;
};

struct machine {
	std::string controller = "FP-CPU-2000";
	std::string firmware;          // the NET firmware ID: reports
	std::vector<io_board> loop;
	std::vector<exp_board> exp;    // the Neuron's own (48) first
	rgb_board rgb;
	seg_board seg;
	mech_board mech;
	std::vector<int> optos;        // switches whose line is lit (closed) at rest, for a game that reads SA: before its SL:s
	bool exp_confirms = false;     // the EXP boards answer BR:, EM: and MF: with a P (Predator waits for each)
	std::vector<positioner> positioners;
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
	void mech_write(const uint8_t *data, size_t size, double now_ms);
	std::string net_take();   // everything the board has said on NET since the last call
	std::string exp_take();
	std::string rgb_take();
	std::string seg_take();
	std::string mech_take(double now_ms);   // and a line due by now (mech_board::after_id)
	// what the machine's own mechanisms have done by now (machine::positioners): call it with each pump, before the takes
	void tick(double now_ms);
	// a positioner's place, an index of its places; -1 while it is between two
	int position(int which) const { return which >= 0 && which < int(m_pos.size()) ? m_pos[size_t(which)].at : -1; }
	int own_switch(int i) const;   // the i-th of the switches they close, -1 past the last
	bool has_rgb() const { return !m_machine.rgb.model.empty(); }
	bool has_seg() const { return !m_machine.seg.model.empty(); }
	bool has_mech() const { return !m_machine.mech.id.empty(); }

	// ---- the playfield
	int switches() const { return m_switches; }   // the I/O loop's (the mech board's have the game's numbers too)
	int drivers() const { return m_drivers; }
	// a switch's physical state (closed = current flows; an opto's beam reaching its receiver). The board
	// reports it after its SL: mode (2 = inverted) and fires the rules that name it
	void set_switch(int id, bool closed, double now_ms);
	bool switch_closed(int id) const;
	// a switch as the game sees it (active: a ball on it, a button in), whatever its SL: mode: the board keeps it
	// so when the game sets the mode (an opto the game inverts is closed while no ball is on it). Once set so, a
	// switch stays the game's way round until set_switch sets it again
	void set_active(int id, bool active, double now_ms);
	bool switch_active(int id) const;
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
	int motor_run(int board, int index, double now_ms) const;   // a DC motor or shaker: 1 forward (MF:), -1 back (MR:), 0 still
	int exp_index(const std::string &address) const;     // machine::exp index of an address, -1 if none
	// the legacy RGB processor's LEDs (0xRRGGBB); the segment displays, a digit at a time
	int rgb_leds() const { return int(m_rgb_led.size()); }
	uint32_t rgb_led(int index) const { return index >= 0 && index < rgb_leds() ? m_rgb_led[size_t(index)] : 0; }
	int seg_displays() const { return int(m_seg.size()); }
	int seg_digits(int display) const { return display >= 0 && display < seg_displays() ? int(m_seg[size_t(display)].size()) : 0; }
	seg_digit seg(int display, int digit) const;
	uint64_t seg_changes() const { return m_seg_changes; }   // PA:/PC: taken, all displays
	// the mech board: its steppers, in mech_board::steppers order, where each was last sent, in the game's own units (a
	// named place is where the board has it; its home until the game sends it anywhere); its coils, magnets and flashers
	// by the board's own ids (kind 'C', 'M', 'F'; a letter A on is 0 on): on now, fired since the last call
	int mech_steppers() const { return int(m_mech_pos.size()); }
	double mech_position(int stepper) const;
	bool mech_on(char kind, int id, double now_ms) const;
	uint32_t mech_take_fires(char kind, int id);

	// ---- telemetry
	std::function<void (const std::string &)> log;
	std::string summary() const;
	const std::map<std::string, uint64_t> &net_verbs() const { return m_net_verbs; }
	const std::map<std::string, uint64_t> &exp_verbs() const { return m_exp_verbs; }
	const std::map<std::string, uint64_t> &rgb_verbs() const { return m_rgb_verbs; }
	const std::map<std::string, uint64_t> &seg_verbs() const { return m_seg_verbs; }
	const std::map<std::string, uint64_t> &mech_verbs() const { return m_mech_verbs; }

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
		std::map<unsigned, std::vector<unsigned>> group;   // LM: an index of 80 on, its LEDs
		uint32_t fade_ms = 0;
		struct running { int way = 0; double until_ms = 0; };
		std::vector<running> run;                          // MF:/MR:'s way and when it ends
		void set_led(unsigned index, uint32_t rgb);
	};

	void net_line(const std::string &line, double now_ms);
	void exp_command(const std::string &verb, const std::string &address, const std::string &args, double now_ms);
	void rgb_line(const std::string &line);
	void seg_line(const std::string &line);
	void mech_line(const std::string &line, double now_ms);
	void fire(int n, double now_ms, bool by_switch);
	void change(int id, bool closed, double now_ms);   // a switch's line, its report and the rules it fires
	void report(int id);
	bool active(int id) const { return m_sw[id].closed != (m_sw[id].mode == 2); }
	void say_net(const std::string &s) { m_net_out += s; m_net_out += '\r'; }
	void say_exp(const std::string &s) { m_exp_out += s; m_exp_out += '\r'; }
	void say_rgb(const std::string &s) { m_rgb_out += s; m_rgb_out += '\r'; }
	void say_seg(const std::string &s) { m_seg_out += s; m_seg_out += '\r'; }
	void say_mech(const std::string &s) { m_mech_out += s; m_mech_out += "\r\n"; }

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
	// the mech board's state: lines, steppers, its switches' lines, and a coil, magnet or flasher's times and last firing
	struct mech_out {
		double fire_ms = 0, hold_ms = 0, from_ms = 0, until_ms = 0;
		double hz = 0, duty = 1;           // a flasher's
		int arm_switch = -1, arm_times = 0;   // ARM:'s (times < 0: every time)
		bool arm_rise = false;
		double arm_delay_ms = 0;
		uint32_t fires = 0;
	};
	void mech_fire(mech_out &o, double now_ms, double delay_ms);
	int mech_switch_index(int id) const;
	bool loop_closed(int id) const { return id >= 0 && id < m_switches && m_sw[id].closed; }   // the I/O loop's own line
	void mech_change(size_t i, bool closed, double now_ms);
	std::vector<char> m_mech_closed;   // in mech_board::switches order
	std::string m_mech_line, m_mech_out;
	std::vector<double> m_mech_pos;
	std::vector<mech_stepper> m_mech_steppers;   // their places as they are now (SET:OFFSET), kept over reset()
	std::map<std::pair<char, int>, mech_out> m_mech_outs;
	double m_mech_after_at = -1;     // when after_id is due (-1: not yet asked, or said)
	bool m_mech_after_done = false;

	struct pos_state { int at = 0, to = -1; double due_ms = 0, option_ms = -1e9; bool told = false; };
	std::vector<pos_state> m_pos;    // in machine::positioners order
	void position_command(int driver, double now_ms);

	bool m_configured = false;       // CH: accepted
	uint32_t m_platform = 0, m_ch_flags = 0;
	bool m_wd_disabled = true;
	double m_wd_until = 0;
	std::string m_active_exp;        // EA: (a command without @ goes there)

	std::map<std::string, uint64_t> m_net_verbs, m_exp_verbs, m_rgb_verbs, m_seg_verbs, m_mech_verbs;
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

// Barrels of Fun's Dune (2026-11-17) and Winchester Mystery House (2026-11-12), Godot 4.5.2 games, as their own
// scripts ask: Neuron firmware 2.26; the loop in the games' own order (Dune 0024, 3208, 1616, 3208 = 104 switches;
// Winchester 0024, 3208, 3208, 0804 = 96); EXP 48 and three LED/servo boards, b4, 84, 86 (Winchester's at 0.44, its
// 84 at 0.48), 84 and 86 each with a breakout board (841, 861), 128 LEDs each; the mech board (Dune's worm
// controller: WORM and MOUTH steppers, four switches the game numbers 49-52; Winchester's Haunt Handler: the HALL
// turntable, seven switches the game numbers 96-102 and one it does not use; it tells the game its power is on once it
// has answered)
machine dune_machine();
machine winchester_machine();

// Pinball Brothers' Predator (1.0.2), as its program sets its boards up (raven_fast_config): the loop 0024, 3208, 1616,
// 3208 (104 switches, 40 drivers); EXP 48 (the Neuron's own), b4 (0071: LEDs, four motors, the helicopter's servo the
// first), d0 (0051: LEDs, two motors; its LEDs 64-87 are the apron's Yautja numerals, one a segment) and 30 (1313: the
// shaker). The game asks every node's name and version and logs them; it checks none
machine predator_machine();

// a machine by the name its driver gives ("labyrinth", "predator" ...); false for one that is not here
bool machine_named(const std::string &name, machine &out);

} // namespace fast

#endif
