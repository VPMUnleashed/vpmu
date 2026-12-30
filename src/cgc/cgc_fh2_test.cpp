// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - a test of cgc_fh2's FAST board: the driver rules and taps
// FunHouse 2.0 sends (traced from pinterface 10.10), checked on emulated time - Rudy's mouth and its
// direction relay, his eyes and lids, the trough's eject, the ramp diverter the board fires itself,
// the Steps Gate, the jets and slingshots the board fires without a rule of the game's.
// Exit 0 when every check holds. Builds on its own:
//
//     g++ -std=c++20 -O2 -static -I src/cgc src/cgc/cgc_fh2_test.cpp src/cgc/cgc_fh2.cpp src/cgc/cgc_memory.cpp -o cgc_fh2_test.exe

#include "cgc_fh2.h"
#include "cgc_memory.h"

#include <cstdio>
#include <string>

static int g_failed = 0;
static void check(bool ok, const char *what)
{
	std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) g_failed++;
}

int main()
{
	cgc_memory mem;
	cgc_fh2 fh2(mem);
	auto ms = [](double m) { return uint64_t(m * 1e6); };
	auto send = [&](const std::string &line, double at_ms) { const std::string l = line + "\r"; fh2.write("/dev/ttyACM0", (const uint8_t *)l.data(), uint32_t(l.size()), ms(at_ms)); };
	auto on = [&](int n, double at_ms) { return fh2.driver_on(n, ms(at_ms)); };

	fh2.set_switch(12, true, 0); // TestPosition, always closed: the game's "action" rules name it
	send("DL:15,1,00,ff", 0);    // rudy_init_mouth: 0x15 follows the mouth

	// Rudy's mouth: an open run, 0x99 = 153 ms; the up/down driver (22) on while it opens
	send("DL:14,19,00,f0,99,ff", 1000);
	check(on(0x14, 1001) && on(0x15, 1001), "mouth opening: motor (21) and up/down (22) on");
	check(on(0x14, 1150) && !on(0x14, 1160), "mouth: the open run lasts 153 ms");
	send("DL:14,9,00,f0,90,ff", 2000);
	check(on(0x14, 2001) && !on(0x15, 2001), "mouth closing: motor on, up/down off");
	check(!on(0x14, 2150), "mouth: the close run lasts 144 ms");
	// talking: rewritten every 7 ms, flipping: the motor never stops, the relay follows
	for (int k = 0; k < 11; k++) send("DL:14,19,00,f0,99,ff", 3000 + 7.0 * k);
	const bool opening = on(0x14, 3075) && on(0x15, 3075);
	for (int k = 0; k < 4; k++) send("DL:14,9,00,f0,90,ff", 3077 + 7.0 * k);
	const bool closing = on(0x14, 3100) && !on(0x15, 3100);
	for (int k = 4; k < 11; k++) send("DL:14,9,00,f0,90,ff", 3077 + 7.0 * k);
	check(opening && closing, "talking: motor runs throughout, up/down flips with it");
	check(on(0x14, 3150 + 144 - 5) && !on(0x14, 3150 + 144 + 5), "talking: the last run ends its 144 ms after the last command");
	check(fh2.take_pulses(0x15) > 0, "a short open run still counts a pulse of 22");

	// eyelids: DL:19 (open, 26) is mode 12 on switch 0x0B, already closed: it fires, 20 + 20 + 60 ms
	send("DL:19,01,0B,12,14,FF,14,FF,3C", 4000);
	check(on(0x19, 4001) && on(0x19, 4099) && !on(0x19, 4101), "eyelids open: 100 ms (mode 12: 20 + 20 + 60)");
	send("DL:1A,01,0B,12,14,FF,14,FF,3C", 4200);
	check(on(0x1a, 4201) && !on(0x1a, 4301), "eyelids closed: 100 ms");
	// eyes left / right: taps with no rule, the game's Coil time, 5 ms
	send("TL:1b,01", 5000);
	check(on(0x1b, 5001) && !on(0x1b, 5006), "eyes left (28): a 5 ms tap");
	send("TL:18,01", 5100);
	check(on(0x18, 5101) && !on(0x18, 5106), "eyes right (25): a 5 ms tap");
	// Rudy's gulp: the dummy eject (16), a 30 ms tap
	send("TL:0F,01", 5200);
	check(on(0x0f, 5229) && !on(0x0f, 5231), "dummy eject (16): a 30 ms tap");

	// the ramp diverter: armed (mode 75 on switch 5 = UpperRampSwitch, roster 6), fired by the board
	// when the ball reaches it: 20 ms + 20 x 100 ms, cancelled by switch 0x17 (roster 24)
	send("DL:1,1,5,75,17,14,14,11,ff", 6000);
	check(!on(0x01, 6001), "diverter armed: nothing yet");
	fh2.set_switch(6, true, ms(6500));
	check(on(0x01, 6501) && on(0x01, 8400) && !on(0x01, 8530), "diverter: the ramp switch fires it, 2020 ms");
	fh2.set_switch(6, false, ms(9000));
	fh2.set_switch(6, true, ms(9100));
	fh2.set_switch(24, true, ms(9600));
	check(on(0x01, 9500) && !on(0x01, 9601), "diverter: its cancel switch ends it");
	send("TL:1,2", 10000);
	fh2.set_switch(6, false, ms(10100));
	fh2.set_switch(6, true, ms(10200));
	check(!on(0x01, 10201), "diverter: TL:1,2 turns it off and away from its switch");

	// the trough eject: mode 12 on 0x0B fires on the write; with bit 7, nothing
	send("DL:0E,01,0B,12,B4,88,3C,EE,3C", 11000);
	check(on(0x0e, 11001) && on(0x0e, 11000 + 180 + 60 + 60 - 1) && !on(0x0e, 11000 + 300 + 1), "trough eject: 180 + 60 + 60 ms");
	send("DL:0E,81,0B,12,B4,88,3C,EE,3C", 12000);
	check(!on(0x0e, 12001), "a disabled rule does not fire");
	// a rule whose switch is open waits for it
	fh2.set_switch(12, false, ms(13000));
	send("DL:19,01,0B,12,14,FF,14,FF,3C", 13100);
	check(!on(0x19, 13101), "eyelids' rule with its switch open: waits");
	fh2.set_switch(12, true, ms(13200));
	check(on(0x19, 13201), "... and fires when the switch closes");

	// the Steps Gate (14): no rule, one tap; the gate stands open for the game's two seconds, and
	// the next tap ("keep gate open": the task starts again as it ends) carries it on
	send("TL:d,01", 14000);
	check(on(0x0d, 14001) && on(0x0d, 15999) && !on(0x0d, 16001), "steps gate (14): a tap holds it open 2 s");
	send("TL:d,01", 16000);
	check(on(0x0d, 16001) && on(0x0d, 17999) && !on(0x0d, 18001), "steps gate: tapped again as it ends, it stays open");

	// the jets and slingshots (9-13): no DL: rule; the board fires each from its own switch, but only
	// after the game has freed them (TL:n,0) and until it switches them off (TL:n,2)
	static const struct { int drv, roster; const char *free, *off; } own[] = {
		{ 0x08, 8, "TL:8,0", "TL:8,2" }, { 0x09, 55, "TL:9,0", "TL:9,2" }, { 0x0a, 48, "TL:0A,0", "TL:0A,2" },
		{ 0x0b, 25, "TL:0B,0", "TL:0B,2" }, { 0x0c, 35, "TL:0C,0", "TL:0C,2" },
	};
	double t = 20000;
	auto hit = [&](int roster) { fh2.set_switch(roster, true, ms(t)); fh2.set_switch(roster, false, ms(t + 5)); };
	auto count = [&]() { uint32_t n = 0; for (const auto &o : own) n += fh2.take_pulses(o.drv); return n; };
	count();
	for (const auto &o : own) { hit(o.roster); t += 100; }
	check(count() == 0, "jets and slings: nothing before the game frees them");
	for (const auto &o : own) send(o.free, t);
	check(count() == 0, "... nor as it frees them");
	bool alone = true, length = true;
	for (const auto &o : own) {
		t += 100;
		hit(o.roster);
		for (const auto &q : own) alone = alone && on(q.drv, t + 1) == (q.drv == o.drv);
		length = length && on(o.drv, t + 29) && !on(o.drv, t + 31);
		alone = alone && count() == 1;
	}
	check(alone, "free: each switch fires its own coil, once, and no other");
	check(length, "... for 30 ms, however short the hit");
	t += 100;
	fh2.set_switch(25, true, ms(t));
	check(count() == 1 && !on(0x0b, t + 500), "a switch that stays closed gives one pulse");
	fh2.set_switch(25, false, ms(t + 600));
	check(count() == 0, "... and none as it opens");
	t += 1000;
	for (const auto &o : own) send(o.off, t);
	for (const auto &o : own) { t += 100; hit(o.roster); }
	check(count() == 0, "off (tilt, game over, attract): their switches do nothing");
	send("TL:0B,01", t += 100);
	check(on(0x0b, t + 1) && !on(0x0b, t + 31) && count() == 1, "off: the ball search's tap still pulses");
	hit(25);
	check(count() == 0, "... and does not free the coil");
	for (const auto &o : own) send(o.free, t += 100);
	hit(25);
	check(count() == 1, "freed again: fires again");
	send("DL:0B,01,07,10,0A,FF,00,00,00", t += 100); // on switch 7 = roster 8
	count();
	hit(25);
	check(count() == 0, "a DL: rule replaces the board's own: the old switch no longer fires it");
	t += 100;
	hit(8);
	check(on(0x0b, t + 9) && !on(0x0b, t + 11) && on(0x08, t + 11), "... the new one does, for the rule's time; the jet keeps its own");
	fh2.reset();
	hit(25);
	check(count() == 0, "a restart: off again until the game frees them");

	// Whirlwind's kit has no such rules here: its driver works its jets and slings (src/wpc/cgcww.c)
	cgc_fh2 ww(mem, cgc_fh2::kit::WHIRLWIND);
	for (const auto &o : own) { const std::string l = std::string(o.free) + "\r"; ww.write("/dev/ttyACM0", (const uint8_t *)l.data(), uint32_t(l.size()), 0); }
	uint32_t n = 0;
	for (const auto &o : own) { ww.set_switch(o.roster, true, ms(100)); for (int d = 0; d < cgc_fh2::DRIVERS; d++) n += ww.take_pulses(d); }
	check(n == 0, "Whirlwind: unchanged");

	std::printf("%s\n", g_failed ? "FAILED" : "all passed");
	return g_failed ? 1 : 0;
}
