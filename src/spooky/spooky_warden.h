// license:BSD-3-Clause

// PinMAME Spooky subsystem - the Warden board
//
// Spooky's later machines run their game as a program on a PC and drive the playfield through one
// serial board, the "Warden" (115200 8N1). This is that board: it takes the game's command bytes,
// answers what the game asks, and keeps the playfield's outputs - coils, flashers, servos, the
// stepper, the RGB LEDs, the cabinet lights, the number sign - and the switches a table sets.
//
// The model holds no I/O and no clock of its own: the caller feeds it the game's bytes, takes the
// bytes it answers with, gives it the time, and reads the outputs. It is written from the games'
// own use of the board (Evil Dead 2026.10.30, Scooby-Doo 2026.09.30.14): what each command they send
// means, what each answer they read must look like. How the lights move and how a flipper drops to
// its hold are the board's own, as its firmware (Scooby-Doo's update carries version 6) does them.
//
// Switches are logical: a table sets a switch the way the game names it (a ball on an opto, a
// button pressed, a target hit = active). The board on the machine turns the raw lines into that
// (the game sends each switch's inversion at start-up); here the table already gives it. So the
// inversion a game gives a switch first is how it is wired, and changes nothing; a later one that
// differs turns the switch round for the game and for the board's own rules, until the game puts it
// back (Scooby-Doo's Snow Ghost: the flippers are up until their buttons are pressed).
//
// The board has more switch lines than the 96 a table has a use for, and the game may drive one as an output. That
// is how Beetlejuice's "Speak & Spook" snake is wired (fit_snake): four lines light and move it, and the game finds it
// by driving a fifth and reading the same line back.

#pragma once

#include "spooky_board.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class spooky_warden : public spooky_board
{
public:
	static constexpr int SWITCHES = 96;
	static constexpr int OUTPUTS = 64;  // coils, PWM outputs and servos (Evil Dead's on 32-38, Scooby-Doo's on 29-31)
	static constexpr int LEDS = 256;    // the two chains together (Evil Dead: 53 + 76, Scooby-Doo: 100 + 19)
	static constexpr int FLIPPERS = 8;
	static constexpr int AUTOACTIONS = 32;
	static constexpr int SNAKE_LINES = 96;      // the snake's head, right eye, left eye and tail: on while low
	static constexpr int SNAKE_LOOP = 100;      // the line the game finds it by

	// stepper status, as the board answers 0xD4: the state in the low 6 bits, the limits above
	enum stepper_state : uint8_t { ST_ACCEL = 0, ST_DECEL = 1, ST_MAX_VELOCITY = 2, ST_IDLE = 3, ST_DISABLED = 4, ST_HOMING = 5 };
	static constexpr uint8_t ST_MAX_LIMIT = 0x40, ST_HOME_LIMIT = 0x80;

	spooky_warden();

	// the power coming on: everything off, nothing configured. Switches keep their levels
	void reset() override;
	// the game's link dropped and came back: a command it had half sent, and what was waiting for
	// it, are gone with the old link. The board itself carries on, as the machine's does
	void restart_link() override { m_in.clear(); m_outgoing.clear(); }

	// the game's bytes, in order. A whole command acts at once; a partial one waits for the rest
	void receive(const uint8_t *data, size_t size, double now_ms) override;
	// the bytes for the game since the last call (replies, switch changes)
	void take_outgoing(std::vector<uint8_t> &out) override;
	// the board's own time passing: pulses end, flippers drop to hold, LEDs blink, the stepper moves
	void tick(double now_ms) override;

	// a switch's logical level from the table, as the game wired it; a change goes to the game at once
	void set_switch(int number, bool level, double now_ms) override;
	bool get_switch(int number) const override { return number >= 0 && number < SWITCHES && m_switch[number]; }

	// outputs
	uint8_t output_level(int number) const override;          // 0-255: what the coil or flasher gets now
	bool output_used(int number) const override;              // configured or driven by the game since the reset
	int servo(int number) const override;                     // its angle (0-180), or -1 when it is off or never set
	int servo360(int number) const override;                  // a continuous servo's value (0xBF on a servo output), -1 for none
	double stepper_mm() const override { return m_stepper.position; }
	uint8_t stepper_status() const override;
	int number_sign() const override { return m_sign; }
	void led(int index, uint8_t rgb[3], double now_ms) const override;  // the colour the LED shows now
	int led_count() const override { return m_chain[0] + m_chain[1]; }
	uint8_t cabinet_lights() const override { return m_cabinet; }
	bool topper_line(int k) const override { return m_snake && k >= 0 && k < SNAKE_LOOP - SNAKE_LINES && !m_line[k]; }
	void fit_snake(bool on) { m_snake = on; }                // the snake plugged onto the board, or not
	bool flippers_enabled() const override;                   // any flipper rule on (the game puts them on with a ball in play)
	bool autoactions_on() const override;                     // any coil the board fires from a switch by itself (the slingshots')
	int flipper_rule(int k, int *button, int *high, int *low, int *eos) const override;
	const counters &stats() const override { return m_stats; }
	// the last unknown opcode, for a log line (0 for none since the last call)
	int take_unknown_opcode() override;

private:
	struct output {
		uint8_t pulse_ms = 10, pulse_pwm = 255, hold_ms = 0, hold_pwm = 0;
		enum mode_t : uint8_t { OFF, PULSE, HOLD, STEADY } mode = OFF;
		uint8_t level = 0;        // now
		uint8_t next_level = 0;   // after the pulse: the hold's
		double pulse_end = 0, hold_end = 0; // hold_end < 0: until told otherwise
		bool used = false;
	};
	// what an LED does. On the overlay NONE is transparent (the base shows), and a solid black is NONE;
	// any other effect there hides the base, in its dark half too
	struct led_state {
		enum mode_t : uint8_t { NONE, SOLID, BLINK, PALETTE_BLINK, BREATHE, CROSSFADE, CHIRP, RAINBOW } mode = NONE;
		uint8_t rgb[3] = { 0, 0, 0 };
		uint8_t rgb2[3] = { 0, 0, 0 };  // the second colour: PALETTE_BLINK's, CROSSFADE's, what CHIRP rests at
		uint8_t speed = 0;              // the blinks': 0 slow, 1 medium, 2 fast
	};
	struct flipper {
		int button = -1, high = -1, low = -1, eos = -1;
		bool pressed = false;     // the button was active when it last moved, or when the rule came
		bool engaged = false, holding = false;
		double since = 0;
	};
	struct autoaction {
		int sw = -1, coil = -1;
		uint8_t delay = 0;
		double due = -1;
	};
	struct stepper {
		bool enabled = true, homing = false, moving = false, homed = false;
		double position = 0, target = 0, velocity = 0;
		double speed = 100, accel = 400; // mm/s, mm/s^2 until the game sets its own
		double last = -1, home_from = 0;
	};

	void command(const uint8_t *c, size_t n, double now);
	void send(std::initializer_list<uint8_t> bytes);
	void pulse(int n, unsigned ms, uint8_t pwm, bool then_hold, double hold_ms, double now);
	void steady(int n, uint8_t pwm);
	void off(int n);
	// a switch as the game sees it now: the table's level, turned round while its inversion is not the first one
	bool active(int n) const { return m_switch[n] != (m_inverted[n] ^ m_wired[n]); }
	void set_leds(bool overlay, int index, int count, led_state::mode_t mode, const uint8_t rgb[3], const uint8_t *rgb2 = nullptr, uint8_t speed = 0);
	void run_flippers(double now);
	void run_stepper(double now);
	static void unpack(uint8_t packed, uint8_t rgb[3]);
	static void palette(uint8_t index, uint8_t rgb[3]);

	uint8_t m_switch[SWITCHES];     // as the table has them
	uint8_t m_inverted[SWITCHES];   // the inversion the game gave it last,
	uint8_t m_wired[SWITCHES];      // and first
	uint8_t m_inversion_known[SWITCHES];
	uint8_t m_debounce[SWITCHES];
	uint8_t m_configured[SWITCHES]; // the game has asked about it or set it up (for the log)
	output m_out[OUTPUTS];
	int m_servo[OUTPUTS];
	int m_servo360[OUTPUTS];
	led_state m_led[2][LEDS];       // the base layer and the overlay the game draws on
	int m_chain[2];
	uint8_t m_cabinet = 0;
	bool m_snake = false;
	uint8_t m_line[SNAKE_LOOP - SNAKE_LINES + 1]; // the levels the game drives the snake's lines at: high until it does
	bool m_loop_inverted = false;
	int m_sign = -1;                // the number sign: what it shows, -1 for off
	bool m_pwm_enabled = false, m_hv_enabled = false;
	uint8_t m_flip_high_ms = 100;   // the firmware's own until the game sets it
	flipper m_flip[FLIPPERS];
	autoaction m_auto[AUTOACTIONS];
	stepper m_stepper;
	std::vector<uint8_t> m_in;       // the game's bytes not yet a whole command
	std::vector<uint8_t> m_outgoing;
	counters m_stats;
	int m_unknown_opcode = 0;
};
