// license:BSD-3-Clause
// Test-only P3-ROC board for the Python 3.14 module. No game files or VPX.
#include "proc_board.h"
#include "proc_link.h"

#include <chrono>
#include <cstdio>
#include <poll.h>
#include <string>
#include <vector>

int main()
{
	vpmu_proc::link link;
	std::string error;
	if (!link.open(error)) {
		std::fprintf(stderr, "Could not start test board: %s\n", error.c_str());
		return 1;
	}
	vpmu_proc::board board;
	std::printf("%s\n", link.address().c_str());
	std::fflush(stdout);

	const auto start = std::chrono::steady_clock::now();
	for (;;) {
		const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		if (elapsed > 30000) {
			std::fprintf(stderr, "Test board timed out\n");
			return 1;
		}
		pollfd input { 0, POLLIN, 0 };
		if (poll(&input, 1, 1) > 0 && (input.revents & (POLLIN | POLLHUP | POLLERR))) break;
		std::vector<uint8_t> in, out;
		std::vector<std::string> notes;
		bool fresh = false;
		link.take(in, fresh, notes);
		if (fresh) board.restart_link();
		if (!in.empty()) board.receive(in.data(), in.size(), elapsed, out);
		else board.tick(elapsed);
		if (!out.empty()) link.send(out);
	}
	const auto stats = link.get_stats();
	std::printf("connections=%llu bytes_in=%llu bytes_out=%llu driver5=%d\n",
		static_cast<unsigned long long>(stats.connects),
		static_cast<unsigned long long>(stats.bytes_in),
		static_cast<unsigned long long>(stats.bytes_out), board.driver_used(5));
	return stats.connects && stats.bytes_in && stats.bytes_out && board.driver_used(5) ? 0 : 1;
}
