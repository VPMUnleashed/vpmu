// license:BSD-3-Clause

// VPMU's Pinball Brothers boards: see pb_board.h. The opcodes' names are those in Queen's pinprog (built with
// its symbols); what each does is from the frames Alien's pinprog sends and the code that sends them.

#include "pb_board.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace vpmu_pb {

namespace {

uint16_t le16(const uint8_t *p) { return uint16_t(p[0] | (p[1] << 8)); }

} // namespace

std::vector<switch_rule> alien_rules()
{
	return {
		{ 77, 0x0E, true },  // LEFT BUTTON -> LEFT FLIPPER
		{ 78, 0x02, true },  // RIGHT BUTTON -> RIGHT FLIPPER
		{ 79, 0x10, true },  // UPPER LEFT BUTTON -> UPPER LEFT FLIPPER
		{ 80, 0x05, true },  // UPPER RIGHT BUTTON -> UPPER RIGHT FLIPPER
		{ 37, 0x03, false }, // RIGHT SLING
		{ 39, 0x0F, false }, // LEFT SLING
		{ 1, 0x0B, false },  // BOTTOM JET
		{ 10, 0x0A, false }, // LEFT JET
		{ 11, 0x07, false }, // RIGHT JET
	};
}

std::vector<stepper_mech> alien_steppers()
{
	return { { 6, 7, 8, 450, 0, 10, 10, 0 } };   // TONGUE MOTOR -> TONGUE MICRO
}

board::board(std::vector<switch_rule> rules, std::vector<stepper_mech> steppers)
	: m_rules(std::move(rules)), m_steppers(std::move(steppers))
{
	std::fill(std::begin(m_servo), std::end(m_servo), -1);
	for (auto &m : m_map) std::fill(std::begin(m), std::end(m), -1);
	m_stepper_pos.resize(m_steppers.size());
	m_stepper_lost.resize(m_steppers.size());
	for (size_t i = 0; i < m_steppers.size(); i++) {
		m_stepper_pos[i] = std::clamp(m_steppers[i].start, 0, m_steppers[i].travel);
		if (m_steppers[i].sw < k_switches) m_mech_switch[m_steppers[i].sw] = true;
		stepper_switch(i);
	}
}

void board::reset()
{
	// a reset (0x12) restarts the boards' firmware: outputs off, the game's settings gone, no notifications, play
	// off. The switches are the machine's and stay as they are, and so does where a stepper's mechanism is
	for (unsigned c = 0; c < k_coils; c++) m_coil[c] = coil();
	for (auto &l : m_led) l = rgb_led();
	for (auto &l : m_blink) l = blink();
	std::fill(std::begin(m_led_groups), std::end(m_led_groups), 0u);
	std::fill(std::begin(m_gpio), std::end(m_gpio), false);
	std::fill(std::begin(m_gpio_until), std::end(m_gpio_until), 0.0);
	for (auto &p : m_program) p = programmed();
	for (auto &m : m_map) std::fill(std::begin(m), std::end(m), -1);
	std::fill(std::begin(m_mapped), std::end(m_mapped), false);
	std::fill(std::begin(m_servo), std::end(m_servo), -1);
	m_play = m_notify = false;
}

void board::receive(const uint8_t *bytes, size_t n, double now_ms, std::vector<uint8_t> &answers)
{
	m_in.insert(m_in.end(), bytes, bytes + n);
	size_t at = 0;
	while (at < m_in.size()) {
		const uint8_t h = m_in[at];
		const size_t len = h & 0x0F;
		if ((h & 0xF0) != 0xA0 || len < 2) {
			// not a header: dropped, never read as one
			m_counts.bytes_dropped++;
			m_after_resync = true;
			at++;
			continue;
		}
		if (m_in.size() - at < len) break; // the rest of it comes later
		frame(&m_in[at], len, now_ms, answers);
		at += len;
	}
	m_in.erase(m_in.begin(), m_in.begin() + ptrdiff_t(at));
}

bool board::answer(uint8_t op, const uint8_t *a, size_t na, std::vector<uint8_t> &out) const
{
	switch (op) {
	case 0x00: // ping, and the firmware version read
		out.insert(out.end(), { 0x54, 0x02, firmware_major, firmware_minor });
		return true;
	case 0x01: // the hardware version read
		out.insert(out.end(), { 0x54, 0x02, hardware_major, hardware_minor });
		return true;
	case 0x53: // read_switch <switch>: 0 open, 1 closed
		out.insert(out.end(), { 0x53, 0x02, uint8_t(switch_closed(na >= 1 ? a[0] : 0) ? 1 : 0) });
		return true;
	default:
		return false;
	}
}

size_t board::answer_requests(const uint8_t *in, size_t n, std::vector<uint8_t> &answers)
{
	size_t at = 0;
	while (n - at >= 2) {
		const size_t len = in[at] & 0x0F;
		if ((in[at] & 0xF0) != 0xA0 || len < 2 || n - at < len) break;
		if (!answer(in[at + 1], in + at + 2, len - 2, answers)) break;
		m_requests++;
		at += len;
	}
	return at;
}

void board::frame(const uint8_t *f, size_t n, double now_ms, std::vector<uint8_t> &answers)
{
	const uint8_t op = f[1];
	const uint8_t *a = f + 2;
	const size_t na = n - 2;
	m_counts.frames++;
	m_counts.by_opcode[op]++;
	// the frame after dropped bytes may itself be an LED index taken for a header: its coil command is not obeyed
	const bool suspect = m_after_resync;
	m_after_resync = false;
	auto coil_ok = [&](unsigned c) {
		if (c >= k_coils) return false;
		if (suspect) { m_counts.fires_ignored++; return false; }
		return true;
	};

	// ---- the requests: data back (the whole frame goes to the request that waits)
	if (answer(op, a, na, answers)) {
		m_counts.data_answers++;
		return;
	}

	// ---- the commands: acknowledged, then done
	ack(answers);
	m_counts.acks++;
	switch (op) {
	case 0x12: reset(); break;                                  // reset
	case 0x13: break;                                           // reset into the bootloader: no firmware here
	case 0x14: m_play = na >= 1 && a[0] != 0;                   // enable_coils / set_game_play
		if (!m_play) for (unsigned c = 0; c < k_coils; c++) if (m_coil[c].on && m_coil[c].held_by >= 0) stop(c, true);
		break;
	case 0x16: break;                                           // measure_signal: its readings are not modelled
	case 0x34:                                                  // write_led_color <led, 16 bits> <r> <g> <b>
		if (na >= 5 && le16(a) < k_leds) { rgb_led &l = m_led[le16(a)]; l.r = a[2]; l.g = a[3]; l.b = a[4]; l.used = true; m_blink[le16(a)] = blink(); }
		break;
	case 0x36:                                                  // set_led_blink <led, 16 bits> <pattern> <r g b> <r g b>
		if (na < 9) break;
		if (!(a[2] & 0x80)) { if (le16(a) < k_leds) blink_led(le16(a), a); }
		else if (le16(a) < 32)                                  // to a group: every LED in it
			for (unsigned i = 0; i < k_leds; i++) if (m_led_groups[i] >> le16(a) & 1) blink_led(i, a);
		break;
	case 0x37: break;                                           // set_led_blink_palette: no game sends it
	case 0x38:                                                  // set_led_groups <led, 16 bits> <groups, 32 bits>
		if (na >= 6 && le16(a) < k_leds) m_led_groups[le16(a)] = uint32_t(le16(a + 2)) | uint32_t(le16(a + 4)) << 16;
		break;
	case 0x41: if (na >= 2 && a[0] < k_coils) { m_coil[a[0]].config.pull_percent = a[1]; m_coil[a[0]].used = true; } break;
	case 0x42: if (na >= 3 && a[0] < k_coils) { m_coil[a[0]].config.pull_ms = le16(a + 1); m_coil[a[0]].used = true; } break;
	case 0x43: if (na >= 2 && a[0] < k_coils) { m_coil[a[0]].config.hold_percent = a[1]; m_coil[a[0]].used = true; } break;
	case 0x44: if (na >= 3 && a[0] < k_coils) { m_coil[a[0]].config.hold_ms = le16(a + 1); m_coil[a[0]].used = true; } break;
	case 0x46: if (na >= 3 && a[0] < k_coils) { m_coil[a[0]].start_delay_ms = le16(a + 1); m_coil[a[0]].used = true; } break; // set_delayed_starttime
	case 0x45: case 0x47: break;                                // repeated pull period, rest period: never sent (Alien)
	case 0x48:                                                  // set_coil_state <coil> [<on>]
		if (na >= 1 && coil_ok(a[0])) {
			if (na >= 2 && a[1]) start_coil(a[0], now_ms);
			else stop(a[0], false);
		}
		break;
	case 0x49:                                                  // set_coil: <coil> <pull%> <pull ms, 16> <hold%> <hold ms, 16>
		if (na >= 7 && coil_ok(a[0])) {
			envelope e;
			e.pull_percent = a[1]; e.pull_ms = le16(a + 2); e.hold_percent = a[4]; e.hold_ms = le16(a + 5);
			m_coil[a[0]].used = true;
			fire(a[0], e, now_ms, -1, false);
		}
		break;
	case 0x4E:                                                  // set_coil_v2 (header): configure, or fire with bit 0
		if (na >= 7 && a[0] < k_coils) {
			envelope e;
			e.pull_percent = a[1]; e.pull_ms = a[2]; e.hold_percent = a[3]; e.hold_ms = le16(a + 4);
			const bool now = (a[6] & 1) != 0, endless = (a[6] & 2) != 0;
			if (endless && e.hold_ms == 0) e.hold_ms = 0xFFFF;
			m_coil[a[0]].used = true;
			if (!now) { m_coil[a[0]].config = e; m_coil[a[0]].held = endless || e.hold_ms == 0xFFFF; }
			else if (coil_ok(a[0])) fire(a[0], e, now_ms, -1, false);
		}
		break;
	case 0x4A: if (na >= 1 && coil_ok(a[0])) start_coil(a[0], now_ms); break; // start_coil
	case 0x4B: if (na >= 1 && coil_ok(a[0])) stop(a[0], false); break;                                    // stop_coil
	case 0x51: m_notify = true; break;                          // set_switch_notify on
	case 0x52: m_notify = false; break;                         // and off
	case 0x57:                                                  // map_switch_to_coils <switch> <coil x 4, 0xFF none>
		if (na >= 5 && a[0] < k_switches) {
			bool any = false;
			for (int i = 0; i < 4; i++) { m_map[a[0]][i] = a[1 + i] < k_coils ? a[1 + i] : -1; any |= m_map[a[0]][i] >= 0; }
			m_mapped[a[0]] = any;          // all 0xFF: unmapped, the machine's own rules again
		}
		break;
	case 0x58: break;                                           // label
	// write_gpio on, off, pulse_gpio <output> <ms, 16 bits>: each ends the output's pulse train, if it has one
	case 0x61: if (na >= 1) { if (a[0] < k_gpio) m_program[a[0]].active = false; gpio(a[0], true, 0); } break;
	case 0x62: if (na >= 1) { if (a[0] < k_gpio) m_program[a[0]].active = false; gpio(a[0], false, 0); } break;
	case 0x63: if (na >= 3) { if (a[0] < k_gpio) m_program[a[0]].active = false; gpio(a[0], true, now_ms + le16(a + 1)); } break;
	case 0x64: if (na >= 7) program(a, now_ms); break;         // set_automatic_output
	case 0x81: if (na >= 2 && a[0] < k_servos) m_servo[a[0]] = a[1]; break;                             // set_servo_position
	default:
		m_counts.unknown++;
		if (!m_told[op]) { m_told[op] = true; if (on_unknown) on_unknown(f, n); }
		break;
	}
}

void board::blink_led(unsigned i, const uint8_t *a)
{
	m_led[i].r = a[3]; m_led[i].g = a[4]; m_led[i].b = a[5]; m_led[i].used = true;
	m_blink[i].pattern = a[2] & 0x0F;
	m_blink[i].r = a[6]; m_blink[i].g = a[7]; m_blink[i].b = a[8];
}

double led_pattern(unsigned pattern, double now_ms)
{
	auto hard = [&](double ms) { return std::fmod(now_ms, 2 * ms) < ms ? 1.0 : 0.0; };
	auto fade = [&](double ms) { const double t = std::fmod(now_ms, 2 * ms) / ms; return t < 1 ? 1 - t : t - 1; };
	const double t = std::fmod(now_ms, 480.0);
	switch (pattern & 0x0F) {
	case 4: return fade(480);
	case 5: return fade(240);
	case 6: return fade(120);
	case 12: return hard(240);
	case 13: return hard(120);
	case 14: return hard(60);
	case 15: return hard(30);
	case 7: return 1;                                           // no name: steady
	default: break;
	}
	const double at = t - 120.0 * (pattern & 3);                // 0-3 and 8-11: one quarter each of 480 ms
	if (at < 0 || at >= 120) return 0;
	return pattern & 8 ? 1 : 1 - std::fabs(at - 60) / 60;
}

rgb_led board::led(unsigned index) const
{
	rgb_led l = m_led[index % k_leds];
	const blink &k = m_blink[index % k_leds];
	if (k.pattern < 0) return l;
	const double f = led_pattern(unsigned(k.pattern), m_led_ms);
	auto mix = [f](uint8_t first, uint8_t second) { return uint8_t(second + (first - second) * f + 0.5); };
	l.r = mix(l.r, k.r); l.g = mix(l.g, k.g); l.b = mix(l.b, k.b);
	return l;
}

// the button a flipper's coil is held from while the game has play on: the closed one, if any is (-1: not a flipper's)
int board::flipper_button(unsigned c) const
{
	int found = -1;
	if (!m_play) return found;
	for (const switch_rule &r : m_rules)
		if (r.coil == c && r.hold && r.sw < k_switches && (found < 0 || switch_closed(r.sw))) found = int(r.sw);
	if (found < 0) return found;
	for (unsigned sw = 0; sw < k_switches; sw++)      // and the switches the game mapped to it (0x57)
		if (m_mapped[sw] && m_switch[sw])
			for (int mapped : m_map[sw]) if (mapped == int(c)) found = int(sw);
	return found;
}

// the game starts a coil by its configuration. A flipper's is still held from its button: when a held flipper is
// knocked down (its EOS opens) the game starts it again for a fresh pull ("EOS lost, reapply") and never stops it, so
// the boards drop it when the button opens. With the button open already it is the pull alone
void board::start_coil(unsigned c, double now_ms)
{
	const envelope &e = m_coil[c].config;
	fire(c, e, now_ms, e.hold_ms == 0xFFFF ? flipper_button(c) : -1, false);
}

void board::fire(unsigned c, const envelope &e, double now_ms, int held_by, bool from_rule)
{
	coil &k = m_coil[c];
	if (!e.pull_percent && !e.hold_percent) { stop(c, from_rule); return; }
	k.on = true;
	// a delayed start (0x46) holds the coil off for its delay, whoever starts it; a stop in that time means it never
	// comes on. The firmware is not to hand: the delay is taken as the boards' own, in milliseconds like the coil's
	// other periods (Alien's right magnet then grabs 50 ms after the game fires it, the ball over it by then)
	k.start = now_ms + k.start_delay_ms;
	k.run = e;
	k.held_by = held_by;
	k.by_rule = from_rule;
	(from_rule ? m_counts.rule_fires : m_counts.host_fires)++;
	if (on_coil) on_coil(c, true, from_rule);
}

void board::stop(unsigned c, bool from_rule)
{
	coil &k = m_coil[c];
	if (!k.on) return;
	k.on = false;
	k.held_by = -1;
	m_counts.stops++;
	if (on_coil) on_coil(c, false, from_rule);
}

unsigned board::coil_percent(unsigned c, double now_ms) const
{
	if (c >= k_coils) return 0;
	const coil &k = m_coil[c];
	if (!k.on) return 0;
	const double t = now_ms - k.start;
	if (t < 0) return 0;                                         // its delayed start (0x46)
	if (t < k.run.pull_ms) return k.run.pull_percent;
	if (!k.run.hold_percent) return 0;
	if (k.run.hold_ms == 0xFFFF) return (k.held_by < 0 || switch_closed(unsigned(k.held_by))) ? k.run.hold_percent : 0;
	return t < double(k.run.pull_ms) + k.run.hold_ms ? k.run.hold_percent : 0;
}

// set_automatic_output <output> <supervision> <switch> <pulses, 16 bits> <delay, 16 bits> (Queen's
// ioboard_set_automatic_output; its pinio_gpio_program sets supervision 0x10 to watch a switch below 0x60, and
// 0x08 for a stop state of closed). The delay's unit is the firmware's: taken as each pulse's on and off time in
// milliseconds (the game sends 1, and reckons a step every 3.2 ms: the pulses run ahead of it, and it ends them
// by turning the driver off when its reckoning arrives)
void board::program(const uint8_t *a, double now_ms)
{
	if (a[0] >= k_gpio) { m_counts.gpio_dropped++; return; }
	programmed &p = m_program[a[0]];
	p = programmed();
	p.left = le16(a + 3);
	p.pulse_ms = le16(a + 5) ? le16(a + 5) : 1;
	p.sw = (a[1] & 0x10) && a[2] < k_switches ? a[2] : -1;
	p.stop_closed = (a[1] & 0x08) != 0;
	p.was_stop = p.sw >= 0 && m_switch[p.sw] == p.stop_closed;
	p.next_ms = now_ms;
	p.active = p.left > 0;
	m_counts.programs++;
}

void board::run_programs(double now_ms)
{
	for (unsigned o = 0; o < k_gpio; o++) {
		programmed &p = m_program[o];
		while (p.active && now_ms >= p.next_ms) {
			const bool rising = !m_gpio[o];
			gpio(o, rising, 0);
			p.next_ms += p.pulse_ms;
			if (rising) continue;
			p.left--;
			if (p.sw >= 0) {
				const bool stop = m_switch[p.sw] == p.stop_closed;
				if (stop && !p.was_stop) { p.active = false; m_counts.programs_stopped++; break; }
				p.was_stop = stop;
			}
			if (p.left == 0) p.active = false;
		}
	}
}

void board::gpio(unsigned o, bool on, double until_ms)
{
	if (o >= k_gpio) { m_counts.gpio_dropped++; return; }
	if (on) m_counts.gpio_seen |= 1u << o;
	const bool was = m_gpio[o];
	m_gpio[o] = on;
	m_gpio_until[o] = until_ms;
	if (!was || on) return;
	// a step output fell: its stepper steps, if its driver is enabled
	for (size_t i = 0; i < m_steppers.size(); i++) {
		const stepper_mech &m = m_steppers[i];
		if (o != m.gpio_step || m.gpio_enable >= k_gpio || !m_gpio[m.gpio_enable]) continue;
		const int to = m_stepper_pos[i] + (m.gpio_dir < k_gpio && m_gpio[m.gpio_dir] ? 1 : -1);
		if (to < 0 || to > m.travel) { m_stepper_lost[i]++; continue; }   // against a stop
		m_stepper_pos[i] = to;
		m_counts.steps++;
		stepper_switch(i);
	}
}

void board::stepper_switch(size_t i)
{
	const stepper_mech &m = m_steppers[i];
	if (m.sw >= k_switches) return;
	const int p = m_stepper_pos[i];
	const bool closed = p <= m.in_zone || p >= m.travel - m.out_zone;
	if (m_switch[m.sw] == closed) return;
	m_switch[m.sw] = closed;
	if (m_notify) {
		m_own_notices.insert(m_own_notices.end(), { 0x54, 0x31, uint8_t(m.sw), uint8_t(closed ? 1 : 0) });
		m_counts.notices++;
	}
}

bool board::gpio_on(unsigned o, double now_ms) const
{
	if (o >= k_gpio || !m_gpio[o]) return false;
	return m_gpio_until[o] == 0 || now_ms < m_gpio_until[o];
}

void board::tick(double now_ms)
{
	m_led_ms = now_ms;
	run_programs(now_ms);
	for (unsigned o = 0; o < k_gpio; o++)
		if (m_gpio_until[o] != 0 && now_ms >= m_gpio_until[o]) gpio(o, false, 0);
	// a coil whose envelope has run out is off: say so once
	for (unsigned c = 0; c < k_coils; c++)
		if (m_coil[c].on && m_coil[c].held_by < 0 && m_coil[c].run.hold_ms != 0xFFFF && coil_percent(c, now_ms) == 0) {
			const double t = now_ms - m_coil[c].start;
			if (t >= m_coil[c].run.pull_ms) stop(c, m_coil[c].by_rule);
		} else if (m_coil[c].on && m_coil[c].held_by >= 0 && !switch_closed(unsigned(m_coil[c].held_by))
			&& now_ms - m_coil[c].start >= m_coil[c].run.pull_ms) {
			stop(c, m_coil[c].by_rule);     // the game fired it with its switch already open: its pull is over
		}
}

void board::set_switch(unsigned number, bool closed, double now_ms, std::vector<uint8_t> &notices)
{
	if (number >= k_switches || m_mech_switch[number] || m_switch[number] == closed) return;
	m_switch[number] = closed;
	if (m_notify) {
		notices.insert(notices.end(), { 0x54, 0x31, uint8_t(number), uint8_t(closed ? 1 : 0) });
		m_counts.notices++;
	}
	if (!m_play) return;
	if (m_mapped[number]) {
		for (int c : m_map[number]) {
			if (c < 0) continue;
			if (closed) fire(unsigned(c), m_coil[c].config, now_ms, m_coil[c].held ? int(number) : -1, true);
			else if (m_coil[c].held_by == int(number)) stop(unsigned(c), true);
		}
		return;
	}
	for (const switch_rule &r : m_rules) {
		if (r.sw != number || r.coil >= k_coils) continue;
		if (closed) fire(r.coil, m_coil[r.coil].config, now_ms, r.hold ? int(number) : -1, true);
		else if (r.hold && m_coil[r.coil].held_by == int(number)) stop(r.coil, true);
	}
}

} // namespace vpmu_pb
