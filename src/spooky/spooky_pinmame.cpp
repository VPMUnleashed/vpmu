// license:BSD-3-Clause

// PinMAME Spooky subsystem - the board, its link to the game, and the game's process
// (see spooky_public.h)
//
// The game opens its board as a serial device. Our host (spooky_host.exe) gives it one that carries
// the bytes over TCP to 127.0.0.1, where this library listens on a port of the system's choosing.
// The host proves it is ours with a token it was started with (its first line on the link), so
// nothing else on the machine can talk to the board. The game may drop the link and open it again
// (its watchdog does when the board is slow to answer): a new connection with the token replaces
// the old one. The game's process runs in a job object that ends with this library, so it never
// outlives the machine.
//
// Linux: the game runs under Spooky's own Linux player (the set's game folder, main.x86_64), with our
// libspooky_host.so preloaded beside it (host/spooky_host_linux.c), which answers below the game what the
// cabinet's Linux would: the board's serial device, /game, an inert shell. The game is a process group of its
// own; a pipe it holds open ends it when this library's process goes. macOS: not yet.

#include "spooky_kit.h"
#include "spooky_public.h"
#include "spooky_pinheck.h"
#include "spooky_warden.h"
#include "spooky_frames.h"
#include "spooky_unpack.h"
#include "../wpc/core_rgb_cxx.h"
#include "godot_screen_mode.h"
#include "program_env.h"
#include "spooky_sandbox.h"

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <chrono>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <share.h>
#include "../proc/proc_sound_in.h"
#include "../vpmu_common/vpmu_container.h"
#pragma comment(lib, "ws2_32.lib")
#include "zlib.h"
#else
#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <dlfcn.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
typedef int SOCKET;
#define INVALID_SOCKET (-1)
static int closesocket(int s) { return close(s); }
#endif
#ifdef MSG_NOSIGNAL
#define SPOOKY_SEND_FLAGS MSG_NOSIGNAL
#else
#define SPOOKY_SEND_FLAGS 0
#endif

namespace {

spooky_log_fn g_log = nullptr;
// the game's playfield board: the Warden, or the PinHeck (spooky_public.h's board)
spooky_warden g_warden;
spooky_pinheck g_pinheck_halloween(0), g_pinheck_ultraman(1);
spooky_board *g_board = &g_warden;
bool g_unpaced = false;   // a USB board's link: no line rate to pace it at
double g_now = 0;

// the screens, the game's LCD and its second program's: the block each one's host puts its frames in
// (spooky_frames.h), made before the program starts
struct screen_state {
	spooky_frames::Mapping block;
	uint32_t seen = 0;     // the block's frame count at the last frame taken
	uint64_t taken = 0;
} g_screens[2];

#ifdef _WIN32
// what each program plays, for PinMAME's sound (../proc/proc_sound_in.h): mixed as they are read
vpmu_proc_sound::input g_sounds[2];
#endif

// the machine's light kit, when it has one: its own board, on a line of its own
spooky_kit g_kit;

// the set's zip, unpacked once into its folder (spooky_unpack.h)
spooky_unpack::set_unpack g_unpack;

// what start() was given, kept for a start after the unpack
struct start_copy {
	std::string set, zip, state, player, folders, unity_args, unity, shell, second, second_line, loaded, seed, first, kit, kit_chains, speech;
	std::string device = "/dev/WARDEN";   // the board's serial device, as the game opens it
	std::string godot;       // a game on Godot: the engine's version (empty: Unity)
	bool one_file = false;   // Windows: the game runs from the zip as it is (spooky_unpack::one_file)
	int width = 0, height = 0, fullscreen = 0, second_width = 0, second_height = 0;
	bool wanted = false;
	std::string failed;   // why the game will not start, once it is known
} g_start;


void logf(const char *fmt, ...)
{
	if (!g_log) return;
	char line[1024];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	g_log(line);
}

// milliseconds on a clock that only goes forward
uint64_t tick_ms()
{
	return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

#ifdef _WIN32

std::wstring widen(const std::string &s)
{
	if (s.empty()) return std::wstring();
	const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
	std::wstring w(n > 1 ? n - 1 : 0, L'\0');
	if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
	return w;
}

std::string narrow(const std::wstring &w)
{
	if (w.empty()) return std::string();
	const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
	std::string s(n > 1 ? n - 1 : 0, '\0');
	if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], n, nullptr, nullptr);
	return s;
}

#endif

// --- the link
// What the games' hosts connect their serial devices to. The board's is read and answered here; the two ends of the
// line between the game and its second program are joined: what one sends goes to the other, kept until it is there. The
// light kit's is its model's (g_kit). The game and what listens to its player for it (its line to the cabinet's speech
// program) are joined in the same way
enum { k_board, k_line_game, k_line_second, k_kit, k_speech_game, k_speech_ear, k_ends };
constexpr size_t k_line_keep = 65536;   // bytes kept for an end that is not there: then dropped, as a full UART would
struct link_state {
	SOCKET listener = INVALID_SOCKET;
	SOCKET ear_listener = INVALID_SOCKET;   // for VPMU's own microphone program when the game runs apart: it does not
	int ear_port = 0;
	SOCKET client[k_ends] = { INVALID_SOCKET, INVALID_SOCKET, INVALID_SOCKET, INVALID_SOCKET, INVALID_SOCKET, INVALID_SOCKET };   // each once it gave its token
	int port = 0;
	std::string token;                // the board's; the others have it with their number after it
	std::mutex mu;                    // client, incoming, notes
	std::vector<uint8_t> incoming;
	std::vector<uint8_t> line[k_ends];   // what waits to go to each end of the line (the link's thread's)
	uint64_t line_bytes[k_ends] = {};    // what each end sent
	bool ball = false;                   // what listens to the player was told that a ball is in play
	std::string said;                    // what the one that listens to the player sent, up to a line's end
	std::vector<std::string> notes;   // log lines from the link's thread, logged by the machine's
	bool fresh = false;               // a new connection since the last pump
	std::atomic<bool> run { false };
	std::thread thread;
	uint64_t bytes_in = 0, bytes_out = 0, connects = 0, refused = 0;
} g_link;

// --- the game's process
#ifdef _WIN32
struct process_state {
	HANDLE job = nullptr, process = nullptr, second = nullptr;   // second: the game's second program
	HANDLE ear = nullptr;                                        // what listens to the player for it
	DWORD pid = 0, second_pid = 0;
	bool wsa = false;
} g_proc;
#else
struct process_state {
	pid_t pid = 0;        // the game's, and its process group's
	pid_t second = 0;     // its second program's, in the same group
	int life_in = -1;     // the lifeline's other end, which the game's programs hold
	int lifeline = -1;    // the pipe's end we hold: when it closes (we stop, or our process goes) the game ends
	bool ended = false;   // reaped: status holds how
	int status = 0;
} g_proc;
#endif

void note(const std::string &line)
{
	std::lock_guard<std::mutex> lk(g_link.mu);
	g_link.notes.push_back(line);
}

// --- the machine's pause: the game stops with it
// The game keeps its own clock, so stopping PinMAME's machine (VPX's pause, Controller.Pause, a debugger) does
// not stop it. PinMAME runs the machine a frame (~17 ms) at a time and the pump runs in each, so once none has
// run for k_pause_after_ms the machine is paused: the link's thread suspends the game's process, every thread of
// it (its picture, sound and clock stop where they are; its board watchdog counts its own ticks, so it does not
// notice), and the next pump resumes it. Linux and macOS: SIGSTOP and SIGCONT.
constexpr uint64_t k_pause_after_ms = 250;
struct pause_state {
	std::mutex mu;                           // suspended, watch, and g_proc.process for these calls
	std::atomic<uint64_t> last_pump { 0 };   // tick_ms at the last pump; 0: none yet
	bool watch = false;                      // the game's process is up and ours to suspend
	bool suspended = false;
	uint64_t pauses = 0;
} g_pause;

// suspend (on) or resume the game's process; true when it changed
#ifdef _WIN32
bool game_suspend(bool on)
{
	using nt_process_fn = LONG(NTAPI *)(HANDLE);
	static const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
	static const auto suspend = ntdll ? reinterpret_cast<nt_process_fn>(GetProcAddress(ntdll, "NtSuspendProcess")) : nullptr;
	static const auto resume = ntdll ? reinterpret_cast<nt_process_fn>(GetProcAddress(ntdll, "NtResumeProcess")) : nullptr;
	std::lock_guard<std::mutex> lk(g_pause.mu);
	if (on == g_pause.suspended || (on && !g_pause.watch) || !g_proc.process) return false;
	const nt_process_fn fn = on ? suspend : resume;
	if (!fn || fn(g_proc.process) < 0) return false;
	if (g_proc.second) fn(g_proc.second);
	if (g_proc.ear) fn(g_proc.ear);
	g_pause.suspended = on;
	g_kit.pause(on);
	if (on) g_pause.pauses++;
	return true;
}
#else
bool game_suspend(bool on)
{
	std::lock_guard<std::mutex> lk(g_pause.mu);
	if (on == g_pause.suspended || (on && !g_pause.watch) || !g_proc.pid || g_proc.ended) return false;
	if (kill(-g_proc.pid, on ? SIGSTOP : SIGCONT) != 0) return false;
	g_pause.suspended = on;
	g_kit.pause(on);
	if (on) g_pause.pauses++;
	return true;
}
#endif

// an end's token
std::string end_token(int end) { return end == k_board ? g_link.token : g_link.token + "-" + std::to_string(end); }

// from the link's thread
void pause_watch()
{
	const uint64_t last = g_pause.last_pump;
	if (last && tick_ms() - last > k_pause_after_ms && game_suspend(true))
		note("the machine is paused: the game is suspended with it");
}

// the first line a new connection sends must be a token; it has two seconds. Which end it is, -1 for none
int check_token(SOCKET s)
{
	std::string got;
	const uint64_t until = tick_ms() + 2000;
	while (got.size() < 128 && tick_ms() < until) {
		fd_set rd;
		FD_ZERO(&rd);
		FD_SET(s, &rd);
		timeval tv { 0, 50000 };
		if (select(int(s) + 1, &rd, nullptr, nullptr, &tv) <= 0) continue;
		char c;
		if (recv(s, &c, 1, 0) != 1) return -1;
		if (c == '\n') {
			for (int end = 0; end < k_ends; end++) if (got == end_token(end)) return end;
			return -1;
		}
		got += c;
	}
	return -1;
}

// the other end of a line that joins two programs
int joined_to(int end)
{
	return end == k_line_game ? k_line_second : end == k_line_second ? k_line_game : end == k_speech_game ? k_speech_ear : k_speech_game;
}

// what listens to the player speaks in whole lines: its own to VPMU ("VPMU:...") are for the log, the others the game's.
// The start of one that is not whole yet stays in g_link.said
void from_ear(const char *data, size_t n)
{
	g_link.said.append(data, n);
	for (size_t end; (end = g_link.said.find('\n')) != std::string::npos; g_link.said.erase(0, end + 1)) {
		if (g_link.said.compare(0, 5, "VPMU:") == 0) {
			std::string line = g_link.said.substr(5, end - 5);
			while (!line.empty() && line.back() == '\r') line.pop_back();
			g_link.notes.push_back(line);
		} else g_link.line[k_speech_game].insert(g_link.line[k_speech_game].end(), g_link.said.begin(), g_link.said.begin() + ptrdiff_t(end + 1));
	}
	if (g_link.said.size() > k_line_keep) g_link.said.clear();
}

// what waits for an end of the line, as far as its socket takes it now (it does not block)
void line_send(int end)
{
	std::vector<uint8_t> &q = g_link.line[end];
	const SOCKET s = g_link.client[end];
	if (s != INVALID_SOCKET && !q.empty()) {
		const int n = int(send(s, reinterpret_cast<const char *>(q.data()), int(q.size()), SPOOKY_SEND_FLAGS));
		if (n > 0) q.erase(q.begin(), q.begin() + n);
	}
	if (q.size() > k_line_keep) q.clear();
}

void link_thread()
{
	std::vector<uint8_t> buf(4096);
	while (g_link.run) {
		fd_set rd;
		FD_ZERO(&rd);
		FD_SET(g_link.listener, &rd);
		SOCKET clients[k_ends];
		SOCKET top = g_link.listener;
		if (g_link.ear_listener != INVALID_SOCKET) {
			FD_SET(g_link.ear_listener, &rd);
			if (g_link.ear_listener > top) top = g_link.ear_listener;
		}
		{
			std::lock_guard<std::mutex> lk(g_link.mu);
			for (int end = 0; end < k_ends; end++) clients[end] = g_link.client[end];
		}
		for (SOCKET s : clients)
			if (s != INVALID_SOCKET) {
				FD_SET(s, &rd);
				if (s > top) top = s;
			}
		timeval tv { 0, 20000 };
		const int ready = select(int(top) + 1, &rd, nullptr, nullptr, &tv);
		pause_watch();
		line_send(k_line_game);
		line_send(k_line_second);
		line_send(k_speech_game);
		line_send(k_speech_ear);
		g_kit.take_sent(g_link.line[k_kit]);
		line_send(k_kit);
		if (ready <= 0) continue;
		for (const SOCKET door : { g_link.listener, g_link.ear_listener }) {
			if (door == INVALID_SOCKET || !FD_ISSET(door, &rd)) continue;
			SOCKET s = accept(door, nullptr, nullptr);
			if (s != INVALID_SOCKET) {
				const int end = check_token(s);
				if (end >= 0) {
					int nd = 1;
					setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&nd), sizeof nd);
#ifdef SO_NOSIGPIPE
					setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &nd, sizeof nd);
#endif
					if (end != k_board) {   // the line's sends must not hold up the board's bytes
#ifdef _WIN32
						u_long on = 1;
						ioctlsocket(s, FIONBIO, &on);
#else
						fcntl(s, F_SETFL, fcntl(s, F_GETFL) | O_NONBLOCK);
#endif
					}
					SOCKET old;
					{
						std::lock_guard<std::mutex> lk(g_link.mu);
						old = g_link.client[end];
						g_link.client[end] = s;
						if (end == k_board) {
							g_link.incoming.clear();
							g_link.fresh = true;
							g_link.connects++;
						}
					}
					if (old != INVALID_SOCKET) closesocket(old);
					if (end == k_kit) g_link.line[k_kit].clear();   // what it said to nobody
					if (end == k_kit) note(old != INVALID_SOCKET ? "the game opened its light kit again" : "the game opened its light kit");
					else if (end == k_line_game) note("the game opened its line to the second program");
					else if (end == k_line_second) note("the second program opened its line to the game");
					else if (end == k_speech_game) note("the game opened its line to what listens to the player");
					else if (end == k_speech_ear) note("what listens to the player is there");
					else note(old != INVALID_SOCKET ? "the game opened its board again (the old link is closed)" : "the game opened its board");
					clients[end] = INVALID_SOCKET; // read the new one on the next round
				} else {
					closesocket(s);
					std::lock_guard<std::mutex> lk(g_link.mu);
					g_link.refused++;
				}
			}
		}
		for (int end = 0; end < k_ends; end++) {
			const SOCKET client = clients[end];
			if (client == INVALID_SOCKET || !FD_ISSET(client, &rd)) continue;
			const int n = int(recv(client, reinterpret_cast<char *>(buf.data()), int(buf.size()), 0));
#ifdef _WIN32
			if (n < 0 && WSAGetLastError() == WSAEWOULDBLOCK) continue;
#else
			if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
#endif
			std::lock_guard<std::mutex> lk(g_link.mu);
			if (g_link.client[end] != client) continue;
			if (n > 0 && end == k_board) {
				g_link.incoming.insert(g_link.incoming.end(), buf.begin(), buf.begin() + n);
				g_link.bytes_in += unsigned(n);
			} else if (n > 0 && end == k_kit) {
				g_kit.receive(buf.data(), size_t(n));
			} else if (n > 0 && end == k_speech_ear) {
				from_ear(reinterpret_cast<const char *>(buf.data()), size_t(n));
				line_send(k_speech_game);
			} else if (n > 0) {
				const int to = joined_to(end);
				g_link.line[to].insert(g_link.line[to].end(), buf.begin(), buf.begin() + n);
				g_link.line_bytes[end] += unsigned(n);
				line_send(to);
			} else {
				static const char *const closed[k_ends] = { "the game closed its board", "the game closed its line to the second program",
					"the second program closed its line to the game", "the game closed its light kit",
					"the game closed its line to what listens to the player", "nothing listens to the player any more" };
				closesocket(client);
				g_link.client[end] = INVALID_SOCKET;
				g_link.notes.push_back(closed[end]);
			}
		}
	}
}

bool link_open(std::string &error)
{
#ifdef _WIN32
	WSADATA wsa;
	if (!g_proc.wsa) {
		if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) { error = "Winsock does not start"; return false; }
		g_proc.wsa = true;
	}
#endif
#ifdef _WIN32
	const vpmu_container::as_game as;   // a game that runs apart reaches only ports made as its own
#endif
	g_link.listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (g_link.listener == INVALID_SOCKET) { error = "no socket for the board's link"; return false; }
	sockaddr_in a {};
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	a.sin_port = 0;
	socklen_t len = sizeof a;
	if (bind(g_link.listener, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0
	 || listen(g_link.listener, 4) != 0
	 || getsockname(g_link.listener, reinterpret_cast<sockaddr *>(&a), &len) != 0) {
		error = "the board's link cannot listen on 127.0.0.1";
		closesocket(g_link.listener);
		g_link.listener = INVALID_SOCKET;
		return false;
	}
	g_link.port = ntohs(a.sin_port);
#ifdef _WIN32
	g_link.ear_port = g_link.port;
	if (vpmu_container::game().is_open() && !g_start.speech.empty()) {
		SetThreadToken(nullptr, nullptr);   // as this user: VPMU's own program comes to it
		const SOCKET l = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		a.sin_port = 0;
		if (l != INVALID_SOCKET && bind(l, reinterpret_cast<sockaddr *>(&a), sizeof a) == 0 && listen(l, 1) == 0
		 && getsockname(l, reinterpret_cast<sockaddr *>(&a), &len) == 0) {
			g_link.ear_listener = l;
			g_link.ear_port = ntohs(a.sin_port);
		} else if (l != INVALID_SOCKET) closesocket(l);
	}
#endif
	std::random_device rd;
	char token[40];
	snprintf(token, sizeof token, "%08x%08x%08x%08x", rd(), rd(), rd(), rd());
	g_link.token = token;
	for (uint64_t &n : g_link.line_bytes) n = 0;
	g_link.run = true;
	g_link.thread = std::thread(link_thread);
	return true;
}

void link_close()
{
	g_link.run = false;
	if (g_link.thread.joinable()) g_link.thread.join();
	g_kit.stop();
	std::lock_guard<std::mutex> lk(g_link.mu);
	for (int end = 0; end < k_ends; end++) {
		if (g_link.client[end] != INVALID_SOCKET) closesocket(g_link.client[end]);
		g_link.client[end] = INVALID_SOCKET;
		g_link.line[end].clear();
	}
	if (g_link.listener != INVALID_SOCKET) closesocket(g_link.listener);
	g_link.listener = INVALID_SOCKET;
	if (g_link.ear_listener != INVALID_SOCKET) closesocket(g_link.ear_listener);
	g_link.ear_listener = INVALID_SOCKET;
	g_link.incoming.clear();
	g_link.notes.clear();
	g_link.said.clear();
	g_link.ball = false;
}

// the game's own folders in /game/code, which are the state folder's: "config" of "code/config logs", ;-separated. The
// light kit's firmware is one of them, so that the game does not find it: the cabinet's game puts it on the board and
// then takes it for done (Evil Dead, Halloween), and VPMU's board has it from the start
std::string code_writes(const std::string &folders, const std::string &kit)
{
	const size_t eq = kit.find('=');
	std::string out = g_kit.running() && kit.compare(eq + 1, 5, "code/") == 0 ? kit.substr(eq + 6) : std::string();
	for (size_t at = 0; at < folders.size();) {
		size_t end = folders.find(' ', at);
		if (end == std::string::npos) end = folders.size();
		if (folders.compare(at, 5, "code/") == 0 && end > at + 5) out += (out.empty() ? "" : ";") + folders.substr(at + 5, end - at - 5);
		at = end + 1;
	}
	return out;
}

// one of the game's programs: the game itself, which process_start starts, then its second one (second_start)
struct program {
	int screen;                // its screen: 0 the game's LCD, 1 the second program's
	std::string folder, name;  // its folder below /game, and the program's name there: <name>_Data, <name>.x86_64
	std::string links;         // SPOOKY_HOST_LINKS: its serial devices
	std::string tag;           // before the names of its logs and temporary folder in vpmu/
	std::string args, shell;
	int width, height, fullscreen;
	std::string loaded;        // SPOOKY_HOST_LOADED: the game's line once loaded (the game's own program only)
};

std::string link_of(const std::string &device, int end)
{
	return device.empty() ? std::string() : device + "=tcp:127.0.0.1:" + std::to_string(g_link.port) +
		((end == k_board && g_unpaced) || end == k_kit || end == k_speech_game ? "" : "@11520") +
		"#" + end_token(end);
}

program main_program(const start_copy &info)
{
	std::string links = link_of(info.device, k_board);
	const size_t eq = info.second_line.find('=');
	if (!info.second.empty() && eq != std::string::npos) links += ";" + link_of(info.second_line.substr(0, eq), k_line_game);
	if (g_kit.running()) links += ";" + link_of(info.kit.substr(0, info.kit.find('=')), k_kit);
#ifdef _WIN32
	if (!info.speech.empty()) links += ";" + link_of("tcp:" + info.speech.substr(0, info.speech.find('=')), k_speech_game);
#endif
	return { 0, info.player.empty() ? "code/uptest" : info.player, "main", links, "", info.unity_args, info.shell,
		info.width > 0 ? info.width : 1280, info.height > 0 ? info.height : 720, info.fullscreen, info.loaded };
}

program second_program(const start_copy &info)
{
	const size_t eq = info.second_line.find('='), slash = info.second.find_last_of('/');
	const std::string name = slash == std::string::npos ? info.second : info.second.substr(slash + 1);
	return { 1, slash == std::string::npos ? std::string() : info.second.substr(0, slash), name,
		eq == std::string::npos ? std::string() : link_of(info.second_line.substr(eq + 1), k_line_second), name + "-", "", "",
		info.second_width > 0 ? info.second_width : 960, info.second_height > 0 ? info.second_height : 540, 0 };
}

// the files the game needs in its state folder (root) before its first boot, from the set (spooky_public.h's seed), and the
// settings file it starts with (first)
bool seed_state(const start_copy &info, const std::string &root, std::string &error)
{
#ifdef _WIN32
	const char sep = '\\';
#else
	const char sep = '/';
#endif
	for (size_t at = 0; at < info.seed.size();) {
		size_t end = info.seed.find(' ', at);
		if (end == std::string::npos) end = info.seed.size();
		const std::string pair = info.seed.substr(at, end - at);
		at = end + 1;
		const size_t eq = pair.find('=');
		if (pair.empty()) continue;
		if (eq == std::string::npos || eq == 0 || eq + 1 == pair.size()) { error = "the driver's seed is not target=source: " + pair; return false; }
		std::string target = root + sep + pair.substr(0, eq);
		for (char &c : target) if (c == '/') c = sep;
		bool made = false;
		if (!spooky_unpack::seed_file(info.one_file ? info.zip : info.set, info.one_file, pair.substr(eq + 1), target, made, error)) return false;
		if (made) logf("the game's %s made from the set's %s, as the cabinet has it before its first boot", pair.substr(0, eq).c_str(), pair.substr(eq + 1).c_str());
	}
	const size_t eq = info.first.find('=');
	if (eq != std::string::npos && eq) {
		std::string target = root + sep + info.first.substr(0, eq);
		for (char &c : target) if (c == '/') c = sep;
		bool made = false;
		std::string why;   // the game plays without it: that part is off, as the game's own settings start
		if (!spooky_unpack::seed_text(info.first.substr(eq + 1), target, made, why)) logf("%s", why.c_str());
		if (made) logf("the game starts with a %s of VPMU's: what it names is on, all else as the game has it", info.first.substr(0, eq).c_str());
	}
	return true;
}

// the light kit's board, powered with its firmware out of the set. Without it the game plays as one that has no kit
void kit_start(const start_copy &info)
{
	const size_t eq = info.kit.find('=');
	if (eq == std::string::npos) return;
	std::string hex, why;
	if (eq + 1 == info.kit.size()) {   // no firmware in the set
		if (g_kit.start_commands(info.kit_chains, why)) logf("the light kit: %d lights, by the game's commands (its firmware is not in the set)", g_kit.leds());
		else logf("the game plays without its light kit: %s", why.c_str());
		return;
	}
	if (spooky_unpack::read_file(info.one_file ? info.zip : info.set, info.one_file, info.kit.substr(eq + 1), hex, why) &&
		g_kit.start(hex, info.kit_chains, why)) {
		logf("the light kit: %d LEDs, on its own firmware (the set's %s)", g_kit.leds(), info.kit.substr(eq + 1).c_str());
		return;
	}
	logf("the game plays without its light kit: %s", why.c_str());
}

// the block for a program's frames, with room for its window or 1080p, whichever is bigger; its name, empty when none
std::string make_block(const program &p)
{
	static unsigned made = 0;
#ifdef _WIN32
	const std::string self = std::to_string(GetCurrentProcessId());
#else
	const std::string self = shm_leftovers::mine();
#endif
	const std::string name = "spooky_frames_" + self + "_" + std::to_string(++made);
	screen_state &s = g_screens[p.screen];
	s.seen = 0;
	s.taken = 0;
#ifdef _WIN32
	void *const access = vpmu_container::game().objects();
#else
	void *const access = nullptr;
#endif
	if (s.block.create(name, uint32_t(std::max(p.width, 1920)) * uint32_t(std::max(p.height, 1080)) * 4, access)) return name;
	logf("no block for the frames of %s: its screen stays black", p.name.c_str());
	return std::string();
}

// --- the set read ahead
// A game reads most of its files as it starts, gigabytes of them in small pieces here and there: from a hard disk that
// takes minutes, unless the system's file cache has them already. So a thread reads them beside it, in big pieces and in
// order, which a disk does at its full speed, and the game finds them in the cache: first what the game loads as it
// starts, then its second program's files, then .resource, Unity's sound and video (Scooby-Doo takes sounds from it right
// after, so it is read at full speed too). As much as the memory has room for beside the game
struct ahead_piece {
	std::filesystem::path file;
	uint64_t at, size;
	int turn;
};
struct read_ahead_state {
	std::thread thread;
	std::atomic<bool> stop { false };
} g_ahead;
constexpr uint64_t k_ahead_room = uint64_t(2) << 30;    // the memory left to the game and the rest
constexpr uint64_t k_ahead_least = uint64_t(256) << 20; // a smaller set starts fast enough without

uint64_t memory_available()
{
#ifdef _WIN32
	MEMORYSTATUSEX m {};
	m.dwLength = sizeof m;
	return GlobalMemoryStatusEx(&m) ? m.ullAvailPhys : 0;
#else
	uint64_t kb = 0;
	if (FILE *f = fopen("/proc/meminfo", "r")) {
		char line[128];
		while (fgets(line, sizeof line, f)) if (sscanf(line, "MemAvailable: %" SCNu64, &kb) == 1) break;
		fclose(f);
	}
	return kb * 1024;
#endif
}

void read_ahead_stop()
{
	g_ahead.stop = true;
	if (g_ahead.thread.joinable()) g_ahead.thread.join();
	g_ahead.stop = false;
}

// name: the file's path below the set
int ahead_turn(const std::string &name)
{
	const auto ends = [&name](const char *e) { const size_t n = strlen(e); return name.size() >= n && !name.compare(name.size() - n, n, e); };
	if (ends(".resource")) return 2;
	const size_t slash = g_start.second.find_last_of('/');
	return slash != std::string::npos && !name.compare(0, 5 + slash + 1, "game/" + g_start.second.substr(0, slash + 1)) ? 1 : 0;
}

void read_ahead(std::vector<ahead_piece> pieces)
{
	read_ahead_stop();
	uint64_t total = 0;
	for (const ahead_piece &p : pieces) total += p.size;
	const uint64_t memory = memory_available();
	if (total < k_ahead_least || memory < k_ahead_room + k_ahead_least) return;
	std::stable_sort(pieces.begin(), pieces.end(), [](const ahead_piece &a, const ahead_piece &b) { return a.turn < b.turn; });
	g_ahead.thread = std::thread([pieces, total, room = memory - k_ahead_room] {
		const uint64_t t0 = tick_ms();
		std::vector<char> part(8 << 20);
		std::filesystem::path open;
		FILE *f = nullptr;
		uint64_t read = 0;
		for (const ahead_piece &p : pieces) {
			if (g_ahead.stop || read >= room) break;
			if (!f || p.file != open) {
				if (f) fclose(f);
				open = p.file;
#ifdef _WIN32
				f = _wfsopen(open.c_str(), L"rb", _SH_DENYNO);
#else
				f = fopen(open.c_str(), "rb");
#endif
				if (!f) continue;
				setvbuf(f, nullptr, _IONBF, 0);
			}
#ifdef _WIN32
			if (_fseeki64(f, int64_t(p.at), SEEK_SET) != 0) continue;
#else
			if (fseeko(f, off_t(p.at), SEEK_SET) != 0) continue;
#endif
			for (uint64_t left = p.size; left && read < room && !g_ahead.stop;) {
				const size_t n = fread(part.data(), 1, size_t(std::min<uint64_t>(left, part.size())), f);
				if (!n) break;
				left -= n;
				read += n;
			}
		}
		if (f) fclose(f);
		char line[128];
		snprintf(line, sizeof line, "read ahead: %.2f of the set's %.2f GB in %.1f s", read / 1e9, total / 1e9, (tick_ms() - t0) / 1e3);
		if (!g_ahead.stop) note(line);
	});
}

#ifdef _WIN32

// the folder of this library, where spooky_host.exe is
std::wstring library_folder()
{
	HMODULE self = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		reinterpret_cast<LPCWSTR>(&library_folder), &self);
	wchar_t path[MAX_PATH * 2];
	const DWORD n = GetModuleFileNameW(self, path, MAX_PATH * 2);
	std::wstring p(path, n);
	const size_t k = p.find_last_of(L"\\/");
	return k == std::wstring::npos ? std::wstring() : p.substr(0, k);
}

bool is_dir(const std::wstring &p)
{
	const DWORD a = GetFileAttributesW(p.c_str());
	return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool is_file(const std::wstring &p)
{
	const DWORD a = GetFileAttributesW(p.c_str());
	return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

// this process's environment with ours set over it, as CreateProcessW takes it
std::vector<wchar_t> environment(const std::vector<std::pair<std::wstring, std::wstring>> &set)
{
	std::vector<wchar_t> block;
	wchar_t *env = GetEnvironmentStringsW();
	for (const wchar_t *e = env; e && *e; e += wcslen(e) + 1) {
		const wchar_t *eq = wcschr(e + 1, L'='); // a name may start with '=' (=C:=C:\...)
		bool replaced = false;
		if (eq)
			for (const auto &kv : set)
				if (size_t(eq - e) == kv.first.size() && _wcsnicmp(e, kv.first.c_str(), kv.first.size()) == 0) replaced = true;
		if (!replaced) block.insert(block.end(), e, e + wcslen(e) + 1);
	}
	if (env) FreeEnvironmentStringsW(env);
	for (const auto &kv : set) {
		const std::wstring line = kv.first + L"=" + kv.second;
		block.insert(block.end(), line.c_str(), line.c_str() + line.size() + 1);
	}
	block.push_back(L'\0');
	return block;
}

// a folder and the ones above it that are not there yet
bool make_dirs(const std::wstring &folder)
{
	if (folder.empty() || is_dir(folder)) return true;
	const size_t k = folder.find_last_of(L"\\/");
	if (k != std::wstring::npos && k > 2 && !make_dirs(folder.substr(0, k))) return false;
	return CreateDirectoryW(folder.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
}

BOOL CALLBACK close_windows(HWND w, LPARAM pid)
{
	DWORD owner = 0;
	GetWindowThreadProcessId(w, &owner);
	if (owner == DWORD(pid) && IsWindowVisible(w)) PostMessageW(w, WM_CLOSE, 0, 0);
	return TRUE;
}

// Unity's player for Windows of the game's Unity version, kept once beside VPMU in unity\<version>\ (Windows loads a
// player only from a folder of its own): the ROM builder puts it there. A zip that holds one (player/windows/, an
// earlier builder's) puts it there too, or the files of it that are not there yet
bool unity_player(const start_copy &info, std::wstring &player, std::string &error)
{
	std::string at, note;
	const bool ok = spooky_unpack::unity_player(narrow(library_folder()), info.unity, info.zip, at, note, error);
	if (!note.empty()) logf("%s", note.c_str());
	player = widen(at);
	return ok;
}

// where a set's programs find what they need
struct places {
	std::wstring set, root, work, host, player;
	bool one_file, apart;
	std::string code_writes;
} g_places;

// the ring for what a program plays (its screen's number); its name, empty when none: it plays on this computer's sound out
std::string make_sound(int screen)
{
	const std::string name = g_sounds[screen].make("spooky_sound");
	if (name.empty()) logf("no block for the game's sound (error %lu): it plays on this computer's sound out", GetLastError());
	return name;
}

// one program started under the host, in the job; its process in pi. False with why it did not start in error
bool launch(const program &p, const places &at, PROCESS_INFORMATION &pi, std::string &error)
{
	std::wstring game = at.set + L"\\game\\" + widen(p.folder);
	for (wchar_t &c : game) if (c == L'/') c = L'\\';
	const std::wstring tag = at.work + L"\\" + widen(p.tag);
	if (!make_dirs(tag + L"temp")) { error = "the game's state folder cannot be made: " + narrow(tag + L"temp"); return false; }
	std::vector<wchar_t> env = environment({
		{ L"SPOOKY_HOST_GAME", game },
		{ L"SPOOKY_HOST_NAME", widen(p.name) },
		{ L"SPOOKY_HOST_PLAYER", at.player },
		{ L"SPOOKY_HOST_CODE", at.apart ? at.set + L"\\game\\code" : std::wstring() },
		{ L"SPOOKY_HOST_CODE_WRITES", widen(at.code_writes) },
		{ L"SPOOKY_HOST_SHELL", widen(p.shell) },
		{ L"SPOOKY_HOST_GAME_ROOT", at.root },
		{ L"SPOOKY_HOST_LINKS", widen(p.links) },
		{ L"SPOOKY_HOST_LOG", tag + L"host.log" },
		{ L"SPOOKY_HOST_OS", L"linux" },
		{ L"SPOOKY_HOST_FRAMES", widen(make_block(p)) },
		{ L"SPOOKY_HOST_SOUND", widen(make_sound(p.screen)) },
		{ L"SPOOKY_HOST_ZIP", at.one_file ? at.set : std::wstring() },
		{ L"SPOOKY_HOST_ZIP_WRITES", at.one_file ? at.work + L"\\zip" : std::wstring() },
		{ L"SPOOKY_HOST_LOADED", widen(p.loaded) },
		{ L"TEMP", tag + L"temp" },
		{ L"TMP", tag + L"temp" },
	});
	// Unity's own command line: the Linux player's shaders are OpenGL's, so the GL core renderer
	wchar_t args[1024];
	swprintf(args, 1024, L"\"%ls\" -force-glcore -screen-fullscreen %d -screen-width %d -screen-height %d -logFile \"%lsplayer.log\" %hs",
		at.host.c_str(), p.fullscreen ? 1 : 0, p.width, p.height, tag.c_str(), p.args.c_str());
	std::wstring cmd(args);
	STARTUPINFOW si {};
	si.cb = sizeof si;
	vpmu_container::game().keep_local(env, at.work + L"\\local");
	if (!vpmu_container::game().start(at.host.c_str(), &cmd[0], CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED,
			env.data(), at.one_file ? at.work.c_str() : game.c_str(), si, {}, &pi)) {
		char e[64];
		snprintf(e, sizeof e, "the game does not start (error %lu)", GetLastError());
		error = e;
		return false;
	}
	if (g_proc.job && !AssignProcessToJobObject(g_proc.job, pi.hProcess))
		logf("the game's process is in no job of ours (error %lu): it is stopped by hand", GetLastError());
	ResumeThread(pi.hThread);
	CloseHandle(pi.hThread);
	logf("%s runs: process %lu, %s", p.screen ? "the game's second program" : "the game", pi.dwProcessId, narrow(cmd).c_str());
	return true;
}

bool process_start(const start_copy &info, std::string &error)
{
	// a set run from its zip: the host reads paths into the zip as it reads a folder's (spooky_host.cpp)
	const bool one_file = info.one_file;
	const std::wstring set = widen(one_file ? info.zip : info.set);
	const std::string player_dir = info.player.empty() ? "code/uptest" : info.player;
	std::wstring game = set + L"\\game\\" + widen(player_dir);
	for (wchar_t &c : game) if (c == L'/') c = L'\\';
	const std::wstring host = library_folder() + L"\\spooky_host.exe";
	if (!is_file(host)) { error = "spooky_host.exe is not beside the library"; return false; }
	std::wstring player;
	if (one_file) {
		if (!spooky_unpack::zip_has(info.zip, "game/" + player_dir + "/main_Data/")) { error = "the set's zip has no game in game/" + player_dir + " (main_Data)"; return false; }
		if (info.state.empty()) { error = "the game has no folder for what it writes (PinMAME's NVRAM folder)"; return false; }
		if (!unity_player(info, player, error)) return false;
	}
	else {
		// Unity's Windows player: the set's player\windows\ (an earlier builder's), else one copied into the game's
		// folder, else the one beside VPMU
		player = set + L"\\player\\windows";
		if (!is_file(player + L"\\UnityPlayer.dll")) player = game;
		if (!is_dir(game + L"\\main_Data")) { error = "the set has no game in " + narrow(game) + " (main_Data)"; return false; }
		if (!is_file(player + L"\\UnityPlayer.dll") && !unity_player(info, player, error)) return false;
	}
	// what the game writes - its /game but code/ - goes in the state folder; without one, in the set's game\ (as
	// the cabinet has it). The host's and Unity's logs and Unity's TEMP go in vpmu\ there; with the set run from its
	// zip, what the game writes into the zip's own tree goes in vpmu\zip\ there
	const bool apart = !info.state.empty();
	const std::wstring root = apart ? widen(info.state) : set + L"\\game";
	const std::wstring work = root + L"\\vpmu";
	if (!make_dirs(work)) { error = "the game's state folder cannot be made: " + narrow(root); return false; }
	// the cabinet's folders the game writes in, as the cabinet has them before its first boot
	for (size_t at = 0; at < info.folders.size();) {
		size_t end = info.folders.find(' ', at);
		if (end == std::string::npos) end = info.folders.size();
		if (end > at) make_dirs(root + L"\\" + widen(info.folders.substr(at, end - at)));
		at = end + 1;
	}
	if (!seed_state(info, narrow(root), error)) return false;
	kit_start(info);

	g_proc.job = CreateJobObjectW(nullptr, nullptr);
	if (g_proc.job) {
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION li {};
		li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		SetInformationJobObject(g_proc.job, JobObjectExtendedLimitInformation, &li, sizeof li);
		vpmu_container::game().limit(g_proc.job);
	}
	g_places = { set, root, work, host, player, one_file, apart, apart ? code_writes(info.folders, info.kit) : std::string() };
	PROCESS_INFORMATION pi {};
	if (!launch(main_program(info), g_places, pi, error)) {
		if (g_proc.job) CloseHandle(g_proc.job);
		g_proc.job = nullptr;
		return false;
	}
	{
		std::lock_guard<std::mutex> lk(g_pause.mu);
		g_proc.process = pi.hProcess;
		g_pause.suspended = false;
		g_pause.watch = true;
	}
	g_proc.pid = pi.dwProcessId;
	std::vector<spooky_unpack::place> places;
	if (one_file && spooky_unpack::zip_places(info.zip, places)) {
		std::vector<ahead_piece> pieces;
		for (const spooky_unpack::place &p : places) pieces.push_back({ std::filesystem::path(set), p.at, p.size, ahead_turn(p.name) });
		read_ahead(std::move(pieces));
	}
	return true;
}

// --- a game on Godot (Looney Tunes)
// The set's zip is the game's pack: its program as Spooky ships it (game/code/main.x86_64, the engine for Linux with
// the game's pack at its end), stored, then a copy of the pack's directory whose places count from the zip's start,
// which the zip's last 12 bytes point Godot at (the ROM builder writes both). The official Godot of the game's version
// runs it, kept once beside VPMU (godot\<version>\, as FAST's games have theirs), started in a folder of ours (vpmu\game\
// in the state folder) whose extension list names vpmu_fast_gd.dll: its SerialPort class is how the game opens its
// board, the port it opens (COM3) the Warden's link, paced and with its token as the Unity host's (VPMU_GD_PORTS). Its
// window, out of sight, is kept the size of the game's LCD; the extension puts each of its pictures in the LCD's block.
// What it writes (user://) goes below the state folder, as APPDATA.

// a file that says text; one that says it already is left as it is (the engine may have it open)
bool write_text(const std::wstring &path, const std::string &text)
{
	HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (f != INVALID_HANDLE_VALUE) {
		std::string had(text.size() + 1, '\0');
		DWORD got = 0;
		const BOOL ok = ReadFile(f, &had[0], DWORD(had.size()), &got, nullptr);
		CloseHandle(f);
		if (ok && got == text.size() && had.compare(0, got, text) == 0) return true;
	}
	f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (f == INVALID_HANDLE_VALUE) return false;
	DWORD put = 0;
	const BOOL ok = WriteFile(f, text.data(), DWORD(text.size()), &put, nullptr);
	CloseHandle(f);
	return ok && put == text.size();
}

// the official engine of the version: its release build (what a shipped game runs on), else its editor (which runs a
// game's pack the same)
std::wstring godot_engine(const std::string &version)
{
	const std::wstring dir = library_folder() + L"\\godot\\" + widen(version) + L"\\";
	for (const std::wstring &name : { std::wstring(L"windows_release_x86_64.exe"), L"Godot_v" + widen(version) + L"-stable_win64.exe" })
		if (is_file(dir + name)) return dir + name;
	return std::wstring();
}

bool godot_start(const start_copy &info, std::string &error)
{
	if (info.state.empty()) { error = "the game has no folder for what it writes (PinMAME's NVRAM folder)"; return false; }
	const std::wstring engine = godot_engine(info.godot);
	if (engine.empty()) { error = "Godot " + info.godot + " is not beside VPMU (godot\\" + info.godot + "\\): in the VPMU app, Games, its Install puts it there"; return false; }
	const std::wstring extension = library_folder() + L"\\vpmu_fast_gd.dll";
	if (!is_file(extension)) { error = "vpmu_fast_gd.dll is not beside the library"; return false; }
	const std::wstring zip = widen(info.zip);
	// Godot reads an override.cfg beside the pack it opens and beside itself over the game's own settings
	for (const std::wstring &dir : { zip.substr(0, zip.find_last_of(L"\\/") + 1), engine.substr(0, engine.find_last_of(L"\\/") + 1) })
		if (is_file(dir + L"override.cfg")) logf("note: %s holds override.cfg, which Godot reads over the game's own settings", narrow(dir).c_str());

	const std::wstring root = widen(info.state), work = root + L"\\vpmu", game = work + L"\\game";
	if (!make_dirs(game + L"\\.godot") || !make_dirs(work + L"\\temp") || !make_dirs(work + L"\\local")) {
		error = "the game's state folder cannot be made: " + info.state;
		return false;
	}
	// the extension's library by its whole path: with a main pack Godot 4.1 has no resource folder, so res:// files not
	// in the pack are found from the folder it runs in, but res://vpmu_fast_gd.dll would be loaded by its bare name, which
	// Windows looks for beside the engine, not there
	std::string library = narrow(game) + "/vpmu_fast_gd.dll";
	std::replace(library.begin(), library.end(), '\\', '/');
	const bool listed = write_text(game + L"\\.godot\\extension_list.cfg", "res://vpmu_fast.gdextension\n")
		&& write_text(game + L"\\vpmu_fast.gdextension",
			"[configuration]\n\nentry_symbol = \"vpmu_fast_gd_init\"\ncompatibility_minimum = \"4.1\"\n\n"
			"[libraries]\n\nwindows.x86_64 = \"" + library + "\"\n");
	if (!listed) { error = "the game's folder cannot be written: " + narrow(game); return false; }
	if (!CopyFileW(extension.c_str(), (game + L"\\vpmu_fast_gd.dll").c_str(), FALSE)) {
		if (!is_file(game + L"\\vpmu_fast_gd.dll")) { error = "vpmu_fast_gd.dll cannot be copied into " + narrow(game); return false; }
		logf("vpmu_fast_gd.dll in the game's folder is in use: the one there is used");
	}

	kit_start(info);
	const program p = main_program(info);
	const std::string block = make_block(p);
	const std::wstring size = std::to_wstring(p.width) + L"x" + std::to_wstring(p.height);
	std::vector<wchar_t> env = environment({
		{ L"VPMU_GD_PORTS", widen(p.links) },
		{ L"VPMU_GD_SIZE", size },
		{ L"VPMU_FAST_GD_LOG", work + L"\\gd.log" },
		{ L"VPMU_FAST_FRAMES", widen(block) },
		{ L"VPMU_FAST_SOUND", widen(make_sound(0)) },
		// PinMAME shows 60 frames a second: no more pictures than that
		{ L"VPMU_FAST_FRAMES_HZ", L"60" },
		{ L"VPMU_FAST_PARK", L"1" },
		{ L"APPDATA", root },
		{ L"LOCALAPPDATA", work + L"\\local" },
		{ L"TEMP", work + L"\\temp" },
		{ L"TMP", work + L"\\temp" },
	});
	DeleteFileW((work + L"\\gd.log").c_str());

	SECURITY_ATTRIBUTES sa { sizeof sa, nullptr, TRUE };
	HANDLE out = CreateFileW((work + L"\\godot.log").c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	g_proc.job = CreateJobObjectW(nullptr, nullptr);
	if (g_proc.job) {
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION li {};
		li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		SetInformationJobObject(g_proc.job, JobObjectExtendedLimitInformation, &li, sizeof li);
		vpmu_container::game().limit(g_proc.job);
	}
	std::wstring cmd = L"\"" + engine + L"\" --path \"" + game + L"\" --main-pack \"" + zip + L"\"";
	STARTUPINFOW si {};
	si.cb = sizeof si;
	if (out != INVALID_HANDLE_VALUE) {
		si.dwFlags = STARTF_USESTDHANDLES;
		si.hStdInput = nullptr;
		si.hStdOutput = si.hStdError = out;
	}
	PROCESS_INFORMATION pi {};
	const BOOL started = vpmu_container::game().start(engine.c_str(), &cmd[0], CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED | CREATE_NO_WINDOW,
		env.data(), game.c_str(), si, out != INVALID_HANDLE_VALUE ? std::vector<HANDLE> { out } : std::vector<HANDLE>(), &pi, true);
	if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
	if (!started) {
		char e[64];
		snprintf(e, sizeof e, "the game does not start (error %lu)", GetLastError());
		error = e;
		if (g_proc.job) CloseHandle(g_proc.job);
		g_proc.job = nullptr;
		g_screens[0].block.close();
		return false;
	}
	if (g_proc.job && !AssignProcessToJobObject(g_proc.job, pi.hProcess))
		logf("the game's process is in no job of ours (error %lu): it is stopped by hand", GetLastError());
	ResumeThread(pi.hThread);
	CloseHandle(pi.hThread);
	{
		std::lock_guard<std::mutex> lk(g_pause.mu);
		g_proc.process = pi.hProcess;
		g_pause.suspended = false;
		g_pause.watch = true;
	}
	g_proc.pid = pi.dwProcessId;
	logf("the game runs on Godot %s: process %lu, %s", info.godot.c_str(), pi.dwProcessId, narrow(cmd).c_str());
	// its pack read ahead, as a Unity set's zip is
	std::vector<spooky_unpack::place> places;
	if (spooky_unpack::zip_places(info.zip, places)) {
		std::vector<ahead_piece> pieces;
		for (const spooky_unpack::place &pl : places) pieces.push_back({ std::filesystem::path(zip), pl.at, pl.size, ahead_turn(pl.name) });
		read_ahead(std::move(pieces));
	}
	return true;
}

// the game's second program, once the game wants it
bool second_start(const start_copy &info, std::string &error)
{
	PROCESS_INFORMATION pi {};
	if (!launch(second_program(info), g_places, pi, error)) return false;
	std::lock_guard<std::mutex> lk(g_pause.mu);
	g_proc.second = pi.hProcess;
	g_proc.second_pid = pi.dwProcessId;
	return true;
}

// what listens to the player for the game (host/spooky_listen.h), once the game wants it: the host once more, in the job
bool ear_start(const start_copy &info, std::string &error)
{
	const size_t file = info.speech.find('=') + 1, more = std::min(info.speech.find('=', file), info.speech.size());
	std::wstring phrases = g_places.root + L"\\" + widen(info.speech.substr(file, more - file));
	for (wchar_t &c : phrases) if (c == L'/') c = L'\\';
	std::vector<wchar_t> env = environment({
		{ L"SPOOKY_HOST_LISTEN", widen(std::to_string(g_link.ear_port) + "#" + end_token(k_speech_ear)) },
		{ L"SPOOKY_HOST_PHRASES", phrases },
		{ L"SPOOKY_HOST_PHRASES_MORE", widen(more < info.speech.size() ? info.speech.substr(more + 1) : std::string()) },
		{ L"SPOOKY_HOST_LOG", g_places.work + L"\\listen.log" },
	});
	std::wstring cmd = L"\"" + g_places.host + L"\" --listen";
	STARTUPINFOW si {};
	si.cb = sizeof si;
	PROCESS_INFORMATION pi {};
	if (!CreateProcessW(g_places.host.c_str(), &cmd[0], nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED,
			env.data(), g_places.work.c_str(), &si, &pi)) {
		error = "error " + std::to_string(GetLastError());
		return false;
	}
	// it must not outlive the game with the microphone open: without the job it does not run
	if (!g_proc.job || !AssignProcessToJobObject(g_proc.job, pi.hProcess)) {
		error = "it cannot be stopped with the game (error " + std::to_string(GetLastError()) + ")";
		TerminateProcess(pi.hProcess, 1);
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
		return false;
	}
	{
		std::lock_guard<std::mutex> lk(g_pause.mu);
		g_proc.ear = pi.hProcess;
	}
	ResumeThread(pi.hThread);
	CloseHandle(pi.hThread);
	logf("this computer's microphone listens for the game when it asks: process %lu", pi.dwProcessId);
	return true;
}

void process_stop()
{
	// a paused game is let go first, so it can close
	if (game_suspend(false)) logf("the game resumed to stop");
	{
		std::lock_guard<std::mutex> lk(g_pause.mu);
		g_pause.watch = false;
		if (g_proc.ear) {   // the microphone first
			TerminateProcess(g_proc.ear, 0);
			CloseHandle(g_proc.ear);
			g_proc.ear = nullptr;
		}
	}
	g_pause.last_pump = 0;
	if (g_proc.process) {
		// asked first, as the cabinet's power button would; then the job ends whatever is left
		if (WaitForSingleObject(g_proc.process, 0) == WAIT_TIMEOUT) {
			EnumWindows(close_windows, LPARAM(g_proc.pid));
			if (g_proc.second) EnumWindows(close_windows, LPARAM(g_proc.second_pid));
			if (WaitForSingleObject(g_proc.process, 3000) == WAIT_TIMEOUT) logf("the game did not close: stopped");
		}
		if (g_proc.job) TerminateJobObject(g_proc.job, 1);
		else {
			TerminateProcess(g_proc.process, 1);
			if (g_proc.second) TerminateProcess(g_proc.second, 1);
		}
		WaitForSingleObject(g_proc.process, 2000);
		if (g_proc.second) WaitForSingleObject(g_proc.second, 2000);
		std::lock_guard<std::mutex> lk(g_pause.mu);
		CloseHandle(g_proc.process);
		if (g_proc.second) CloseHandle(g_proc.second);
		g_proc.process = g_proc.second = nullptr;
	}
	if (g_proc.job) CloseHandle(g_proc.job);
	g_proc.process = g_proc.second = g_proc.job = nullptr;
	g_proc.pid = g_proc.second_pid = 0;
	for (screen_state &s : g_screens) s.block.close();
	for (vpmu_proc_sound::input &s : g_sounds) {
		const std::string how = s.close();
		if (!how.empty()) logf("%s", how.c_str());
	}
}

// the game's process: 1 while it runs, else 0 and how it ended
int process_alive(std::string &reason)
{
	if (!g_proc.process) { reason = "not started"; return 0; }
	if (WaitForSingleObject(g_proc.process, 0) == WAIT_TIMEOUT) return 1;
	DWORD code = 0;
	GetExitCodeProcess(g_proc.process, &code);
	char r[80];
	snprintf(r, sizeof r, "the game's process ended (exit code %lu)", code);
	reason = r;
	return 0;
}

#else

// the folder of this library, where libspooky_host.so is
std::string library_folder()
{
	Dl_info di {};
	if (!dladdr(reinterpret_cast<void *>(&tick_ms), &di) || !di.dli_fname) return std::string();
	const std::string p = di.dli_fname;
	const size_t k = p.find_last_of('/');
	return k == std::string::npos ? std::string(".") : p.substr(0, k);
}

bool is_dir(const std::string &p)
{
	struct stat st;
	return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool is_file(const std::string &p)
{
	struct stat st;
	return stat(p.c_str(), &st) == 0 && !S_ISDIR(st.st_mode);
}

// a folder and the ones above it that are not there yet
bool make_dirs(const std::string &folder)
{
	if (folder.empty() || is_dir(folder)) return true;
	const size_t k = folder.find_last_of('/');
	if (k != std::string::npos && k > 0 && !make_dirs(folder.substr(0, k))) return false;
	return mkdir(folder.c_str(), 0755) == 0 || errno == EEXIST;
}

// this process's environment with ours set over it ("NAME=value" lines); an empty value removes the name
std::vector<std::string> environment(const std::vector<std::pair<std::string, std::string>> &set)
{
	std::vector<std::string> out;
	for (char **e = environ; e && *e; e++) {
		const char *eq = strchr(*e, '=');
		bool replaced = false;
		if (eq)
			for (const auto &kv : set)
				if (size_t(eq - *e) == kv.first.size() && strncmp(*e, kv.first.c_str(), kv.first.size()) == 0) replaced = true;
		if (!replaced) out.push_back(*e);
	}
	for (const auto &kv : set)
		if (!kv.second.empty()) out.push_back(kv.first + "=" + kv.second);
	program_env::drop_static_tls(out);
	return out;
}

// Unity's extra arguments, split at spaces ("..." keeps one with spaces together)
std::vector<std::string> split_args(const std::string &s)
{
	std::vector<std::string> out;
	std::string cur;
	bool quoted = false, any = false;
	for (char c : s) {
		if (c == '"') { quoted = !quoted; any = true; continue; }
		if (c == ' ' && !quoted) { if (any) out.push_back(cur); cur.clear(); any = false; continue; }
		cur += c;
		any = true;
	}
	if (any) out.push_back(cur);
	return out;
}

#ifndef __APPLE__
// where a set's programs find what they need
struct places {
	std::string set, root, work, shim, code_writes;
	bool apart;
	int life = -1;       // the lifeline's end the programs hold
	pid_t group = 0;     // the game's process group; 0: this program starts it
} g_places;

// --- The sandbox: the game runs inside bubblewrap (bwrap), not raw (spooky_sandbox.h, shared with the P-ROC games).
// Of the user's files it sees the set (read-only), the state folder (read-write) and the shim. Without bwrap the game
// does not start, and the table's display says to install bubblewrap; when bwrap itself fails (no user namespaces,
// say), its error line is the reason shown (bwrap's and the game's error output go in the state folder's
// vpmu/errors.log). SPOOKY_SANDBOX=0 runs the game raw.

// sandboxed, the file the game's error output goes in, bwrap's first; "" when the game runs raw
std::string g_errors_log;

// where the game draws (godot_screen_mode.h). It is started again when it came to nothing without a window, in one
godot_screen::choice g_game_screen;

// one program started on its own Linux player with the host's library in it; its process, 0 with why in error
pid_t launch(const program &p, const places &at, std::string &error)
{
	const std::string game = at.set + "/game/" + p.folder, exe = game + "/" + p.name + ".x86_64", tag = at.work + "/" + p.tag;
	if (!is_dir(game + "/" + p.name + "_Data")) { error = "the set has no game in " + game + " (" + p.name + "_Data)"; return 0; }
	if (!is_file(exe)) { error = "the set has no Linux player for the game (" + exe + ")"; return 0; }
	if (access(exe.c_str(), X_OK) != 0) { error = "the game's player is not executable: " + exe; return 0; }
	if (!make_dirs(tag + "temp")) { error = "the game's state folder cannot be made: " + tag + "temp"; return 0; }
	const char *pre = getenv("LD_PRELOAD");
	const std::string preload = at.shim + (pre && *pre ? std::string(":") + pre : std::string());
	// sandboxed: the shim must not load into bwrap itself (its exec hook would stop bwrap starting the game), so
	// bwrap's environment has no LD_PRELOAD and bwrap sets it for the game (--setenv)
	const bool sandboxed = spooky_sandbox::wanted();
	std::string bwrap;
	if (sandboxed) {
		bwrap = spooky_sandbox::find_on_path("bwrap");
		// on the table's display for half a minute ("Spooky: " and this): what to do first
		if (bwrap.empty()) { error = "install bubblewrap: the game runs only inside it, and its program (bwrap) is not on the PATH"; return 0; }
		if (!make_dirs(at.work + "/home")) { error = "the game's home cannot be made: " + at.work + "/home"; return 0; }
	}
	const std::string block = make_block(p);
	std::vector<std::pair<std::string, std::string>> set = {
		{ "LD_PRELOAD", sandboxed ? std::string() : preload },
		{ "SPOOKY_HOST_GAME", game },
		{ "SPOOKY_HOST_CODE", at.apart ? at.set + "/game/code" : std::string() },
		{ "SPOOKY_HOST_CODE_WRITES", at.code_writes },
		{ "SPOOKY_HOST_SHELL", p.shell },
		{ "SPOOKY_HOST_GAME_ROOT", at.root },
		{ "SPOOKY_HOST_LINKS", p.links },
		{ "SPOOKY_HOST_LOG", tag + "host.log" },
		{ "SPOOKY_HOST_FRAMES", block },
		{ "SPOOKY_HOST_LIFELINE", std::to_string(at.life) },
		{ "SPOOKY_HOST_LOADED", p.loaded },
		{ "TMPDIR", tag + "temp" },
	};
	// without a block for its pictures the window is the only place they are seen
	spooky_sandbox::paths sp;
	if (!block.empty()) {
		godot_screen::apply_unity(g_game_screen, p.width, p.height, set, sp);
		logf("%s draws %s, %dx%d (%s)", p.screen ? "the game's second program" : "the game",
			g_game_screen.window ? "in a window out of sight" : "without a window", p.width, p.height, g_game_screen.why.c_str());
	}
	const std::vector<std::string> env = environment(set);
	// Unity's own command line, as on Windows
	std::vector<std::string> args = { exe, "-force-glcore", "-screen-fullscreen", p.fullscreen ? "1" : "0",
		"-screen-width", std::to_string(p.width), "-screen-height", std::to_string(p.height), "-logFile", tag + "player.log" };
	for (const std::string &a : split_args(p.args)) args.push_back(a);
	if (sandboxed) {
		sp.ro = { at.set, at.shim };
		sp.rw = { at.root };
		sp.home = at.work + "/home";
		sp.chdir = game;
		sp.setenv = { { "LD_PRELOAD", preload } };
		std::vector<std::string> wrapped = spooky_sandbox::args(bwrap, sp);
		wrapped.insert(wrapped.end(), args.begin(), args.end());
		args.swap(wrapped);
	}
	else
		logf("SPOOKY_SANDBOX=0: the game runs raw, outside bubblewrap");
	std::vector<char *> argv, envp;
	for (const std::string &a : args) argv.push_back(const_cast<char *>(a.c_str()));
	argv.push_back(nullptr);
	for (const std::string &e : env) envp.push_back(const_cast<char *>(e.c_str()));
	envp.push_back(nullptr);
	std::string cmd;
	for (const std::string &a : args) cmd += (cmd.empty() ? "" : " ") + a;
	// sandboxed, the error output goes in <tag>errors.log: a bwrap that cannot start the game says why there
	const std::string errors_log = sandboxed ? tag + "errors.log" : std::string();
	const int errors = sandboxed ? open(errors_log.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644) : -1;
	if (!p.screen) g_errors_log = errors >= 0 ? errors_log : std::string();

	// the child does only system calls between fork and exec: everything it needs is made above
	const pid_t pid = fork();
	if (pid < 0) {
		if (errors >= 0) close(errors);
		error = std::string("the game does not start (") + strerror(errno) + ")";
		return 0;
	}
	if (pid == 0) {
		setpgid(0, at.group);
		fcntl(at.life, F_SETFD, 0);
		if (errors >= 0) dup2(errors, 2);
		if (chdir(game.c_str()) != 0) _exit(126);
		execve(sandboxed ? bwrap.c_str() : exe.c_str(), argv.data(), envp.data());
		_exit(127);
	}
	if (errors >= 0) close(errors);
	setpgid(pid, at.group ? at.group : pid);   // also here, so it holds before the parent signals the group
	logf("%s runs: process %ld, %s", p.screen ? "the game's second program" : "the game", long(pid), cmd.c_str());
	return pid;
}
#endif

bool process_start(const start_copy &info, std::string &error, bool again = false)
{
#ifdef __APPLE__
	(void)info;
	(void)again;
	error = "Spooky's games do not run on macOS yet (Unity's Mac player is still to come)";
	return false;
#else
	// Spooky's own Linux player, as the cabinet runs it
	const std::string set = info.set;
	const std::string shim = library_folder() + "/libspooky_host.so";
	if (!is_file(shim)) { error = "libspooky_host.so is not beside the library"; return false; }
	if (!again && !godot_screen::choose(g_game_screen, error)) return false;
	// what the game writes - its /game but code/ - goes in the state folder; without one, in the set's game/ (as
	// the cabinet has it). The host's and Unity's logs and the game's temporary files go in vpmu/ there
	const bool apart = !info.state.empty();
	const std::string root = apart ? info.state : set + "/game";
	const std::string work = root + "/vpmu";
	if (!make_dirs(work)) { error = "the game's state folder cannot be made: " + root; return false; }
	for (size_t at = 0; at < info.folders.size();) {
		size_t end = info.folders.find(' ', at);
		if (end == std::string::npos) end = info.folders.size();
		if (end > at) make_dirs(root + "/" + info.folders.substr(at, end - at));
		at = end + 1;
	}
	if (!seed_state(info, root, error)) return false;
	if (!again) kit_start(info);

	// the lifeline: the game holds the read end; when ours closes, the host ends the game's process group
	int life[2];
	if (pipe(life) != 0) { error = "no pipe for the game's lifeline"; return false; }
	fcntl(life[0], F_SETFD, FD_CLOEXEC);
	fcntl(life[1], F_SETFD, FD_CLOEXEC);

	g_places.set = set;
	g_places.root = root;
	g_places.work = work;
	g_places.shim = shim;
	g_places.code_writes = apart ? code_writes(info.folders, info.kit) : std::string();
	g_places.apart = apart;
	g_places.life = life[0];
	g_places.group = 0;
	const pid_t pid = launch(main_program(info), g_places, error);
	if (!pid) {
		close(life[0]);
		close(life[1]);
		return false;
	}
	g_places.group = pid;
	{
		std::lock_guard<std::mutex> lk(g_pause.mu);
		g_proc.pid = pid;
		g_proc.life_in = life[0];   // for the second program, should there be one
		g_proc.ended = false;
		g_proc.status = 0;
		g_proc.lifeline = life[1];
		g_pause.suspended = false;
		g_pause.watch = true;
	}
	if (again) return true;   // its files are being read already
	std::vector<ahead_piece> pieces;
	std::error_code ec;
	for (std::filesystem::recursive_directory_iterator i(set + "/game/" + main_program(info).folder, ec), end; !ec && i != end; i.increment(ec)) {
		std::error_code bad;
		const uint64_t n = i->is_regular_file(bad) ? i->file_size(bad) : 0;
		if (n && !bad) pieces.push_back({ i->path(), 0, n, ahead_turn(i->path().string().substr(set.size() + 1)) });
	}
	std::sort(pieces.begin(), pieces.end(), [](const ahead_piece &a, const ahead_piece &b) { return a.file < b.file; });
	read_ahead(std::move(pieces));
	return true;
#endif
}

// --- a game on Godot (Looney Tunes), on Linux: as on Windows (godot_start above, for Windows), the official engine of
// the game's version - its release build for Linux, kept once beside VPMU (godot/<version>/) - with the set's zip as
// its main pack, started in a folder of ours (vpmu/game in the state folder) whose extension list names
// vpmu_fast_gd.so. The game looks for its board on Linux by name (a port that begins /dev/WARDEN, as Spooky's Linux
// image names it), so that is the name the extension gives the Warden's link. It runs inside bubblewrap under
// libspooky_host.so, for the lifeline (the game's process group ends with ours) and its picture, the LCD's size: drawn
// without a window, or in one parked out of sight (godot_screen_mode.h). The extension takes the pictures. What the game
// writes (user://) goes below the state folder (XDG_DATA_HOME).
#ifndef __APPLE__
// a file that says text; one that says it already is left as it is (the engine may have it open)
bool write_text(const std::string &path, const std::string &text)
{
	if (FILE *f = fopen(path.c_str(), "rb")) {
		std::string had(text.size() + 1, '\0');
		const size_t got = fread(&had[0], 1, had.size(), f);
		fclose(f);
		if (got == text.size() && had.compare(0, got, text) == 0) return true;
	}
	FILE *f = fopen(path.c_str(), "wb");
	if (!f) return false;
	const bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
	return fclose(f) == 0 && ok;
}

bool godot_start(const start_copy &info, std::string &error, bool again = false)
{
	if (info.state.empty()) { error = "the game has no folder for what it writes (PinMAME's NVRAM folder)"; return false; }
	if (info.zip.empty() || !is_file(info.zip)) { error = "a game on Godot runs from its set's zip as VPMU's ROM builder writes it: there is none"; return false; }
	// VPMU's folder whole, as the sandbox binds it
	std::error_code ec;
	const std::filesystem::path whole = std::filesystem::canonical(library_folder(), ec);
	const std::string lib = ec ? library_folder() : whole.string();
	const std::string engine = godot_screen::engine(lib, info.godot, error);
	if (engine.empty()) return false;
	const std::string extension = lib + "/vpmu_fast_gd.so", shim = lib + "/libspooky_host.so";
	for (const std::string &needed : { extension, shim })
		if (!is_file(needed)) { error = needed.substr(lib.size() + 1) + " is not beside the library"; return false; }
	const bool sandboxed = spooky_sandbox::wanted();
	const std::string bwrap = sandboxed ? spooky_sandbox::find_on_path("bwrap") : std::string();
	if (sandboxed && bwrap.empty()) { error = "install bubblewrap: the game runs only inside it, and its program (bwrap) is not on the PATH"; return false; }
	if (!again && !godot_screen::choose(g_game_screen, error)) return false;
	// Godot reads an override.cfg beside the pack it opens and beside itself over the game's own settings
	for (const std::string &beside : { info.zip, engine }) {
		const std::string dir = beside.substr(0, beside.find_last_of('/') + 1);
		if (is_file(dir + "override.cfg")) logf("note: %s holds override.cfg, which Godot reads over the game's own settings", dir.c_str());
	}

	const std::string root = info.state, work = root + "/vpmu", game = work + "/game", home = work + "/home";
	for (const std::string &d : { game + "/.godot", work + "/temp", work + "/config", home })
		if (!make_dirs(d)) { error = "the game's state folder cannot be made: " + d; return false; }
	std::filesystem::copy_file(extension, game + "/vpmu_fast_gd.so", std::filesystem::copy_options::overwrite_existing, ec);
	if (ec || !write_text(game + "/.godot/extension_list.cfg", "res://vpmu_fast.gdextension\n")
		|| !write_text(game + "/vpmu_fast.gdextension",
			"[configuration]\n\nentry_symbol = \"vpmu_fast_gd_init\"\ncompatibility_minimum = \"4.1\"\n\n"
			"[libraries]\n\nlinux.x86_64 = \"res://vpmu_fast_gd.so\"\n")) {
		error = "the game's folder cannot be written: " + game;
		return false;
	}

	// the board and the light kit by the names the game looks for on Linux (info has its Windows ones, COM3 and COM4)
	start_copy linux_info = info;
	linux_info.device = "/dev/WARDEN";
	if (linux_info.kit.find('=') != std::string::npos) linux_info.kit = "/dev/spookynano" + linux_info.kit.substr(linux_info.kit.find('='));
	if (!again) kit_start(linux_info);
	const program p = main_program(linux_info);
	const std::string block = make_block(p);
	unlink((work + "/gd.log").c_str());

	// the lifeline: the game holds the read end; when ours closes, the shim ends the game's process group
	int life[2];
	if (pipe(life) != 0) { error = "no pipe for the game's lifeline"; return false; }
	fcntl(life[0], F_SETFD, FD_CLOEXEC);
	fcntl(life[1], F_SETFD, FD_CLOEXEC);

	// what the engine alone is given: the shim must not load into bubblewrap itself
	std::vector<std::pair<std::string, std::string>> for_engine = {
		{ "LD_PRELOAD", shim },
		{ "SPOOKY_HOST_LOG", work + "/host.log" },
		{ "SPOOKY_HOST_LIFELINE", std::to_string(life[0]) },
	};
	// the LCD's size, whatever the game's project asks (full screen, which would cover the table)
	spooky_sandbox::paths box;
	if (!block.empty()) {
		godot_screen::apply(g_game_screen, p.width, p.height, for_engine, box);
		logf("the game draws %s, %dx%d (%s)", g_game_screen.window ? "in a window out of sight" : "without a window", p.width, p.height, g_game_screen.why.c_str());
	}
	std::vector<std::pair<std::string, std::string>> set = {
		{ "LD_PRELOAD", std::string() },
		{ "VPMU_GD_PORTS", p.links },
		{ "VPMU_GD_SIZE", std::to_string(p.width) + "x" + std::to_string(p.height) },
		{ "VPMU_FAST_GD_LOG", work + "/gd.log" },
		{ "VPMU_FAST_FRAMES", block },
		// PinMAME shows 60 frames a second: no more pictures than that
		{ "VPMU_FAST_FRAMES_HZ", "60" },
		{ "XDG_DATA_HOME", root },
		{ "XDG_CONFIG_HOME", work + "/config" },
		{ "XDG_CACHE_HOME", work + "/temp" },
		{ "TMPDIR", work + "/temp" },
	};
	if (!block.empty()) godot_screen::hide_displays(g_game_screen, set);
	std::vector<std::string> args;
	if (sandboxed) {
		box.ro = { info.zip, lib };
		box.rw = { root };
		box.home = home;
		box.chdir = game;
		box.setenv = for_engine;
		args = spooky_sandbox::args(bwrap, box);
	} else {
		logf("SPOOKY_SANDBOX=0: the game runs raw, outside bubblewrap");
		set.erase(set.begin());
		set.insert(set.end(), for_engine.begin(), for_engine.end());
	}
	const size_t engine_at = args.size();
	args.push_back(engine);
	for (const std::string &a : godot_screen::arguments(p.width, p.height)) args.push_back(a);
	args.insert(args.end(), { "--path", game, "--main-pack", info.zip });
	const std::vector<std::string> env = environment(set);
	std::vector<char *> argv, envp;
	for (const std::string &a : args) argv.push_back(const_cast<char *>(a.c_str()));
	argv.push_back(nullptr);
	for (const std::string &e : env) envp.push_back(const_cast<char *>(e.c_str()));
	envp.push_back(nullptr);
	std::string cmd;
	for (size_t i = engine_at; i < args.size(); i++) cmd += (cmd.empty() ? "" : " ") + args[i];
	// the engine's output in vpmu/godot.log; sandboxed, bwrap's error line is there too (the reason process_alive shows)
	const std::string output = work + "/godot.log";
	const int nothing = open("/dev/null", O_RDWR | O_CLOEXEC), file = open(output.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	const int out = file >= 0 ? file : nothing;
	g_errors_log = file >= 0 ? output : std::string();

	// the child does only system calls between fork and exec: everything it needs is made above
	const pid_t pid = fork();
	if (pid == 0) {
		setpgid(0, 0);
		if (nothing >= 0) dup2(nothing, 0);
		if (out >= 0) { dup2(out, 1); dup2(out, 2); }
		fcntl(life[0], F_SETFD, 0);
		if (chdir(game.c_str()) != 0) _exit(126);
		execve(sandboxed ? bwrap.c_str() : engine.c_str(), argv.data(), envp.data());
		_exit(127);
	}
	const int why = errno;
	if (file >= 0) close(file);
	if (nothing >= 0) close(nothing);
	close(life[0]);
	if (pid < 0) {
		close(life[1]);
		g_screens[0].block.close();
		error = std::string("the game does not start (") + strerror(why) + ")";
		return false;
	}
	setpgid(pid, pid);   // here too, so it holds before the group is signalled
	{
		std::lock_guard<std::mutex> lk(g_pause.mu);
		g_proc.pid = pid;
		g_proc.life_in = -1;
		g_proc.ended = false;
		g_proc.status = 0;
		g_proc.lifeline = life[1];
		g_pause.suspended = false;
		g_pause.watch = true;
	}
	logf("the game runs on Godot %s%s: process %ld, %s", info.godot.c_str(), sandboxed ? " in bubblewrap" : "", long(pid), cmd.c_str());
	// its pack read ahead, as a Unity set's files are
	std::vector<spooky_unpack::place> places;
	if (!again && spooky_unpack::zip_places(info.zip, places)) {
		std::vector<ahead_piece> pieces;
		for (const spooky_unpack::place &pl : places) pieces.push_back({ std::filesystem::path(info.zip), pl.at, pl.size, ahead_turn(pl.name) });
		read_ahead(std::move(pieces));
	}
	return true;
}
#else
bool godot_start(const start_copy &, std::string &error)
{
	error = "Spooky's games on Godot do not run on macOS yet";
	return false;
}
#endif

// the game's second program, once the game wants it
bool second_start(const start_copy &info, std::string &error)
{
#ifdef __APPLE__
	(void)info;
	(void)error;
	return false;
#else
	const pid_t pid = launch(second_program(info), g_places, error);
	if (!pid) return false;
	std::lock_guard<std::mutex> lk(g_pause.mu);
	g_proc.second = pid;
	return true;
#endif
}

// reap the game's process if it ended; true when it has
bool process_reaped()
{
	if (!g_proc.pid) return true;
	if (g_proc.ended) return true;
	int st = 0;
	const pid_t r = waitpid(g_proc.pid, &st, WNOHANG);
	if (r == g_proc.pid || (r < 0 && errno == ECHILD)) {
		g_proc.ended = true;
		g_proc.status = r == g_proc.pid ? st : 0;
		return true;
	}
	return false;
}

void process_stop()
{
	// a paused game is let go first, so it can close
	if (game_suspend(false)) logf("the game resumed to stop");
	{
		std::lock_guard<std::mutex> lk(g_pause.mu);
		g_pause.watch = false;
	}
	g_pause.last_pump = 0;
	if (g_proc.pid) {
		// asked first, as the cabinet's power button would; then the whole group is ended
		if (!process_reaped()) {
			kill(-g_proc.pid, SIGTERM);
			const uint64_t until = tick_ms() + 3000;
			while (!process_reaped() && tick_ms() < until) usleep(20000);
			if (!g_proc.ended) logf("the game did not close: stopped");
		}
		kill(-g_proc.pid, SIGKILL);   // whatever of its group is left
		if (!g_proc.ended) {
			int st = 0;
			if (waitpid(g_proc.pid, &st, 0) == g_proc.pid) g_proc.status = st;
			g_proc.ended = true;
		}
		if (g_proc.second) waitpid(g_proc.second, nullptr, 0);
	}
	if (g_proc.lifeline >= 0) close(g_proc.lifeline);
	if (g_proc.life_in >= 0) close(g_proc.life_in);
	std::lock_guard<std::mutex> lk(g_pause.mu);
	g_proc = process_state();
	for (screen_state &s : g_screens) s.block.close();
}

// the game's process: 1 while it runs, else 0 and how it ended
int process_alive(std::string &reason)
{
	if (!g_proc.pid) { reason = "not started"; return 0; }
	if (!process_reaped()) return 1;
	char r[96];
	if (WIFSIGNALED(g_proc.status)) snprintf(r, sizeof r, "the game's process ended (signal %d)", WTERMSIG(g_proc.status));
	else snprintf(r, sizeof r, "the game's process ended (exit code %d)", WEXITSTATUS(g_proc.status));
	reason = r;
#ifndef __APPLE__
	// an error end that bwrap or the shim explains is told as they do, short enough for the display
	if (!WIFSIGNALED(g_proc.status) && WEXITSTATUS(g_proc.status) != 0 && !g_errors_log.empty()) {
		const std::string why = godot_screen::why_ended(g_errors_log);
		if (!why.empty()) reason = why;
	}
	// a game that came to nothing without a window: once more, in one
	const spooky_frames::Header *h = g_screens[0].block.header();
	if (h && !h->frames.load()
		&& godot_screen::in_window_now(g_game_screen, WIFSIGNALED(g_proc.status) || WEXITSTATUS(g_proc.status) != 0, reason)) {
		logf("%s: it starts once more, in a window", reason.c_str());
		process_stop();
		return (g_start.godot.empty() ? process_start(g_start, reason, true) : godot_start(g_start, reason, true)) ? 1 : 0;
	}
#endif
	return 0;
}

#endif // _WIN32

} // namespace

extern "C" {

void spooky_pinmame_set_log(spooky_log_fn log) { g_log = log; }

static int start_game(const spooky_start_info *info, char *error, int error_size)
{
	std::string why;
	const bool pinheck = info->board && std::strcmp(info->board, "pinheck") == 0;
	if (info->board && !pinheck) {
		snprintf(error, size_t(error_size), "the game's board is one VPMU does not know: %s", info->board);
		return 0;
	}
	g_board = pinheck ? info->board_title == 1 ? static_cast<spooky_board *>(&g_pinheck_ultraman) : &g_pinheck_halloween : &g_warden;
	g_warden.fit_snake(info->snake != 0);
	g_unpaced = pinheck;
	g_board->reset();
	g_start = start_copy();
	if (pinheck) g_start.device = "/dev/pinheck";
	if (info->port && *info->port) g_start.device = info->port;
	g_start.godot = info->godot ? info->godot : "";
	g_start.seed = info->seed ? info->seed : "";
	g_start.first = info->first ? info->first : "";
	g_start.kit = info->kit ? info->kit : "";
	g_start.kit_chains = info->kit_chains ? info->kit_chains : "";
	g_start.speech = info->speech ? info->speech : "";
	g_start.set = info->set ? info->set : "";
	g_start.zip = info->zip ? info->zip : "";
	g_start.unity = info->unity ? info->unity : "";
	g_start.state = info->state ? info->state : "";
	g_start.player = info->player ? info->player : "";
	g_start.folders = info->folders ? info->folders : "";
	g_start.shell = info->shell ? info->shell : "";
	g_start.second = info->second ? info->second : "";
	g_start.second_line = info->second_line ? info->second_line : "";
	g_start.loaded = info->loaded ? info->loaded : "";
	g_start.second_width = info->second_width;
	g_start.second_height = info->second_height;
	g_start.unity_args = info->unity_args ? info->unity_args : "";
	g_start.width = info->width;
	g_start.height = info->height;
	g_start.fullscreen = info->fullscreen;
	g_unpack.stop();
	if (!link_open(why)) {
		link_close();
		snprintf(error, size_t(error_size), "%s", why.c_str());
		return 0;
	}
	logf("the board's link listens on 127.0.0.1:%d", g_link.port);
	// the set: a folder of the user's own as it is; on Windows a zip the ROM builder wrote runs as it is,
	// nothing unpacked; else the zip, unpacked into that folder unless it already is
	std::string note;
#ifdef _WIN32
	g_start.one_file = spooky_unpack::one_file(g_start.set, g_start.zip, note);
	if (!note.empty()) logf("%s", note.c_str());
	if (g_start.one_file) {
		logf("the set runs from its zip, read where it lies: %s", g_start.zip.c_str());
		if (g_start.godot.empty() ? process_start(g_start, why) : godot_start(g_start, why)) return 1;
		link_close();
		snprintf(error, size_t(error_size), "%s", why.c_str());
		return 0;
	}
#endif
	// a game on Godot runs only from the ROM builder's zip, the pack Godot opens: there is nothing to unpack for it
	if (!g_start.godot.empty()) {
#ifdef _WIN32
		link_close();
		snprintf(error, size_t(error_size), "a game on Godot runs from its set's zip as VPMU's ROM builder writes it: %s",
			g_start.zip.empty() ? "there is none" : note.empty() ? "this one is not" : note.c_str());
#else
		if (godot_start(g_start, why)) return 1;
		link_close();
		snprintf(error, size_t(error_size), "%s", why.c_str());
#endif
		return 0;
	}
	const int u = g_unpack.begin(g_start.set, info->zip ? info->zip : "", note);
	if (u == spooky_unpack::set_unpack::missing) why = note;
	else if (u == spooky_unpack::set_unpack::unpacking) {
		g_start.wanted = true;
		logf("%s", note.c_str());
		return 1;
	}
	else {
		if (!note.empty()) logf("%s", note.c_str());
		if (process_start(g_start, why)) return 1;
	}
	link_close();
	snprintf(error, size_t(error_size), "%s", why.c_str());
	return 0;
}

int spooky_pinmame_start(const spooky_start_info *info, char *error, int error_size)
{
#ifdef _WIN32
	// apart from this computer (vpmu_container.h); when that cannot be, or the game does not start so, as it did before
	const auto w = [](const char *s) { return widen(s ? s : ""); };
	logf("%s", vpmu_container::enter(w(info->set), w(info->zip), w(info->state), library_folder(), { L"spooky_host.exe", L"unity", L"godot" }).c_str());
	if (start_game(info, error, error_size)) return 1;
	if (!vpmu_container::game().is_open()) return 0;
	logf("the game does not start apart from this computer (%s): once more, as it did before", error);
	spooky_pinmame_stop();
#endif
	return start_game(info, error, error_size);
}

void spooky_pinmame_stop(void)
{
	g_unpack.stop();
	read_ahead_stop();
	process_stop();
	link_close();
#ifdef _WIN32
	vpmu_container::game().close();
#endif
	g_board->reset();
	g_start = start_copy();
}

int spooky_pinmame_running(char *reason, int reason_size)
{
	if (!g_start.failed.empty()) { snprintf(reason, size_t(reason_size), "%s", g_start.failed.c_str()); return 0; }
	if (g_start.wanted) return 1;   // the set is being unpacked
	std::string why;
	if (process_alive(why)) return 1;
	snprintf(reason, size_t(reason_size), "%s", why.c_str());
	return 0;
}

// what the game's programs play, from PinMAME's sound thread: their rings, mixed
int spooky_pinmame_sound(short *left, short *right, int frames)
{
#ifdef _WIN32
	bool any = false;
	for (vpmu_proc_sound::input &s : g_sounds) any = s.read(left, right, frames, any) || any;
	return any ? 1 : 0;
#else
	(void)left;
	(void)right;
	(void)frames;
	return 0;
#endif
}

int spooky_pinmame_preparing(char *what, int what_size)
{
	if (!g_start.wanted || g_unpack.state() != 1) return -1;
	const int percent = g_unpack.percent();
	snprintf(what, size_t(what_size), "unpacking the set (its zip's first run): %d%%", percent);
	return percent;
}

void spooky_pinmame_pump(double now_ms)
{
	g_now = now_ms;
	// the machine runs: so does the game
	g_pause.last_pump = tick_ms();
	if (game_suspend(false)) logf("the machine runs again: the game resumed (pause %llu)", (unsigned long long)g_pause.pauses);
	// the set unpacked: the game starts now, from the machine's thread as it would have at the start
	if (g_start.wanted) {
		const int state = g_unpack.state();
		if (state == 1) {
			const int tenth = g_unpack.new_tenth();
			if (tenth >= 0) logf("unpacking the set: %d%% of %.2f GB", tenth * 10, g_unpack.total() / 1e9);
		} else if (state >= 2) {
			g_unpack.finish();
			g_start.wanted = false;
			std::string why;
			if (state == 3) why = "the set could not be unpacked: " + g_unpack.error();
			else {
				logf("the set is unpacked: %.2f GB", g_unpack.total() / 1e9);
				process_start(g_start, why);
			}
			if (!why.empty()) {
				g_start.failed = why;
				logf("%s", why.c_str());
			}
		}
	}
	std::vector<uint8_t> in;
	std::vector<std::string> notes;
	bool fresh, line_up, speech_up;
	{
		std::lock_guard<std::mutex> lk(g_link.mu);
		line_up = g_link.client[k_line_game] != INVALID_SOCKET;
		speech_up = g_link.client[k_speech_game] != INVALID_SOCKET;
		in.swap(g_link.incoming);
		notes.swap(g_link.notes);
		fresh = g_link.fresh;
		g_link.fresh = false;
	}
	for (const std::string &n : notes) logf("%s", n.c_str());
	// the second program, once the game is up and opened its line to it
	if (!g_start.second.empty() && (line_up || g_start.second_line.empty()) && !g_start.wanted) {
		std::string why;
		if (!second_start(g_start, why)) logf("the game plays without its second program: %s", why.c_str());
		g_start.second.clear();
	}
#ifdef _WIN32
	// what listens to the player, once the game opened its line to it
	if (!g_start.speech.empty() && speech_up) {
		std::string why;
		if (!ear_start(g_start, why)) logf("the game does not hear its player: %s", why.c_str());
		g_start.speech.clear();
	}
#else
	(void)speech_up;
#endif
	if (fresh) g_board->restart_link();
	if (!in.empty()) g_board->receive(in.data(), in.size(), now_ms);
	else g_board->tick(now_ms);
	// the game asks to listen and never to stop, though it takes no words with a ball in play: what listens is told of the
	// ball and closes the microphone itself (spooky_listen.h's k_ball and k_no_ball)
	if (speech_up && g_board->flippers_enabled() != g_link.ball) {
		std::lock_guard<std::mutex> lk(g_link.mu);
		g_link.ball = !g_link.ball;
		const std::string word = g_link.ball ? "VPMU:BALL" : "VPMU:NONE";
		g_link.line[k_speech_ear].insert(g_link.line[k_speech_ear].end(), word.begin(), word.end());
	}
	const int unknown = g_board->take_unknown_opcode();
	if (unknown) logf("the board took a command it does not know: %s %02X", g_unpaced ? "3C" : "3E", unknown & 0xFF);
	std::vector<uint8_t> out;
	g_board->take_outgoing(out);
	if (!out.empty()) {
		std::lock_guard<std::mutex> lk(g_link.mu);
		if (g_link.client[k_board] != INVALID_SOCKET) {
			size_t sent = 0;
			while (sent < out.size()) {
				const int n = int(send(g_link.client[k_board], reinterpret_cast<const char *>(out.data() + sent), int(out.size() - sent), SPOOKY_SEND_FLAGS));
				if (n <= 0) break;
				sent += size_t(n);
			}
			g_link.bytes_out += sent;
		}
	}
}

void spooky_pinmame_set_switch(int number, int active, double now_ms) { g_board->set_switch(number, active != 0, now_ms); }
unsigned spooky_pinmame_output(int number) { return g_board->output_level(number); }
int spooky_pinmame_output_used(int number) { return g_board->output_used(number) ? 1 : 0; }
int spooky_pinmame_servo(int number) { return g_board->servo(number); }
int spooky_pinmame_servo360(int number) { return g_board->servo360(number); }
int spooky_pinmame_stepper_mm(void) { return int(g_board->stepper_mm() + 0.5); }
int spooky_pinmame_number_sign(void) { return g_board->number_sign(); }
int spooky_pinmame_led_count(void) { return g_board->led_count(); }
void spooky_pinmame_led(int index, unsigned char rgb[3], double now_ms) { g_board->led(index, rgb, now_ms); }
int spooky_pinmame_cabinet_lights(void) { return g_board->cabinet_lights(); }
int spooky_pinmame_topper_line(int k) { return g_board->topper_line(k) ? 1 : 0; }
void spooky_pinmame_kit_led(int index, unsigned char rgb[3]) { g_kit.led(index, rgb); }
int spooky_pinmame_kit_show(void) { return g_kit.show(); }
int spooky_pinmame_flippers_enabled(void) { return g_board->flippers_enabled() ? 1 : 0; }
int spooky_pinmame_autocoils_on(void) { return g_board->autoactions_on() ? 1 : 0; }
int spooky_pinmame_flipper_rule(int k, int *button, int *high, int *low, int *eos) { return g_board->flipper_rule(k, button, high, low, eos); }

/* The second screen's picture, lying as its window has it (width rows of height pixels), a quarter turn counter-clockwise
   into dst: dst row y, column x is lying[x][height - 1 - y]. In 4x4 blocks, each transposed in registers (SSE2, NEON through
   sse2neon), so both sides are read and written a row of 4 at a time rather than a pixel at a time across the rows */
static void rotate_ccw(uint32_t *dst, int dst_pitch, const uint32_t *lying, int width, int height)
{
	int y0 = 0;
#ifdef CORE_RGB_SIMD
	for (; y0 + 4 <= height; y0 += 4) {
		const int c = height - 4 - y0; // the lying columns c..c+3 are dst rows y0+3..y0
		int x0 = 0;
		for (; x0 + 4 <= width; x0 += 4) {
			const uint32_t *const s = lying + size_t(x0) * height + c;
			const __m128i r0 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(s));
			const __m128i r1 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(s + height));
			const __m128i r2 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(s + 2 * size_t(height)));
			const __m128i r3 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(s + 3 * size_t(height)));
			const __m128i t0 = _mm_unpacklo_epi32(r0, r1), t1 = _mm_unpacklo_epi32(r2, r3);
			const __m128i t2 = _mm_unpackhi_epi32(r0, r1), t3 = _mm_unpackhi_epi32(r2, r3);
			uint32_t *const d = dst + size_t(y0) * dst_pitch + x0;
			_mm_storeu_si128(reinterpret_cast<__m128i *>(d + 3 * size_t(dst_pitch)), _mm_unpacklo_epi64(t0, t1)); // lying column c
			_mm_storeu_si128(reinterpret_cast<__m128i *>(d + 2 * size_t(dst_pitch)), _mm_unpackhi_epi64(t0, t1)); // c + 1
			_mm_storeu_si128(reinterpret_cast<__m128i *>(d + dst_pitch), _mm_unpacklo_epi64(t2, t3));            // c + 2
			_mm_storeu_si128(reinterpret_cast<__m128i *>(d), _mm_unpackhi_epi64(t2, t3));                         // c + 3
		}
		for (; x0 < width; x0++)
			for (int y = y0; y < y0 + 4; y++) dst[size_t(y) * dst_pitch + x0] = lying[size_t(x0) * height + (height - 1 - y)];
	}
#endif
	for (; y0 < height; y0++)
		for (int x = 0; x < width; x++) dst[size_t(y0) * dst_pitch + x] = lying[size_t(x) * height + (height - 1 - y0)];
}

int spooky_pinmame_screen(int screen, unsigned int *dst, int dst_pitch, int width, int height)
{
	if (screen < 0 || screen > 1) return -1;
	screen_state &s = g_screens[screen];
	int r;
	if (screen == 0) r = spooky_frames::read_newest(s.block.header(), s.seen, reinterpret_cast<uint32_t *>(dst), dst_pitch, width, height);
	else {
		// as its window has it, height x width, then a quarter turn counter-clockwise
		static std::vector<uint32_t> lying;
		lying.resize(size_t(width) * size_t(height));
		r = spooky_frames::read_newest(s.block.header(), s.seen, lying.data(), height, height, width);
		if (r > 0) rotate_ccw(reinterpret_cast<uint32_t *>(dst), dst_pitch, lying.data(), width, height);
	}
	if (r > 0) s.taken++;
	return r;
}

void spooky_pinmame_counters(char *buffer, int size)
{
	const spooky_board::counters &c = g_board->stats();
	uint64_t bin, bout, conn, refused;
	bool up;
	{
		std::lock_guard<std::mutex> lk(g_link.mu);
		bin = g_link.bytes_in; bout = g_link.bytes_out; conn = g_link.connects; refused = g_link.refused;
		up = g_link.client[k_board] != INVALID_SOCKET;
	}
	const spooky_frames::Header *fh = g_screens[0].block.header(), *sh = g_screens[1].block.header();
	int n = snprintf(buffer, size_t(size), "link %s (%llu connects, %llu refused), %llu bytes in, %llu out; %llu commands, %llu unknown bytes, %llu messages (%llu switch changes), %llu pulses, %llu LED commands, stepper %d mm status %02X; LCD %u frames from the game, %llu shown",
		up ? "up" : "down", (unsigned long long)conn, (unsigned long long)refused, (unsigned long long)bin, (unsigned long long)bout,
		(unsigned long long)c.commands, (unsigned long long)c.unknown, (unsigned long long)c.replies, (unsigned long long)c.switch_events,
		(unsigned long long)c.pulses, (unsigned long long)c.led_commands, spooky_pinmame_stepper_mm(), g_board->stepper_status(),
		fh ? fh->frames.load() : 0u, (unsigned long long)g_screens[0].taken);
	if (sh && n > 0 && n < size)
		n += snprintf(buffer + n, size_t(size - n), "; second screen %u frames, %llu shown; its line %llu bytes to it, %llu back", sh->frames.load(),
			(unsigned long long)g_screens[1].taken, (unsigned long long)g_link.line_bytes[k_line_game], (unsigned long long)g_link.line_bytes[k_line_second]);
	if (g_kit.running() && n > 0 && n < size) snprintf(buffer + n, size_t(size - n), "; %s", g_kit.counters().c_str());
}

} // extern "C"
