// license:BSD-3-Clause

// PinMAME Spooky subsystem - the PinHeck board
//
// Halloween and Ultraman (Spooky Pinball: one game, two themes) drive their playfield through Spooky's PinHeck
// board, a USB serial device (/dev/pinheck) with no line rate to pace it. This is that board: it takes the game's
// commands, answers what the game asks, and keeps the playfield's outputs - the coils, a bank of 16 lamp and
// flasher outputs, the servos, the RGB lamps, the start and launch buttons' lights - and the switches a table sets.
//
// The model holds no I/O and no clock of its own (spooky_board.h). It is written from the games' own use of the
// board (Halloween and Ultraman v1.19): what each command they send means and what each answer they read must look
// like, with the board's name, versions and refusals as its firmware (the update's config/firmware_*.bin) has them.
// How fast a lamp blinks or pulses is an estimate, not yet the firmware's.
//
// The wire: the game sends 3C <opcode> <length mark> <payload>, the mark 0x80 | (2 x the payload's length + 1);
// the mark, not the opcode, gives the length (a fade, opcode 55, comes in two). One exception: opcode 25 goes out
// with the mark for one byte and two bytes after it. The board answers 3E <opcode> <payload>, each opcode's of a
// length of its own. At start the game asks for every switch, twice; then it asks the board to tell it each change
// as it happens, which the board does from then on.
//
// Switches are the board's raw inputs, as wired: closed is a button pressed, a ball on a trough opto, a rollover
// made. The board reports them as they are, and the game itself inverts those it wires the other way round:
// Halloween's subway, scoop, ramp and hedge optos read closed while empty, its drop bank's targets closed while up.
//
// Outputs, numbered here: 0-31 the coils (the game's coil numbers; it drives 0-23), 48-63 the lamp and flasher
// bank's outputs 0-15. A coil is pulsed for its time, then held at its PWM for its hold time where the game gave it
// one. The board fires the flippers from their buttons and the slingshots from their switches by itself, as the game
// sets it up to, while the coils have power. Lamps: up to 160, as the game numbers them (Halloween's 146); a light
// show the game streams lies over them, wholly or where it is not dark.

#pragma once

#include "spooky_board.h"

#include <cstddef>
#include <cstdint>
#include <vector>

class spooky_pinheck : public spooky_board
{
public:
	static constexpr int SWITCHES = 128;   // a switch's number is 7 bits; the games wire 96
	static constexpr int COILS = 32;
	static constexpr int BANK = 16;        // the lamp and flasher bank's outputs
	static constexpr int BANK_OUTPUT = 48; // the bank's output 0, here
	static constexpr int OUTPUTS = 64;
	static constexpr int LIGHTS = 160;     // a light show's frame: 8 parts of 20
	static constexpr int SERVOS = 8;       // the games move 6
	static constexpr uint32_t NVM_SIZE = 0x40000;
	static constexpr uint32_t GAME_ROW = 8064; // the row of the board's flash that names the game it is set up for

	// title: the game the board's flash names, as Spooky sets it up: 0 Halloween, 1 Ultraman
	explicit spooky_pinheck(int title = 0);

	void reset() override;
	void restart_link() override { m_in.clear(); m_outgoing.clear(); }
	void receive(const uint8_t *data, size_t size, double now_ms) override;
	void take_outgoing(std::vector<uint8_t> &out) override;
	void tick(double now_ms) override;

	// a switch as wired, the board's raw input: closed is true
	void set_switch(int number, bool closed, double now_ms) override;
	bool get_switch(int number) const override { return number >= 0 && number < SWITCHES && m_switch[number]; }

	uint8_t output_level(int number) const override;
	bool output_used(int number) const override;
	int servo(int number) const override;          // by servo number (0-7): its angle now, -1 when off or never set
	int servo360(int) const override { return -1; }
	double stepper_mm() const override { return 0; }
	uint8_t stepper_status() const override { return 0; }
	int number_sign() const override { return -1; }
	void led(int index, uint8_t rgb[3], double now_ms) const override;
	int led_count() const override { return m_light_count; }
	uint8_t cabinet_lights() const override;
	bool flippers_enabled() const override { return m_power && m_flippers; }
	bool autoactions_on() const override;
	int flipper_rule(int k, int *button, int *high, int *low, int *eos) const override;
	const counters &stats() const override { return m_stats; }
	int take_unknown_opcode() override;

private:
	struct coil {
		uint8_t pulse_ms = 0;              // 0: never set (a pulse then lasts the board's default)
		uint8_t hold_on = 0, hold_period = 0;
		uint16_t hold_ms = 0;              // 65535: until the game turns it off
		enum mode_t : uint8_t { OFF, PULSE, HOLD, STEADY } mode = OFF;
		uint8_t level = 0;                 // now
		uint8_t flip_type = 0;             // not 0: a flipper's power coil, which its button drives
		int next = -1;                     // a flipper's hold coil, when not the one after it
		int eos = -1;                      // its end-of-stroke switch
		uint8_t holds = 0;                 // the buttons holding it now
		bool flipping = false;             // driven by a button: held after the pulse while the button is
		double pulse_end = 0, hold_end = 0;
		bool used = false;
	};
	struct lamp {
		enum mode_t : uint8_t { SOLID, BLINK, PULSE, FADE } mode = SOLID;
		uint8_t rgb[3] = { 0, 0, 0 };
		uint8_t from[3] = { 0, 0, 0 };     // a fade's start
		uint8_t speed = 1;
		double since = 0;
	};
	struct autoaction {
		int coil = -1;
		uint8_t trigger = 0;               // 64: as the switch closes, 32: as it opens, 0: none
		uint16_t delay_ms = 0;
		double due = -1;
	};
	struct servo_state {
		bool set = false, on = false;
		double from = 0, to = 0, start = 0, ms = 0;
	};
	struct button_light {
		uint8_t mode = 0;                  // 0 off, 1 on, 2 blinking
		uint16_t off_ms = 250, on_ms = 250;
	};

	void command(uint8_t op, const uint8_t *p, int n, double now);
	void send(const uint8_t *bytes, size_t n);
	void push_switch(int number);
	void pulse(int n, unsigned ms, double now);
	void hold_or_off(coil &c, double now);
	void coil_off(int n);
	void press(int button, double now);
	void release(int button);
	void release_all();
	void set_lamps(int which, int count, lamp::mode_t mode, const uint8_t rgb[3], uint8_t speed, double now);
	void update(double now);
	int hold_coil(int high) const;
	uint8_t hold_level(const coil &c) const;
	void base_colour(int index, double now, uint8_t rgb[3]) const;

	int m_title;
	uint8_t m_switch[SWITCHES];
	uint8_t m_owed[SWITCHES];          // a change the game is still to hear of
	uint8_t m_report = 0;              // 0: the game asks; 1: the board tells it each change
	bool m_seen = false;               // the game has spoken since the reset
	coil m_coil[COILS];
	uint8_t m_bank[BANK];
	uint8_t m_bank_used[BANK];
	bool m_power = false, m_flippers = false;
	int8_t m_buttons[SWITCHES][4];     // the coils each flipper button drives (-1: none)
	int8_t m_held[SWITCHES][4];        // what a button pressed now holds
	autoaction m_auto[SWITCHES];
	servo_state m_servo[SERVOS];
	lamp m_lamp[LIGHTS];
	uint8_t m_show[LIGHTS][3];         // the light show's layer
	uint8_t m_show_mode = 0;           // 0 none, 1 over every lamp, 2 over the lamps it does not leave dark
	int m_light_count = LIGHTS;
	button_light m_start, m_launch;
	std::vector<uint8_t> m_nvm;
	uint32_t m_nvm_at = 0;
	int m_half = 0;                    // half pages written at the address
	double m_now = 0;
	std::vector<uint8_t> m_in;
	std::vector<uint8_t> m_outgoing;
	counters m_stats;
	int m_unknown_opcode = 0;
};
