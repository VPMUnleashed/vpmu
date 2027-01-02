// license:BSD-3-Clause

// VPMU's Pinball Brothers boards (Alien, Queen: PIC32MX795F512L I/O boards), at the level of the two USB serial
// lines the game's program (pinprog) opens together: one for its commands and their answers (ttyACM), one for
// switch notifications (ttyUSB). With either missing it closes both and looks again.
//
// The wire. Host to board: [0xA0 | length] [opcode] [arguments], the length the whole frame's (2-15). Board to
// host: [0x50 | length] [type] [body], length 2-7. Type 0x00 acknowledges a command and 0x01 refuses it (NAK);
// type 0x31 is a switch notification (54 31 <switch> <1 closed, 0 open>); any other type answers a request: the
// game gives the whole frame to the request waiting for it. The game keeps a budget of commands in flight, so
// every command gets exactly one answer: data for the three that ask (0x00, the ping and the firmware version;
// 0x01, the hardware version; 0x53, a switch), an acknowledgement for the rest (read from the game's own code: those
// four are the only commands it sends with an answer to wait for).
//
// The boards fire the flippers, slings and jets themselves, from their switches, with the envelopes the game set
// for those coils (0x41-0x44: pull strength %, pull time ms, hold strength %, hold time ms; a hold of 0xFFFF lasts
// while the switch stays closed): measured, the game never sends them a fire command while it plays, though it
// sees and scores their switches. They fire only while the game has play enabled (0x14). Which switch fires
// which coil is the machine's (the rules a driver gives the board), unless the game maps the switch itself
// (0x57, map_switch_to_coils: Alien's centre magnet's grab, from switches 2 and 3). Every other coil fires when
// the game says (0x49: the whole envelope in the frame). With firmware 0x46 and later the game sets and fires
// coils with 0x4E instead (set_coil_v2: <coil> <pull %> <pull ms, a byte> <hold %> <hold ms, 16 bits>
// <options>), its options read from its callers: bit 0 fires the coil now (5, 7: its pinio_sol_start_general),
// without it the envelope is the coil's configuration (0: the flippers'; 2: the magnet's grab); bit 1, a hold
// with no end of its own (7 when its hold time is 0, which the older firmware refused: "inf not permitted"):
// from a switch, it lasts while the switch stays closed, at most its hold time if it has one.
//
// A motor the boards drive through a stepper driver on three of their GPIO outputs (Alien's xeno head: its
// tongue) is the boards' to model with its mechanism: the game drives it open-loop and checks it by the switch the
// mechanism closes (stepper_mech). With firmware 0x46 and later the game programs the boards to pulse the step
// output itself (0x64, set_automatic_output: so many pulses, stopping early at the mechanism's switch), and its
// own reckoning of where the tongue is runs by time.
//
// The firmware the boards report (0x00) decides what the game asks of them, from its own code (Alien's pinprog,
// the same checks in Queen's): 0x46 and later, the programmed motor and its flipper-mode coil settings; 0x48 and
// later, every LED it has (0-375; below, only 0-209: no topper) and every GPIO lamp (its ids 376-407, among them
// the flashers and the beacon; below, only the first 9); above 0xFF, the boards blink the LEDs themselves (0x36)
// and keep groups of them that blink as one (0x38). The model reports 0.72 (0x0048) unless the machine sets another:
// everything Alien has, its blinking its own. Queen takes no boards below 1.00, and its settings are for 5 and later
// ("PRE-V5 FIRMWARE" off, "USE F.W. LED BLINK" and "GROUP" on): its boards report 5.00.
//
// The LED patterns are Queen's own names for them (led_pattern): HARD_240MS is 240 ms of one colour, then 240 ms of the
// other; HARD_120_OF_480MS_A-D the first colour for one quarter of 480 ms, each its own quarter, so the boards run them
// all off one clock; FADE_240MS 240 ms from one to the other and 240 ms back (the periods agree with what the game
// draws itself for the same lamp mode, pinio_gradual_value). The fades' curve is the firmware's: taken as a straight line.
//
// The length is the wire's only framing: no sync word, no checksum. A byte that cannot start a frame is counted
// and dropped, never read as one; and the frame after such a byte is answered but, if it is a coil's, not obeyed
// (an LED's index byte in 0xA0-0xAF can pass for a header, a coil fire's 0xA9 among them).
//
// The model holds no I/O and no clock of its own: the caller gives it the host's bytes and the time in
// milliseconds, sends what it answers on the command line and its notifications on the other, and reads the
// outputs (as vpmu_proc::board).

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace vpmu_pb {

constexpr unsigned k_switches = 96;   // 0x00-0x5F: the game reads them all at start
constexpr unsigned k_coils = 32;
constexpr unsigned k_leds = 512;      // an RGB LED's id is 16 bits (Alien's: 0-241 named, 0-375 sent at most)
constexpr unsigned k_gpio = 32;       // outputs the game turns on and off (Alien writes 0-27: flashers, tongue)
constexpr unsigned k_servos = 16;

// a switch the boards act on themselves: closing it fires coil; with hold, the coil's hold lasts while it stays
// closed (a flipper) and ends when it opens
struct switch_rule {
	unsigned sw;
	unsigned coil;
	bool hold;
};

// a stepper motor on three GPIO outputs (enable, direction, step) and the switch its mechanism closes. A step
// each time the step output falls while enable is on (when the game counts one: motor_service_toggle), outward
// while direction is on; the travel ends at its two stops, and steps past them are lost. The switch is closed
// within in_zone steps of the in stop and out_zone of the out stop (Alien's TONGUE MICRO: its own test shows it
// as IN/OUT closed, MIDDLE open), and the switch is the mechanism's alone: the machine's sets of it are ignored
struct stepper_mech {
	unsigned gpio_enable, gpio_dir, gpio_step;
	int travel;               // steps from the in stop to the out stop
	unsigned sw;
	int in_zone, out_zone;
	int start;                // where it is at power-up (0: at the in stop)
};

// a coil's envelope, as the game set it (0x41-0x44) or sent it with a fire (0x49)
struct envelope {
	uint8_t pull_percent = 0;
	uint16_t pull_ms = 0;
	uint8_t hold_percent = 0;
	uint16_t hold_ms = 0;      // 0xFFFF: until stopped (from a switch: while it is closed)
};

struct rgb_led {
	uint8_t r = 0, g = 0, b = 0;
	bool used = false;
};

// how far an LED of a pattern (0x36, its low four bits) is from its second colour to its first at now_ms: 0-1
double led_pattern(unsigned pattern, double now_ms);

struct board_counts {
	uint64_t frames = 0, bytes_dropped = 0, acks = 0, data_answers = 0, notices = 0;
	uint64_t host_fires = 0, rule_fires = 0, stops = 0, fires_ignored = 0;
	uint64_t unknown = 0;      // an opcode the model does not know (it is acknowledged)
	uint64_t steps = 0;        // a stepper's steps
	uint64_t programs = 0, programs_stopped = 0;   // pulse trains the game set (0x64), and those its switch ended
	uint64_t gpio_dropped = 0; // writes to an output past k_gpio
	uint32_t gpio_seen = 0;    // the outputs the game ever turned on, a bit each
	uint64_t by_opcode[256] = {};
};

// what a machine reads of its boards, whichever maker's: Pinball Brothers' (board), Heighway Pinball's (heighway,
// pb_heighway.h)
class io_outputs {
public:
	virtual ~io_outputs() = default;
	virtual bool switch_closed(unsigned number) const = 0;
	virtual unsigned coil_percent(unsigned coil, double now_ms) const = 0;
	virtual bool coil_used(unsigned coil) const = 0;
	virtual rgb_led led(unsigned index) const = 0;
	virtual bool gpio_on(unsigned output, double now_ms) const = 0;
	virtual int servo_position(unsigned servo) const = 0;
	virtual int stepper_position(unsigned i) const = 0;
	virtual uint64_t stepper_lost(unsigned i) const = 0;
	virtual size_t steppers() const = 0;
	virtual bool play_enabled() const = 0;
};

class board : public io_outputs {
public:
	explicit board(std::vector<switch_rule> rules = {}, std::vector<stepper_mech> steppers = {});

	// the host's bytes on the command line at now_ms: the answers are appended to answers, for the command line
	// (a command never makes a switch notification: those come from set_switch)
	void receive(const uint8_t *bytes, size_t n, double now_ms, std::vector<uint8_t> &answers);
	// switch notifications the boards made themselves (a mechanism's switch), appended to notices for the other line
	void take_notices(std::vector<uint8_t> &notices) { notices.insert(notices.end(), m_own_notices.begin(), m_own_notices.end()); m_own_notices.clear(); }
	// the boards' own time passing: a GPIO pulse ends, a programmed output pulses (a coil's level is worked out
	// when it is read). Called often (VPMU: 1000 a second): a programmed pulse train's time is caught up in sim
	// time, but its switch is looked at only between pulses
	void tick(double now_ms);
	// the command line dropped and came back: a frame it had half sent is gone with it; the boards carry on
	void restart_link() { m_in.clear(); }
	bool mid_frame() const { return !m_in.empty(); }

	// the requests (ping and versions, read_switch) at the start of what waits on the command line, answered at once
	// and from any thread: the bytes they took. The boards answer in about a millisecond and the game counts on it:
	// at its start it reads all 96 switches and gives the last answer 16 ms, a frame, before it reads them all again,
	// and the balls it saw in its trough the first time are then missing
	size_t answer_requests(const uint8_t *in, size_t n, std::vector<uint8_t> &answers);
	uint64_t requests_answered() const { return m_requests; }

	// a switch the machine moved (closed as the switch is, not inverted). Notifies the game (once it asked for
	// notifications) and fires the coil of a rule for it
	void set_switch(unsigned number, bool closed, double now_ms, std::vector<uint8_t> &notices);
	bool switch_closed(unsigned number) const override { return number < k_switches && m_switch[number]; }

	// a coil's strength now (percent; 0 off), whether the game ever configured or fired it, its configuration
	unsigned coil_percent(unsigned coil, double now_ms) const override;
	bool coil_used(unsigned coil) const override { return coil < k_coils && m_coil[coil].used; }
	const envelope &coil_config(unsigned coil) const { return m_coil[coil % k_coils].config; }
	rgb_led led(unsigned index) const override;   // as it is at the last tick, blinking
	bool gpio_on(unsigned output, double now_ms) const override;
	int servo_position(unsigned servo) const override { return servo < k_servos ? m_servo[servo] : -1; }   // -1: never set
	// a stepper's position, steps from its in stop (-1: no such stepper), and the steps it lost at its stops
	int stepper_position(unsigned i) const override { return i < m_steppers.size() ? m_stepper_pos[i] : -1; }
	uint64_t stepper_lost(unsigned i) const override { return i < m_steppers.size() ? m_stepper_lost[i] : 0; }
	size_t steppers() const override { return m_steppers.size(); }
	bool play_enabled() const override { return m_play; }
	bool notifications_on() const { return m_notify; }
	uint8_t firmware_major = 0, firmware_minor = 0x48, hardware_major = 0, hardware_minor = 0;   // the versions it reports (header)
	const board_counts &counts() const { return m_counts; }

	// told as it happens: a coil started (from_rule: by the boards, from a switch) or was stopped
	std::function<void(unsigned coil, bool on, bool from_rule)> on_coil;
	// told once per opcode the model does not know, with the frame
	std::function<void(const uint8_t *frame, size_t n)> on_unknown;

private:
	struct coil {
		envelope config;
		bool used = false;
		bool on = false;
		double start = 0;
		envelope run;          // the envelope this firing goes by
		int held_by = -1;      // the switch whose closing keeps a 0xFFFF hold on (a flipper), -1 none
		bool by_rule = false;  // this firing is the boards' own (from a switch), not the game's
		bool held = false;     // its configuration's hold lasts while its switch stays closed (0x4E bit 1)
		uint16_t start_delay_ms = 0;   // set_delayed_starttime (0x46): each start waits this long (Alien: RIGHT MAGNET 50)
	};

	void frame(const uint8_t *f, size_t n, double now_ms, std::vector<uint8_t> &answers);
	void fire(unsigned c, const envelope &e, double now_ms, int held_by, bool from_rule);
	void start_coil(unsigned c, double now_ms);
	int flipper_button(unsigned c) const;
	void stop(unsigned c, bool from_rule);
	void reset();
	void gpio(unsigned o, bool on, double until_ms);
	void program(const uint8_t *a, double now_ms);
	void blink_led(unsigned led, const uint8_t *a);
	void run_programs(double now_ms);
	void stepper_switch(size_t i);
	bool answer(uint8_t op, const uint8_t *a, size_t na, std::vector<uint8_t> &out) const;   // a request's; false: not one
	static void ack(std::vector<uint8_t> &out) { out.push_back(0x52); out.push_back(0x00); }

	std::vector<switch_rule> m_rules;
	std::vector<uint8_t> m_in;          // the command line's bytes not yet a whole frame
	bool m_after_resync = false;        // bytes were dropped: the next frame's coil command is not obeyed
	std::atomic<bool> m_switch[k_switches] = {};   // answer_requests reads them from another thread
	std::atomic<uint64_t> m_requests{ 0 };
	coil m_coil[k_coils];
	rgb_led m_led[k_leds];
	// an LED the boards blink (0x36): its second colour and the pattern, -1 none; and the groups it is in (0x38), a bit each
	struct blink { int pattern = -1; uint8_t r = 0, g = 0, b = 0; };
	blink m_blink[k_leds];
	uint32_t m_led_groups[k_leds] = {};
	double m_led_ms = 0;                // the last tick's time, which the patterns go by
	bool m_gpio[k_gpio] = {};
	double m_gpio_until[k_gpio] = {};   // a pulse's end; 0 none
	// an output the boards pulse themselves (0x64): so many pulses, each pulse_ms on and pulse_ms off; with a
	// switch to watch, stopping when it goes into the stop state (an edge: a tongue starts at a closed stop)
	struct programmed {
		bool active = false;
		unsigned left = 0;
		double pulse_ms = 1, next_ms = 0;
		int sw = -1;           // the switch watched, -1 none
		bool stop_closed = false, was_stop = false;
	};
	programmed m_program[k_gpio];
	int m_servo[k_servos];
	std::vector<stepper_mech> m_steppers;
	std::vector<int> m_stepper_pos;
	std::vector<uint64_t> m_stepper_lost;
	bool m_mech_switch[k_switches] = {};   // a switch a mechanism owns
	int m_map[k_switches][4];              // the coils the game mapped a switch to (0x57), -1 none
	bool m_mapped[k_switches] = {};        // the game mapped it: its own rules give way
	std::vector<uint8_t> m_own_notices;
	bool m_play = false, m_notify = false;
	board_counts m_counts;
	bool m_told[256] = {};
};

// Alien's switch rules: its flippers (measured in the game's own configuration: 77 -> 0x0E, 78 -> 0x02, upper 79
// -> 0x10, 80 -> 0x05, the same on Queen), slings (37 -> 3, 39 -> 15) and jets (1 -> 11, 10 -> 10, 11 -> 7)
std::vector<switch_rule> alien_rules();

// Alien's xeno head: its tongue's stepper (motor_config TONGUE MOTOR, read from its pinprog: GPIO 6 enable
// ("gpio_disable", on while it runs), 7 direction (on: out), 8 step; 450 steps out) and TONGUE MICRO (switch 0)
std::vector<stepper_mech> alien_steppers();

} // namespace vpmu_pb
