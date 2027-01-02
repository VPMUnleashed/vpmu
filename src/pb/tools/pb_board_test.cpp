// license:BSD-3-Clause

// Tests of VPMU's Pinball Brothers boards (pb_board.h): what the game's pinprog sends, and what it must get back.
// Each check is a behaviour measured on the game or read from its code. Exit code: the number of failures.

#include "../pb_board.h"

#include <cstdio>
#include <initializer_list>
#include <string>
#include <vector>

using namespace vpmu_pb;

namespace {

int g_pass = 0, g_fail = 0;
void check(bool ok, const char *what)
{
	if (ok) g_pass++;
	else { g_fail++; printf("FAIL %s\n", what); }
}

using bytes = std::vector<uint8_t>;
struct rig {
	board b{ alien_rules() };
	bytes answers, notices;
	void send(std::initializer_list<uint8_t> f, double t = 0) { bytes v(f); b.receive(v.data(), v.size(), t, answers); }
	void send(const bytes &v, double t = 0) { b.receive(v.data(), v.size(), t, answers); }
	void clear() { answers.clear(); notices.clear(); }
	void sw(unsigned n, bool c, double t = 0) { b.set_switch(n, c, t, notices); }
	// the game's init for a flipper: pull 100 % 40 ms, hold 25 % for as long as it is held
	void flipper_config(uint8_t c)
	{
		send({ 0xA4, 0x41, c, 100 }); send({ 0xA5, 0x42, c, 40, 0 }); send({ 0xA4, 0x43, c, 25 }); send({ 0xA5, 0x44, c, 0xFF, 0xFF });
	}
};

void requests()
{
	rig r;
	r.send({ 0xA2, 0x00 });
	check(r.answers == bytes({ 0x54, 0x02, 0, 0x48 }), "ping / firmware version: a 4-byte data answer of a type other than 0, 1, 0x31; 0.72, all the game has");
	r.clear();
	r.send({ 0xA2, 0x01 });
	check(r.answers == bytes({ 0x54, 0x02, 0, 0 }), "hardware version: a data answer");
	r.clear();
	r.sw(42, true);
	r.send({ 0xA3, 0x53, 42 });
	check(r.answers == bytes({ 0x53, 0x02, 1 }), "read_switch of a closed switch: 53 02 01 (exactly 3 bytes, header 0x53)");
	r.clear();
	r.send({ 0xA3, 0x53, 43 });
	check(r.answers == bytes({ 0x53, 0x02, 0 }), "read_switch of an open switch: 53 02 00");
}

void one_answer_each()
{
	// the game keeps a budget of commands in flight: each needs exactly one answer
	rig r;
	const bytes all = { 0xA2, 0x00, 0xA2, 0x01, 0xA3, 0x14, 0x01, 0xA2, 0x51, 0xA3, 0x53, 0x05,
		0xA7, 0x34, 0x10, 0x00, 0xFF, 0x80, 0x00, 0xA4, 0x41, 0x0E, 0x64, 0xA5, 0x42, 0x0E, 0x28, 0x00,
		0xA3, 0x61, 0x03, 0xA3, 0x62, 0x03, 0xA4, 0x81, 0x00, 0x64, 0xA9, 0x49, 0x01, 0x32, 0x28, 0x00, 0x19, 0x64, 0x00 };
	r.send(all);
	unsigned frames = 0;
	for (size_t i = 0; i < r.answers.size(); i += r.answers[i] & 7) frames++;
	check(frames == 12, "12 commands, 12 answers");
	check(r.b.counts().acks == 9 && r.b.counts().data_answers == 3, "9 acknowledgements, 3 data answers");
	check(r.answers[r.answers.size() - 2] == 0x52 && r.answers.back() == 0x00, "a command's answer is the acknowledgement 52 00");
}

void split_frames()
{
	rig r;
	r.send({ 0xA9, 0x49, 0x01 }, 0);
	check(r.answers.empty(), "half a frame: no answer yet");
	r.send({ 0x32, 0x28, 0x00, 0x19, 0x64, 0x00 }, 1);
	check(r.answers == bytes({ 0x52, 0x00 }), "the rest of it: one answer");
	check(r.b.coil_percent(1, 1) == 50, "and the coil fires");
}

void leds_gpio_servo()
{
	rig r;
	r.send({ 0xA7, 0x34, 0x9A, 0x00, 0x10, 0x20, 0x30 });
	const rgb_led &l = r.b.led(0x9A);
	check(l.used && l.r == 0x10 && l.g == 0x20 && l.b == 0x30, "write_led_color sets an LED");
	r.send({ 0xA7, 0x34, 0x2C, 0x01, 0x0F, 0x0D, 0x07 });
	check(r.b.led(0x12C).used && r.b.led(0x12C).r == 0x0F && !r.b.led(0x2C).used, "its id is 16 bits, low byte first: LED 300 is not LED 44");
	r.send({ 0xA3, 0x61, 27 });
	check(r.b.gpio_on(27, 0) && r.b.counts().gpio_dropped == 0, "GPIO 27, the highest the game writes");
	r.send({ 0xA3, 0x61, 0x03 });
	check(r.b.gpio_on(3, 0), "write_gpio on (0x61)");
	r.send({ 0xA3, 0x62, 0x03 });
	check(!r.b.gpio_on(3, 0), "write_gpio off (0x62)");
	r.send({ 0xA5, 0x63, 0x04, 100, 0 }, 1000);
	check(r.b.gpio_on(4, 1050) && !r.b.gpio_on(4, 1100), "pulse_gpio: on for its time");
	r.send({ 0xA4, 0x81, 0x00, 0x64 });
	check(r.b.servo_position(0) == 100, "set_servo_position");
}

void host_fires()
{
	rig r;
	// TROUGH RELEASE as the game fires it: pull 50 % 40 ms, hold 25 % 100 ms
	r.send({ 0xA9, 0x49, 0x01, 0x32, 0x28, 0x00, 0x19, 0x64, 0x00 }, 1000);
	check(r.b.coil_percent(1, 1000) == 50 && r.b.coil_percent(1, 1039) == 50, "the pull, at its strength, for its time");
	check(r.b.coil_percent(1, 1041) == 25 && r.b.coil_percent(1, 1139) == 25, "then the hold, for its time");
	check(r.b.coil_percent(1, 1141) == 0, "then off");
	// a fire with a hold of 0xFFFF holds until stopped
	r.send({ 0xA9, 0x49, 0x13, 0x64, 0xC8, 0x00, 0x19, 0xFF, 0xFF }, 0);
	check(r.b.coil_percent(0x13, 60000) == 25, "a 0xFFFF hold from the game lasts");
	r.send({ 0xA3, 0x4B, 0x13 }, 60000);
	check(r.b.coil_percent(0x13, 60001) == 0, "until stop_coil");
	check(r.b.counts().host_fires == 2 && r.b.counts().rule_fires == 0, "counted as the game's");
}

void flippers()
{
	rig r;
	r.flipper_config(0x0E);
	r.sw(77, true, 0);
	check(r.b.coil_percent(0x0E, 1) == 0, "no flipper while the game has play off");
	r.sw(77, false, 2);
	r.send({ 0xA3, 0x14, 0x01 });
	r.sw(77, true, 1000);
	check(r.b.coil_percent(0x0E, 1000) == 100 && r.b.coil_percent(0x0E, 1039) == 100, "button closed: the pull, 100 % for 40 ms");
	check(r.b.coil_percent(0x0E, 1041) == 25 && r.b.coil_percent(0x0E, 90000) == 25, "then the hold, for as long as it is held");
	r.sw(77, false, 90000);
	check(r.b.coil_percent(0x0E, 90000) == 0, "button open: off at once");
	r.sw(77, true, 100000);
	r.sw(77, false, 100010);
	check(r.b.coil_percent(0x0E, 100011) == 0, "a tap shorter than the pull: off when it opens");
	r.sw(77, true, 200000);
	r.send({ 0xA3, 0x14, 0x00 });
	check(r.b.coil_percent(0x0E, 200100) == 0, "play turned off drops a held flipper");
	check(r.b.counts().rule_fires == 3, "counted as the boards' own");
	// a held flipper knocked down: the game starts its coil again and never stops it
	r.send({ 0xA3, 0x14, 0x01 }, 300000);
	r.sw(77, true, 300000);
	r.send({ 0xA3, 0x4A, 0x0E }, 300500);
	check(r.b.coil_percent(0x0E, 300510) == 100 && r.b.coil_percent(0x0E, 300541) == 25, "EOS lost, start_coil with the button held: a fresh pull, then the hold");
	r.sw(77, false, 301000);
	check(r.b.coil_percent(0x0E, 301000) == 0, "and the button still drops it");
	r.send({ 0xA3, 0x4A, 0x0E }, 302000);
	check(r.b.coil_percent(0x0E, 302010) == 100 && r.b.coil_percent(0x0E, 302041) == 0, "start_coil with the button just opened: the pull alone");
	r.b.tick(302050);
	r.sw(77, true, 303000);
	check(r.b.coil_percent(0x0E, 303100) == 25, "the next press holds it again");
	r.sw(77, false, 304000);
	check(r.b.coil_percent(0x0E, 304000) == 0, "and lets it go");
}

void slings_and_jets()
{
	rig r;
	r.send({ 0xA4, 0x41, 0x03, 100 }); r.send({ 0xA5, 0x42, 0x03, 10, 0 }); // RIGHT SLING, as the game sets it
	r.send({ 0xA3, 0x14, 0x01 });
	r.sw(37, true, 500);
	check(r.b.coil_percent(3, 505) == 100 && r.b.coil_percent(3, 511) == 0, "a sling: a 10 ms pull and no hold");
	int ended_by_rule = -1;
	r.b.on_coil = [&](unsigned c, bool on, bool from_rule) { if (c == 3 && !on) ended_by_rule = from_rule ? 1 : 0; };
	r.sw(37, false, 600);
	r.b.tick(600);
	check(ended_by_rule == 1, "a sling's end is told as the boards' own, as its start was");
	r.b.on_coil = nullptr;
	r.sw(1, true, 700);
	check(r.b.coil_percent(0x0B, 700) == 0, "a jet the game never configured does not fire");
}

void notifications()
{
	rig r;
	r.sw(75, true);
	check(r.notices.empty(), "no notifications before the game asks (0x51)");
	r.send({ 0xA2, 0x51 });
	r.sw(75, false);
	check(r.notices == bytes({ 0x54, 0x31, 75, 0 }), "a switch notification: 54 31 <switch> <state>");
	r.notices.clear();
	r.sw(75, true);
	check(r.notices == bytes({ 0x54, 0x31, 75, 1 }), "closed is 1");
	r.notices.clear();
	r.sw(75, true);
	check(r.notices.empty(), "no notification without a change");
	r.send({ 0xA2, 0x52 });
	r.sw(75, false);
	check(r.notices.empty(), "notifications off (0x52)");
}

void resync()
{
	rig r;
	// garbage, then an LED index taken for a coil fire's header, then a real frame
	r.send({ 0x07, 0x99, 0xA9, 0x49, 0x01, 0x64, 0x28, 0x00, 0x00, 0x00, 0x00, 0xA2, 0x00 });
	check(r.b.counts().bytes_dropped == 2, "bytes that cannot start a frame are counted and dropped");
	check(r.b.coil_percent(1, 1) == 0 && r.b.counts().fires_ignored == 1, "the frame after them is answered but its coil not fired");
	check(r.answers == bytes({ 0x52, 0x00, 0x54, 0x02, 0, 0x48 }), "and every frame still gets its answer");
	r.send({ 0xA9, 0x49, 0x01, 0x64, 0x28, 0x00, 0x00, 0x00, 0x00 });
	check(r.b.coil_percent(1, 1) == 100, "the next good frame is obeyed");
}

void reset_and_unknown()
{
	rig r;
	int told = 0;
	r.b.on_unknown = [&](const uint8_t *, size_t) { told++; };
	r.send({ 0xA2, 0x99 });
	r.send({ 0xA2, 0x99 });
	check(r.answers == bytes({ 0x52, 0x00, 0x52, 0x00 }) && told == 1, "an unknown opcode is acknowledged, and told once");
	r.send({ 0xA7, 0x34, 0x05, 0x00, 1, 2, 3 });
	r.send({ 0xA2, 0x51 });
	r.sw(9, true);
	r.send({ 0xA2, 0x12 });
	check(!r.b.led(5).used && !r.b.notifications_on() && r.b.switch_closed(9), "reset: outputs and settings gone, switches as they are");
}

void tongue()
{
	// Alien's xeno head: its pinprog drives the tongue's stepper as motor_control and motor_service_toggle do -
	// enable (GPIO 6) and direction (7) set, then the step output (8) up and down, a step counted as it falls
	rig r{ board(alien_rules(), alien_steppers()) };
	r.send({ 0xA2, 0x51 });
	auto steps = [&](bool out, int n) {
		r.send({ 0xA3, uint8_t(out ? 0x61 : 0x62), 7 });
		r.send({ 0xA3, 0x61, 6 });
		for (int i = 0; i < n; i++) { r.send({ 0xA3, 0x61, 8 }); r.send({ 0xA3, 0x62, 8 }); }
	};
	check(r.b.stepper_position(0) == 0 && r.b.switch_closed(0), "at power-up the tongue is in, TONGUE MICRO closed (IN/OUT)");
	r.sw(0, false);
	check(r.b.switch_closed(0), "the machine's sets of TONGUE MICRO are ignored: it is the mechanism's");
	r.send({ 0xA3, 0x61, 8 });
	check(r.b.stepper_position(0) == 0, "no step while the driver is off");
	r.notices.clear();
	steps(true, 30);
	r.b.take_notices(r.notices);
	check(r.b.stepper_position(0) == 30 && !r.b.switch_closed(0), "30 steps out: in the middle, the switch open (the game's 'moving forward slightly')");
	check(r.notices == bytes({ 0x54, 0x31, 0, 0 }), "and the game told, on the notifications' line");
	steps(true, 420);
	check(r.b.stepper_position(0) == 450 && r.b.switch_closed(0), "out to 450 (the game's 'Testing out position'): closed again");
	steps(true, 5);
	check(r.b.stepper_position(0) == 450 && r.b.stepper_lost(0) == 5, "steps past the out stop are lost");
	steps(false, 60);
	check(r.b.stepper_position(0) == 390 && !r.b.switch_closed(0), "60 back from the out stop: open");
	r.send({ 0xA3, 0x62, 6 });
	r.send({ 0xA3, 0x61, 8 }); r.send({ 0xA3, 0x62, 8 });
	check(r.b.stepper_position(0) == 390, "the driver off (motor_stop): no steps");
	steps(false, 500);
	check(r.b.stepper_position(0) == 0 && r.b.switch_closed(0), "all the way in: at the in stop, closed");
	r.send({ 0xA2, 0x12 });
	check(r.b.stepper_position(0) == 0 && r.b.switch_closed(0), "a reset leaves the mechanism where it is");
}

void coil_v2_and_maps()
{
	// firmware 0x46 and later: Alien's flipper init (FLn: initializing hold 25) sends 0x4E with options 0 - a
	// configuration, which must not fire; its pinio_sol_start_general fires with options 5 or 7
	rig r;
	r.send({ 0xA3, 0x14, 0x01 });
	r.send({ 0xA9, 0x4E, 0x0E, 100, 40, 25, 0xFF, 0xFF, 0x00 }, 0);
	check(r.b.coil_percent(0x0E, 1) == 0 && r.b.coil_config(0x0E).pull_ms == 40 && r.b.coil_config(0x0E).hold_ms == 0xFFFF,
		"0x4E options 0: the coil's configuration (pull ms a byte, hold 16 bits), not fired");
	r.sw(77, true, 100);
	check(r.b.coil_percent(0x0E, 120) == 100 && r.b.coil_percent(0x0E, 500) == 25, "and the flipper fires from its switch by it");
	r.sw(77, false, 600);
	check(r.b.coil_percent(0x0E, 601) == 0, "its hold ends as the button opens");
	r.send({ 0xA9, 0x4E, 0x09, 60, 30, 12, 0xE8, 0x03, 0x05 }, 1000);
	check(r.b.coil_percent(0x09, 1010) == 60 && r.b.coil_percent(0x09, 1500) == 12 && r.b.coil_percent(0x09, 2100) == 0,
		"options 5: fired now, its own envelope (the post's 60 %, then 12 % for a second)");
	r.send({ 0xA9, 0x4E, 0x06, 80, 30, 25, 0x00, 0x00, 0x07 }, 3000);
	check(r.b.coil_percent(0x06, 9000) == 25, "options 7, hold time 0: a hold with no end");
	r.send({ 0xA3, 0x4B, 0x06 }, 9000);
	check(r.b.coil_percent(0x06, 9001) == 0, "until the game stops it");
	// the centre magnet's grab (its FUN_0042cca0): configured with options 2, switches 2 and 3 mapped to it
	r.send({ 0xA9, 0x4E, 0x13, 100, 126, 79, 0xB8, 0x0B, 0x02 }, 10000);
	r.send({ 0xA7, 0x57, 2, 0x13, 0xFF, 0xFF, 0xFF }, 10000);
	r.send({ 0xA7, 0x57, 3, 0x13, 0xFF, 0xFF, 0xFF }, 10000);
	check(r.b.coil_percent(0x13, 10001) == 0, "mapping fires nothing");
	r.sw(2, true, 11000);
	check(r.b.coil_percent(0x13, 11050) == 100 && r.b.coil_percent(0x13, 12000) == 79, "a mapped switch fires the magnet by its configuration");
	r.sw(2, false, 12500);
	check(r.b.coil_percent(0x13, 12501) == 0, "its hold lasts while the switch stays closed");
	r.send({ 0xA9, 0x4E, 0x13, 100, 126, 79, 0x00, 0x00, 0x07 }, 13000);
	r.b.tick(20000);
	check(r.b.coil_percent(0x13, 20000) == 79, "the game's own endless grab lasts, with both its switches open");
	r.send({ 0xA3, 0x4B, 0x13 }, 20001);
	check(r.b.coil_percent(0x13, 20002) == 0, "until the game stops it");
	r.sw(3, true, 13000);
	check(r.b.coil_percent(0x13, 16200) == 0 && r.b.coil_percent(0x13, 15000) == 79, "and at most its hold time (3 s)");
	r.sw(3, false, 17000);
	r.send({ 0xA7, 0x57, 2, 0xFF, 0xFF, 0xFF, 0xFF }, 17000);
	r.sw(2, true, 18000);
	check(r.b.coil_percent(0x13, 18010) == 0, "unmapped: the switch fires nothing again");
	r.send({ 0xA9, 0x4E, 0x09, 60, 30, 12, 0xE8, 0x03, 0x00 }, 19000);
	r.send({ 0xA7, 0x57, 37, 0x09, 0xFF, 0xFF, 0xFF }, 19000);
	r.sw(37, true, 19000);
	check(r.b.coil_percent(0x03, 19010) == 0 && r.b.coil_percent(0x09, 19010) == 60, "a mapping takes a switch from the machine's own rule (sling 37 -> 3)");
}

void programmed_tongue()
{
	// with firmware 0x46 and later the game's motor_service_multi_pulse programs the step output instead
	// (pinio_gpio_program: supervision 0x18, the stop switch, so many pulses, delay 1) and turns the driver off
	// when its own reckoning gets there (motor_service)
	rig r{ board(alien_rules(), alien_steppers()) };
	r.send({ 0xA2, 0x51 });
	auto program = [&](bool out, unsigned n, double t) {
		r.send({ 0xA3, uint8_t(out ? 0x61 : 0x62), 7 }, t);
		r.send({ 0xA3, 0x61, 6 }, t);
		r.send({ 0xA9, 0x64, 8, 0x18, 0, uint8_t(n), uint8_t(n >> 8), 1, 0 }, t);
	};
	program(true, 100, 0);
	r.b.tick(50);
	check(r.b.stepper_position(0) == 25 && !r.b.switch_closed(0), "a programmed train: a pulse every 2 ms (1 on, 1 off)");
	r.b.tick(1000);
	check(r.b.stepper_position(0) == 100 && r.b.counts().programs == 1, "and so many pulses, no more");
	program(true, 500, 1000);
	r.b.tick(3000);
	check(r.b.stepper_position(0) == 440 && r.b.switch_closed(0) && r.b.counts().programs_stopped == 1,
		"out to where TONGUE MICRO closes: the train stops there (it started with it open)");
	r.send({ 0xA3, 0x62, 6 }, 3000);
	program(false, 450, 3000);
	r.b.tick(3005);
	check(r.b.stepper_position(0) == 437 && !r.b.switch_closed(0), "from a closed stop, the train goes (the stop is an edge, not the level)");
	r.b.tick(4000);
	check(r.b.stepper_position(0) == 10 && r.b.switch_closed(0) && r.b.counts().programs_stopped == 2, "and stops where it closes at the in end");
	program(false, 50, 4000);
	r.b.tick(4009);
	r.send({ 0xA3, 0x62, 8 }, 4009);
	r.b.tick(5000);
	check(r.b.stepper_position(0) == 5, "a write to the output ends its train");
}

} // namespace

void delayed_start()
{
	rig r;
	// the right magnet as Alien sets it up (FW 0.72: one 0x4E, then 0x46): pull 80 % 40 ms, hold 25 % 1050 ms, a
	// 50 ms delayed start
	r.send({ 0xA9, 0x4E, 0x06, 0x50, 0x28, 0x19, 0x1A, 0x04, 0x00 });
	r.send({ 0xA5, 0x46, 0x06, 0x32, 0x00 });
	r.send({ 0xA3, 0x4A, 0x06 }, 1000);
	r.b.tick(1020);
	check(r.b.coil_percent(6, 1000) == 0 && r.b.coil_percent(6, 1049) == 0, "a delayed start (0x46): off for its delay");
	check(r.b.coil_percent(6, 1050) == 80 && r.b.coil_percent(6, 1089) == 80, "then the pull, at its strength, for its time");
	check(r.b.coil_percent(6, 1091) == 25 && r.b.coil_percent(6, 2139) == 25 && r.b.coil_percent(6, 2141) == 0, "then the hold, then off");
	// the game's own fire of it (0x49) waits too; stopped in the wait, it never comes on
	r.send({ 0xA9, 0x49, 0x06, 0x50, 0x28, 0x00, 0x19, 0x1A, 0x04 }, 5000);
	check(r.b.coil_percent(6, 5049) == 0 && r.b.coil_percent(6, 5050) == 80, "a fire with its envelope (0x49) waits as well");
	r.send({ 0xA3, 0x4B, 0x06 }, 6000);
	r.send({ 0xA9, 0x49, 0x06, 0x50, 0x28, 0x00, 0x19, 0x1A, 0x04 }, 7000);
	r.send({ 0xA3, 0x4B, 0x06 }, 7015);
	check(r.b.coil_percent(6, 7050) == 0 && r.b.coil_percent(6, 7100) == 0, "stopped inside its delay: it never comes on");
	r.send({ 0xA9, 0x49, 0x01, 0x32, 0x28, 0x00, 0x19, 0x64, 0x00 }, 8000);
	check(r.b.coil_percent(1, 8000) == 50, "another coil starts at once");
	r.send({ 0xA2, 0x12 });
	r.send({ 0xA9, 0x49, 0x06, 0x50, 0x28, 0x00, 0x19, 0x1A, 0x04 }, 9000);
	check(r.b.coil_percent(6, 9000) == 80, "a reset (0x12) forgets the delay");
}

// the requests at the start of what waits, answered as they come (answer_requests)
void requests_as_they_come()
{
	rig r;
	r.b.set_switch(42, true, 0, r.notices);
	bytes out;
	const bytes some = { 0xA3, 0x53, 42, 0xA2, 0x00, 0xA3, 0x53, 43, 0xA3, 0x14, 0x01, 0xA3, 0x53, 42 };
	check(r.b.answer_requests(some.data(), some.size(), out) == 8, "it takes the requests up to the first command");
	check(out == bytes({ 0x53, 0x02, 1, 0x54, 0x02, 0, 0x48, 0x53, 0x02, 0 }), "and answers them in their order, as the machine does");
	out.clear();
	check(r.b.answer_requests(some.data() + 8, some.size() - 8, out) == 0 && out.empty(), "a command first: nothing is taken, so its answer comes first");
	check(r.b.answer_requests(some.data(), 2, out) == 0 && out.empty(), "part of a request: it waits for the rest");
	const bytes junk = { 0x10, 0xA2, 0x00 };
	check(r.b.answer_requests(junk.data(), junk.size(), out) == 0 && out.empty(), "not a header: the machine's to drop");
	check(r.b.requests_answered() == 3 && r.b.counts().frames == 0, "counted apart");
}

// LEDs the boards blink themselves (0x36), and in groups (0x38): Queen
void blinking_leds()
{
	rig r;
	auto red = [&](unsigned led, double t) { r.b.tick(t); return int(r.b.led(led).r); };
	r.send({ 0xAB, 0x36, 0x04, 0x01, 12, 200, 100, 50, 0, 0, 0 });      // LED 260: HARD_240MS
	check(r.answers == bytes({ 0x52, 0x00 }), "set_led_blink is acknowledged once");
	check(red(260, 10) == 200 && red(260, 239) == 200 && red(260, 241) == 0 && red(260, 479) == 0 && red(260, 481) == 200, "HARD_240MS: 240 ms the first colour, 240 the second");
	check(r.b.led(260).g == 100 && r.b.led(260).b == 50, "the whole colour");
	r.send({ 0xAB, 0x36, 1, 0, 5, 200, 0, 0, 100, 0, 0 });              // FADE_240MS between two colours
	check(red(1, 480) == 200 && red(1, 600) == 150 && red(1, 720) == 100 && red(1, 840) == 150, "FADE_240MS: there and back between the colours");
	r.send({ 0xA7, 0x34, 1, 0, 30, 0, 0 });
	check(red(1, 600) == 30 && red(1, 720) == 30, "a colour written ends the blinking");
	for (uint8_t p = 8; p < 12; p++) r.send({ 0xAB, 0x36, uint8_t(p), 0, p, 255, 0, 0, 0, 0, 0 });
	bool one = true;
	for (int t = 5; t < 960; t += 10) { int on = 0; for (unsigned l = 8; l < 12; l++) on += red(l, t) == 255; one &= on == 1; }
	check(one, "HARD_120_OF_480MS A-D: one of the four at a time");
	r.send({ 0xA8, 0x38, 20, 0, 0x01, 0, 0, 0x80 });                    // LED 20 in groups 0 and 31, LED 21 in 31
	r.send({ 0xA8, 0x38, 21, 0, 0, 0, 0, 0x80 });
	r.send({ 0xAB, 0x36, 31, 0, 0x8D, 90, 0, 0, 0, 0, 0 });
	check(red(20, 960) == 90 && red(21, 960) == 90 && red(20, 1090) == 0 && red(21, 1090) == 0, "a pattern to a group: every LED in it, as one");
	check(!r.b.led(31).used, "and not the LED of the group's number");
	r.send({ 0xAB, 0x36, 0, 0, 0x8C, 70, 0, 0, 70, 0, 0 });
	check(red(20, 1200) == 70 && red(20, 1340) == 70 && red(21, 1340) == 0, "a steady colour to a group is the same colour twice; the others go on");
	r.send({ 0xAB, 0x36, 0, 0, 0x8C, 0, 0, 0, 0, 0, 0 });
	check(red(20, 1200) == 0, "off");
	r.send({ 0xA2, 0x12 });
	r.send({ 0xAB, 0x36, 31, 0, 0x8D, 90, 0, 0, 0, 0, 0 });
	check(!r.b.led(20).used, "a reset forgets the groups");
}

int main()
{
	requests();
	requests_as_they_come();
	one_answer_each();
	split_frames();
	leds_gpio_servo();
	host_fires();
	delayed_start();
	flippers();
	slings_and_jets();
	notifications();
	resync();
	reset_and_unknown();
	tongue();
	programmed_tongue();
	coil_v2_and_maps();
	blinking_leds();
	printf("pb_board_test: %d passed, %d failed\n", g_pass, g_fail);
	return g_fail;
}
