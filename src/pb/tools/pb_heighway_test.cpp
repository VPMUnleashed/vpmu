// license:BSD-3-Clause

// Tests of VPMU's Heighway Pinball boards (pb_heighway.h): what the game's pinprog sends, and what it must get back.
// Each check is a behaviour read from the game's code. Exit code: the number of failures.

#include "../pb_heighway.h"

#include <cstdio>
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

struct rig {
	heighway b{ heighway_alien_banks, heighway_alien_steppers() };
	std::string send(unsigned line, const std::string &s)
	{
		std::vector<uint8_t> out;
		b.receive(line, reinterpret_cast<const uint8_t *>(s.data()), s.size(), out);
		return { out.begin(), out.end() };
	}
	std::string told(unsigned line)
	{
		std::vector<uint8_t> out;
		b.take_notices(line, out);
		return { out.begin(), out.end() };
	}
	// as the game sets a board up
	void up() { for (unsigned i = 0; i < 4; i++) { send(i, "\nRST\n"); send(i, "SLE OFF\nVER\nLOC\nRDG 0\nECO\nSSN ON\n"); } b.tick(0); }
};

void connect()
{
	rig r;
	check(r.send(0, "\nRST\n") == "Initialized\n", "a reset: one line, that begins Initial");
	check(r.send(0, "VER\n") == "1010\nOK\n", "the versions: four digits, then OK (firmware past 0.8: LU and SCH)");
	// the game's table of places: digit 1 is its board 0, 2 its 1, 3 its 2, 0 its 3
	check(r.send(0, "LOC\n") == "1\nOK\n" && r.send(1, "LOC\n") == "2\nOK\n" && r.send(2, "LOC\n") == "3\nOK\n" && r.send(3, "LOC\n") == "0\nOK\n",
		"each board says its own place");
	check(r.send(1, "RDG 0\n") == "0:111111111111111111111111\nOK\n", "24 switches, all open");
	check(r.send(1, "VE") == "" && r.send(1, "R\nLOC\n") == "1010\nOK\n2\nOK\n", "a line in two pieces, two lines in one");
	check(r.send(2, "SLE OFF\nPWM 3 OFF\nSCH3+\nRFU\nXYZ 1\n") == "OK\nOK\nOK\nOK\nOK\n", "one OK for every command, known or not");
	check(r.b.counts().unknown == 1, "the unknown one is counted");
}

void switches()
{
	rig r;
	r.b.set_switch(27, true);
	check(r.told(1).empty(), "a switch the game has not asked to hear of");
	r.up();
	check(r.send(1, "RDG 0\n") == "0:111011111111111111111111\nOK\n", "switch 27: board 1's fourth");
	r.b.set_switch(95, true);
	check(r.told(3) == "SWV 0:111111111111111111111110\n", "a notice: every switch of its board");
	r.b.set_switch(95, true);
	check(r.told(3).empty() && r.told(0).empty(), "no change, no notice");
	r.b.set_switch(72, true);
	r.b.set_switch(72, false);
	check(r.told(3) == "SWV 0:011111111111111111111110\nSWV 0:111111111111111111111110\n", "a quick closure is both its changes");
}

void coils()
{
	rig r;
	std::string log;
	r.b.on_coil = [&](unsigned c, bool on, bool) { log += std::to_string(c) + (on ? "+" : "-"); };
	r.send(2, "STC 5 30 60\n");
	r.b.tick(0);
	check(r.b.coil_percent(20, 1) == 0, "no coil before the coils have their power (ECO)");
	r.up();
	check(r.b.play_enabled() && r.b.boards_up() == 4, "four boards up");
	r.send(2, "STC 5 30 60\n");
	r.b.tick(100);
	check(r.b.coil_percent(20, 101) == 60 && r.b.coil_percent(20, 131) == 0, "coil 20 (board 2's fifth): 60 % for 30 ms");
	r.b.tick(131);
	check(log == "20+20-", "it is told on and off once");
	r.send(2, "STC 5 30 100\n"); r.b.tick(200);
	r.send(2, "STC 5 999 25\n"); r.b.tick(220);
	check(r.b.coil_percent(20, 1000) == 25, "a hold");
	r.b.tick(1100);
	r.send(2, "STC 5 999 25\n"); r.b.tick(1200);
	check(r.b.coil_percent(20, 2100) == 25 && log == "20+20-20+", "held on by the next one, without a gap");
	r.send(2, "SPC 5\n"); r.b.tick(1300);
	check(r.b.coil_percent(20, 1301) == 0 && log == "20+20-20+20-", "stopped");
	r.send(0, "STC 1 999 99\n"); r.b.tick(1400);
	r.send(0, "RST\n"); r.b.tick(1401);
	check(r.b.coil_percent(0, 1402) == 0, "a restart drops the coils");
}

void lights()
{
	rig r;
	r.up();
	check(!r.b.led(0).used, "an LED the game has not set");
	r.send(0, "LU101o0?\n"); r.b.tick(0);
	const rgb_led a = r.b.led(0);
	check(a.used && a.r == 255 && a.g == 0 && a.b == (15 << 2), "bank 1's first on board 0: light 0, six bits a colour");
	r.send(0, "LU101-\n"); r.b.tick(1);
	check(r.b.led(0).used && r.b.led(0).r == 0, "off");
	r.send(0, "LU101+\n"); r.b.tick(2);
	check(r.b.led(0).r == 255 && r.b.led(0).g == 0, "on again, in its colour");
	r.send(1, "LU320+\n"); r.b.tick(3);
	check(r.b.led(109).r == 255 && r.b.led(109).g == 255, "board 1's bank 3, the last: light 109, white without a colour");
	r.send(3, "SLC 50 FC8040\nSLCC 1 1 040404\n"); r.b.tick(4);
	check(r.b.led(199).r == 0xfc && r.b.led(199).b == 0x40 && r.b.led(150).g == 4, "the older firmware's commands");
	r.send(3, "SLM 50 OFF\n"); r.b.tick(5);
	check(r.b.led(199).r == 0, "and its off");
	check(r.send(3, "LU151+\nLU201+\nLU999+\n") == "OK\nOK\nOK\n", "an LED that is not there is acknowledged");
	r.send(3, "SOS 01\n"); r.b.tick(6);
	check(r.b.gpio_on(8, 6) && !r.b.gpio_on(0, 6), "board 3's first output (START): output 8");
}

void tongue()
{
	rig r;
	r.up();
	check(r.b.switch_closed(0) && r.b.stepper_position(0) == 0, "in, TONGUE MARK closed");
	check(r.send(0, "RDG 0\n").substr(0, 4) == "0:01", "and the game hears so");
	double t = 0;
	auto step = [&](int n, bool out) {
		// as pinprog drives it: enable low, direction low for out; a step is the step output's fall
		const int base = (out ? 0 : 0x20) | 1;
		char a[16], c[16];
		snprintf(a, sizeof a, "SOS %02X\n", base | 0x10);
		snprintf(c, sizeof c, "SOS %02X\n", base);
		for (int i = 0; i < n; i++) { r.send(0, a); r.send(0, c); r.b.tick(t += 32); }
		r.send(0, "SOS 39\n"); r.b.tick(t += 1);
	};
	step(30, true);
	check(!r.b.switch_closed(0) && r.b.stepper_position(0) == 30, "30 steps out: open");
	check(r.told(0) == "SWV 0:111111111111111111111111\n", "told once");
	step(430, true);
	check(r.b.stepper_position(0) == 450 && r.b.stepper_lost(0) == 10 && r.b.switch_closed(0), "out: closed again, at its stop");
	r.send(0, "SOS 38\nSOS 28\nSOS 38\n"); r.b.tick(t += 1);
	check(r.b.stepper_position(0) == 450, "no step while its driver is off");
	step(450, false);
	check(r.b.stepper_position(0) == 0 && r.b.switch_closed(0) && r.b.gpio_on(0, t), "and back in; the jaw's output is its own");
	r.b.set_switch(0, false);
	check(r.b.switch_closed(0), "the switch is the mechanism's");
}

} // namespace

int main()
{
	connect();
	switches();
	coils();
	lights();
	tongue();
	printf("%d passed, %d failed\n", g_pass, g_fail);
	return g_fail;
}
