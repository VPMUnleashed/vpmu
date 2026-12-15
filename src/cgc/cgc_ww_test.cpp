// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - a test of what Whirlwind: Total Chaos has of its own in the 2.0
// kits' board and sound models: the FAST board's lines (traced from pinterface 0.70) on emulated time,
// a folder of WAVs in place of a sound pack, made here, and the Original game's two boards (cgc_s11b,
// cgc_s11cs) with a little program of its own each. Exit 0 when every check holds. Builds on
// its own:
//
//     gcc -O2 -I ext -c src/cgc/cgc_fh2_ogg.c -o cgc_fh2_ogg.o
//     g++ -std=c++20 -O2 -static -I src/cgc src/cgc/cgc_ww_test.cpp src/cgc/cgc_fh2.cpp src/cgc/cgc_fh2_sound.cpp src/cgc/cgc_pinsound.cpp src/cgc/cgc_memory.cpp src/cgc/cgc_s11b.cpp src/cgc/cgc_s11cs.cpp src/cgc/cgc_m6808.cpp src/cgc/cgc_m6809.cpp cgc_fh2_ogg.o -o cgc_ww_test.exe
//     cgc_ww_test [<Whirlwind_Original.pspack>]

#include "cgc_fh2.h"
#include "cgc_fh2_sound.h"
#include "cgc_memory.h"
#include "cgc_s11b.h"
#include "cgc_s11cs.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

static int g_failed = 0;
static void check(bool ok, const char *what)
{
	std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) g_failed++;
}

// A WAV of `frames` frames whose left sample is `left` and right `right` (mono: left), with chunks the
// player has to pass over on the way to the samples, one of them of an odd length
static std::vector<uint8_t> make_wav(unsigned channels, unsigned bits, unsigned rate, unsigned frames, int left, int right)
{
	std::vector<uint8_t> w;
	auto put = [&](uint32_t v, int bytes) { for (int i = 0; i < bytes; i++) w.push_back(uint8_t(v >> (8 * i))); };
	auto tag = [&](const char *t) { w.insert(w.end(), t, t + 4); };
	const unsigned block = channels * bits / 8;
	tag("RIFF"); put(0, 4); tag("WAVE");
	tag("JUNK"); put(3, 4); put(0, 4);
	tag("fmt "); put(16, 4); put(1, 2); put(channels, 2); put(rate, 4); put(rate * block, 4); put(block, 2); put(bits, 2);
	tag("data"); put(frames * block, 4);
	for (unsigned i = 0; i < frames; i++)
		for (unsigned c = 0; c < channels; c++) put(uint32_t(c ? right : left) << (bits - 16), int(bits / 8));
	tag("LIST"); put(4, 4); put(0x7f7f7f7f, 4);
	return w;
}

// The Original game's display. A program as the 1990 one drives it: a digit a millisecond, every
// segment lit for an instant before the next digit is selected. Its text goes from all 1s to all 2s
// in the middle of a pass over the digits, and in the end it stops driving them
static void test_display()
{
	static const uint8_t program[] = {
		0x0f,                                                                         // sei
		0x86, 0xff, 0xb7, 0x28, 0x00, 0xb7, 0x28, 0x02, 0xb7, 0x2c, 0x02,             // the ports are outputs
		0x86, 0x04, 0xb7, 0x28, 0x01, 0xb7, 0x28, 0x03, 0xb7, 0x2c, 0x03,
		0x7f, 0x00, 0x00, 0x7f, 0x00, 0x01, 0xc6, 0xf9,                               // digit 0, pass 0, "1"
		0x86, 0x00, 0xb7, 0x2c, 0x02, 0x86, 0xff, 0xb7, 0x2c, 0x02,                   // all lit, all dark
		0x96, 0x00, 0xb7, 0x28, 0x00, 0xf7, 0x2c, 0x02, 0xce, 0x00, 0x7d, 0x09, 0x26, 0xfd, // the digit, 1 ms
		0x96, 0x00, 0x4c, 0x84, 0x0f, 0x97, 0x00, 0x81, 0x07, 0x26, 0xdd,             // the next; at digit 7:
		0x7c, 0x00, 0x01, 0x96, 0x01, 0x81, 0x50, 0x27, 0xfe,                         // pass 80: stop there
		0x81, 0x28, 0x26, 0xd0, 0xc6, 0xa4, 0x20, 0xcc,                               // pass 40: "2"
	};
	std::vector<uint8_t> u26(cgc_s11b::U26_SIZE), u27(cgc_s11b::U27_SIZE);
	std::copy(std::begin(program), std::end(program), u27.begin());
	u27[0x7ffe] = 0x80; // the reset vector: 0x8000
	cgc_s11b board;
	check(!board.load(u26.data(), 1, u27.data(), u27.size(), 12, 2), "a ROM of another size is refused");
	check(board.load(u26.data(), u26.size(), u27.data(), u27.size(), 12, 2), "the two ROMs load");
	board.power_on();
	std::vector<uint16_t> texts;
	bool whole = true;
	for (int t = 0; t < 1600; t++) {
		board.run(1000000);
		const uint16_t *d = board.display();
		for (int c = 1; c < 16; c++) whole = whole && d[c] == d[0];
		for (int c = 17; c < 32; c++) whole = whole && d[c] == d[16];
		if (texts.empty() || texts.back() != d[0]) texts.push_back(d[0]);
	}
	check(whole, "every picture is one text, never two mixed");
	check(texts == std::vector<uint16_t>({ 0x00, 0x06, 0x5b, 0x00 }), "dark, 1s, 2s, and dark again when nobody drives it");
}

// The Original game's music board: an answer at each of the YM2151's timer A, and one to a command
static void test_music_board()
{
	static const uint8_t reset[] = {
		0x1a, 0x50, 0x10, 0xce, 0x07, 0xff, 0x86, 0xff, 0xb7, 0x40, 0x02,             // no interrupts; a stack; port B out
		0x86, 0x3d, 0xb7, 0x40, 0x01, 0xb7, 0x40, 0x03,                               // both sides may interrupt
		0x8e, 0x20, 0x00, 0x86, 0x10, 0xa7, 0x84, 0x6f, 0x01,                         // timer A from 0: 18.308 ms
		0x86, 0x14, 0xa7, 0x84, 0x86, 0x15, 0xa7, 0x01, 0x1c, 0xaf, 0x20, 0xfe,       // go, and wait
	};
	static const uint8_t firq[] = { 0x34, 0x02, 0xb6, 0x40, 0x00, 0x86, 0x14, 0xb7, 0x20, 0x00, 0x86, 0x15, 0xb7, 0x20, 0x01,
		0x86, 0x21, 0xbd, 0x82, 0x40, 0x35, 0x02, 0x3b };                             // answer 0x21
	static const uint8_t send[] = { 0xb7, 0x40, 0x02, 0x86, 0x35, 0xb7, 0x40, 0x03, 0x86, 0x3d, 0xb7, 0x40, 0x03, 0x39 };
	static const uint8_t nmi[] = {                                                   // answer the command + 1
		0x34, 0x02, 0x86, 0x38, 0xb7, 0x40, 0x03, 0x7f, 0x40, 0x02,                   // port B in
		0x86, 0x3c, 0xb7, 0x40, 0x03, 0xb6, 0x40, 0x02, 0x34, 0x02,                   // the command
		0x86, 0x38, 0xb7, 0x40, 0x03, 0x86, 0xff, 0xb7, 0x40, 0x02,                   // port B out
		0x86, 0x3d, 0xb7, 0x40, 0x03, 0x35, 0x02, 0x4c, 0xbd, 0x82, 0x40, 0x35, 0x02, 0x3b };
	std::vector<uint8_t> rom(cgc_s11cs::ROM_SIZE, 0x12);
	auto put = [&](size_t at, const uint8_t *from, size_t n) { std::copy(from, from + n, rom.begin() + std::ptrdiff_t(at)); };
	put(0x100, reset, sizeof(reset)); put(0x200, firq, sizeof(firq)); put(0x240, send, sizeof(send)); put(0x280, nmi, sizeof(nmi));
	static const uint8_t vectors[] = { 0x82, 0x00, 0x82, 0x00, 0x82, 0x00, 0x82, 0x80, 0x81, 0x00 }; // FIRQ, IRQ, SWI, NMI, reset
	put(0x7ff6, vectors, sizeof(vectors));

	cgc_s11cs board;
	check(!board.load(nullptr, rom.data(), nullptr), "no music board without its program");
	check(board.load(rom.data(), nullptr, nullptr), "its program alone will do");
	std::vector<uint8_t> answers;
	board.on_strobe = [&](bool level) { if (!level) answers.push_back(board.answer()); };
	board.power_on();
	board.run_to(1000000000);
	check(answers == std::vector<uint8_t>(54, 0x21), "an answer every 18.3 ms");
	answers.clear();
	board.command(0x40);
	board.strobe(true);
	board.run_to(1000100000);
	check(answers.empty(), "a command waits for its strobe to fall");
	board.strobe(false);
	board.run_to(1000200000);
	check(answers == std::vector<uint8_t>({ 0x41 }), "and is answered then");
}

int main(int argc, char **argv)
{
	test_display();
	test_music_board();
	cgc_memory mem;
	cgc_fh2 ww(mem, cgc_fh2::kit::WHIRLWIND);
	ww.set_identity(cgc_fh2::plain_identity());
	std::string note;
	auto ms = [](double m) { return uint64_t(m * 1e6); };
	auto send = [&](const std::string &line, double at_ms) { const std::string l = line + "\r"; ww.write("/dev/ttyACM0", (const uint8_t *)l.data(), uint32_t(l.size()), ms(at_ms)); };
	auto flush = [&](double at_ms) { ww.ioctl("/dev/ttyACM0", 0x540b, 2, ms(at_ms), note); };
	auto answer = [&](double at_ms) {
		uint8_t b[128];
		const int32_t n = ww.read("/dev/ttyACM0", b, sizeof(b), ms(at_ms));
		return n > 0 && n <= int32_t(sizeof(b)) ? std::string(b, b + n) : std::string();
	};
	auto on = [&](int n, double at_ms) { return ww.driver_on(n, ms(at_ms)); };

	// each write is followed at once by a flush: the answer comes after it
	send("ID:", 1);
	flush(1.01);
	check(answer(2).rfind("IS:NET FP-CPU-2000  02.21 ", 0) == 0, "ID: answered, though the line was flushed right after it");
	send("SA:", 10);
	flush(15);
	check(answer(16).empty(), "an answer that has been waiting is flushed");

	// the A/C select relay
	send("TL:13,2", 20);
	answer(21);
	send("DR:", 22);
	check(answer(23) == "DR:00\r", "DR: the A/C relay off");
	send("TL:13,3", 24);
	send("DR:", 25);
	check(answer(26) == "DR:01\r", "DR: the A/C relay on");

	// the auxiliary latch, low when on
	check(ww.aux() == 0, "the auxiliary latch starts off");
	send("A1:1F", 30);
	check(ww.aux() == 0, "A1:1F: all five off");
	send("A1:E", 31);
	check(ww.aux() == 0x11, "A1:E: the left flashers (37) and the spinning wheels (41)");
	send("A1:F", 32);
	check(ww.aux() == 0x10, "A1:F: the wheels alone");

	// the flippers' enable: held, whatever the game taps on that driver for the back panel's flashers
	send("DL:1E,1,0,18,1,ff,ff,00", 40);
	send("TL:1e,01", 41);
	check(!ww.driver_held(0x1e), "a tap does not enable the flippers");
	send("TL:1E,3", 42);
	send("TL:1e,01", 43);
	check(ww.driver_held(0x1e) && on(0x1e, 5000), "TL:1E,3 does, and a tap leaves them on");
	send("TL:1E,2", 5001);
	check(!ww.driver_held(0x1e) && !on(0x1e, 5002), "TL:1E,2 ends it");

	// the ramp diverter: on as its rule is written, until it is freed
	send("DL:14,C1,00,18,10,FF,99,ff", 6000);
	check(on(0x14, 6001) && on(0x14, 8999), "diverter: the rule with bit 6 holds it on");
	send("TL:14,0", 9000);
	check(!on(0x14, 9001), "diverter: TL:14,0 frees it");
	// a rule without that bit, deaf to its switch: nothing until it is held
	send("DL:12,0x81,0,0x18,1,ff,ff,0,0", 9100);
	check(!on(0x12, 9101), "GI relay: its rule alone does nothing");
	send("TL:12,3", 9200);
	check(on(0x12, 9201) && on(0x12, 20000), "GI relay: TL:12,3 holds it (dark)");
	// a coil has no rule: a tap of 30 ms, the drivers FunHouse times differently too
	send("TL:0,01", 9300);
	send("TL:d,01", 9300);
	check(on(0x00, 9329) && !on(0x00, 9331) && !on(0x0d, 9331), "a tap is 30 ms, 0x0d's too");
	check(ww.unknown_lines() == 0, "every line understood");

	// the folder of WAVs
	const std::vector<uint8_t> mono = make_wav(1, 16, 48000, 480, 20000, 0), wide = make_wav(2, 24, 48000, 480, 10000, -10000),
		loop = make_wav(2, 16, 48000, 100, 5000, 5000), half = make_wav(1, 16, 24000, 480, 20000, 0), broken(40, 0);
	auto file = [](const char *path, const std::vector<uint8_t> &w) { return cgc_fh2_sound::folder_file{ path, w.data(), w.size(), nullptr }; };
	cgc_fh2_sound s(48000, 10);
	std::string why;
	std::vector<uint8_t> original;
	if (argc > 1) { // the Original game's pack, which the stick lists first
		std::ifstream in(argv[1], std::ios::binary);
		original.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
		check(s.open_pack(original.data(), original.size(), why), "the Original game's pack opens");
	}
	check(!s.open_folder("none", {}, why), "a folder without WAVs is refused");
	check(s.open_folder("test", { file("/voice/000537-a/a.wav", mono), file("/sfx/000235-b/b.wav", wide), file("/music/000001-c/c.wav", loop),
		file("/voice/000538-d/d.wav", half), file("/jingle/000100-e/e.wav", broken), file("/jingle/000101-f/f.wav", mono) }, why), "the folder opens");
	check(s.summary().find(": test, 6 cues") != std::string::npos, "the kit's folder is the one playing");
	std::vector<int16_t> pcm(2 * 48000);
	auto mix = [&](size_t frames) { std::fill(pcm.begin(), pcm.end(), int16_t(1)); s.mix(pcm.data(), frames); };
	auto near = [](int v, int want) { return std::abs(v - want) <= 2; };
	auto count = [&](size_t frames) { size_t n = 0; for (size_t i = 0; i < frames; i++) n += pcm[2 * i] != 0; return n; };
	s.command("#SETXL");
	s.command("#XLVOL25");
	s.command("537");
	mix(1000);
	check(near(pcm[20], 20000) && near(pcm[21], 20000), "a mono voice at full volume: its own level, on both sides");
	check(count(1000) >= 479 && count(1000) <= 480, "it ends with its samples, not with the chunk after them");
	s.command("235");
	mix(1000);
	check(near(pcm[20], 10000) && near(pcm[21], -10000), "24 bits, stereo: the upper 16, left and right in place");
	s.command("538");
	mix(2000);
	check(count(2000) >= 957 && count(2000) <= 961, "half the rate: twice the frames");
	s.command("1");
	mix(48000);
	check(count(48000) == 48000 && near(pcm[2 * 47999], 5000), "music goes round");
	s.command("#XLVOL10");
	mix(100);
	check(near(pcm[20], 2000), "#XLVOL10: two fifths of it");
	s.command("#XLVOL25");
	s.command("537");
	mix(100);
	check(near(pcm[20], 25000), "a voice over the music: no ducking");
	s.command("#STOPALL");
	s.command("101");
	s.command("101");
	mix(100);
	check(near(pcm[20], 20000), "one jingle at a time");
	s.command("#STOPALL");
	s.command("100");
	mix(100);
	check(count(100) == 0, "a file that is no WAV is silent");
	if (argc > 1) {
		s.command("#LOADPACK db94e225a5fc0605");
		check(s.summary().find("Whirlwind-Original, 189 cues") != std::string::npos, "#LOADPACK: the Original game's, by its id");
		// its two sound boards: 0 the CPU board's cues 000-0ff, 1 the other's 100-1ff
		auto sounding = [&] { const std::string t = s.summary(); return t.substr(t.find("sounding:") + 9); };
		s.s11(1, 0x21);
		check(sounding().empty(), "no System 11 bus before #SETSYS11AB");
		s.command("#SETSYS11AB");
		s.s11(1, 0x21);
		s.s11(0, 0x10);
		check(sounding() == " 289(music) 16(voice)", "a music of the second board and a voice of the first");
		s.s11(1, 0x22);
		check(sounding() == " 16(voice) 290(music)", "one music at a time");
		s.s11(0, 0x00);
		check(sounding() == " 290(music)", "00 quiets its own board only");
		s.s11(1, 0x60);
		check(sounding() == " 352(music)", "a single takes the music's place");
		for (int i = 0; i < 60; i++) s.mix(pcm.data(), 48000);
		check(sounding().empty(), "and plays once");
		s.s11(1, 0x21);
		s.s11(1, 0x20);
		check(sounding().empty(), "20 quiets the second board");
	}

	std::printf("%s\n", g_failed ? "FAILED" : "all passed");
	return g_failed ? 1 : 0;
}
