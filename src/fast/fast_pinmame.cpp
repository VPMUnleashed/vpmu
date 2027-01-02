// license:BSD-3-Clause

// PinMAME FAST subsystem - the board, its links to the game, and the game's process (see fast_public.h)
//
// The game opens the FAST Neuron's serial ports: a Godot game NET and EXP (and, on Dune and Winchester, the mech
// board's port, MECH), through the SerialPort class our GDExtension (gd/fast_serial_gd.cpp) gives the engine; an MPF game NET and, on Fathom's boards, the legacy RGB and
// SEG ports, through pySerial's vpmu://<bus> URLs (mpf/vpmu_fast_link). Each port is a TCP connection to 127.0.0.1,
// where this library listens on a port of the system's choosing for each bus the machine has. The game's side proves
// it is ours with the token it was started with, "<token> <bus>" as its first line, so nothing else on the machine
// can talk to the board. The game may close a port and open it again: a new connection with the token replaces the
// old one. The game's processes run in a job object that ends with this library, so they never outlive the machine.
//
// A Godot game: the engine is Godot's own, untouched. It starts in a folder of ours (the state folder's vpmu\game\),
// whose .godot\extension_list.cfg names the extension, and opens the set as its main pack. What the game writes
// (user://) goes below the state folder, as APPDATA. On Linux the same, in bubblewrap (fast_linux.cpp).
//
// An MPF game: MPF and MPF-MC as their makers ship them, in a Python kept beside VPMU (mpf\<version>\), started by
// our launcher (mpf\vpmu_mpf.py). The set is the game's machine folder as one file, its zip: the launcher starts in
// the state folder's vpmu\, names the zip as MPF's machine folder and has MPF and MPF-MC run from it as it is, nothing
// unpacked (mpf\vpmu_set_zip.py for their Python, mpf\vpmu_mpf_zip.dll for what MPF-MC's media libraries open); what
// the game would write in its machine folder goes to vpmu\zip\. A folder of the user's own is run in place, as mpf
// is run in its folder. A config file of ours (the state folder's vpmu\vpmu_mpf.yaml), which MPF reads after the
// game's, names the ports and puts MPF's data files (audits, high scores) below the state folder; its logs go there
// too, so nothing is written in the game's set (but the empty logs folder MPF makes in a folder that has none).
// `mpf both` is two processes, MPF and MPF-MC, both in the job. MPF-MC's window is made out of sight, never takes the
// focus (so no key reaches the game's keyboard map) and Esc does not end the game; the launcher puts its pictures in
// the frame block, as the extension does a Godot game's.

#include "fast_public.h"
#include "fast_board.h"
#include "lisy_board.h"
#include "fast_frames.h"
#ifdef FAST_PROGRAMS
#include "../proc/proc_game.h"
#include "../proc/proc_link.h"
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include "../proc/proc_sound_in.h"
#pragma comment(lib, "ws2_32.lib")
#else
#include "fast_linux.h"
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {

fast_log_fn g_log = nullptr;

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

std::unique_ptr<fast::board> g_board;
std::unique_ptr<fast::lisy_board> g_lisy;   // a machine whose board speaks LISY has this one instead; its line is the link NET

// the screens: rectangles of the game's window, each read out of the one frame block
struct screen_state {
	fast_frames::rect r{};
	uint32_t seen = 0;
	uint64_t taken = 0, black = 0;   // the pictures it showed; those with nothing on them
};
struct pictures_state {
	spooky_frames::Mapping block;
	int width = 0, height = 0;   // the game's window, as it asks for it
	int screens = 0;
	screen_state screen[FAST_MAX_SCREENS];
} g_pictures;

#ifdef FAST_PROGRAMS
// a program game (Pinball Brothers' Predator): the maker's Linux programs under VPMU's ELF host, started, paused and
// stopped by P-ROC's game starter; its two serial lines are links of P-ROC's kind, which the host opens as the game's
// /dev/ttyACM0 (NET) and /dev/ttyACM1 (EXP)
struct program_state {
	vpmu_proc::link net, exp;
	std::unique_ptr<vpmu_proc::game> game;
	uint64_t shown[FAST_MAX_SCREENS] = {};
};
std::unique_ptr<program_state> g_program;

bool program_start(const fast_start_info &info, std::string &error)
{
	g_program.reset(new program_state);
	if (!g_program->net.open(error) || !g_program->exp.open(error)) { error = "the board's links do not open: " + error; return false; }
	vpmu_proc::game_setup s;
	s.set = info.set ? info.set : "";
	s.zip = info.pack ? info.pack : "";
	s.state = info.state ? info.state : "";
	s.start = "VPMU_ELF_SERIAL=/dev/ttyACM0=" + g_program->net.address() + ";/dev/ttyACM1=" + g_program->exp.address() + " " + info.start;
	s.code = "root";
	s.screens = info.windows ? info.windows : "";
	s.sound = true;
	s.respawn = true;   // as its cabinet's init has it: the game ends itself to start again
	g_program->game.reset(new vpmu_proc::game([](const std::string &line) { logf("%s", line.c_str()); }));
	return g_program->game->start(s, error);
}

void program_stop()
{
	if (!g_program) return;
	g_program->game.reset();   // the game first: its lines then close on a board that is still there
	g_program->net.close();
	g_program->exp.close();
	g_program.reset();
}

void program_pump(double now_ms)
{
	// kept from call to call: take() swaps, so the links' readers get these back with their capacity
	static std::vector<uint8_t> net_in, exp_in;
	static std::vector<std::string> notes;
	bool fresh = false;
	g_program->game->pump();
	net_in.clear(); exp_in.clear(); notes.clear();
	g_program->net.take(net_in, fresh, notes);
	g_program->exp.take(exp_in, fresh, notes);
	for (const std::string &n : notes) logf("%s", n.c_str());
	if (!net_in.empty()) g_board->net_write(net_in.data(), net_in.size(), now_ms);
	if (!exp_in.empty()) g_board->exp_write(exp_in.data(), exp_in.size(), now_ms);
	g_board->tick(now_ms);
	const std::string net = g_board->net_take(), exp = g_board->exp_take();
	if (!net.empty()) g_program->net.send(std::vector<uint8_t>(net.begin(), net.end()));
	if (!exp.empty()) g_program->exp.send(std::vector<uint8_t>(exp.begin(), exp.end()));
}
#endif // FAST_PROGRAMS

uint64_t tick_ms()
{
	return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

#ifdef _WIN32
std::wstring widen(const std::string &s)
{
	if (s.empty()) return std::wstring();
	const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
	std::wstring w(n > 1 ? size_t(n - 1) : 0, L'\0');
	if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
	return w;
}

std::string narrow(const std::wstring &w)
{
	if (w.empty()) return std::string();
	const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
	std::string s(n > 1 ? size_t(n - 1) : 0, '\0');
	if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], n, nullptr, nullptr);
	return s;
}
#endif

// a picture with nothing on it, for the log: a sample of its pixels is as good as black. A table whose screen goes dark
// can then be told from a game that draws it so
bool all_black(const uint32_t *px, int pitch, int width, int height)
{
	uint64_t sum = 0, n = 0;
	for (int y = 0; y < height; y += 8)
		for (int x = 0; x < width; x += 8, n += 3) {
			const uint32_t c = px[size_t(y) * size_t(pitch) + size_t(x)];
			sum += (c >> 16 & 0xff) + (c >> 8 & 0xff) + (c & 0xff);
		}
	return n && sum < n * 4;
}

// ---------------------------------------------------------------------------------------------------- the links
// one a bus the machine has, each its own listener: what the game writes on it, kept for the machine's thread
#ifdef _WIN32
using socket_t = SOCKET;
constexpr socket_t k_none = INVALID_SOCKET;
void close_socket(socket_t s) { closesocket(s); }
void not_inherited(socket_t) {}   // the game's process is given only the handle of its log
std::string this_process() { return std::to_string(GetCurrentProcessId()); }
#else
using socket_t = int;
constexpr socket_t k_none = -1;
void close_socket(socket_t s) { close(s); }
void not_inherited(socket_t s) { fcntl(s, F_SETFD, FD_CLOEXEC); }
std::string this_process() { return shm_leftovers::mine(); }
#endif
#ifdef MSG_NOSIGNAL
constexpr int k_send_flags = MSG_NOSIGNAL;   // a link the game closed is an error here, no SIGPIPE
#else
constexpr int k_send_flags = 0;
#endif

enum { k_net, k_exp, k_rgb, k_seg, k_mech, k_buses };
const char *const k_bus_name[k_buses] = { "NET", "EXP", "RGB", "SEG", "MECH" };

struct bus_state {
	bool used = false;                // the machine has it: listened on (set before the link's thread starts)
	socket_t listener = k_none;
	socket_t client = k_none;         // once it gave the token
	int port = 0;
	std::vector<uint8_t> incoming;
	uint64_t bytes_in = 0, bytes_out = 0, connects = 0;
};
struct link_state {
	bus_state bus[k_buses];
	std::string token;
	std::mutex mu;                    // bus[].client, incoming and the counts; notes
	std::vector<std::string> notes;   // log lines from the link's thread, logged by the machine's
	uint64_t refused = 0;
	std::atomic<bool> run{ false };
	std::thread thread;
	bool wsa = false;
} g_link;

void note(const std::string &line)
{
	std::lock_guard<std::mutex> lk(g_link.mu);
	g_link.notes.push_back(line);
}

// --- the game's process (an MPF game's MPF; MPF-MC is its child, in the same job)
#ifdef _WIN32
struct process_state {
	HANDLE job = nullptr, process = nullptr;
	DWORD pid = 0;
	bool mpf = false;
} g_proc;

// the game's processes: those in its job, else the one started
std::vector<DWORD> game_pids()
{
	std::vector<DWORD> pids;
	if (g_proc.job) {
		std::vector<uint8_t> buf(sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) + 64 * sizeof(ULONG_PTR));
		auto *list = reinterpret_cast<JOBOBJECT_BASIC_PROCESS_ID_LIST *>(buf.data());
		if (QueryInformationJobObject(g_proc.job, JobObjectBasicProcessIdList, list, DWORD(buf.size()), nullptr))
			for (DWORD i = 0; i < list->NumberOfProcessIdsInList; i++) pids.push_back(DWORD(list->ProcessIdList[i]));
	}
	if (pids.empty() && g_proc.pid) pids.push_back(g_proc.pid);
	return pids;
}
#elif defined(__linux__)
fast_linux::game g_game(logf);
#endif

// --- the machine's pause: the game stops with it
// The game keeps its own clock, so stopping PinMAME's machine (VPX's pause, a debugger) does not stop it; its
// watchdog on the board would run out. Once no pump has run for k_pause_after_ms the machine is paused: the link's
// thread suspends the game's processes, and the next pump resumes them (as Spooky's)
constexpr uint64_t k_pause_after_ms = 250;
struct pause_state {
	std::mutex mu;
	std::atomic<uint64_t> last_pump{ 0 };
	bool watch = false, suspended = false;
	uint64_t pauses = 0;
} g_pause;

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
	if (!fn) return false;
	int done = 0;
	for (const DWORD pid : game_pids()) {
		const HANDLE h = pid == g_proc.pid ? g_proc.process : OpenProcess(PROCESS_SUSPEND_RESUME, FALSE, pid);
		if (!h) continue;
		if (fn(h) >= 0) done++;
		if (h != g_proc.process) CloseHandle(h);
	}
	if (!done) return false;
	g_pause.suspended = on;
	if (on) g_pause.pauses++;
	return true;
}
#else
bool game_suspend([[maybe_unused]] bool on)
{
#ifdef __linux__
	std::lock_guard<std::mutex> lk(g_pause.mu);
	if (on == g_pause.suspended || (on && !g_pause.watch) || !g_game.pause(on)) return false;
	g_pause.suspended = on;
	if (on) g_pause.pauses++;
	return true;
#else
	return false;
#endif
}
#endif

// the first line a new connection sends: "<token> <bus>", within two seconds. Which bus, -1 for none
int check_token(socket_t s)
{
	std::string got;
	const uint64_t until = tick_ms() + 2000;
	while (got.size() < 128 && tick_ms() < until) {
		fd_set rd;
		FD_ZERO(&rd);
		FD_SET(s, &rd);
		timeval tv{ 0, 50000 };
		if (select(int(s) + 1, &rd, nullptr, nullptr, &tv) <= 0) continue;   // (Windows leaves the count unread)
		char c;
		if (recv(s, &c, 1, 0) != 1) return -1;
		if (c == '\n') {
			for (int b = 0; b < k_buses; b++)
				if (g_link.bus[b].used && got == g_link.token + " " + k_bus_name[b]) return b;
			return -1;
		}
		got += c;
	}
	return -1;
}

void link_thread()
{
	std::vector<char> buf(65536);
	while (g_link.run) {
		fd_set rd;
		FD_ZERO(&rd);
		socket_t clients[k_buses];
		{
			std::lock_guard<std::mutex> lk(g_link.mu);
			for (int b = 0; b < k_buses; b++) clients[b] = g_link.bus[b].client;
		}
		socket_t top = 0;
		for (int b = 0; b < k_buses; b++) {
			if (!g_link.bus[b].used) continue;
			for (const socket_t s : { g_link.bus[b].listener, clients[b] }) {
				if (s == k_none) continue;
				FD_SET(s, &rd);
				top = std::max(top, s);
			}
		}
		timeval tv{ 0, 20000 };
		const int ready = select(int(top) + 1, &rd, nullptr, nullptr, &tv);
		const uint64_t last = g_pause.last_pump;
		if (last && tick_ms() - last > k_pause_after_ms && game_suspend(true)) note("the machine is paused: the game is suspended with it");
		if (ready <= 0) continue;
		for (int b = 0; b < k_buses; b++) {
			if (!g_link.bus[b].used) continue;
			if (FD_ISSET(g_link.bus[b].listener, &rd)) {
				const socket_t s = accept(g_link.bus[b].listener, nullptr, nullptr);
				if (s == k_none) continue;
				not_inherited(s);
				const int which = check_token(s);
				if (which != b) {
					close_socket(s);
					std::lock_guard<std::mutex> lk(g_link.mu);
					g_link.refused++;
					continue;
				}
				const int nd = 1;
				setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&nd), sizeof nd);
				socket_t old;
				{
					std::lock_guard<std::mutex> lk(g_link.mu);
					old = g_link.bus[b].client;
					g_link.bus[b].client = s;
					g_link.bus[b].incoming.clear();
					g_link.bus[b].connects++;
				}
				if (old != k_none) close_socket(old);
				note(std::string("the game opened ") + k_bus_name[b] + (old != k_none ? " again (the old link is closed)" : ""));
				clients[b] = k_none;   // read the new one on the next round
			}
			const socket_t client = clients[b];
			if (client == k_none || !FD_ISSET(client, &rd)) continue;
			const int n = int(recv(client, buf.data(), int(buf.size()), 0));
			std::lock_guard<std::mutex> lk(g_link.mu);
			if (g_link.bus[b].client != client) continue;
			if (n > 0) {
				g_link.bus[b].incoming.insert(g_link.bus[b].incoming.end(), buf.begin(), buf.begin() + n);
				g_link.bus[b].bytes_in += unsigned(n);
			} else {
				close_socket(client);
				g_link.bus[b].client = k_none;
				g_link.notes.push_back(std::string("the game closed ") + k_bus_name[b]);
			}
		}
	}
}

// a listener for each bus the machine has
bool link_open(const bool (&used)[k_buses], std::string &error)
{
#ifdef _WIN32
	if (!g_link.wsa) {
		WSADATA wsa;
		if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) { error = "Winsock does not start"; return false; }
		g_link.wsa = true;
	}
#endif
	for (int i = 0; i < k_buses; i++) {
		bus_state &b = g_link.bus[i];
		b = bus_state();
		b.used = used[i];
		if (!b.used) continue;
#ifdef _WIN32
		const vpmu_container::as_game as;   // a game that runs apart reaches only ports made as its own
#endif
		b.listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (b.listener != k_none) not_inherited(b.listener);
		sockaddr_in a{};
		a.sin_family = AF_INET;
		a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		a.sin_port = 0;
		socklen_t len = sizeof a;
		if (b.listener == k_none || bind(b.listener, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0 || listen(b.listener, 4) != 0
			|| getsockname(b.listener, reinterpret_cast<sockaddr *>(&a), &len) != 0) {
			error = "the board's links cannot listen on 127.0.0.1";
			return false;
		}
		b.port = ntohs(a.sin_port);
	}
	std::random_device rd;
	char token[40];
	snprintf(token, sizeof token, "%08x%08x%08x%08x", rd(), rd(), rd(), rd());
	g_link.token = token;
	g_link.refused = 0;
	g_link.run = true;
	g_link.thread = std::thread(link_thread);
	return true;
}

void link_close()
{
	g_link.run = false;
	if (g_link.thread.joinable()) g_link.thread.join();
	std::lock_guard<std::mutex> lk(g_link.mu);
	for (bus_state &b : g_link.bus) {
		if (b.client != k_none) close_socket(b.client);
		if (b.listener != k_none) close_socket(b.listener);
		b.client = b.listener = k_none;
		b.incoming.clear();
	}
	g_link.notes.clear();
}

// ---------------------------------------------------------------------------------------------------- the game's surroundings

// what the game is told of its links, "NET=127.0.0.1:<port>;EXP=...": the buses the machine has
std::string links_env()
{
	std::string links;
	for (int b = 0; b < k_buses; b++) {
		if (!g_link.bus[b].used) continue;
		char item[48];
		snprintf(item, sizeof item, "%s%s=127.0.0.1:%d", links.empty() ? "" : ";", k_bus_name[b], g_link.bus[b].port);
		links += item;
	}
	return links;
}

#ifdef _WIN32
// what the game plays, for PinMAME's sound
vpmu_proc_sound::input g_sound;

std::string sound_ring()
{
	const std::string name = g_sound.make("fast_sound");
	if (name.empty()) logf("no block for the game's sound (error %lu): it plays on this computer's sound out", GetLastError());
	return name;
}
#endif

// the block the game's pictures go to: room for its window at half as big again (the system's display scale). Its
// name, or "" if there is none (the screens stay black)
std::string pictures_block(const fast_start_info &info)
{
	static unsigned made = 0;
	const std::string block = "vpmu_fast_frames_" + this_process() + "_" + std::to_string(++made);
	const uint32_t room = uint32_t(std::max(info.width, 640) * 3 / 2) * uint32_t(std::max(info.height, 480) * 3 / 2) * 4;
	g_pictures.width = info.width;
	g_pictures.height = info.height;
#ifdef _WIN32
	void *const access = vpmu_container::game().objects();
#else
	void *const access = nullptr;
#endif
	if (g_pictures.block.create(block, room, access)) return block;
	logf("no block for the game's pictures: its screens stay black");
	return std::string();
}

// ---------------------------------------------------------------------------------------------------- the files
#ifdef _WIN32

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

bool is_file(const std::wstring &p)
{
	const DWORD a = GetFileAttributesW(p.c_str());
	return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool make_dirs(const std::wstring &folder)
{
	const DWORD a = GetFileAttributesW(folder.c_str());
	if (folder.empty() || (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY))) return true;
	const size_t k = folder.find_last_of(L"\\/");
	if (k != std::wstring::npos && k > 2 && !make_dirs(folder.substr(0, k))) return false;
	return CreateDirectoryW(folder.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
}

// a file written whole, unless it already holds just that (the engine may have it open)
bool write_file(const std::wstring &path, const std::string &text)
{
	HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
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

// this process's environment with ours set over it, as CreateProcessW takes it
std::vector<wchar_t> environment(const std::vector<std::pair<std::wstring, std::wstring>> &set)
{
	std::vector<wchar_t> block;
	wchar_t *env = GetEnvironmentStringsW();
	for (const wchar_t *e = env; e && *e; e += wcslen(e) + 1) {
		const wchar_t *eq = wcschr(e + 1, L'=');   // a name may start with '=' (=C:=C:\...)
		bool replaced = false;
		if (eq)
			for (const auto &kv : set)
				if (size_t(eq - e) == kv.first.size() && _wcsnicmp(e, kv.first.c_str(), kv.first.size()) == 0) replaced = true;
		if (!replaced && _wcsnicmp(e, L"VPMU_FAST_", 10) != 0) block.insert(block.end(), e, e + wcslen(e) + 1);
	}
	if (env) FreeEnvironmentStringsW(env);
	for (const auto &kv : set) {
		if (kv.second.empty()) continue;
		const std::wstring line = kv.first + L"=" + kv.second;
		block.insert(block.end(), line.c_str(), line.c_str() + line.size() + 1);
	}
	block.push_back(L'\0');
	return block;
}

// the official engine of the game's version, kept once beside VPMU: the release export template (as a shipped game
// runs on), else the editor of that version (which runs a game's pack the same)
std::wstring find_engine(const std::string &version)
{
	const std::wstring dir = library_folder() + L"\\godot\\" + widen(version) + L"\\";
	for (const std::wstring &name : { std::wstring(L"windows_release_x86_64.exe"), L"Godot_v" + widen(version) + L"-stable_win64.exe" })
		if (is_file(dir + name)) return dir + name;
	return std::wstring();
}

// the kit of the game's MPF version, kept once beside VPMU: a Python that holds that MPF and its MPF-MC
std::wstring find_mpf(const std::string &version)
{
	const std::wstring python = library_folder() + L"\\mpf\\" + widen(version) + L"\\python.exe";
	return is_file(python) ? python : std::wstring();
}

// a path as a YAML string for MPF to open: single-quoted, / for \.
std::string yaml_path(const std::wstring &path)
{
	std::string q = "'";
	for (const char c : narrow(path)) {
		if (c == '\\') q += '/';
		else if (c == '\'') q += "''";
		else q += c;
	}
	return q + "'";
}

// the windows of the game's processes (pids: a std::vector<DWORD>), asked to close
BOOL CALLBACK close_windows(HWND w, LPARAM pids)
{
	DWORD owner = 0;
	GetWindowThreadProcessId(w, &owner);
	const std::vector<DWORD> &of = *reinterpret_cast<const std::vector<DWORD> *>(pids);
	if (std::find(of.begin(), of.end(), owner) != of.end()) PostMessageW(w, WM_CLOSE, 0, 0);
	return TRUE;
}

// ---------------------------------------------------------------------------------------------------- the game

// the game's process, in a job of ours, its output to log
bool launch(const std::wstring &exe, std::wstring cmd, const std::wstring &folder, std::vector<wchar_t> &env, const std::wstring &log,
	std::string &error)
{
	SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
	HANDLE out = CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	g_proc.job = CreateJobObjectW(nullptr, nullptr);
	if (g_proc.job) {
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
		li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		SetInformationJobObject(g_proc.job, JobObjectExtendedLimitInformation, &li, sizeof li);
		vpmu_container::game().limit(g_proc.job);
	}
	STARTUPINFOW si{};
	si.cb = sizeof si;
	if (out != INVALID_HANDLE_VALUE) {
		si.dwFlags = STARTF_USESTDHANDLES;
		si.hStdInput = nullptr;
		si.hStdOutput = si.hStdError = out;
	}
	PROCESS_INFORMATION pi{};
	const BOOL started = vpmu_container::game().start(exe.c_str(), &cmd[0], CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED | CREATE_NO_WINDOW,
		env.data(), folder.c_str(), si, out != INVALID_HANDLE_VALUE ? std::vector<HANDLE> { out } : std::vector<HANDLE>(), &pi, true);
	if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
	if (!started) {
		char e[80];
		snprintf(e, sizeof e, "the game does not start (error %lu)", GetLastError());
		error = e;
		if (g_proc.job) CloseHandle(g_proc.job);
		g_proc.job = nullptr;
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
	logf("the game runs: process %lu, %s", pi.dwProcessId, narrow(cmd).c_str());
	return true;
}

// the settings the game starts with before its first boot (fast_public.h's first), in the engine's folder of the
// game's files (user://, below APPDATA). Without them it plays with its own
void first_settings(const fast_start_info &info, const std::wstring &state)
{
	const std::string first = info.first ? info.first : "";
	const size_t eq = first.find('='), slash = first.find('/');
	if (eq == std::string::npos || slash == std::string::npos || slash > eq) return;
	const std::wstring folder = state + L"\\Godot\\app_userdata\\" + widen(first.substr(0, slash));
	if (GetFileAttributesW(folder.c_str()) != INVALID_FILE_ATTRIBUTES) return;   // it has run: they are the player's
	const std::string name = first.substr(slash + 1, eq - slash - 1);
	const bool ok = make_dirs(folder) && write_file(folder + L"\\" + widen(name), first.substr(eq + 1));
	logf(ok ? "the game starts with a %s of VPMU's: what it names is on, all else as the game has it" : "the game's %s cannot be written: it starts with its own", name.c_str());
}

bool process_start_godot(const fast_start_info &info, std::string &error)
{
	if (!info.pack || !*info.pack || !is_file(widen(info.pack))) { error = std::string("the set is not there: ") + (info.pack ? info.pack : "(none)"); return false; }
	if (!info.state || !*info.state) { error = "the game has no folder for what it writes (PinMAME's NVRAM folder)"; return false; }
	const std::string version = info.godot ? info.godot : "";
	const std::wstring engine = find_engine(version);
	if (engine.empty()) { error = "Godot " + version + " is not beside VPMU (godot\\" + version + "\\): in the VPMU app, Games, its Install puts it there"; return false; }
	const std::wstring extension = library_folder() + L"\\vpmu_fast_gd.dll";
	if (!is_file(extension)) { error = "vpmu_fast_gd.dll is not beside the library"; return false; }
	// Godot reads an override.cfg beside the pack it opens and beside itself over the game's own settings
	const std::wstring pack = widen(info.pack);
	for (const std::wstring &dir : { pack.substr(0, pack.find_last_of(L"\\/") + 1), engine.substr(0, engine.find_last_of(L"\\/") + 1) })
		if (is_file(dir + L"override.cfg")) logf("note: %s holds override.cfg, which Godot reads over the game's own settings", narrow(dir).c_str());

	// the folder the engine starts in: the extension, named in .godot\extension_list.cfg, and nothing else
	const std::wstring state = widen(info.state), work = state + L"\\vpmu", game = work + L"\\game";
	if (!make_dirs(game + L"\\.godot") || !make_dirs(work + L"\\temp") || !make_dirs(work + L"\\local")) {
		error = "the game's state folder cannot be made: " + std::string(info.state);
		return false;
	}
	const bool listed = write_file(game + L"\\.godot\\extension_list.cfg", "res://vpmu_fast.gdextension\n")
		&& write_file(game + L"\\vpmu_fast.gdextension",
			"[configuration]\n\nentry_symbol = \"vpmu_fast_gd_init\"\ncompatibility_minimum = \"4.1\"\n\n"
			"[libraries]\n\nwindows.x86_64 = \"res://vpmu_fast_gd.dll\"\n");
	if (!listed) { error = "the game's folder cannot be written: " + narrow(game); return false; }
	if (!CopyFileW(extension.c_str(), (game + L"\\vpmu_fast_gd.dll").c_str(), FALSE)) {
		if (!is_file(game + L"\\vpmu_fast_gd.dll")) { error = "vpmu_fast_gd.dll cannot be copied into " + narrow(game); return false; }
		logf("vpmu_fast_gd.dll in the game's folder is in use: the one there is used");
	}

	first_settings(info, state);
	const std::string block = pictures_block(info);
	wchar_t read[16] = L"";   // how the game's picture is read (gd/fast_serial_gd.cpp)
	if (GetEnvironmentVariableW(L"VPMU_FAST_READ", read, 16) >= 16) read[0] = 0;
	std::vector<wchar_t> env = environment({
		{ L"VPMU_FAST_LINKS", widen(links_env()) },
		{ L"VPMU_FAST_TOKEN", widen(g_link.token) },
		{ L"VPMU_FAST_GD_LOG", work + L"\\vpmu_fast_gd.log" },
		{ L"VPMU_FAST_FRAMES", widen(block) },
		{ L"VPMU_FAST_SOUND", widen(sound_ring()) },
		// PinMAME shows 60 frames a second, so no more pictures than that: one costs the game's render thread some 0.5 to
		// 1 ms, or 7 to 10 ms when it is read with the graphics card waited for
		{ L"VPMU_FAST_FRAMES_HZ", L"60" },
		{ L"VPMU_FAST_READ", read },
		{ L"VPMU_FAST_PARK", L"1" },
		{ L"APPDATA", state },
		{ L"LOCALAPPDATA", work + L"\\local" },
		{ L"TEMP", work + L"\\temp" },
		{ L"TMP", work + L"\\temp" },
	});
	DeleteFileW((work + L"\\vpmu_fast_gd.log").c_str());
	const std::wstring cmd = L"\"" + engine + L"\" --path \"" + game + L"\" --main-pack \"" + pack + L"\"";
	if (launch(engine, cmd, game, env, work + L"\\godot.log", error)) return true;
	g_pictures.block.close();
	return false;
}

bool process_start_mpf(const fast_start_info &info, std::string &error)
{
	const std::string version = info.mpf;
	const std::wstring game = info.pack && *info.pack ? widen(info.pack) : std::wstring();
	// the set's zip, run from as it is; else a folder of the user's own
	const bool one_file = game.size() > 4 && _wcsicmp(game.c_str() + game.size() - 4, L".zip") == 0 && is_file(game);
	if (game.empty() || (!one_file && !is_file(game + (info.bundle ? L"\\mpf_config.bundle" : L"\\config\\config.yaml")))) {
		error = std::string("the game's set is not there (its zip, or a folder with ") + (info.bundle ? "mpf_config.bundle" : "config\\config.yaml") + "): "
			+ (info.pack && *info.pack ? info.pack : "(none)");
		return false;
	}
	if (!info.state || !*info.state) { error = "the game has no folder for what it writes (PinMAME's NVRAM folder)"; return false; }
	const std::wstring python = find_mpf(version);
	if (python.empty()) { error = "MPF " + version + " is not beside VPMU (mpf\\" + version + "\\python.exe): in the VPMU app, Games, its Install puts it there"; return false; }
	const std::wstring mpf = library_folder() + L"\\mpf\\", launcher = mpf + L"vpmu_mpf.py";
	if (!is_file(launcher) || !is_file(mpf + L"vpmu_fast_link\\protocol_vpmu.py")) { error = "vpmu_mpf.py and vpmu_fast_link are not beside the library (mpf\\)"; return false; }
	if (one_file && (!is_file(mpf + L"vpmu_set_zip.py") || !is_file(mpf + L"vpmu_mpf_zip.dll"))) {
		error = "vpmu_set_zip.py and vpmu_mpf_zip.dll are not beside the library (mpf\\): the game cannot run from its zip";
		return false;
	}
	if (info.bundle && !is_file(mpf + L"vpmu_mpf_bundle.py")) { error = "vpmu_mpf_bundle.py is not beside the library (mpf\\)"; return false; }

	const std::wstring state = widen(info.state), work = state + L"\\vpmu";
	for (const wchar_t *d : { L"\\data", L"\\temp", L"\\local", L"\\appdata", L"\\kivy", L"\\zip" })
		if (!make_dirs(work + d)) { error = "the game's state folder cannot be made: " + std::string(info.state); return false; }
	// MPF splits -c's list at commas (and at spaces outside braces, if it holds a brace)
	const std::wstring config = work + L"\\vpmu_mpf.yaml";
	if (config.find_first_of(L",{") != std::wstring::npos) { error = "MPF cannot be given a file in " + narrow(work) + ": its path holds a comma or a brace"; return false; }

	// ours, read after the game's own config: its FAST ports are the links; MPF's four data files are below the
	// state folder; no crash report goes anywhere (else MPF asks, on a console no one sees). A bundle game's is put over its
	// bundles by the launcher; its data files stay where it has them, in its machine folder, so with what its own code
	// writes there: for a zip, below the state folder too
	std::string yaml = info.bundle ? "# VPMU's, which vpmu_mpf_bundle.py puts over the game's bundles: the board's port is VPMU's link\n"
		"lisy:\n    connection: serial\n    port: vpmu://net\nmpf:\n    report_crashes: never\n" : "#config_version=6\n"
		"# VPMU's, which MPF reads after the game's own config (vpmu_mpf.py ... -c config.yaml,<this file>): the game's\n"
		"# FAST ports are VPMU's links to its board, and what it keeps is below PinMAME's NVRAM folder\n"
		"fast:\n";
	for (int b = 0; b < k_buses && !info.bundle; b++) {
		if (!g_link.bus[b].used) continue;
		std::string bus = k_bus_name[b];
		for (char &c : bus) c = char(std::tolower(static_cast<unsigned char>(c)));
		yaml += "    " + bus + ":\n        port: vpmu://" + bus + "\n";
	}
	if (!info.bundle) {
		yaml += "mpf:\n    report_crashes: never\n    paths:\n";
		for (const char *f : { "audits", "machine_vars", "high_scores", "earnings" })
			yaml += std::string("        ") + f + ": " + yaml_path(work + L"\\data\\" + widen(f) + L".yaml") + "\n";
	}
	// MPF-MC's window: made left of every monitor, where the launcher keeps it (out of sight, never active, so no key
	// reaches the game's keyboard map); Esc does not end the game (Kivy's own setting, and MPF-MC's over it)
	const int left = GetSystemMetrics(SM_XVIRTUALSCREEN) - std::max(info.width, 640) - 64, top = GetSystemMetrics(SM_YVIRTUALSCREEN);
	yaml += "window:\n    left: " + std::to_string(left) + "\n    top: " + std::to_string(top) + "\n    exit_on_escape: false\n"
		// a cabinet's bundle asks for the whole monitor; and its older SDL knows no hint to be shown without the focus: made
		// hidden, the launcher shows it
		+ (info.bundle ? "    fullscreen: false\n    borderless: true\n" : "") +
		"kivy_config:\n    kivy:\n        exit_on_escape: false\n" + (info.bundle ? "    graphics:\n        window_state: hidden\n" : "");
	if (!write_file(config, yaml)) { error = "the game's state folder cannot be written: " + narrow(work); return false; }

	const std::string block = pictures_block(info);
	std::vector<wchar_t> env = environment({
		{ L"VPMU_FAST_LINKS", widen(links_env()) },
		{ L"VPMU_FAST_TOKEN", widen(g_link.token) },
		{ L"VPMU_FAST_FRAMES", widen(block) },   // the launcher, in MPF-MC's process: its window's pictures go there
		{ L"VPMU_FAST_SOUND", widen(sound_ring()) },   // and what MPF-MC plays, into PinMAME's sound
		{ L"VPMU_FAST_SOUND_LOG", work + L"\\sound.log" },
		{ L"VPMU_FAST_FRAMES_HZ", L"60" },
		{ L"VPMU_FAST_PARK", L"1" },             // and the window is kept out of sight, never active
		{ L"SDL_WINDOW_NO_ACTIVATION_WHEN_SHOWN", L"1" },   // SDL's hint: shown without taking the focus
		{ L"APPDATA", work + L"\\appdata" },
		{ L"LOCALAPPDATA", work + L"\\local" },
		{ L"TEMP", work + L"\\temp" },        // MPF's config cache
		{ L"TMP", work + L"\\temp" },
		{ L"KIVY_HOME", work + L"\\kivy" },   // MPF-MC's Kivy: its settings and logs
		// the set as one file: the launcher has MPF and MPF-MC read the zip as a folder (none for a folder's)
		{ L"VPMU_MPF_ZIP", one_file ? game : std::wstring() },
		{ L"VPMU_MPF_ZIP_WRITES", one_file ? work + L"\\zip" : std::wstring() },
		{ L"VPMU_MPF_BUNDLE", info.bundle ? config : std::wstring() },
		// the kit's own Python and packages, whatever the user's settings name
		{ L"PYTHONHOME", L"" },
		{ L"PYTHONPATH", L"" },
		{ L"PYTHONSTARTUP", L"" },
		{ L"PYTHONNOUSERSITE", L"1" },
		{ L"PYTHONUTF8", L"1" },              // text files are read as UTF-8, not in the PC's own code page
		{ L"PYTHONUNBUFFERED", L"1" },        // what it says reaches mpf_console.log before it ends
	});
	// the zip: named as the machine folder, the processes in the state folder's vpmu\; a folder: run in it, as mpf is
	const std::wstring cmd = L"\"" + python + L"\" \"" + launcher + L"\" both " + (one_file ? L"\"" + game + L"\" " : std::wstring())
		+ (info.bundle ? std::wstring(L"-P -t") : L"-t -c \"config.yaml," + config + L"\"") + L" -l \"" + work + L"\\mpf.log\" -L \"" + work + L"\\mpf_mc.log\"";
	if (!launch(python, cmd, one_file ? work : game, env, work + L"\\mpf_console.log", error)) { g_pictures.block.close(); return false; }
	g_proc.mpf = true;
	return true;
}

bool process_start(const fast_start_info &info, std::string &error)
{
	return info.mpf && *info.mpf ? process_start_mpf(info, error) : process_start_godot(info, error);
}

void process_stop()
{
	if (game_suspend(false)) logf("the game resumed to stop");
	{
		std::lock_guard<std::mutex> lk(g_pause.mu);
		g_pause.watch = false;
	}
	g_pause.last_pump = 0;
	if (g_proc.process) {
		// asked first, as closing its windows would (an MPF game's is MPF-MC's, and MPF stops with it); then the job
		// ends whatever is left
		if (WaitForSingleObject(g_proc.process, 0) == WAIT_TIMEOUT) {
			const std::vector<DWORD> pids = game_pids();
			EnumWindows(close_windows, LPARAM(&pids));
			DWORD code = 0;
			if (WaitForSingleObject(g_proc.process, g_proc.mpf ? 8000 : 3000) == WAIT_TIMEOUT) logf("the game did not close: stopped");
			else if (GetExitCodeProcess(g_proc.process, &code) && code >= 0xC0000000) logf("the game crashed as it closed (0x%08lX)", code);
		}
		if (g_proc.job) TerminateJobObject(g_proc.job, 1);
		else TerminateProcess(g_proc.process, 1);
		WaitForSingleObject(g_proc.process, 2000);
		std::lock_guard<std::mutex> lk(g_pause.mu);
		CloseHandle(g_proc.process);
		g_proc.process = nullptr;
	}
	if (g_proc.job) CloseHandle(g_proc.job);
	g_proc.job = nullptr;
	g_proc.pid = 0;
	g_proc.mpf = false;
	g_pictures.block.close();
	const std::string how = g_sound.close();
	if (!how.empty()) logf("%s", how.c_str());
}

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

#elif defined(__linux__)

bool process_start(const fast_start_info &info, std::string &error)
{
	if (info.mpf && *info.mpf) { error = "MPF's games run on Windows only for now"; return false; }
	if (!info.pack || !fast_linux::game::is_file(info.pack)) { error = std::string("the set is not there: ") + (info.pack ? info.pack : "(none)"); return false; }
	if (!info.state || !*info.state) { error = "the game has no folder for what it writes (PinMAME's NVRAM folder)"; return false; }
	fast_linux::setup s;
	s.pack = info.pack;
	s.state = info.state;
	s.version = info.godot ? info.godot : "";
	s.first = info.first ? info.first : "";
	s.width = info.width;
	s.height = info.height;
	s.links = links_env();
	s.token = g_link.token;
	s.frames = pictures_block(info);
	if (!g_game.start(s, error)) { g_pictures.block.close(); return false; }
	std::lock_guard<std::mutex> lk(g_pause.mu);
	g_pause.suspended = false;
	g_pause.watch = true;
	return true;
}

void process_stop()
{
	if (game_suspend(false)) logf("the game resumed to stop");
	{
		std::lock_guard<std::mutex> lk(g_pause.mu);
		g_pause.watch = false;
	}
	g_pause.last_pump = 0;
	g_game.stop();
	g_pictures.block.close();
}

int process_alive(std::string &reason)
{
	if (g_game.alive(reason)) return 1;
	const spooky_frames::Header *h = g_pictures.block.header();
	return h && !h->frames.load() && g_game.start_in_window(reason) ? 1 : 0;
}

#else

bool process_start(const fast_start_info &, std::string &error) { error = "FAST games run on Windows and Linux only for now"; return false; }
void process_stop() {}
int process_alive(std::string &reason) { reason = "not started"; return 0; }

#endif

} // namespace

extern "C" {

void fast_pinmame_set_log(fast_log_fn log) { g_log = log; }

static int start_game(const fast_start_info *info, char *error, int error_size)
{
	fast::machine m;
	fast::lisy_machine lisy;
	g_board.reset();
	g_lisy.reset();
	if (info->machine && fast::lisy_machine_named(info->machine, lisy)) {
		g_lisy.reset(new fast::lisy_board(lisy));
		g_lisy->log = [](const std::string &s) { logf("board: %s", s.c_str()); };
	} else if (!info->machine || !fast::machine_named(info->machine, m)) {
		snprintf(error, size_t(error_size), "the game's boards are ones VPMU does not know: %s", info->machine ? info->machine : "(none)");
		return 0;
	}
	if (!g_lisy) {
		g_board.reset(new fast::board(m));
		g_board->log = [](const std::string &s) { logf("board: %s", s.c_str()); };
	}
	g_pictures.screens = std::min(std::max(info->screens, 0), FAST_MAX_SCREENS);
	for (int i = 0; i < g_pictures.screens; i++) {
		g_pictures.screen[i] = screen_state();
		g_pictures.screen[i].r = { info->screen[i].x, info->screen[i].y, info->screen[i].width, info->screen[i].height, info->screen[i].mirrored != 0 };
	}
	if (info->start && *info->start) {
		std::string bad = "this build of VPMU has no ELF host for the game's programs";
#ifdef FAST_PROGRAMS
		if (program_start(*info, bad)) return 1;
		program_stop();
#endif
		snprintf(error, size_t(error_size), "%s", bad.c_str());
		return 0;
	}
	std::string why;
	// the buses the machine has: the Neuron's NET; EXP for its expansion boards; Fathom's legacy RGB and SEG ports;
	// Barrels of Fun's mech board (Dune, Winchester: never Labyrinth, which takes any port it is offered as NET)
	const bool used[k_buses] = { true, g_board && g_board->exp_boards() > 0, g_board && g_board->has_rgb(), g_board && g_board->has_seg(),
		g_board && g_board->has_mech() };
	if (!link_open(used, why)) {
		link_close();
		snprintf(error, size_t(error_size), "%s", why.c_str());
		return 0;
	}
	std::string listening;
	for (int b = 0; b < k_buses; b++)
		if (g_link.bus[b].used) listening += (listening.empty() ? "" : ", ") + std::string(k_bus_name[b]) + " " + std::to_string(g_link.bus[b].port);
	logf("the board's links listen on 127.0.0.1: %s", listening.c_str());
	if (process_start(*info, why)) return 1;
	link_close();
	snprintf(error, size_t(error_size), "%s", why.c_str());
	return 0;
}

int fast_pinmame_start(const fast_start_info *info, char *error, int error_size)
{
#ifdef _WIN32
	// apart from this computer (vpmu_container.h); when that cannot be, or the game does not start so, as it did before
	const std::wstring pack = widen(info->pack ? info->pack : ""), state = widen(info->state ? info->state : "");
	logf("%s", vpmu_container::enter(pack, std::wstring(), state, library_folder(),
		info->start && *info->start ? std::vector<std::wstring> { L"elf_host.exe" }
		: info->mpf && *info->mpf ? std::vector<std::wstring> { L"mpf" } : std::vector<std::wstring> { L"godot" }).c_str());
	if (start_game(info, error, error_size)) return 1;
	if (!vpmu_container::game().is_open()) return 0;
	logf("the game does not start apart from this computer (%s): once more, as it did before", error);
	fast_pinmame_stop();
#endif
	return start_game(info, error, error_size);
}

void fast_pinmame_stop(void)
{
#ifdef FAST_PROGRAMS
	program_stop();
#endif
	process_stop();
	link_close();
#ifdef _WIN32
	vpmu_container::game().close();
#endif
	g_board.reset();
	g_lisy.reset();
}

int fast_pinmame_running(char *reason, int reason_size)
{
#ifdef FAST_PROGRAMS
	if (g_program) {
		std::string ended;
		if (g_program->game->running(ended)) return 1;
		snprintf(reason, size_t(reason_size), "%s", ended.c_str());
		return 0;
	}
#endif
	std::string why;
	if (process_alive(why)) return 1;
	snprintf(reason, size_t(reason_size), "%s", why.c_str());
	return 0;
}

int fast_pinmame_preparing(char *what, int what_size)
{
#ifdef FAST_PROGRAMS
	const int percent = g_program ? g_program->game->preparing() : -1;
	if (percent >= 0) snprintf(what, size_t(what_size), "unpacking the set (its zip's first run): %d%%", percent);
	return percent;
#else
	(void)what; (void)what_size;
	return -1;
#endif
}

int fast_pinmame_sound(short *left, short *right, int frames)
{
#ifdef FAST_PROGRAMS
	if (g_program) return g_program->game->sound(left, right, frames) ? 1 : 0;
#endif
#ifdef _WIN32
	return g_sound.read(left, right, frames, false) ? 1 : 0;
#else
	(void)left; (void)right; (void)frames;
	return 0;
#endif
}

void fast_pinmame_pump(double now_ms)
{
	if (!g_board && !g_lisy) return;
#ifdef FAST_PROGRAMS
	if (g_program) { program_pump(now_ms); return; }
#endif
	// the machine runs: so does the game
	g_pause.last_pump = tick_ms();
	const bool resumed = game_suspend(false);
	std::vector<uint8_t> in[k_buses];
	std::vector<std::string> notes;
	{
		std::lock_guard<std::mutex> lk(g_link.mu);
		for (int b = 0; b < k_buses; b++) in[b].swap(g_link.bus[b].incoming);
		notes.swap(g_link.notes);
	}
	for (const std::string &n : notes) logf("%s", n.c_str());   // the pause's note among them, before its end
	if (resumed) logf("the machine runs again: the game resumed (pause %llu)", (unsigned long long)g_pause.pauses);
	std::string say[k_buses];
	if (g_lisy) {
		if (!in[k_net].empty()) g_lisy->write(in[k_net].data(), in[k_net].size(), now_ms);
		say[k_net] = g_lisy->take();
	} else {
		if (!in[k_net].empty()) g_board->net_write(in[k_net].data(), in[k_net].size(), now_ms);
		if (!in[k_exp].empty()) g_board->exp_write(in[k_exp].data(), in[k_exp].size(), now_ms);
		if (!in[k_rgb].empty()) g_board->rgb_write(in[k_rgb].data(), in[k_rgb].size(), now_ms);
		if (!in[k_seg].empty()) g_board->seg_write(in[k_seg].data(), in[k_seg].size(), now_ms);
		if (!in[k_mech].empty()) g_board->mech_write(in[k_mech].data(), in[k_mech].size(), now_ms);
		g_board->tick(now_ms);
		say[k_net] = g_board->net_take();
		say[k_exp] = g_board->exp_take();
		say[k_rgb] = g_board->rgb_take();
		say[k_seg] = g_board->seg_take();
		say[k_mech] = g_board->mech_take(now_ms);
	}
	std::lock_guard<std::mutex> lk(g_link.mu);
	for (int b = 0; b < k_buses; b++) {
		const socket_t s = g_link.bus[b].client;
		if (say[b].empty() || s == k_none) continue;
		size_t sent = 0;
		while (sent < say[b].size()) {
			const int n = int(send(s, say[b].data() + sent, int(say[b].size() - sent), k_send_flags));
			if (n <= 0) break;
			sent += size_t(n);
		}
		g_link.bus[b].bytes_out += sent;
	}
}

int fast_pinmame_switches(void) { return g_lisy ? g_lisy->switches() : g_board ? g_board->switches() : 0; }
int fast_pinmame_drivers(void) { return g_lisy ? g_lisy->solenoids() : g_board ? g_board->drivers() : 0; }
void fast_pinmame_set_switch(int number, int active, double now_ms)
{
	if (g_lisy) g_lisy->set_active(number, active != 0, now_ms);
	else if (g_board) g_board->set_active(number, active != 0, now_ms);
}
int fast_pinmame_driver_on(int number, double now_ms)
{
	return g_lisy ? g_lisy->level(number, now_ms) > 0 : g_board && g_board->driver_on(number, now_ms) ? 1 : 0;
}
unsigned fast_pinmame_driver_pulses(int number) { return g_lisy ? g_lisy->take_pulses(number) : g_board ? g_board->take_pulses(number) : 0; }
int fast_pinmame_watchdog(double now_ms)
{
	return g_lisy ? g_lisy->watchdog_running(now_ms) : g_board && g_board->watchdog_running(now_ms) ? 1 : 0;
}
int fast_pinmame_exp_boards(void) { return g_board ? g_board->exp_boards() : 0; }
int fast_pinmame_exp_leds(int board) { return g_board ? g_board->exp_leds(board) : 0; }
unsigned fast_pinmame_led(int board, int index) { return g_board ? g_board->led(board, index) : 0; }
int fast_pinmame_exp_motors(int board) { return g_board ? g_board->exp_motors(board) : 0; }
int fast_pinmame_motor(int board, int index) { return g_board ? g_board->motor(board, index) : -1; }
int fast_pinmame_motor_run(int board, int index, double now_ms) { return g_board ? g_board->motor_run(board, index, now_ms) : 0; }
int fast_pinmame_own_switch(int i) { return g_board ? g_board->own_switch(i) : -1; }
int fast_pinmame_switch(int number) { return g_lisy ? g_lisy->switch_active(number) : g_board && g_board->switch_active(number) ? 1 : 0; }
int fast_pinmame_mech_steppers(void) { return g_board ? g_board->mech_steppers() : 0; }
double fast_pinmame_mech_position(int stepper) { return g_board ? g_board->mech_position(stepper) : 0; }
int fast_pinmame_mech_on(char kind, int id, double now_ms) { return g_board && g_board->mech_on(kind, id, now_ms) ? 1 : 0; }
unsigned fast_pinmame_mech_fires(char kind, int id) { return g_board ? g_board->mech_take_fires(kind, id) : 0; }
int fast_pinmame_rgb_leds(void) { return g_lisy ? g_lisy->lamps() / 3 : g_board ? g_board->rgb_leds() : 0; }
unsigned fast_pinmame_rgb_led(int index, double now_ms)
{
	if (!g_lisy) return g_board ? g_board->rgb_led(index) : 0;
	unsigned rgb = 0;
	for (int c = 0; c < 3; c++) rgb = rgb << 8 | unsigned(g_lisy->lamp(3 * index + c, now_ms) * 255 + 0.5);
	return rgb;
}
int fast_pinmame_seg_displays(void) { return g_board ? g_board->seg_displays() : 0; }
int fast_pinmame_seg_digits(int display) { return g_board ? g_board->seg_digits(display) : 0; }

int fast_pinmame_seg(int display, int digit, fast_seg_digit *out)
{
	if (!g_board || !out || digit < 0 || digit >= g_board->seg_digits(display)) return 0;
	const fast::seg_digit d = g_board->seg(display, digit);
	out->c = d.c;
	out->dot = d.dot ? 1 : 0;
	out->comma = d.comma ? 1 : 0;
	out->colour = d.colour;
	return 1;
}

int fast_pinmame_screen(int screen, unsigned int *dst, int dst_pitch, int width, int height)
{
	if (screen < 0 || screen >= g_pictures.screens) return -1;
#ifdef FAST_PROGRAMS
	if (g_program) {
		const int got = g_program->game->frame(reinterpret_cast<uint32_t *>(dst), dst_pitch, width, height, screen);
		if (got > 0) g_program->shown[screen]++;
		return got;
	}
#endif
	screen_state &s = g_pictures.screen[screen];
	const int r = fast_frames::read_rect(g_pictures.block.header(), s.seen, s.r, g_pictures.width, g_pictures.height,
		reinterpret_cast<uint32_t *>(dst), dst_pitch, width, height);
	if (r > 0) {
		s.taken++;
		if (all_black(reinterpret_cast<const uint32_t *>(dst), dst_pitch, width, height)) s.black++;
	}
	return r;
}

void fast_pinmame_counters(char *buffer, int size)
{
	int n = 0;
#ifdef FAST_PROGRAMS
	if (g_program) {
		const auto a = g_program->net.get_stats(), b = g_program->exp.get_stats();
		n = snprintf(buffer, size_t(size), "NET %s (%llu connects), %llu bytes in, %llu out; EXP %s, %llu in, %llu out; %s; %s", a.up ? "up" : "down",
			(unsigned long long)a.connects, (unsigned long long)a.bytes_in, (unsigned long long)a.bytes_out, b.up ? "up" : "down",
			(unsigned long long)b.bytes_in, (unsigned long long)b.bytes_out, g_board ? g_board->summary().c_str() : "", g_program->game->describe().c_str());
		return;
	}
#endif
	{
		std::lock_guard<std::mutex> lk(g_link.mu);
		for (int b = 0; b < k_buses && n >= 0 && n < size; b++) {
			const bus_state &s = g_link.bus[b];
			if (!s.used) continue;
			n += snprintf(buffer + n, size_t(size - n), "%s%s %s (%llu connects), %llu bytes in, %llu out", n ? "; " : "", k_bus_name[b],
				s.client != k_none ? "up" : "down", (unsigned long long)s.connects, (unsigned long long)s.bytes_in,
				(unsigned long long)s.bytes_out);
		}
		if (g_link.refused && n >= 0 && n < size) n += snprintf(buffer + n, size_t(size - n), "; %llu refused", (unsigned long long)g_link.refused);
	}
	if (n >= 0 && n < size && (g_lisy || g_board))
		n += snprintf(buffer + n, size_t(size - n), "%s%s", n ? "; " : "", (g_lisy ? g_lisy->summary() : g_board->summary()).c_str());
	const spooky_frames::Header *h = g_pictures.block.header();
	if (n >= 0 && n < size) n += snprintf(buffer + n, size_t(size - n), "%spictures %u from the game", n ? "; " : "", h ? h->frames.load() : 0u);
	for (int i = 0; i < g_pictures.screens && n >= 0 && n < size; i++)
		n += snprintf(buffer + n, size_t(size - n), ", screen %d %llu shown, %llu of them black", i, (unsigned long long)g_pictures.screen[i].taken,
			(unsigned long long)g_pictures.screen[i].black);
	if (size > 0 && n <= 0) buffer[0] = 0;
}

} // extern "C"
