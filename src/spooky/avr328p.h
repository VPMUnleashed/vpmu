// license:BSD-3-Clause

// PinMAME Spooky subsystem - an ATmega328P, as an Arduino Nano has it (16 MHz)
//
// The machines' light kit - the RGB LEDs of the topper, the speaker panel and the buttons - is a Nano on a serial
// line of its own, and its effects run in the Nano: the game only names them. So VPMU runs the kit's own firmware, out
// of the user's set, on this. It is the chip as far as the Arduino core and an LED library use it: the whole
// instruction set at its own speed, timers 0 and 1, the serial port, the pins, the ADC and the EEPROM's registers.
//
// The LEDs are the one-wire kind (WS2812): a bit is a pulse, its length the bit's value, a pause of 50 microseconds the
// end of the picture. A pin that carries such pulses is read as a chain; led_bytes() is the last whole picture on it, in
// the wire's own order.
//
// No I/O and no clock of its own: the caller gives it the bytes for its serial port and runs it up to a time.

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

class avr328p
{
public:
	static const uint64_t HZ = 16000000;
	static const int PINS = 20;          // Arduino's numbers: 0-7 port D, 8-13 port B, 14-19 port C

	// the firmware, as Intel HEX; false with why
	bool load_hex(const char *text, size_t size, std::string &error);
	bool loaded() const { return !m_code.empty(); }
	// the power coming on
	void reset();
	// on to this cycle since the reset
	void run(uint64_t until);
	uint64_t cycles() const { return m_now; }

	// the serial port: bytes to it, taken at its own rate and none lost, and what it sent
	void receive(const uint8_t *data, size_t size);
	void take_sent(std::vector<uint8_t> &out);
	uint32_t baud() const;               // as the firmware set it, 0 before

	// the pins: what the firmware drives (false for an input), and the LED chain on one
	bool pin(int number) const;
	const std::vector<uint8_t> &led_bytes(int number);
	uint32_t led_pictures(int number) const { return m_chain[number].pictures; }

	bool stopped() const { return m_bad != 0; }   // an instruction the chip does not have
	uint32_t stopped_at() const { return m_bad; }

private:
	struct insn { uint8_t op, d, r; uint8_t two; uint16_t k; };   // two: it takes two words
	struct chain {
		bool high = false;
		uint64_t rose = 0, fell = 0;
		std::vector<uint8_t> building, shown;
		uint8_t byte = 0;
		int bits = 0;
		uint32_t pictures = 0;
	};

	static insn decode(uint16_t w, uint16_t next);
	void step();
	uint8_t read(uint16_t a);
	void write(uint16_t a, uint8_t v);
	void push(uint8_t v) { m_data[sp()] = v; set_sp(uint16_t(sp() - 1)); }
	uint8_t pop() { set_sp(uint16_t(sp() + 1)); return m_data[sp()]; }
	uint16_t sp() const { return uint16_t((m_data[0x5D] | m_data[0x5E] << 8) & 0x0FFF); }
	void set_sp(uint16_t v) { m_data[0x5D] = uint8_t(v); m_data[0x5E] = uint8_t(v >> 8); }
	uint16_t pair(int r) const { return uint16_t(m_data[r] | m_data[r + 1] << 8); }
	void set_pair(int r, uint16_t v) { m_data[r] = uint8_t(v); m_data[r + 1] = uint8_t(v >> 8); }
	void skip();                         // over the next instruction
	void interrupt(int vector);
	void events();                       // what the time brings: the timers, the serial port, the ADC
	void next_event();                   // when that is due again
	void timer0_sync();
	void timer1_sync();
	unsigned timer1_top() const;
	void drive(int port, uint8_t was, uint8_t is);
	void edge(chain &c, bool high);
	void latch(chain &c);
	uint32_t byte_cycles() const;

	std::vector<insn> m_code;            // one a word of the flash
	std::vector<uint8_t> m_flash;
	uint8_t m_data[0x1000] = {};         // registers, I/O, 2 KB of RAM from 0x100 (past it: open)
	uint8_t m_eeprom[1024];
	uint16_t m_pc = 0;
	uint8_t m_sreg = 0;
	uint64_t m_now = 0, m_due = 0;
	bool m_check = false;                // an interrupt may be waiting
	bool m_hold = false;                 // the instruction after SEI and RETI runs before one is taken
	uint32_t m_bad = 0;

	uint64_t m_t0_at = 0, m_t1_at = 0;   // the timers' last count
	uint32_t m_t1 = 0;                   // timer 1's place in its period (up and down for the phase-correct ones)
	std::deque<uint8_t> m_rx;
	uint8_t m_rx_byte = 0;
	uint64_t m_rx_at = 0, m_tx_at = 0, m_adc_at = 0;
	bool m_tx_busy = false, m_adc_busy = false;
	std::vector<uint8_t> m_sent;
	chain m_chain[PINS];
};
