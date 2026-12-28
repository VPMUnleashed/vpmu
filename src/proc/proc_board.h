// license:BSD-3-Clause

// VPMU's P-ROC and P3-ROC, at the level of the board's USB link.
//
// libpinproc talks to the board's FPGA in 32-bit words, most significant byte first. A header word says what
// follows: bit 31 set is a write of <length> words (bits 20-30) to <module> (bits 16-19) starting at <address>
// (bits 0-15); bit 31 clear asks the board for <length> words from there. The board answers a request with a
// header (bit 31 clear) and the words, and sends events on its own with a header that has bit 31 set and one
// word. This is that FPGA: the registers a game reads, the switches it reports, the switch rules that drive
// coils without the host, the drivers' own timing (pulses, schedules, patter), the watchdog, and the boards
// behind it that a game reaches through it: PD-LED boards on the PDB bus, and chips on the P3-ROC's I2C bus
// (the PCA9685 servo driver among them).
//
// The model holds no I/O and no clock of its own: the caller feeds it the host's bytes, takes the bytes it
// answers with, gives it the time in milliseconds, and reads the outputs.

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace vpmu_proc {

constexpr uint32_t k_p_roc_chip_id = 0xfeedbeef;
constexpr uint32_t k_p3_roc_chip_id = 0xf33db33f;
constexpr unsigned k_switches = 256;
constexpr unsigned k_drivers = 256;
constexpr unsigned k_pdb_boards = 64;     // board addresses on the PDB bus; 0x3f is all of them
constexpr unsigned k_pdled_outputs = 256; // the LED index register is 8 bits
constexpr unsigned k_i2c_devices = 128;

// a driver as the game last set it: the two words of its entry in the driver table
struct driver_config {
	uint32_t w0 = 0, w1 = 0;
	bool on() const { return (w0 >> 9) & 1; }
	unsigned drive_ms() const { return w0 & 0xff; }     // a pulse's ms; a schedule's seconds; patter's first ms
	bool polarity() const { return (w0 >> 8) & 1; }
	bool wait_first_slot() const { return (w0 >> 11) & 1; }
	uint32_t timeslots() const { return (w0 >> 16) | (w1 << 16); }
	unsigned patter_on_ms() const { return (w1 >> 16) & 0x7f; }
	unsigned patter_off_ms() const { return (w1 >> 23) & 0x7f; }
	bool patter() const { return (w1 >> 30) & 1; }
	bool future() const { return (w1 >> 31) & 1; }
	std::string describe() const;   // "off", "on", "pulse 30 ms", "schedule 0x0f0f0f0f", "patter 2/8 ms"...
};

struct board_counts {
	uint64_t words = 0, requests = 0, writes = 0, events = 0;
	uint64_t driver_writes = 0, rule_writes = 0, rules_fired = 0, reload_held = 0, drivers_ended = 0;
	uint64_t pdb_words = 0, pdled_writes = 0, pdb_unknown = 0;
	uint64_t aux_words = 0, i2c_writes = 0, i2c_reads = 0;
	uint64_t watchdog = 0, watchdog_expired = 0;
	uint64_t unknown_words = 0;   // a header the board does not know, and what followed it
};

class board {
public:
	explicit board(uint32_t chip_id = k_p3_roc_chip_id, uint16_t version = 2, uint16_t revision = 6);

	// bytes from the host at now_ms; the board's answers are appended to reply
	void receive(const uint8_t *bytes, size_t n, double now_ms, std::vector<uint8_t> &reply);
	// the board's own time passing: pulses end, the watchdog runs out
	void tick(double now_ms);
	// the host's link dropped and came back: a word or burst it had half sent is gone with the old link. The
	// board itself carries on, as the machine's does
	void restart_link() { m_partial_n = 0; m_burst.clear(); m_burst_need = 0; }

	// a switch the machine moved, as it is wired: an NC opto at rest is closed. Sends the events the game's
	// rules ask for and applies the rules' driver changes, as the FPGA does.
	void set_switch(unsigned number, bool closed, double now_ms, std::vector<uint8_t> &reply);
	bool switch_closed(unsigned number) const { return number < k_switches && !((m_open[number >> 5] >> (number & 31)) & 1); }
	// whether a switch's own rules (and those they link to) change this driver when the switch closes (closed) or
	// opens: a game's flipper rules show this way, so a machine can tell whether its flippers are on
	bool rule_drives(unsigned number, bool closed, unsigned driver) const;

	// drivers: whether one is on at now_ms, and how much of the time it is on (0-1: patter's duty once its first
	// pulse is over; otherwise 0 or 1, as on() is)
	const driver_config &driver(unsigned n) const { return m_drivers[n % k_drivers]; }
	bool driver_on(unsigned n, double now_ms) const;
	double driver_duty(unsigned n, double now_ms) const;
	// whether driver n is a plain pulse (no patter, no schedule) that the board's clock ended after since_ms and by
	// now_ms: what the game's pulse time ends, not the game's own command
	bool pulse_ended(unsigned n, double since_ms, double now_ms) const;
	bool driver_used(unsigned n) const { return m_run[n % k_drivers].used; }

	// PD-LED: an output's brightness at now_ms (0-255, as the game sent it: its polarity is the game's), and
	// whether the game has written to that board
	uint8_t pdled(unsigned board_address, unsigned index, double now_ms) const;
	bool pdled_used(unsigned board_address) const { return board_address < k_pdb_boards && m_pdled[board_address].used; }

	// I2C: a chip's register as the game last wrote it, and whether the game has touched the chip. For a PCA9685
	// (0x40-0x7f): a channel's pulse width now in microseconds (-1: none, the channel or chip is off), and the
	// width it was last driven with, where a servo on it sits (-1: never driven). Games power a servo down once
	// it has moved, so the second is the servo's position.
	uint8_t i2c_register(unsigned device, unsigned reg) const;
	bool i2c_used(unsigned device) const { return device < k_i2c_devices && m_i2c[device].used; }
	int pca9685_pulse_us(unsigned device, unsigned channel) const;
	int pca9685_position_us(unsigned device, unsigned channel) const;
	// a PCA9685 channel's on-time in counts of its 4096-count cycle (0-4096; 0 while the chip sleeps), which is
	// how much an LED on it lights: -1 before the game has written to the chip
	int pca9685_on_counts(unsigned device, unsigned channel) const;

	// the aux port: a program of up to 256 commands (the P-ROC's in its driver module, the P3-ROC's in module 5,
	// where libpinproc always writes it from address 0) that the FPGA runs from address 0 while the entry there is
	// active, putting a byte on its eight data lines with each output command and waiting its delay (microseconds),
	// until a jump back to 0 starts the next pass. The rising edges on data line `line` (0-7) since power-up, a
	// fraction of a pass while one runs: a stepper's step input on that line takes a step on each (Dutch Pinball's)
	double aux_rises(unsigned line, double now_ms) const;
	// a WPC machine's drivers 64-71 (solenoids 25-28 and the four after them) share a latch with the aux port's
	// data lines, which holds what was written to it last: the driver table's entry, or the byte the aux port put
	// out (always that while a loop runs there, which writes it on each pass). From the aux port, a driver of the
	// eight is on while its line is at the driver's polarity (low for a WPC machine's). Bride of Pinbot 2.0 drives
	// the helmet's lights (data, clock) and the head's motor and relay that way, never by the driver table
	static constexpr unsigned k_wpc_aux_drivers = 64;
	// Bride of Pinbot's helmet: 16 lights on a shift register that takes a bit each time C26 (driver 65, the clock)
	// turns on, 1 if C25 (64, the data) is on then, from the driver table or the aux port; the newest is bit 0 (a
	// loop on the aux port: what it holds once the loop has run a while). False while nothing was clocked in
	void set_wpc_helmet(bool helmet) { m_helmet = helmet; }
	bool wpc_helmet(uint64_t &bits) const { bits = m_helmet_bits; return m_helmet_count > 0; }
	// the times driver n turned on since power-up, each of a patter's cycles counted: a stepper's step input on a
	// driver takes a step on each
	double driver_rises(unsigned n, double now_ms) const;

	bool host_events() const { return m_host_events; }
	bool watchdog_expired() const { return m_wd_expired; }
	unsigned watchdog_ms() const { return m_wd_word & 0x3fff; }
	const board_counts &counts() const { return m_counts; }
	uint32_t chip_id() const { return m_chip_id; }
	// the board's setting for the machine it is in: a WPC machine's (a Williams cabinet's driver boards) or not
	// (Stern, PDB). libpinproc reads it when it opens the board, and refuses a WPC game on a board set otherwise
	void set_wpc(bool wpc) { m_wpc = wpc; }
	bool wpc() const { return m_wpc; }

	// told as they happen: a driver the game or a switch rule changed (from_rule), a PDB bus word, a write to
	// the I2C bus (P3-ROC), the watchdog running out or being tickled again after it did
	std::function<void(unsigned driver, const driver_config &now, bool from_rule)> on_driver;
	std::function<void(uint32_t word)> on_pdb;
	std::function<void(unsigned device, unsigned reg, uint8_t value)> on_i2c;
	std::function<void(bool expired)> on_watchdog;

private:
	struct driver_run {
		bool active = false, used = false;
		double start = 0, end = -1;   // end < 0: until told otherwise
		double rises = 0;             // the times it turned on before this run
		double written = -1;          // when the game last wrote its entry
	};
	struct aux_engine {
		bool running = false;
		double since = 0, pass_ms = 1;   // when the running loop's first pass began, and how long a pass takes
		double per_pass[8] = {};         // each data line's rising edges in a pass
		double base[8] = {};             // and before 'since'
		uint8_t data = 0;                // the lines at the end of the last pass worked out
		bool wrote = false;              // a byte has been put out since power-up (a WPC machine's latch holds it)
		double out_at = -1;              // when the last program that put one out was written
	};
	struct rule {
		uint32_t w[3] = { 0, 0, 0 };
		double last = -1e9;           // its last driver change, for the reload limit
	};
	struct pdled_output {
		uint8_t from = 0, to = 0;
		double start = 0, ms = 0;     // a fade from 'from' to 'to' over ms from start; ms 0: 'to' now
	};
	struct pdled_board {
		bool used = false;
		uint8_t index = 0;
		uint16_t fade_rate = 0;
		pdled_output out[k_pdled_outputs];
	};
	struct i2c_device {
		bool used = false;
		uint8_t reg[512] = {};
		uint16_t driven[16] = {};   // PCA9685: each channel's last pulse, in counts (0: never)
	};

	void header(uint32_t w, std::vector<uint8_t> &reply);
	void write_burst(unsigned module, uint32_t address, const uint32_t *words, size_t n, std::vector<uint8_t> &reply);
	uint32_t read_word(unsigned module, uint32_t address);
	void set_driver(unsigned d, uint32_t w0, uint32_t w1, bool from_rule);
	void apply_rule(unsigned index, uint32_t event_word, std::vector<uint8_t> &reply, int depth);
	void event(uint32_t word, std::vector<uint8_t> &reply);
	void pdb_word(uint32_t word);
	void pdled_write(pdled_board &b, unsigned reg, uint8_t data);
	i2c_device &i2c(unsigned device);
	void pca9685_write(unsigned device, unsigned reg, uint8_t value);
	bool pca9685_answers(unsigned chip, unsigned address) const;
	void watchdog_write(uint32_t word);
	static double run_rises(const driver_run &r, const driver_config &c, double until);
	void aux_write(uint32_t address, const uint32_t *words, size_t n);
	void aux_settle(double now_ms);
	static void put(uint32_t w, std::vector<uint8_t> &out);

	uint32_t m_chip_id;
	uint32_t m_version;
	double m_now = 0;
	uint32_t m_open[k_switches / 32];    // a set bit is an open switch, as the board reports them
	driver_config m_drivers[k_drivers];
	driver_run m_run[k_drivers];
	std::unordered_map<unsigned, rule> m_rules;   // by rule index: debounce << 9 | open << 8 | switch, or a link
	std::unordered_map<uint32_t, uint32_t> m_regs;   // module << 16 | address -> the last word written there
	bool m_host_events = false;
	bool m_wpc = false;
	// the watchdog (manager register 2): enabled, its time, when it runs out, and whether it has
	bool m_wd_enabled = false, m_wd_expired = false;
	uint32_t m_wd_word = 0;
	double m_wd_due = 0;
	pdled_board m_pdled[k_pdb_boards];
	i2c_device m_i2c[k_i2c_devices];
	board_counts m_counts;
	uint32_t m_aux[256] = {};
	aux_engine m_auxrun;
	static constexpr unsigned k_helmet_data = 64, k_helmet_clock = 65;
	bool m_helmet = false;
	uint64_t m_helmet_bits = 0, m_helmet_count = 0;
	void helmet_in(bool bit) { m_helmet_bits = (m_helmet_bits << 1) | (bit ? 1u : 0u); m_helmet_count++; }
	bool wpc_latched(unsigned n) const;   // driver n (64-71) is the aux port's on a WPC machine now

	// the word stream from the host
	uint8_t m_partial[4];
	unsigned m_partial_n = 0;
	uint32_t m_burst_header = 0;
	std::vector<uint32_t> m_burst;
	size_t m_burst_need = 0;
};

} // namespace vpmu_proc
