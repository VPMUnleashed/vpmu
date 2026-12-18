// license:BSD-3-Clause

// A test of the Warden board model (builds on its own: spooky_warden.cpp beside it). Reads lines on stdin,
//   h <ms> <hex>   bytes from the game        s <ms> <switch> <0|1>   a switch        t <ms>   time passes
//   q <ms>         prints the state: coils' pulse counts, held coils' states, LEDs, servos
// and prints what the board sends as "o <hex>". spooky_warden_test.py compares it with the Python original.

#include "spooky_warden.h"
#include <cstdio>
#include <iostream>
#include <sstream>

int main()
{
	spooky_warden board;
	std::string line;
	while (std::getline(std::cin, line)) {
		std::istringstream in(line);
		char what = 0;
		uint64_t now = 0;
		in >> what >> now;
		board.tick(now);
		if (what == 'h') {
			std::string hex;
			in >> hex;
			std::vector<uint8_t> b;
			for (size_t i = 0; i + 1 < hex.size(); i += 2) b.push_back(uint8_t(std::stoi(hex.substr(i, 2), nullptr, 16)));
			board.host_bytes(b.data(), b.size(), now);
		} else if (what == 's') {
			int n = 0, on = 0;
			in >> n >> on;
			board.set_switch(n, on != 0, now);
		}
		const std::vector<uint8_t> out = board.take_output();
		if (!out.empty()) {
			std::printf("o ");
			for (const uint8_t c : out) std::printf("%02x", c);
			std::printf("\n");
		}
		if (what == 'q') {
			std::printf("q");
			for (int n = 0; n < 256; n++) if (board.coil_pulses(n)) std::printf(" p%d=%u", n, board.coil_pulses(n));
			for (int n = 0; n < 256; n++) if (board.coil_on(n, now)) std::printf(" c%d", n);
			for (int n = 0; n < 256; n++) if (board.led(n, 0)) std::printf(" l%d=%06x", n, board.led(n, 0));
			for (int n = 0; n < 256; n++) if (board.servo(n) >= 0) std::printf(" v%d=%d", n, board.servo(n));
			std::printf("\n");
		}
	}
	return 0;
}
