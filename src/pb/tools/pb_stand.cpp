// license:BSD-3-Clause

// A stand-in for a Pinball Brothers machine's boards, for running the game's pinprog under the ELF host without
// PinMAME: VPMU's board model (pb_board.h) behind two of VPMU's links (proc_link.h), one per serial line. Prints
// the VPMU_ELF_SERIAL the host is to be given. A control port takes a line at a time:
//   sw <n> <0|1>      a switch opens or closes
//   pulse <n> <ms>    a switch closes for ms
//   counts            the opcodes seen so far, as {'0xNN': count, ...}
//   coils             each coil's strength now
//   mark <text>       a line in the wire log
//   quit              this connection ends
// The wire log (--wire <file>) has a line per frame: seconds, '>' host to boards or '<' boards to host, the bytes.
// Windows only (a developer's tool, like the ELF host it runs against).
//
//   pb_stand [--control <port>] [--wire <file>] [--seconds <n>] [--closed <n,n,...>]

#include "../pb_board.h"
#include "../../proc/proc_link.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "ws2_32.lib")

namespace {

using clk = std::chrono::steady_clock;
const clk::time_point g_t0 = clk::now();
double now_ms() { return std::chrono::duration<double, std::milli>(clk::now() - g_t0).count(); }

std::mutex g_mu;                      // the board, the queue, the wire log
vpmu_pb::board g_board(vpmu_pb::alien_rules());
struct pending { double at; unsigned sw; bool closed; };
std::deque<pending> g_queue;         // by time: a pulse's opening waits, a switch moved later need not
void queue(double at, unsigned sw, bool closed)
{
	auto it = g_queue.begin();
	while (it != g_queue.end() && it->at <= at) ++it;
	g_queue.insert(it, { at, sw, closed });
}
FILE *g_wire = nullptr;
std::atomic<bool> g_run{ true };

void wire(char dir, const std::vector<uint8_t> &bytes)
{
	if (!g_wire || bytes.empty()) return;
	// one line per frame: the host's frames by their 4-bit length, the boards' by their 3-bit one
	for (size_t i = 0; i < bytes.size();) {
		size_t len = dir == '>' ? (bytes[i] & 0x0F) : (bytes[i] & 0x07);
		if (len < 2 || i + len > bytes.size()) len = bytes.size() - i;
		fprintf(g_wire, "%12.6f %c", now_ms() / 1000.0, dir);
		for (size_t k = 0; k < len; k++) fprintf(g_wire, " %02X", bytes[i + k]);
		fputc('\n', g_wire);
		i += len;
	}
}

std::string counts_text()
{
	std::ostringstream o;
	o << "{";
	bool first = true;
	for (unsigned op = 0; op < 256; op++) {
		const uint64_t n = g_board.counts().by_opcode[op];
		if (!n) continue;
		char k[16];
		snprintf(k, sizeof k, "'0x%02X'", op);
		o << (first ? "" : ", ") << k << ": " << n;
		first = false;
	}
	const auto &c = g_board.counts();
	o << "} acks " << c.acks << " data " << c.data_answers << " notices " << c.notices << " host_fires " << c.host_fires
		<< " rule_fires " << c.rule_fires << " dropped " << c.bytes_dropped << " unknown " << c.unknown;
	return o.str();
}

void serve(SOCKET c)
{
	std::string line;
	char ch;
	auto reply = [&](const std::string &s) { std::string t = s + "\n"; send(c, t.data(), int(t.size()), 0); };
	while (recv(c, &ch, 1, 0) == 1) {
		if (ch != '\n') { if (ch != '\r') line += ch; continue; }
		std::istringstream in(line);
		line.clear();
		std::string cmd;
		in >> cmd;
		std::lock_guard<std::mutex> l(g_mu);
		if (cmd == "sw") { unsigned n; int v; in >> n >> v; queue(now_ms(), n, v != 0); reply("ok"); }
		else if (cmd == "pulse") {
			unsigned n; double ms = 120; in >> n >> ms;
			const double t = now_ms();
			queue(t, n, true);
			queue(t + ms, n, false);
			reply("ok");
		}
		else if (cmd == "counts") reply(counts_text());
		else if (cmd == "coils") {
			std::ostringstream o;
			for (unsigned k = 0; k < vpmu_pb::k_coils; k++) if (g_board.coil_used(k)) o << k << ":" << g_board.coil_percent(k, now_ms()) << " ";
			reply(o.str());
		}
		else if (cmd == "mark") { std::string rest; std::getline(in, rest); if (g_wire) fprintf(g_wire, "==== MARK%s ====\n", rest.c_str()); reply("ok"); }
		else if (cmd == "quit") { reply("bye"); break; }
		else reply("?");
	}
	closesocket(c);
}

void control(int port)
{
	SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	sockaddr_in a = {};
	a.sin_family = AF_INET;
	a.sin_port = htons(uint16_t(port));
	inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
	const BOOL yes = TRUE;
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&yes), sizeof yes);
	if (bind(s, reinterpret_cast<sockaddr *>(&a), sizeof a) || listen(s, 4)) { fprintf(stderr, "pb_stand: no control port %d\n", port); return; }
	while (g_run) {
		SOCKET c = accept(s, nullptr, nullptr);
		if (c == INVALID_SOCKET) break;
		std::thread(serve, c).detach();
	}
}

} // namespace

int main(int argc, char **argv)
{
	int port = 4600;
	double seconds = 1e9;
	const char *wire_path = nullptr;
	std::vector<unsigned> closed;
	for (int i = 1; i + 1 < argc; i += 2) {
		if (!strcmp(argv[i], "--control")) port = atoi(argv[i + 1]);
		else if (!strcmp(argv[i], "--wire")) wire_path = argv[i + 1];
		else if (!strcmp(argv[i], "--seconds")) seconds = atof(argv[i + 1]);
		else if (!strcmp(argv[i], "--closed")) { std::istringstream in(argv[i + 1]); std::string t; while (std::getline(in, t, ',')) closed.push_back(unsigned(atoi(t.c_str()))); }
	}
	if (wire_path) g_wire = fopen(wire_path, "w");

	vpmu_proc::link acm, usb;
	std::string err;
	if (!acm.open(err) || !usb.open(err)) { fprintf(stderr, "pb_stand: %s\n", err.c_str()); return 1; }
	printf("VPMU_ELF_SERIAL=/dev/ttyACM0=%s;/dev/ttyUSB0=%s\n", acm.address().c_str(), usb.address().c_str());
	fflush(stdout);

	std::vector<uint8_t> scratch;
	for (unsigned n : closed) g_board.set_switch(n, true, 0, scratch); // the machine at rest: notifications are not on yet
	g_board.on_coil = [](unsigned coil, bool on, bool from_rule) {
		if (g_wire) fprintf(g_wire, "%12.6f # coil %u %s (%s)\n", now_ms() / 1000.0, coil, on ? "on" : "off", from_rule ? "boards" : "game");
	};
	g_board.on_unknown = [](const uint8_t *f, size_t n) {
		fprintf(stderr, "pb_stand: unknown opcode 0x%02X (%zu bytes)\n", f[1], n);
	};
	std::thread(control, port).detach();

	HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
	std::vector<uint8_t> in, uin, answers, notices;
	std::vector<std::string> notes;
	while (now_ms() < seconds * 1000) {
		bool fresh = false, ufresh = false;
		in.clear(); uin.clear(); answers.clear(); notices.clear(); notes.clear();
		acm.take(in, fresh, notes);
		usb.take(uin, ufresh, notes);
		for (auto &n : notes) fprintf(stderr, "pb_stand: %s\n", n.c_str());
		{
			std::lock_guard<std::mutex> l(g_mu);
			const double t = now_ms();
			if (fresh) g_board.restart_link();
			if (!in.empty()) { wire('>', in); g_board.receive(in.data(), in.size(), t, answers); }
			while (!g_queue.empty() && g_queue.front().at <= t) {
				g_board.set_switch(g_queue.front().sw, g_queue.front().closed, t, notices);
				g_queue.pop_front();
			}
			g_board.tick(t);
			wire('<', answers);
			wire('<', notices);
			if (g_wire) fflush(g_wire);
		}
		if (!answers.empty()) acm.send(answers);
		if (!notices.empty()) usb.send(notices);
		LARGE_INTEGER due;
		due.QuadPart = -2500; // 0.25 ms
		SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0);
		WaitForSingleObject(timer, INFINITE);
	}
	g_run = false;
	{
		std::lock_guard<std::mutex> l(g_mu);
		printf("pb_stand: %s\n", counts_text().c_str());
	}
	return 0;
}
