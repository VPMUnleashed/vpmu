// license:BSD-3-Clause

// PinMAME FAST subsystem - the board, its links to the game, and the game's process (see fast_public.h)
//
// The game opens the FAST Neuron's two serial ports, NET and EXP, through the SerialPort class our GDExtension
// (gd/fast_serial_gd.cpp) gives the engine: each port is a TCP connection to 127.0.0.1, where this library listens
// on a port of the system's choosing for each bus. The extension proves it is ours with the token it was started
// with, "<token> <bus>" as its first line, so nothing else on the machine can talk to the board. The game may close
// a port and open it again: a new connection with the token replaces the old one. The game's process runs in a job
// object that ends with this library, so it never outlives the machine.
//
// The engine is Godot's own, untouched. It starts in a folder of ours (the state folder's vpmu\game\), whose
// .godot\extension_list.cfg names the extension, and opens the set as its main pack. What the game writes (user://)
// goes below the state folder, as APPDATA.

#include "fast_public.h"
#include "fast_board.h"
#include "fast_frames.h"

#include <algorithm>
#include <atomic>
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
#pragma comment(lib, "ws2_32.lib")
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

// the screens: rectangles of the game's window, each read out of the one frame block
struct screen_state {
	fast_frames::rect r{};
	uint32_t seen = 0;
	uint64_t taken = 0;
};
struct pictures_state {
	spooky_frames::Mapping block;
	int width = 0, height = 0;   // the game's window, as it asks for it
	int screens = 0;
	screen_state screen[FAST_MAX_SCREENS];
} g_pictures;

#ifdef _WIN32

uint64_t tick_ms()
{
	return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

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

// ---------------------------------------------------------------------------------------------------- the links
// one a bus, each its own listener: what the game writes on it, kept for the machine's thread
enum { k_net, k_exp, k_buses };
const char *const k_bus_name[k_buses] = { "NET", "EXP" };

struct bus_state {
	SOCKET listener = INVALID_SOCKET;
	SOCKET client = INVALID_SOCKET;   // once it gave the token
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

// --- the game's process
struct process_state {
	HANDLE job = nullptr, process = nullptr;
	DWORD pid = 0;
} g_proc;

// --- the machine's pause: the game stops with it
// The game keeps its own clock, so stopping PinMAME's machine (VPX's pause, a debugger) does not stop it; its
// watchdog on the board would run out. Once no pump has run for k_pause_after_ms the machine is paused: the link's
// thread suspends the game's process, and the next pump resumes it (as Spooky's)
constexpr uint64_t k_pause_after_ms = 250;
struct pause_state {
	std::mutex mu;
	std::atomic<uint64_t> last_pump{ 0 };
	bool watch = false, suspended = false;
	uint64_t pauses = 0;
} g_pause;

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
	g_pause.suspended = on;
	if (on) g_pause.pauses++;
	return true;
}

// the first line a new connection sends: "<token> <bus>", within two seconds. Which bus, -1 for none
int check_token(SOCKET s)
{
	std::string got;
	const uint64_t until = tick_ms() + 2000;
	while (got.size() < 128 && tick_ms() < until) {
		fd_set rd;
		FD_ZERO(&rd);
		FD_SET(s, &rd);
		timeval tv{ 0, 50000 };
		if (select(0, &rd, nullptr, nullptr, &tv) <= 0) continue;
		char c;
		if (recv(s, &c, 1, 0) != 1) return -1;
		if (c == '\n') {
			for (int b = 0; b < k_buses; b++)
				if (got == g_link.token + " " + k_bus_name[b]) return b;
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
		SOCKET clients[k_buses];
		{
			std::lock_guard<std::mutex> lk(g_link.mu);
			for (int b = 0; b < k_buses; b++) clients[b] = g_link.bus[b].client;
		}
		for (int b = 0; b < k_buses; b++) {
			FD_SET(g_link.bus[b].listener, &rd);
			if (clients[b] != INVALID_SOCKET) FD_SET(clients[b], &rd);
		}
		timeval tv{ 0, 20000 };
		const int ready = select(0, &rd, nullptr, nullptr, &tv);
		const uint64_t last = g_pause.last_pump;
		if (last && tick_ms() - last > k_pause_after_ms && game_suspend(true)) note("the machine is paused: the game is suspended with it");
		if (ready <= 0) continue;
		for (int b = 0; b < k_buses; b++) {
			if (FD_ISSET(g_link.bus[b].listener, &rd)) {
				SOCKET s = accept(g_link.bus[b].listener, nullptr, nullptr);
				if (s == INVALID_SOCKET) continue;
				const int which = check_token(s);
				if (which != b) {
					closesocket(s);
					std::lock_guard<std::mutex> lk(g_link.mu);
					g_link.refused++;
					continue;
				}
				BOOL nd = TRUE;
				setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&nd), sizeof nd);
				SOCKET old;
				{
					std::lock_guard<std::mutex> lk(g_link.mu);
					old = g_link.bus[b].client;
					g_link.bus[b].client = s;
					g_link.bus[b].incoming.clear();
					g_link.bus[b].connects++;
				}
				if (old != INVALID_SOCKET) closesocket(old);
				note(std::string("the game opened ") + k_bus_name[b] + (old != INVALID_SOCKET ? " again (the old link is closed)" : ""));
				clients[b] = INVALID_SOCKET;   // read the new one on the next round
			}
			const SOCKET client = clients[b];
			if (client == INVALID_SOCKET || !FD_ISSET(client, &rd)) continue;
			const int n = recv(client, buf.data(), int(buf.size()), 0);
			std::lock_guard<std::mutex> lk(g_link.mu);
			if (g_link.bus[b].client != client) continue;
			if (n > 0) {
				g_link.bus[b].incoming.insert(g_link.bus[b].incoming.end(), buf.begin(), buf.begin() + n);
				g_link.bus[b].bytes_in += unsigned(n);
			} else {
				closesocket(client);
				g_link.bus[b].client = INVALID_SOCKET;
				g_link.notes.push_back(std::string("the game closed ") + k_bus_name[b]);
			}
		}
	}
}

bool link_open(std::string &error)
{
	if (!g_link.wsa) {
		WSADATA wsa;
		if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) { error = "Winsock does not start"; return false; }
		g_link.wsa = true;
	}
	for (bus_state &b : g_link.bus) {
		b = bus_state();
		b.listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		sockaddr_in a{};
		a.sin_family = AF_INET;
		a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		a.sin_port = 0;
		int len = sizeof a;
		if (b.listener == INVALID_SOCKET || bind(b.listener, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0 || listen(b.listener, 4) != 0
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
		if (b.client != INVALID_SOCKET) closesocket(b.client);
		if (b.listener != INVALID_SOCKET) closesocket(b.listener);
		b.client = b.listener = INVALID_SOCKET;
		b.incoming.clear();
	}
	g_link.notes.clear();
}

// ---------------------------------------------------------------------------------------------------- the files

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

BOOL CALLBACK close_windows(HWND w, LPARAM pid)
{
	DWORD owner = 0;
	GetWindowThreadProcessId(w, &owner);
	if (owner == DWORD(pid)) PostMessageW(w, WM_CLOSE, 0, 0);
	return TRUE;
}

// ---------------------------------------------------------------------------------------------------- the game

bool process_start(const fast_start_info &info, std::string &error)
{
	if (!info.pack || !*info.pack || !is_file(widen(info.pack))) { error = std::string("the set is not there: ") + (info.pack ? info.pack : "(none)"); return false; }
	if (!info.state || !*info.state) { error = "the game has no folder for what it writes (PinMAME's NVRAM folder)"; return false; }
	const std::string version = info.godot ? info.godot : "";
	const std::wstring engine = find_engine(version);
	if (engine.empty()) { error = "Godot " + version + " is not beside VPMU (godot\\" + version + "\\): VPMU's ROM builder puts it there"; return false; }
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

	// the frame block: room for the game's window at half as big again (the system's display scale)
	static unsigned made = 0;
	const std::string block = "vpmu_fast_frames_" + std::to_string(GetCurrentProcessId()) + "_" + std::to_string(++made);
	const uint32_t room = uint32_t(std::max(info.width, 640) * 3 / 2) * uint32_t(std::max(info.height, 480) * 3 / 2) * 4;
	g_pictures.width = info.width;
	g_pictures.height = info.height;
	const bool pictures = g_pictures.block.create(block, room);
	if (!pictures) logf("no block for the game's pictures: its screens stay black");

	char links[96];
	snprintf(links, sizeof links, "NET=127.0.0.1:%d;EXP=127.0.0.1:%d", g_link.bus[k_net].port, g_link.bus[k_exp].port);
	std::vector<wchar_t> env = environment({
		{ L"VPMU_FAST_LINKS", widen(links) },
		{ L"VPMU_FAST_TOKEN", widen(g_link.token) },
		{ L"VPMU_FAST_GD_LOG", work + L"\\vpmu_fast_gd.log" },
		{ L"VPMU_FAST_FRAMES", pictures ? widen(block) : std::wstring() },
		// PinMAME shows 60 frames a second: a picture costs the game's render thread ~4 ms, so no more than that
		{ L"VPMU_FAST_FRAMES_HZ", L"60" },
		{ L"VPMU_FAST_PARK", L"1" },
		{ L"APPDATA", state },
		{ L"LOCALAPPDATA", work + L"\\local" },
		{ L"TEMP", work + L"\\temp" },
		{ L"TMP", work + L"\\temp" },
	});
	DeleteFileW((work + L"\\vpmu_fast_gd.log").c_str());

	SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
	HANDLE out = CreateFileW((work + L"\\godot.log").c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	g_proc.job = CreateJobObjectW(nullptr, nullptr);
	if (g_proc.job) {
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
		li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		SetInformationJobObject(g_proc.job, JobObjectExtendedLimitInformation, &li, sizeof li);
	}
	std::wstring cmd = L"\"" + engine + L"\" --path \"" + game + L"\" --main-pack \"" + pack + L"\"";
	STARTUPINFOW si{};
	si.cb = sizeof si;
	if (out != INVALID_HANDLE_VALUE) {
		si.dwFlags = STARTF_USESTDHANDLES;
		si.hStdInput = nullptr;
		si.hStdOutput = si.hStdError = out;
	}
	PROCESS_INFORMATION pi{};
	const BOOL started = CreateProcessW(engine.c_str(), &cmd[0], nullptr, nullptr, out != INVALID_HANDLE_VALUE, CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED | CREATE_NO_WINDOW,
		env.data(), game.c_str(), &si, &pi);
	if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
	if (!started) {
		char e[80];
		snprintf(e, sizeof e, "the game does not start (error %lu)", GetLastError());
		error = e;
		if (g_proc.job) CloseHandle(g_proc.job);
		g_proc.job = nullptr;
		g_pictures.block.close();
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

void process_stop()
{
	if (game_suspend(false)) logf("the game resumed to stop");
	{
		std::lock_guard<std::mutex> lk(g_pause.mu);
		g_pause.watch = false;
	}
	g_pause.last_pump = 0;
	if (g_proc.process) {
		// asked first, as closing its window would; then the job ends whatever is left
		if (WaitForSingleObject(g_proc.process, 0) == WAIT_TIMEOUT) {
			EnumWindows(close_windows, LPARAM(g_proc.pid));
			if (WaitForSingleObject(g_proc.process, 3000) == WAIT_TIMEOUT) logf("the game did not close: stopped");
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
	g_pictures.block.close();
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

#endif // _WIN32

} // namespace

extern "C" {

void fast_pinmame_set_log(fast_log_fn log) { g_log = log; }

int fast_pinmame_start(const fast_start_info *info, char *error, int error_size)
{
	if (!info->machine || std::strcmp(info->machine, "labyrinth") != 0) {
		snprintf(error, size_t(error_size), "the game's boards are ones VPMU does not know: %s", info->machine ? info->machine : "(none)");
		return 0;
	}
	g_board.reset(new fast::board(fast::labyrinth_machine()));
	g_board->log = [](const std::string &s) { logf("board: %s", s.c_str()); };
	g_pictures.screens = std::min(std::max(info->screens, 0), FAST_MAX_SCREENS);
	for (int i = 0; i < g_pictures.screens; i++) {
		g_pictures.screen[i] = screen_state();
		g_pictures.screen[i].r = { info->screen[i].x, info->screen[i].y, info->screen[i].width, info->screen[i].height };
	}
#ifdef _WIN32
	std::string why;
	if (!link_open(why)) {
		link_close();
		snprintf(error, size_t(error_size), "%s", why.c_str());
		return 0;
	}
	logf("the board's links listen on 127.0.0.1: NET %d, EXP %d", g_link.bus[k_net].port, g_link.bus[k_exp].port);
	if (process_start(*info, why)) return 1;
	link_close();
	snprintf(error, size_t(error_size), "%s", why.c_str());
	return 0;
#else
	snprintf(error, size_t(error_size), "FAST games run on Windows only for now");
	return 0;
#endif
}

void fast_pinmame_stop(void)
{
#ifdef _WIN32
	process_stop();
	link_close();
#endif
	g_board.reset();
}

int fast_pinmame_running(char *reason, int reason_size)
{
#ifdef _WIN32
	std::string why;
	if (process_alive(why)) return 1;
	snprintf(reason, size_t(reason_size), "%s", why.c_str());
#else
	snprintf(reason, size_t(reason_size), "FAST games run on Windows only for now");
#endif
	return 0;
}

void fast_pinmame_pump(double now_ms)
{
	if (!g_board) return;
#ifdef _WIN32
	// the machine runs: so does the game
	g_pause.last_pump = tick_ms();
	if (game_suspend(false)) logf("the machine runs again: the game resumed (pause %llu)", (unsigned long long)g_pause.pauses);
	std::vector<uint8_t> in[k_buses];
	std::vector<std::string> notes;
	{
		std::lock_guard<std::mutex> lk(g_link.mu);
		for (int b = 0; b < k_buses; b++) in[b].swap(g_link.bus[b].incoming);
		notes.swap(g_link.notes);
	}
	for (const std::string &n : notes) logf("%s", n.c_str());
	if (!in[k_net].empty()) g_board->net_write(in[k_net].data(), in[k_net].size(), now_ms);
	if (!in[k_exp].empty()) g_board->exp_write(in[k_exp].data(), in[k_exp].size(), now_ms);
	const std::string say[k_buses] = { g_board->net_take(), g_board->exp_take() };
	std::lock_guard<std::mutex> lk(g_link.mu);
	for (int b = 0; b < k_buses; b++) {
		const SOCKET s = g_link.bus[b].client;
		if (say[b].empty() || s == INVALID_SOCKET) continue;
		size_t sent = 0;
		while (sent < say[b].size()) {
			const int n = send(s, say[b].data() + sent, int(say[b].size() - sent), 0);
			if (n <= 0) break;
			sent += size_t(n);
		}
		g_link.bus[b].bytes_out += sent;
	}
#else
	(void)now_ms;
#endif
}

int fast_pinmame_switches(void) { return g_board ? g_board->switches() : 0; }
int fast_pinmame_drivers(void) { return g_board ? g_board->drivers() : 0; }
void fast_pinmame_set_switch(int number, int active, double now_ms) { if (g_board) g_board->set_active(number, active != 0, now_ms); }
int fast_pinmame_driver_on(int number, double now_ms) { return g_board && g_board->driver_on(number, now_ms) ? 1 : 0; }
unsigned fast_pinmame_driver_pulses(int number) { return g_board ? g_board->take_pulses(number) : 0; }
int fast_pinmame_watchdog(double now_ms) { return g_board && g_board->watchdog_running(now_ms) ? 1 : 0; }
int fast_pinmame_exp_boards(void) { return g_board ? g_board->exp_boards() : 0; }
int fast_pinmame_exp_leds(int board) { return g_board ? g_board->exp_leds(board) : 0; }
unsigned fast_pinmame_led(int board, int index) { return g_board ? g_board->led(board, index) : 0; }
int fast_pinmame_exp_motors(int board) { return g_board ? g_board->exp_motors(board) : 0; }
int fast_pinmame_motor(int board, int index) { return g_board ? g_board->motor(board, index) : -1; }

int fast_pinmame_screen(int screen, unsigned int *dst, int dst_pitch, int width, int height)
{
	if (screen < 0 || screen >= g_pictures.screens) return -1;
	screen_state &s = g_pictures.screen[screen];
	const int r = fast_frames::read_rect(g_pictures.block.header(), s.seen, s.r, g_pictures.width, g_pictures.height,
		reinterpret_cast<uint32_t *>(dst), dst_pitch, width, height);
	if (r > 0) s.taken++;
	return r;
}

void fast_pinmame_counters(char *buffer, int size)
{
	int n = 0;
#ifdef _WIN32
	{
		std::lock_guard<std::mutex> lk(g_link.mu);
		for (int b = 0; b < k_buses && n >= 0 && n < size; b++) {
			const bus_state &s = g_link.bus[b];
			n += snprintf(buffer + n, size_t(size - n), "%s%s %s (%llu connects), %llu bytes in, %llu out", b ? "; " : "", k_bus_name[b],
				s.client != INVALID_SOCKET ? "up" : "down", (unsigned long long)s.connects, (unsigned long long)s.bytes_in,
				(unsigned long long)s.bytes_out);
		}
		if (g_link.refused && n >= 0 && n < size) n += snprintf(buffer + n, size_t(size - n), "; %llu refused", (unsigned long long)g_link.refused);
	}
#endif
	if (n >= 0 && n < size && g_board) n += snprintf(buffer + n, size_t(size - n), "%s%s", n ? "; " : "", g_board->summary().c_str());
	const spooky_frames::Header *h = g_pictures.block.header();
	if (n >= 0 && n < size) n += snprintf(buffer + n, size_t(size - n), "%spictures %u from the game", n ? "; " : "", h ? h->frames.load() : 0u);
	for (int i = 0; i < g_pictures.screens && n >= 0 && n < size; i++)
		n += snprintf(buffer + n, size_t(size - n), ", screen %d %llu shown", i, (unsigned long long)g_pictures.screen[i].taken);
	if (size > 0 && n <= 0) buffer[0] = 0;
}

} // extern "C"
