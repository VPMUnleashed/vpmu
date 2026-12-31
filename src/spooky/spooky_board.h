// license:BSD-3-Clause

// PinMAME Spooky subsystem - a playfield board, as the library drives it
//
// Each of Spooky's PC games drives its playfield through one serial board: the Warden (spooky_warden.h: Evil Dead,
// Scooby-Doo) or the PinHeck (spooky_pinheck.h: Halloween, Ultraman). The library feeds the board the game's bytes,
// sends the game what the board answers, gives it the time and reads its outputs through this; the driver
// (src/wpc/spooky.c) numbers them for PinMAME. A board holds no I/O and no clock of its own.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

class spooky_board
{
public:
	struct counters {
		uint64_t commands = 0;      // whole commands taken
		uint64_t unknown = 0;       // bytes dropped: an opcode the board does not know, or no sync byte
		uint64_t replies = 0;       // messages sent to the game
		uint64_t switch_events = 0; // of them, switch changes
		uint64_t pulses = 0;        // coil pulses started
		uint64_t led_commands = 0;
	};

	virtual ~spooky_board() = default;

	// the power coming on: everything off, nothing configured. Switches keep their levels
	virtual void reset() = 0;
	// the game's link dropped and came back: a command it had half sent, and what was waiting for it, are gone with
	// the old link. The board itself carries on, as the machine's does
	virtual void restart_link() = 0;

	// the game's bytes, in order. A whole command acts at once; a partial one waits for the rest
	virtual void receive(const uint8_t *data, size_t size, double now_ms) = 0;
	// the bytes for the game since the last call (replies, switch changes)
	virtual void take_outgoing(std::vector<uint8_t> &out) = 0;
	// the board's own time passing: pulses end, flippers drop to hold, lights blink
	virtual void tick(double now_ms) = 0;

	// a switch from the table, as the board's own spec has it (each board's header says); a change goes to the game
	virtual void set_switch(int number, bool active, double now_ms) = 0;
	virtual bool get_switch(int number) const = 0;

	// outputs, in the board's own numbering (each board's header says)
	virtual uint8_t output_level(int number) const = 0;          // 0-255: what the coil or flasher gets now
	virtual bool output_used(int number) const = 0;              // configured or driven by the game since the reset
	virtual int servo(int number) const = 0;                     // its angle (0-180), or -1 when it is off or never set
	virtual int servo360(int number) const = 0;                  // a continuous servo's value, -1 for none
	virtual double stepper_mm() const = 0;
	virtual uint8_t stepper_status() const = 0;
	virtual int number_sign() const = 0;                         // the two-digit number sign: 0-99, -1 when it is off or not there
	virtual void led(int index, uint8_t rgb[3], double now_ms) const = 0;  // the colour the LED shows now
	virtual int led_count() const = 0;
	// the start and launch buttons' lights: bit 0 and bit 1, each on when CLEAR (the Warden's own sense)
	virtual uint8_t cabinet_lights() const = 0;
	// a topper on switch lines of the board that the game drives as outputs: the k-th one on (the Warden's snake)
	virtual bool topper_line(int k) const { (void)k; return false; }
	virtual bool flippers_enabled() const = 0;                   // GAME ON: the flipper rules are live
	virtual bool autoactions_on() const = 0;                     // a coil the board fires from a switch by itself
	// the k-th flipper rule: 1 and its button, coils and EOS switch (-1 for none), 0 for no k-th rule
	virtual int flipper_rule(int k, int *button, int *high, int *low, int *eos) const = 0;
	virtual const counters &stats() const = 0;
	// the last unknown opcode, for a log line: 0x100 | the opcode, 0 for none since the last call
	virtual int take_unknown_opcode() = 0;
};
