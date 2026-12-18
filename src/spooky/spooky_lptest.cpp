// license:BSD-3-Clause

// A test tool: runs a Spooky game on the board model without VPX.
//   spooky_lptest <vpmu_unity.exe> <uptest> <assets> <game> --seconds 60 [--closed 1,2,3] [--press <switch>:<at s>:<ms>]
//                 [--shot <at s>:<file.bmp>] [--wav <file>] [--balls 6]
// --balls plays Evil Dead's trough, lanes and cabin drops, so that a game can start: a served ball goes into its
// lane, a launched one into play, and `--press 0:<s>` drains it.
// It prints the coils as they fire, the lit LEDs and the pictures' rate.

#include "spooky_machine.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <thread>

static void bmp(const std::string &file, const std::vector<uint8_t> &px, int w, int h)
{
	uint8_t head[54] = { 'B', 'M' };
	const auto put = [&](int at, int32_t v) { memcpy(head + at, &v, 4); };
	put(2, 54 + w * h * 4); put(10, 54); put(14, 40); put(18, w); put(22, -h); head[26] = 1; head[28] = 32;
	if (FILE *f = std::fopen(file.c_str(), "wb")) { std::fwrite(head, 1, 54, f); std::fwrite(px.data(), 1, px.size(), f); std::fclose(f); }
}

int main(int argc, char **argv)
{
	if (argc < 5) return 2;
	double seconds = 60;
	struct press { int sw; double at, until; };
	struct shot { double at; std::string file; };
	std::vector<press> presses;
	std::vector<shot> shots;
	std::set<int> closed;
	std::string wav;
	int balls = 0;
	for (int i = 5; i + 1 < argc; i += 2) {
		const std::string k = argv[i], v = argv[i + 1];
		if (k == "--seconds") seconds = atof(v.c_str());
		if (k == "--wav") wav = v;
		if (k == "--balls") balls = atoi(v.c_str());
		if (k == "--closed") for (size_t p = 0; p != std::string::npos && p < v.size(); p = v.find(',', p), p += p != std::string::npos) closed.insert(atoi(v.c_str() + p));
		if (k == "--press") { press p{}; double ms = 150; sscanf(v.c_str(), "%d:%lf:%lf", &p.sw, &p.at, &ms); p.until = p.at + ms / 1000; presses.push_back(p); }
		if (k == "--shot") { const size_t c = v.find(':'); shots.push_back({ atof(v.c_str()), v.substr(c + 1) }); }
	}
	const auto t0 = std::chrono::steady_clock::now();
	const auto t = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
	spooky_machine m([&](const std::string &s) { std::printf("%7.2f %s\n", t(), s.c_str()); std::fflush(stdout); });
	std::string error;
	static const int TROUGH[] = { 66, 13, 12, 11, 10, 9, 8 };
	const auto trough = [&](uint64_t ms) { for (int i = 0; i < 7; i++) m.board().set_switch(TROUGH[i], i < balls, ms); };
	std::vector<std::pair<uint64_t, std::pair<int, bool>>> moves;
	std::vector<int16_t> sound, buffer(2 * 4800);
	const bool table = balls > 0;
	if (table) { trough(1000); for (const int n : { 68, 45, 46, 47, 48, 49, 50 }) m.board().set_switch(n, true, 1000); }
	for (const int n : closed) m.board().set_switch(n, true, 1000);
	if (!m.start({ argv[1], argv[2], argv[3], argv[4] }, error)) { std::printf("%s\n", error.c_str()); return 1; }
	std::vector<uint32_t> pulses(256);
	std::vector<uint8_t> px;
	int w = 0, h = 0;
	uint32_t have = 0, last = 0;
	double said = 0;
	while (t() < seconds) {
		const double now = t();
		const uint64_t ms = 1000 + uint64_t(now * 1000);
		for (const press &p : presses) if (p.sw > 0 && now >= p.at - 0.01 && now < p.until + 1) m.board().set_switch(p.sw, now >= p.at && now < p.until, ms);
		m.poll(ms);
		for (int n = 0; n < 256; n++)
			if (m.board().coil_pulses(n) != pulses[size_t(n)]) { 
				pulses[size_t(n)] = m.board().coil_pulses(n);
				std::printf("%7.2f coil %d\n", now, n);
				if (!table) continue;
				const int lane = m.board().servo(33) < 118 ? 14 : 15;
				if (n == 15 && balls && !m.board().switch_state(lane)) { balls--; trough(ms); moves.push_back({ ms + 500, { lane, true } }); }
				if (n == 13) moves.push_back({ ms + 60, { 14, false } });
				if (n == 14) moves.push_back({ ms + 60, { 15, false } });
				if (n == 6) for (const int g : { 45, 46, 47 }) moves.push_back({ ms + 60, { g, true } });
				if (n == 7) for (const int g : { 48, 49, 50 }) moves.push_back({ ms + 60, { g, true } });
			}
		for (size_t i = 0; i < moves.size();)
			if (moves[i].first <= ms) { m.board().set_switch(moves[i].second.first, moves[i].second.second, ms); moves.erase(moves.begin() + ptrdiff_t(i)); } else i++;
		for (press &p : presses) if (p.sw == 0 && now >= p.at) { p.sw = -1; if (balls < 6) balls++; trough(ms); }
		for (unsigned n; (n = m.sound(buffer.data(), 4800)) > 0;) if (!wav.empty()) sound.insert(sound.end(), buffer.begin(), buffer.begin() + 2 * n);
		for (shot &s : shots)
			if (s.at >= 0 && now >= s.at) { have = m.picture(0, px, w, h); if (have) { bmp(s.file, px, w, h); std::printf("%7.2f picture %u, %dx%d: %s\n", now, have, w, h, s.file.c_str()); } s.at = -1; }
		if (now - said >= 5) {
			int lit = 0;
			for (int n = 0; n < 256; n++) lit += m.board().led(n, ms) != 0;
			const uint32_t frames = m.picture(0, px, w, h);
			std::printf("%7.2f messages %llu, coils configured %d, LEDs lit %d, 48 V %s, pictures %.1f/s\n", now, (unsigned long long)m.board().messages(),
				m.board().coils_configured(), lit, m.board().power_48v() ? "on" : "off", (frames - last) / (now - said));
			last = frames;
			said = now;
			std::fflush(stdout);
		}
		if (!m.running(error)) { std::printf("%7.2f the game stopped: %s\n", now, error.c_str()); return 1; }
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	if (!wav.empty())
		if (FILE *f = std::fopen(wav.c_str(), "wb")) {
			const uint32_t bytes = uint32_t(sound.size() * 2), hz = spooky_machine::AUDIO_HZ;
			const uint32_t head[11] = { 0x46464952, bytes + 36, 0x45564157, 0x20746d66, 16, 0x00020001, hz, hz * 4, 0x00100004, 0x61746164, bytes };
			std::fwrite(head, 4, 11, f);
			std::fwrite(sound.data(), 2, sound.size(), f);
			std::fclose(f);
		}
	for (int n = 0; n < 256; n++) if (m.board().servo(n) >= 0) std::printf("servo %d at %d\n", n, m.board().servo(n));
	return 0;
}
