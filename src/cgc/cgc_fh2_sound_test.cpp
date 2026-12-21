// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - a test of cgc_fh2_sound on the kit's two packs: which pack
// plays, how the game changes it, and that the classic game's sound-bus bytes play only once the
// board has been made a WPC89 one. Exit 0 when every check holds. Builds on its own:
//
//     gcc -O2 -I ext -c src/cgc/cgc_fh2_ogg.c -o cgc_fh2_ogg.o
//     g++ -std=c++20 -O2 -static -I src/cgc src/cgc/cgc_fh2_sound_test.cpp src/cgc/cgc_fh2_sound.cpp src/cgc/cgc_pinsound.cpp cgc_fh2_ogg.o -o cgc_fh2_sound_test.exe
//     cgc_fh2_sound_test <Funhouse_20.pspack> <Funhouse_Original.pspack>

#include "cgc_fh2_sound.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

static int g_failed = 0;
static void check(bool ok, const char *what)
{
	std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) g_failed++;
}

static std::vector<uint8_t> read(const char *path)
{
	std::ifstream in(path, std::ios::binary);
	return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

int main(int argc, char **argv)
{
	if (argc < 3) { std::fprintf(stderr, "usage: cgc_fh2_sound_test <Funhouse_20.pspack> <Funhouse_Original.pspack>\n"); return 2; }
	const std::vector<uint8_t> kit = read(argv[1]), classic = read(argv[2]);
	std::vector<std::string> notes;
	cgc_fh2_sound s;
	s.log = [&](const std::string &line) { notes.push_back(line); };
	auto has = [&](const char *what) { return s.summary().find(what) != std::string::npos; };
	auto noted = [&](const char *what) { for (const auto &n : notes) if (n.find(what) != std::string::npos) return true; return false; };
	auto mixed = [&](size_t frames) { std::vector<int16_t> pcm(frames * 2); s.mix(pcm.data(), frames); return pcm; };
	auto peak_of = [](const std::vector<int16_t> &pcm) { int p = 0; for (int16_t v : pcm) p = std::max(p, std::abs(int(v))); return p; };
	auto peak = [&](size_t frames) { return peak_of(mixed(frames)); }; // the mix's loudest sample over that many frames
	auto rail_runs = [](const std::vector<int16_t> &pcm) { // three samples or more in a row at full scale on a channel: clipping
		int runs = 0;
		for (int c = 0; c < 2; c++)
			for (size_t i = c, n = 0; i < pcm.size(); i += 2) {
				n = (pcm[i] >= 32767 || pcm[i] <= -32767) ? n + 1 : 0;
				if (n == 3) runs++;
			}
		return runs;
	};
	std::string why;
	// the classic pack first, as a stick may list it: the kit's still plays
	check(s.open_pack(classic.data(), classic.size(), why), "the classic pack opens");
	check(s.open_pack(kit.data(), kit.size(), why), "the kit's pack opens");
	check(noted("Funhouse-Original (252dfe06f03b1418), engine WPC89: 224 cues, 224 takes, 224 previews left alone"), "the classic pack: 224 cues, a take each, the previews not takes");
	check(noted("Funhouse-20 (142142142142): 351 cues, 364 takes, 351 previews left alone"), "the kit's pack: 351 cues, 364 takes, the previews not takes");
	check(has("Funhouse-20,"), "the kit's pack is the one playing");
	check(peak(4410) == 0, "silence before anything is asked for");
	// the kit's game: cues by number
	s.command("#SETXL");
	s.command("#LOADPACK 142142142142");
	s.command("6\r");
	check(has(" 6(music)") && peak(44100) > 500, "cue 6 is the main theme, and sounds");
	s.wpc(0x01);
	check(!has(" 1(music)"), "a sound-bus byte means nothing to the XL board");
	s.command("#STOPALL");
	check(!has("(music)"), "#STOPALL");
	// the player picks the original FunHouse
	s.command("#SETWPC89");
	s.command("#LOADPACK 252dfe06f03b1418");
	check(has("Funhouse-Original,") && has("WPC89"), "#SETWPC89 and #LOADPACK: the classic pack, the sound bus");
	for (uint8_t b : { 0x5f, 0x00, 0x79, 0x0c, 0xf3 }) s.wpc(b);
	check(has("volume 12") && has("sounding:") && !has("("), "5F, 00, 79 0C F3: nothing sounds, volume 12");
	s.wpc(0x94);
	check(has(" 148(sfx)") && peak(22050) > 500, "94, the coin: money_introduce sounds");
	s.wpc(0x01);
	s.wpc(0x7a);
	s.wpc(0x52);
	check(has(" 1(music)") && has(" 31314(voice)"), "01 is the main theme, 7A 52 a voice (power on)");
	const int loud = peak(22050);
	for (uint8_t b : { 0x79, 0x04, 0xfb }) s.wpc(b);
	const int soft = peak(22050);
	check(has("volume 4") && soft > 0 && soft * 2 < loud, "79 04 FB turns it down");
	for (uint8_t b : { 0x79, 0x1f, 0x00 }) s.wpc(b);
	check(has("volume 4"), "a volume whose check byte is wrong is not taken");
	s.wpc(0x02);
	check(has(" 2(music)") && !has(" 1(music)"), "02: the music bed is one");
	s.wpc(0x00);
	check(!has("("), "00 quiets the board");
	s.command("#LOADPACK 999");
	check(has("Funhouse-Original,") && noted("no pack 999"), "a pack that is not on the stick: the one loaded stays");
	// back to the kit's game (on the machine the daemon restarts; the commands are the same)
	s.command("#SETXL");
	s.command("#LOADPACK 142142142142");
	s.wpc(0x94);
	s.command("225");
	check(has("Funhouse-20,") && has(" 225(sfx)") && !has(" 148(sfx)"), "#SETXL, #LOADPACK: the kit's cues again");
	// a cue of several takes plays them in turn, and a preview is never one of them
	bool previews = false;
	for (int k = 0; k < 12; k++) { s.command("#STOPALL"); s.command("223"); previews = previews || noted("PREVIEW"); }
	check(!previews && has(" 223(sfx)"), "cue 223, four takes: all decode, none a preview");
	// the machine's volume: 25 is full scale; the kit's buttons go to 100, and higher is louder, limited at
	// full scale. The same cues from the start at each volume (after a second of silence, the limiter at rest)
	auto play = [&](int volume, std::initializer_list<const char *> cues, size_t frames) {
		s.command("#STOPALL");
		mixed(44100);
		s.command("#XLVOL" + std::to_string(volume));
		for (const char *c : cues) s.command(c);
		return mixed(frames);
	};
	const auto at13 = play(13, { "6" }, 88200), at25 = play(25, { "6" }, 88200);
	const int p13 = peak_of(at13), p25 = peak_of(at25);
	check(p13 > 0 && std::abs(p13 * 25 - p25 * 13) < 25 * 13, "#XLVOL13 plays it at 13/25 of 25's level");
	// past full scale (cues at once near full level) the mix is limited, not clipped: no flat tops. A voice
	// twice and an effect three times, started together, add up in step: past full scale even at 25
	const auto many = play(25, { "6", "621", "621", "225", "225", "225" }, 88200);
	std::printf("     at once: %s; peak %d, %d stretches at full scale\n", s.summary().c_str(), peak_of(many), rail_runs(many));
	check(rail_runs(many) == 0, "a voice twice and an effect three times at once, full volume: no stretch of samples at full scale");
	for (const int volume : { 71, 99 }) {
		const auto loud = play(volume, { "6", "621", "225" }, 88200);
		std::printf("     #XLVOL%d: peak %d, %d stretches at full scale\n", volume, peak_of(loud), rail_runs(loud));
		check(rail_runs(loud) == 0 && peak_of(loud) > p25, ("#XLVOL" + std::to_string(volume) + ": the theme, a voice and an effect louder than at 25, no stretch at full scale").c_str());
	}
	std::printf("%s\n%s\n", s.summary().c_str(), g_failed ? "FAILED" : "all passed");
	return g_failed ? 1 : 0;
}
