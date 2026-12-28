// license:BSD-3-Clause

#include "proc_board.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace vpmu_proc {

namespace {

// module selects
constexpr unsigned k_manager = 0, k_switch = 2, k_driver = 3, k_state_change = 4, k_aux = 5, k_i2c = 7, k_unassociated = 15;

// manager registers
constexpr uint32_t k_reg_chip_id = 0, k_reg_version = 1, k_reg_watchdog = 2;
// the board's own setting switches (manager register 3), which libpinproc reads with the chip's ID: bit 0 set is a
// WPC machine's board, clear a Stern one's
constexpr uint32_t k_reg_settings = 3, k_settings_wpc = 1;
// the watchdog register: its time in ms (bits 0-13), on (bit 14), run out (bit 30)
constexpr unsigned k_wd_enable = 14, k_wd_expired = 30;
constexpr uint32_t k_wd_time_mask = 0x3fff;

// state-change module: its configuration word, where bit 0 turns the events to the host on
constexpr uint32_t k_state_change_config = 0x1000;
constexpr uint32_t k_rule_drive_now = 1u << 13;

// switch-rule word 2
constexpr unsigned k_rule_notify = 23, k_rule_reload = 31, k_rule_link_active = 10, k_rule_link_address = 11, k_rule_change_output = 9;
// a rule with its reload bit changes its driver at most once in this time
constexpr double k_reload_ms = 256;

// switch event, its layout by the FPGA's version: from 2 (the P3-ROC's, the P-ROC's from 2.0) the switch in bits 0-10,
// open 12, debounced 13, a 16-bit time from 16 (the type, 0: a switch, in 14-15); before 2 (a P-ROC 1.x) the switch in
// 0-7, open 8, debounced 9, the type in 10-11, a 20-bit time from 12. libpinproc reads it by the version it reads;
// one from before the second layout (Bride of Pinbot 2.0's PinMAME's) reads every event in the first
constexpr unsigned k_event_state = 12, k_event_debounced = 13, k_event_time = 16;
constexpr unsigned k_event_v1_state = 8, k_event_v1_debounced = 9, k_event_v1_time = 12;

// a schedule's 32 bits are the 32 slots of each second, counted by the board's clock
constexpr double k_slot_ms = 1000.0 / 32;

// PDB bus words: command << 24 | board << 16 | register << 8 | data. PD-LED's registers: the LED index, its
// colour now, a colour to fade to, and the board's fade rate (low and high byte), in 4 ms steps (procgame sends
// its fade time / 4)
constexpr unsigned k_pdb_write = 0x01, k_pdb_clear_all = 0x07, k_pdb_broadcast = 0x3f;
constexpr unsigned k_led_index = 0, k_led_color = 1, k_led_fade_color = 2, k_led_rate_low = 3, k_led_rate_high = 4;
constexpr double k_led_fade_unit_ms = 4;

// I2C: a write's address is device << 9 | register, its word the byte
constexpr unsigned k_i2c_device_shift = 9;
constexpr uint32_t k_i2c_register_mask = 0x1ff;

// PCA9685 (16 PWM channels, at 0x40-0x7f): MODE1 (sleep is bit 4), the channels' ON/OFF counts from register 6,
// four a channel, a full-on or full-off flag in bit 4 of the high bytes, and the prescaler for its 25 MHz clock
constexpr unsigned k_pca_mode1 = 0x00, k_pca_mode2 = 0x01, k_pca_led0 = 0x06, k_pca_prescale = 0xfe;
constexpr uint8_t k_pca_sleep = 0x10, k_pca_full = 0x10;
// its other addresses: SUBADR1-3 (registers 2-4, answered when MODE1 bits 3-1 are set) and ALLCALLADR (register 5,
// MODE1 bit 0; 0x70 at power-up), each as the address shifted left by one. ALL_LED_ON_L to ALL_LED_OFF_H (0xfa-0xfd)
// load that byte of all sixteen channels
constexpr unsigned k_pca_subadr1 = 0x02, k_pca_allcall = 0x05, k_pca_all_led = 0xfa;

double next_slot(double now) { return std::ceil(now / k_slot_ms) * k_slot_ms; }

// a PCA9685 channel's pulse in counts of its clock (0: none)
unsigned pca9685_counts(const uint8_t *r, unsigned channel)
{
	const uint8_t *c = r + k_pca_led0 + 4 * channel;
	if (c[3] & k_pca_full) return 0;
	if (c[1] & k_pca_full) return 4096;
	const unsigned on = c[0] | ((c[1] & 0x0f) << 8), off = c[2] | ((c[3] & 0x0f) << 8);
	return (off - on) & 0xfff;
}

// one count is (prescale + 1) / 25 MHz
int pca9685_us(const uint8_t *r, unsigned counts) { return int(std::lround(counts * (r[k_pca_prescale] + 1) / 25.0)); }

} // namespace

std::string driver_config::describe() const
{
	char s[96];
	if (!on() && !patter()) return "off";
	if (patter())
		snprintf(s, sizeof s, "%spatter %u/%u ms%s", on() ? "" : "pulsed ", patter_on_ms(), patter_off_ms(),
		         drive_ms() ? (std::string(on() ? ", first " : " for ") + std::to_string(drive_ms()) + " ms").c_str() : "");
	else if (future())
		snprintf(s, sizeof s, "pulse %u ms at %u", drive_ms(), timeslots() & 0x3ff);
	else if (timeslots())
		snprintf(s, sizeof s, "schedule 0x%08x%s", timeslots(), drive_ms() ? (std::string(" for ") + std::to_string(drive_ms()) + " s").c_str() : "");
	else if (drive_ms())
		snprintf(s, sizeof s, "pulse %u ms", drive_ms());
	else
		return "on";
	return s;
}

board::board(uint32_t chip_id, uint16_t version, uint16_t revision)
	: m_chip_id(chip_id), m_version((uint32_t(version) << 16) | revision)
{
	for (uint32_t &w : m_open) w = 0xffffffff;
	// a PCA9685 powers up asleep, at its default prescaler, every channel fully off
	for (unsigned d = 0x40; d < k_i2c_devices; d++) {
		uint8_t *r = m_i2c[d].reg;
		r[k_pca_mode1] = 0x11;
		r[k_pca_mode2] = 0x04;
		r[k_pca_subadr1] = 0xe2;
		r[k_pca_subadr1 + 1] = 0xe4;
		r[k_pca_subadr1 + 2] = 0xe8;
		r[k_pca_allcall] = 0xe0;
		r[k_pca_prescale] = 0x1e;
		for (unsigned c = 0; c < 16; c++) r[k_pca_led0 + 4 * c + 3] = k_pca_full;
	}
}

void board::put(uint32_t w, std::vector<uint8_t> &out)
{
	out.push_back(uint8_t(w >> 24));
	out.push_back(uint8_t(w >> 16));
	out.push_back(uint8_t(w >> 8));
	out.push_back(uint8_t(w));
}

void board::receive(const uint8_t *bytes, size_t n, double now_ms, std::vector<uint8_t> &reply)
{
	tick(now_ms);
	for (size_t i = 0; i < n; i++) {
		m_partial[m_partial_n++] = bytes[i];
		if (m_partial_n < 4) continue;
		m_partial_n = 0;
		const uint32_t w = (uint32_t(m_partial[0]) << 24) | (uint32_t(m_partial[1]) << 16) | (uint32_t(m_partial[2]) << 8) | m_partial[3];
		m_counts.words++;
		if (m_burst_need) {
			m_burst.push_back(w);
			if (m_burst.size() == m_burst_need) {
				write_burst((m_burst_header >> 16) & 0xf, m_burst_header & 0xffff, m_burst.data(), m_burst.size(), reply);
				m_burst.clear();
				m_burst_need = 0;
			}
		}
		else
			header(w, reply);
	}
}

void board::tick(double now_ms)
{
	m_now = now_ms;
	for (unsigned d = 0; d < k_drivers; d++) {
		driver_run &r = m_run[d];
		if (r.active && r.end >= 0 && now_ms >= r.end) {
			r.rises += run_rises(r, m_drivers[d], r.end);
			r.active = false;
			m_counts.drivers_ended++;
		}
	}
	// the watchdog runs out: the FPGA turns every driver off
	if (m_wd_enabled && !m_wd_expired && now_ms >= m_wd_due) {
		m_wd_expired = true;
		m_counts.watchdog_expired++;
		for (unsigned d = 0; d < k_drivers; d++) {
			driver_run &r = m_run[d];
			if (r.active) r.rises += run_rises(r, m_drivers[d], m_wd_due);
			r.active = false;
		}
		if (on_watchdog) on_watchdog(true);
	}
}

// the times a driver's run turned it on from its start until 'until'
double board::run_rises(const driver_run &r, const driver_config &c, double until)
{
	if (!r.active) return 0;
	if (r.end >= 0 && until > r.end) until = r.end;
	if (until < r.start) return 0;
	double t = until - r.start;
	if (c.patter()) {
		double n = 0;
		if (c.on() && c.drive_ms()) {   // on for drive_ms, then the patter's first on time goes on from it
			n = 1;
			if (t < c.drive_ms()) return n;
			t -= c.drive_ms();
			const unsigned on = c.patter_on_ms(), off = c.patter_off_ms();
			if (!on || !off) return n;
			return n + std::floor(t / double(on + off));
		}
		const unsigned on = c.patter_on_ms(), off = c.patter_off_ms();
		if (!on) return 0;
		if (!off) return 1;
		return 1 + std::floor(t / double(on + off));
	}
	if (c.timeslots() && !c.future()) {
		// a schedule: each slot that is on after one that is off, its 32 slots a second
		const uint32_t s = c.timeslots();
		unsigned per_second = 0;
		for (uint32_t b = s & ~((s << 1) | (s >> 31)); b; b &= b - 1) per_second++;
		const double first = std::floor(r.start / k_slot_ms), last = std::floor(until / k_slot_ms);
		const double cycles = std::floor((last - first) / 32);
		double n = cycles * per_second;
		const double from = first + cycles * 32;
		bool was = cycles > 0 && ((s >> (unsigned(from - 1) & 31)) & 1);
		for (double k = from; k <= last; k++) {
			const bool is = (s >> (unsigned(k) & 31)) & 1;
			if (is && !was) n++;
			was = is;
		}
		return n;
	}
	return 1;
}

double board::driver_rises(unsigned n, double now_ms) const
{
	n %= k_drivers;
	const driver_run &r = m_run[n];
	return r.rises + run_rises(r, m_drivers[n], now_ms);
}

// --- the aux port
namespace {
constexpr unsigned k_aux_active = 31, k_aux_command = 16, k_aux_output_delay = 20;
constexpr uint32_t k_aux_output_delay_mask = 0x7ff, k_aux_delay_mask = 0x3fff;
constexpr unsigned k_aux_cmd_jump = 0, k_aux_cmd_delay = 1, k_aux_cmd_output = 2;
} // namespace

void board::aux_settle(double now_ms)
{
	aux_engine &e = m_auxrun;
	if (!e.running || now_ms <= e.since) return;
	const double passes = std::floor((now_ms - e.since) / e.pass_ms);
	for (unsigned b = 0; b < 8; b++) e.base[b] += passes * e.per_pass[b];
	e.since += passes * e.pass_ms;
}

void board::aux_write(uint32_t address, const uint32_t *words, size_t n)
{
	aux_engine &e = m_auxrun;
	aux_settle(m_now);
	for (size_t i = 0; i < n; i++) m_aux[(address + i) & 0xff] = words[i];

	// the program from address 0: one pass, from the lines' state 'data', to a jump back to 0 (a loop) or an entry
	// that is off (the engine stops there)
	// the helmet's lines (Bride of Pinbot, WPC): the bits a pass clocks in
	const bool helmet = m_wpc && m_helmet;
	const unsigned hd = k_helmet_data - k_wpc_aux_drivers, hc = k_helmet_clock - k_wpc_aux_drivers;
	const unsigned hdp = m_drivers[k_helmet_data].polarity(), hcp = m_drivers[k_helmet_clock].polarity();
	struct pass { double us = 0; unsigned rises[8] = {}; uint8_t data = 0; bool loops = false, out = false; std::vector<uint8_t> clocked; };
	auto run = [&](uint8_t data) {
		pass p;
		p.data = data;
		unsigned pc = 0;
		for (unsigned step = 0; step < 4096; step++) {
			const uint32_t w = m_aux[pc];
			if (!((w >> k_aux_active) & 1)) return p;
			const unsigned cmd = (w >> k_aux_command) & 3;
			if (cmd == k_aux_cmd_jump) {
				pc = w & 0xff;
				if (pc == 0) { p.loops = true; return p; }
				continue;
			}
			if (cmd == k_aux_cmd_output) {
				const uint8_t to = uint8_t(w);
				for (unsigned b = 0; b < 8; b++)
					if (((to & ~p.data) >> b) & 1) p.rises[b]++;
				if (helmet && ((unsigned(to) >> hc) & 1u) == hcp && ((unsigned(p.data) >> hc) & 1u) != hcp && p.clocked.size() < 4096)
					p.clocked.push_back(((unsigned(to) >> hd) & 1u) == hdp ? 1 : 0);
				p.data = to;
				p.out = true;
				p.us += (w >> k_aux_output_delay) & k_aux_output_delay_mask;
			}
			else if (cmd == k_aux_cmd_delay)
				p.us += w & k_aux_delay_mask;
			pc = (pc + 1) & 0xff;
		}
		p.loops = true;   // a program that never comes back to 0 runs on: count it as a loop of what it did
		return p;
	};

	const bool on = (m_aux[0] >> k_aux_active) & 1;
	if (e.running) {
		// the engine finishes the pass it is in before it looks at address 0 again
		for (unsigned b = 0; b < 8; b++) e.base[b] += e.per_pass[b];
		e.running = false;
		if (e.wrote) e.out_at = m_now;   // a loop wrote the latch on each pass, up to now
	}
	if (!on) return;
	const pass first = run(e.data);
	if (first.out) {
		e.wrote = true;
		e.out_at = m_now;
	}
	for (const uint8_t b : first.clocked) helmet_in(b != 0);
	if (!first.loops || first.us <= 0) {   // runs once (or does nothing)
		for (unsigned b = 0; b < 8; b++) e.base[b] += first.rises[b];
		e.data = first.data;
		return;
	}
	// a loop: count a pass as the engine sees it once running, from the lines' state at the end of a pass
	const pass steady = run(first.data);
	e.running = true;
	e.since = m_now;
	e.pass_ms = std::max(steady.us, 1.0) / 1000.0;
	e.data = steady.data;
	for (unsigned b = 0; b < 8; b++) e.per_pass[b] = steady.rises[b];
	// the helmet once the loop has run a while: its passes until 64 bits went in
	for (unsigned k = 0; !steady.clocked.empty() && k < 64 && k * steady.clocked.size() < 64; k++)
		for (const uint8_t b : steady.clocked) helmet_in(b != 0);
}

bool board::wpc_latched(unsigned n) const
{
	const aux_engine &e = m_auxrun;
	return m_wpc && n >= k_wpc_aux_drivers && n < k_wpc_aux_drivers + 8 && e.wrote &&
		(e.running || e.out_at >= m_run[n].written);
}

double board::aux_rises(unsigned line, double now_ms) const
{
	if (line >= 8) return 0;
	const aux_engine &e = m_auxrun;
	double n = e.base[line];
	if (e.running && now_ms > e.since) n += e.per_pass[line] * (now_ms - e.since) / e.pass_ms;
	return n;
}

void board::header(uint32_t w, std::vector<uint8_t> &reply)
{
	const bool write = w >> 31;
	const unsigned length = (w >> 20) & 0x7ff;
	const unsigned module = (w >> 16) & 0xf;
	const uint32_t address = w & 0xffff;
	if (write) {
		if (length) {
			m_burst_header = w;
			m_burst_need = length;
		}
		return;
	}
	m_counts.requests++;
	put((uint32_t(length) << 20) | (uint32_t(module) << 16) | address, reply);
	for (unsigned i = 0; i < length; i++)
		put(read_word(module, address + i), reply);
}

uint32_t board::read_word(unsigned module, uint32_t address)
{
	if (module == k_manager) {
		if (address == k_reg_chip_id) return m_chip_id;
		if (address == k_reg_version) return m_version;
		if (address == k_reg_watchdog) return (m_wd_word & ~(1u << k_wd_expired)) | (uint32_t(m_wd_expired) << k_wd_expired);
		if (address == k_reg_settings) return m_wpc ? k_settings_wpc : 0;
	}
	if (module == k_switch) {
		// the switch states, a set bit open, then whether each has settled (all have, here)
		const uint32_t state = m_chip_id == k_p3_roc_chip_id ? 16 : 4;
		const uint32_t debounce = m_chip_id == k_p3_roc_chip_id ? 32 : 12;
		if (address >= state && address < state + k_switches / 32) return m_open[address - state];
		if (address >= debounce && address < debounce + k_switches / 32) return 0xffffffff;
	}
	if (module == k_i2c && m_chip_id == k_p3_roc_chip_id) {
		m_counts.i2c_reads++;
		return i2c_register((address >> k_i2c_device_shift) & 0x7f, address & k_i2c_register_mask);
	}
	const auto r = m_regs.find((uint32_t(module) << 16) | address);
	return r == m_regs.end() ? 0 : r->second;
}

void board::write_burst(unsigned module, uint32_t address, const uint32_t *words, size_t n, std::vector<uint8_t> &reply)
{
	m_counts.writes++;
	auto store = [&] {
		for (size_t i = 0; i < n; i++) m_regs[(uint32_t(module) << 16) | ((address + i) & 0xffff)] = words[i];
	};
	switch (module) {
	case k_manager:
		for (size_t i = 0; i < n; i++)
			if (((address + i) & 0xffff) == k_reg_watchdog) watchdog_write(words[i]);
		store();
		break;

	case k_driver: {
		const unsigned decode = (address >> 10) & 3;
		if (decode == 1) {   // the driver table: two words a driver, w0 then w1
			m_counts.driver_writes++;
			for (size_t i = 0; i < n; i++) {
				const uint32_t a = (address + i) & 0x3ff;
				const unsigned d = (a >> 1) % k_drivers;
				driver_config c = m_drivers[d];
				(a & 1 ? c.w1 : c.w0) = words[i];
				// a driver changes when its second word is written (or a burst ends after its first)
				if ((a & 1) || i + 1 == n) set_driver(d, c.w0, c.w1, false);
				else m_drivers[d] = c;
			}
		}
		else if (decode == 2) {   // the P-ROC's aux port
			m_counts.aux_words += n;
			aux_write(address & 0xff, words, n);
		}
		else if (decode == 3) {   // the PDB bus (driver and LED boards)
			m_counts.pdb_words += n;
			for (size_t i = 0; i < n; i++) {
				if (on_pdb) on_pdb(words[i]);
				pdb_word(words[i]);
			}
		}
		else
			store();
		break;
	}

	case k_state_change:
		if ((address & ~k_rule_drive_now) == k_state_change_config) {
			m_host_events = words[0] & 1;
			break;
		}
		{
			m_counts.rule_writes++;
			const uint32_t base = address & ~k_rule_drive_now;
			for (size_t i = 0; i < n; i++) {
				const uint32_t a = base + uint32_t(i);
				if ((a & 3) < 3) m_rules[(a >> 2) & 0x3ff].w[a & 3] = words[i];
			}
			// "drive outputs now": a rule for the state a switch is already in acts at once
			if (address & k_rule_drive_now) {
				const unsigned index = (base >> 2) & 0x3ff;
				const unsigned sw = index & 0xff;
				const bool open = (index >> 8) & 1;
				if (!switch_closed(sw) == open) apply_rule(index, 0, reply, 0);
			}
		}
		break;

	case k_aux:   // the P3-ROC's aux port (the P-ROC's DMD)
		m_counts.aux_words += n;
		if (m_chip_id == k_p3_roc_chip_id) aux_write(address, words, n);
		else store();
		break;

	case k_i2c:
		for (size_t i = 0; i < n; i++) {
			const uint32_t a = (address + i) & 0xffff;
			const unsigned dev = (a >> k_i2c_device_shift) & 0x7f, reg = a & k_i2c_register_mask;
			const uint8_t v = uint8_t(words[i]);
			m_counts.i2c_writes++;
			if (dev >= 0x40) {
				// the chip at that address (a write to the all-call address is to no chip of its own), and the others
				// that answer it too (all-call, sub-addresses)
				const bool own = m_i2c[dev].used || dev != unsigned(m_i2c[dev].reg[k_pca_allcall] >> 1);
				for (unsigned c = 0x40; c < k_i2c_devices; c++)
					if (c != dev && m_i2c[c].used && pca9685_answers(c, dev)) pca9685_write(c, reg, v);
				if (own) {
					i2c(dev);
					pca9685_write(dev, reg, v);
				}
			} else {
				i2c(dev).reg[reg] = v;
			}
			if (on_i2c) on_i2c(dev, reg, v);
		}
		break;

	case k_unassociated:   // the FTDI start-up pattern
		break;

	case k_switch:
		store();
		break;

	default:
		m_counts.unknown_words += n;
		store();
		break;
	}
}

void board::set_driver(unsigned d, uint32_t w0, uint32_t w1, bool from_rule)
{
	driver_config &c = m_drivers[d];
	driver_run &r = m_run[d];
	// what the run so far did, and whether the driver is on now: a new run that starts on is no new rise then
	const bool was_on = driver_on(d, m_now);
	r.rises += run_rises(r, c, m_now);
	c.w0 = w0;
	c.w1 = w1;
	r.used = true;
	r.written = m_now;
	r.active = c.on() || c.patter();
	r.start = m_now;
	r.end = -1;
	if (r.active) {
		if (c.patter()) {
			if (c.wait_first_slot()) r.start = next_slot(m_now);
			// pulsed patter: the patter for drive_ms, then off
			if (!c.on()) r.end = r.start + c.drive_ms();
		}
		else if (c.future()) {
			// a pulse when the low 10 bits of the board's millisecond clock reach the given time
			const unsigned at = c.timeslots() & 0x3ff, clock = unsigned(m_now) & 0x3ff;
			r.start = m_now + double((at - clock) & 0x3ff);
			r.end = r.start + c.drive_ms();
		}
		else if (c.timeslots()) {
			if (c.wait_first_slot()) r.start = next_slot(m_now);
			if (c.drive_ms()) r.end = r.start + c.drive_ms() * 1000.0;
		}
		else if (c.drive_ms())
			r.end = m_now + c.drive_ms();
	}
	if (was_on && driver_on(d, m_now)) r.rises -= 1;
	// the helmet's clock from the driver table (the 1991 game, PinMAME's own on the board, pulses it)
	if (m_wpc && m_helmet && d == k_helmet_clock && !was_on && driver_on(d, m_now)) helmet_in(driver_on(k_helmet_data, m_now));
	if (on_driver) on_driver(d, c, from_rule);
}

bool board::driver_on(unsigned n, double now_ms) const
{
	n %= k_drivers;
	const driver_run &r = m_run[n];
	const driver_config &c = m_drivers[n];
	if (wpc_latched(n))   // a WPC machine's latch, from the aux port
		return ((m_auxrun.data >> (n - k_wpc_aux_drivers)) & 1) == unsigned(c.polarity());
	if (!r.active || now_ms < r.start || (r.end >= 0 && now_ms >= r.end)) return false;
	if (c.patter()) {
		double t = now_ms - r.start;
		if (c.on() && c.drive_ms()) {
			if (t < c.drive_ms()) return true;
			t -= c.drive_ms();
		}
		const unsigned on = c.patter_on_ms(), off = c.patter_off_ms();
		if (!on) return false;
		if (!off) return true;
		return std::fmod(t, double(on + off)) < on;
	}
	if (c.timeslots() && !c.future()) {
		const unsigned slot = unsigned(std::floor(now_ms / k_slot_ms)) & 31;
		return (c.timeslots() >> slot) & 1;
	}
	return true;
}

bool board::pulse_ended(unsigned n, double since_ms, double now_ms) const
{
	n %= k_drivers;
	const driver_run &r = m_run[n];
	const driver_config &c = m_drivers[n];
	// tick() has ended the run by now (active false): its end and its entry still tell what it was
	if (wpc_latched(n) || !c.on() || r.end < 0 || c.patter() || (c.timeslots() && !c.future()) || m_wd_expired) return false;
	return r.end > since_ms && r.end <= now_ms;
}

double board::driver_duty(unsigned n, double now_ms) const
{
	n %= k_drivers;
	const driver_run &r = m_run[n];
	const driver_config &c = m_drivers[n];
	if (c.patter() && r.active && now_ms >= r.start && (r.end < 0 || now_ms < r.end)) {
		const bool first = c.on() && c.drive_ms() && now_ms - r.start < c.drive_ms();
		const unsigned on = c.patter_on_ms(), off = c.patter_off_ms();
		if (!first && on + off) return double(on) / (on + off);
	}
	return driver_on(n, now_ms) ? 1.0 : 0.0;
}

void board::apply_rule(unsigned index, uint32_t event_word, std::vector<uint8_t> &reply, int depth)
{
	const auto it = m_rules.find(index);
	if (it == m_rules.end()) return;
	rule &ru = it->second;
	const uint32_t w2 = ru.w[2];
	if (event_word && ((w2 >> k_rule_notify) & 1) && m_host_events) event(event_word, reply);
	if ((w2 >> k_rule_change_output) & 1) {
		if (((w2 >> k_rule_reload) & 1) && m_now - ru.last < k_reload_ms)
			m_counts.reload_held++;
		else {
			ru.last = m_now;
			m_counts.rules_fired++;
			set_driver((w2 & 0x1ff) % k_drivers, ru.w[0], ru.w[1], true);
		}
	}
	if (((w2 >> k_rule_link_active) & 1) && depth < 16) apply_rule((w2 >> k_rule_link_address) & 0x3ff, 0, reply, depth + 1);
}

void board::event(uint32_t word, std::vector<uint8_t> &reply)
{
	m_counts.events++;
	put((1u << 31) | (1u << 20) | (uint32_t(k_state_change) << 16), reply);
	put(word, reply);
}

bool board::rule_drives(unsigned number, bool closed, unsigned driver) const
{
	if (number >= k_switches) return false;
	for (unsigned debounced = 0; debounced < 2; debounced++) {
		unsigned index = (debounced << 9) | (closed ? 0u : 1u) << 8 | number;
		for (int depth = 0; depth <= 16; depth++) {
			const auto it = m_rules.find(index);
			if (it == m_rules.end()) break;
			const uint32_t w2 = it->second.w[2];
			if (((w2 >> k_rule_change_output) & 1) && (w2 & 0x1ff) % k_drivers == driver) return true;
			if (!((w2 >> k_rule_link_active) & 1)) break;
			index = (w2 >> k_rule_link_address) & 0x3ff;
		}
	}
	return false;
}

void board::set_switch(unsigned number, bool closed, double now_ms, std::vector<uint8_t> &reply)
{
	tick(now_ms);
	if (number >= k_switches || switch_closed(number) == closed) return;
	uint32_t &w = m_open[number >> 5];
	const uint32_t bit = 1u << (number & 31);
	w = closed ? (w & ~bit) : (w | bit);
	const uint32_t open = closed ? 0 : 1;
	const bool v2 = (m_version >> 16) >= 2;
	const uint32_t ms = uint32_t(int64_t(now_ms));
	const uint32_t time = v2 ? (ms & 0xffff) << k_event_time : (ms & 0xfffff) << k_event_v1_time;
	// switches from 192 up are never debounced; their debounced rules hold the links of other rules
	const uint32_t kinds = number < 192 ? 2 : 1;
	for (uint32_t debounced = 0; debounced < kinds; debounced++) {
		const uint32_t word = v2 ? time | (debounced << k_event_debounced) | (open << k_event_state) | number
		                         : time | (debounced << k_event_v1_debounced) | (open << k_event_v1_state) | (number & 0xff);
		apply_rule((debounced << 9) | (open << 8) | number, word, reply, 0);
	}
}

void board::watchdog_write(uint32_t word)
{
	m_counts.watchdog++;
	m_wd_word = word;
	m_wd_enabled = (word >> k_wd_enable) & 1;
	if (m_wd_enabled) m_wd_due = m_now + (word & k_wd_time_mask);
	if (m_wd_expired && !((word >> k_wd_expired) & 1)) {
		m_wd_expired = false;
		if (on_watchdog) on_watchdog(false);
	}
}

// --- the PDB bus: PD-LED boards
void board::pdb_word(uint32_t word)
{
	const unsigned command = word >> 24, address = (word >> 16) & 0xff, reg = (word >> 8) & 0xff;
	const uint8_t data = uint8_t(word);
	if (command == k_pdb_write) {
		if (address == k_pdb_broadcast)
			for (pdled_board &b : m_pdled) pdled_write(b, reg, data);
		else if (address < k_pdb_boards)
			pdled_write(m_pdled[address], reg, data);
		else
			m_counts.pdb_unknown++;
	}
	else if (command == k_pdb_clear_all) {
		for (unsigned a = 0; a < k_pdb_boards; a++)
			if (address == k_pdb_broadcast || address == a) {
				m_pdled[a].used = true;
				for (pdled_output &o : m_pdled[a].out) o = pdled_output();
			}
	}
	else
		m_counts.pdb_unknown++;
}

void board::pdled_write(pdled_board &b, unsigned reg, uint8_t data)
{
	b.used = true;
	m_counts.pdled_writes++;
	switch (reg) {
	case k_led_index: b.index = data; break;
	case k_led_color: b.out[b.index] = { data, data, m_now, 0 }; break;
	case k_led_fade_color: {
		pdled_output &o = b.out[b.index];
		const uint8_t from = pdled(unsigned(&b - m_pdled), b.index, m_now);
		o = { from, data, m_now, b.fade_rate * k_led_fade_unit_ms };
		break;
	}
	case k_led_rate_low: b.fade_rate = uint16_t((b.fade_rate & 0xff00) | data); break;
	case k_led_rate_high: b.fade_rate = uint16_t((b.fade_rate & 0x00ff) | (data << 8)); break;
	default: m_counts.pdb_unknown++; break;
	}
}

uint8_t board::pdled(unsigned board_address, unsigned index, double now_ms) const
{
	if (board_address >= k_pdb_boards || index >= k_pdled_outputs) return 0;
	const pdled_output &o = m_pdled[board_address].out[index];
	if (o.ms <= 0 || now_ms >= o.start + o.ms) return o.to;
	if (now_ms <= o.start) return o.from;
	const double f = (now_ms - o.start) / o.ms;
	return uint8_t(std::lround(o.from + (double(o.to) - o.from) * f));
}

// --- the I2C bus (P3-ROC)
board::i2c_device &board::i2c(unsigned device)
{
	i2c_device &d = m_i2c[device % k_i2c_devices];
	d.used = true;
	return d;
}

bool board::pca9685_answers(unsigned chip, unsigned address) const
{
	const uint8_t *r = m_i2c[chip].reg;
	if ((r[k_pca_mode1] & 0x01) && unsigned(r[k_pca_allcall] >> 1) == address) return true;
	for (unsigned k = 0; k < 3; k++)
		if ((r[k_pca_mode1] & (0x08 >> k)) && unsigned(r[k_pca_subadr1 + k] >> 1) == address) return true;
	return false;
}

void board::pca9685_write(unsigned device, unsigned reg, uint8_t value)
{
	i2c_device &d = m_i2c[device];
	d.reg[reg] = value;
	unsigned first = 0, last = 0;   // the channels whose OFF_H this wrote: set, and where a servo on it goes
	if (reg >= k_pca_all_led && reg < k_pca_all_led + 4) {
		for (unsigned c = 0; c < 16; c++) d.reg[k_pca_led0 + 4 * c + (reg - k_pca_all_led)] = value;
		if (reg == k_pca_all_led + 3) last = 16;
	} else if (reg >= k_pca_led0 && reg < k_pca_led0 + 64 && (reg - k_pca_led0) % 4 == 3) {
		first = (reg - k_pca_led0) / 4;
		last = first + 1;
	}
	for (unsigned c = first; c < last; c++) {
		const unsigned counts = pca9685_counts(d.reg, c);
		if (counts) d.driven[c] = uint16_t(counts);
	}
}

int board::pca9685_on_counts(unsigned device, unsigned channel) const
{
	if (device < 0x40 || device >= k_i2c_devices || channel >= 16 || !m_i2c[device].used) return -1;
	const uint8_t *r = m_i2c[device].reg;
	return r[k_pca_mode1] & k_pca_sleep ? 0 : int(pca9685_counts(r, channel));
}

uint8_t board::i2c_register(unsigned device, unsigned reg) const
{
	return device < k_i2c_devices ? m_i2c[device].reg[reg & k_i2c_register_mask] : 0;
}

int board::pca9685_pulse_us(unsigned device, unsigned channel) const
{
	if (device < 0x40 || device >= k_i2c_devices || channel >= 16) return -1;
	const uint8_t *r = m_i2c[device].reg;
	if (r[k_pca_mode1] & k_pca_sleep) return -1;
	const unsigned counts = pca9685_counts(r, channel);
	return counts ? pca9685_us(r, counts) : -1;
}

int board::pca9685_position_us(unsigned device, unsigned channel) const
{
	if (device < 0x40 || device >= k_i2c_devices || channel >= 16) return -1;
	const i2c_device &d = m_i2c[device];
	return d.driven[channel] ? pca9685_us(d.reg, d.driven[channel]) : -1;
}

} // namespace vpmu_proc
