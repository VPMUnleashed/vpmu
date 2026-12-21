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

#include "spooky_public.h"
#include "spooky_warden.h"
#include "spooky_frames.h"
#include "spooky_unpack.h"

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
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
spooky_warden g_board;
double g_now = 0;

// the game's LCD: the block its host puts each frame in (spooky_frames.h), made before the game starts
spooky_frames::Mapping g_frames;
uint32_t g_frames_seen = 0;     // the block's frame count at the last frame taken
uint64_t g_frames_taken = 0;

// the set's zip, unpacked once into its folder (spooky_unpack.h)
spooky_unpack::set_unpack g_unpack;

// what start() was given, kept for a start after the unpack
struct start_copy {
	std::string set, zip, state, player, folders, unity_args, unity;
	bool one_file = false;   // Windows: the game runs from the zip as it is (spooky_unpack::one_file)
	int width = 0, height = 0, fullscreen = 0;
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
struct link_state {
	SOCKET listener = INVALID_SOCKET;
	SOCKET client = INVALID_SOCKET;   // the game's, once it gave the token
	int port = 0;
	std::string token;
	std::mutex mu;                    // client, incoming, notes
	std::vector<uint8_t> incoming;
	std::vector<std::string> notes;   // log lines from the link's thread, logged by the machine's
	bool fresh = false;               // a new connection since the last pump
	std::atomic<bool> run { false };
	std::thread thread;
	uint64_t bytes_in = 0, bytes_out = 0, connects = 0, refused = 0;
} g_link;

// --- the game's process
#ifdef _WIN32
struct process_state {
	HANDLE job = nullptr, process = nullptr;
	DWORD pid = 0;
	bool wsa = false;
} g_proc;
#else
struct process_state {
	pid_t pid = 0;        // the game's, and its process group's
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
	g_pause.suspended = on;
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
	if (on) g_pause.pauses++;
	return true;
}
#endif

// from the link's thread
void pause_watch()
{
	const uint64_t last = g_pause.last_pump;
	if (last && tick_ms() - last > k_pause_after_ms && game_suspend(true))
		note("the machine is paused: the game is suspended with it");
}

// the first line a new connection sends must be the token; it has two seconds
bool check_token(SOCKET s)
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
		if (recv(s, &c, 1, 0) != 1) return false;
		if (c == '\n') return got == g_link.token;
		got += c;
	}
	return false;
}

void link_thread()
{
	std::vector<uint8_t> buf(4096);
	while (g_link.run) {
		fd_set rd;
		FD_ZERO(&rd);
		FD_SET(g_link.listener, &rd);
		SOCKET client;
		{
			std::lock_guard<std::mutex> lk(g_link.mu);
			client = g_link.client;
		}
		if (client != INVALID_SOCKET) FD_SET(client, &rd);
		timeval tv { 0, 20000 };
		const int top = int(client != INVALID_SOCKET && client > g_link.listener ? client : g_link.listener);
		const int ready = select(top + 1, &rd, nullptr, nullptr, &tv);
		pause_watch();
		if (ready <= 0) continue;
		if (FD_ISSET(g_link.listener, &rd)) {
			SOCKET s = accept(g_link.listener, nullptr, nullptr);
			if (s != INVALID_SOCKET) {
				if (check_token(s)) {
					int nd = 1;
					setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&nd), sizeof nd);
#ifdef SO_NOSIGPIPE
					setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &nd, sizeof nd);
#endif
					SOCKET old;
					{
						std::lock_guard<std::mutex> lk(g_link.mu);
						old = g_link.client;
						g_link.client = s;
						g_link.incoming.clear();
						g_link.fresh = true;
						g_link.connects++;
					}
					if (old != INVALID_SOCKET) closesocket(old);
					note(old != INVALID_SOCKET ? "the game opened its board again (the old link is closed)" : "the game opened its board");
					client = INVALID_SOCKET; // read the new one on the next round
				} else {
					closesocket(s);
					std::lock_guard<std::mutex> lk(g_link.mu);
					g_link.refused++;
				}
			}
		}
		if (client != INVALID_SOCKET && FD_ISSET(client, &rd)) {
			const int n = int(recv(client, reinterpret_cast<char *>(buf.data()), int(buf.size()), 0));
			std::lock_guard<std::mutex> lk(g_link.mu);
			if (n > 0) {
				if (g_link.client == client) {
					g_link.incoming.insert(g_link.incoming.end(), buf.begin(), buf.begin() + n);
					g_link.bytes_in += unsigned(n);
				}
			} else if (g_link.client == client) {
				closesocket(client);
				g_link.client = INVALID_SOCKET;
				g_link.notes.push_back("the game closed its board");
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
	std::random_device rd;
	char token[40];
	snprintf(token, sizeof token, "%08x%08x%08x%08x", rd(), rd(), rd(), rd());
	g_link.token = token;
	g_link.run = true;
	g_link.thread = std::thread(link_thread);
	return true;
}

void link_close()
{
	g_link.run = false;
	if (g_link.thread.joinable()) g_link.thread.join();
	std::lock_guard<std::mutex> lk(g_link.mu);
	if (g_link.client != INVALID_SOCKET) closesocket(g_link.client);
	if (g_link.listener != INVALID_SOCKET) closesocket(g_link.listener);
	g_link.client = g_link.listener = INVALID_SOCKET;
	g_link.incoming.clear();
	g_link.notes.clear();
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
	if (!make_dirs(work + L"\\temp")) { error = "the game's state folder cannot be made: " + narrow(root); return false; }
	// the cabinet's folders the game writes in, as the cabinet has them before its first boot
	for (size_t at = 0; at < info.folders.size();) {
		size_t end = info.folders.find(' ', at);
		if (end == std::string::npos) end = info.folders.size();
		if (end > at) make_dirs(root + L"\\" + widen(info.folders.substr(at, end - at)));
		at = end + 1;
	}

	// the LCD: a block for the game's frames, with room for its window or 1080p, whichever is bigger
	std::wstring frames;
	{
		static unsigned made = 0;
		char name[64];
		snprintf(name, sizeof name, "spooky_frames_%lu_%u", GetCurrentProcessId(), ++made);
		const uint32_t w = uint32_t(std::max(info.width > 0 ? info.width : 1280, 1920));
		const uint32_t h = uint32_t(std::max(info.height > 0 ? info.height : 720, 1080));
		g_frames_seen = 0;
		g_frames_taken = 0;
		if (g_frames.create(name, w * h * 4)) frames = widen(name);
		else logf("no block for the game's frames (error %lu): PinMAME's screen stays black", GetLastError());
	}

	wchar_t links[256];
	swprintf(links, 256, L"/dev/WARDEN=tcp:127.0.0.1:%d@11520#%hs", g_link.port, g_link.token.c_str());
	std::vector<wchar_t> env = environment({
		{ L"SPOOKY_HOST_GAME", game },
		{ L"SPOOKY_HOST_PLAYER", player },
		{ L"SPOOKY_HOST_CODE", apart ? set + L"\\game\\code" : std::wstring() },
		{ L"SPOOKY_HOST_GAME_ROOT", root },
		{ L"SPOOKY_HOST_LINKS", links },
		{ L"SPOOKY_HOST_LOG", work + L"\\host.log" },
		{ L"SPOOKY_HOST_OS", L"linux" },
		{ L"SPOOKY_HOST_FRAMES", frames },
		{ L"SPOOKY_HOST_ZIP", one_file ? set : std::wstring() },
		{ L"SPOOKY_HOST_ZIP_WRITES", one_file ? work + L"\\zip" : std::wstring() },
		{ L"TEMP", work + L"\\temp" },
		{ L"TMP", work + L"\\temp" },
	});
	// Unity's own command line: the Linux player's shaders are OpenGL's, so the GL core renderer
	wchar_t args[1024];
	swprintf(args, 1024, L"\"%ls\" -force-glcore -screen-fullscreen %d -screen-width %d -screen-height %d -logFile \"%ls\\player.log\" %hs",
		host.c_str(), info.fullscreen ? 1 : 0, info.width > 0 ? info.width : 1280, info.height > 0 ? info.height : 720,
		work.c_str(), info.unity_args.c_str());
	std::wstring cmd(args);

	g_proc.job = CreateJobObjectW(nullptr, nullptr);
	if (g_proc.job) {
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION li {};
		li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		SetInformationJobObject(g_proc.job, JobObjectExtendedLimitInformation, &li, sizeof li);
	}
	STARTUPINFOW si {};
	si.cb = sizeof si;
	PROCESS_INFORMATION pi {};
	if (!CreateProcessW(host.c_str(), &cmd[0], nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED,
			env.data(), one_file ? work.c_str() : game.c_str(), &si, &pi)) {
		char e[64];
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
	logf("the game runs: process %lu, %s", g_proc.pid, narrow(cmd).c_str());
	return true;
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
	if (g_proc.process) {
		// asked first, as the cabinet's power button would; then the job ends whatever is left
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
	g_proc.process = g_proc.job = nullptr;
	g_proc.pid = 0;
	g_frames.close();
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

bool process_start(const start_copy &info, std::string &error)
{
#ifdef __APPLE__
	(void)info;
	error = "Spooky's games do not run on macOS yet (Unity's Mac player is still to come)";
	return false;
#else
	const std::string set = info.set;
	const std::string game = set + "/game/" + (info.player.empty() ? "code/uptest" : info.player);
	// Spooky's own Linux player, as the cabinet runs it
	const std::string exe = game + "/main.x86_64";
	const std::string shim = library_folder() + "/libspooky_host.so";
	if (!is_file(shim)) { error = "libspooky_host.so is not beside the library"; return false; }
	if (!is_dir(game + "/main_Data")) { error = "the set has no game in " + game + " (main_Data)"; return false; }
	if (!is_file(exe)) { error = "the set has no Linux player for the game (" + exe + ")"; return false; }
	if (access(exe.c_str(), X_OK) != 0) { error = "the game's player is not executable: " + exe; return false; }
	// what the game writes - its /game but code/ - goes in the state folder; without one, in the set's game/ (as
	// the cabinet has it). The host's and Unity's logs and the game's temporary files go in vpmu/ there
	const bool apart = !info.state.empty();
	const std::string root = apart ? info.state : set + "/game";
	const std::string work = root + "/vpmu";
	if (!make_dirs(work + "/temp")) { error = "the game's state folder cannot be made: " + root; return false; }
	for (size_t at = 0; at < info.folders.size();) {
		size_t end = info.folders.find(' ', at);
		if (end == std::string::npos) end = info.folders.size();
		if (end > at) make_dirs(root + "/" + info.folders.substr(at, end - at));
		at = end + 1;
	}

	// the LCD: a block for the game's frames, with room for its window or 1080p, whichever is bigger
	std::string frames;
	{
		static unsigned made = 0;
		char name[64];
		snprintf(name, sizeof name, "spooky_frames_%ld_%u", long(getpid()), ++made);
		const uint32_t w = uint32_t(std::max(info.width > 0 ? info.width : 1280, 1920));
		const uint32_t h = uint32_t(std::max(info.height > 0 ? info.height : 720, 1080));
		g_frames_seen = 0;
		g_frames_taken = 0;
		if (g_frames.create(name, w * h * 4)) frames = name;
		else logf("no block for the game's frames (%s): PinMAME's screen stays black", strerror(errno));
	}

	// the lifeline: the game holds the read end; when ours closes, the host ends the game's process group
	int life[2];
	if (pipe(life) != 0) { error = "no pipe for the game's lifeline"; return false; }
	fcntl(life[0], F_SETFD, FD_CLOEXEC);
	fcntl(life[1], F_SETFD, FD_CLOEXEC);

	char links[256], lifeline[16];
	snprintf(links, sizeof links, "/dev/WARDEN=tcp:127.0.0.1:%d@11520#%s", g_link.port, g_link.token.c_str());
	snprintf(lifeline, sizeof lifeline, "%d", life[0]);
	const char *pre = getenv("LD_PRELOAD");
	const std::vector<std::string> env = environment({
		{ "LD_PRELOAD", shim + (pre && *pre ? std::string(":") + pre : std::string()) },
		{ "SPOOKY_HOST_GAME", game },
		{ "SPOOKY_HOST_CODE", apart ? set + "/game/code" : std::string() },
		{ "SPOOKY_HOST_GAME_ROOT", root },
		{ "SPOOKY_HOST_LINKS", links },
		{ "SPOOKY_HOST_LOG", work + "/host.log" },
		{ "SPOOKY_HOST_FRAMES", frames },
		{ "SPOOKY_HOST_LIFELINE", lifeline },
		{ "TMPDIR", work + "/temp" },
	});
	// Unity's own command line, as on Windows
	std::vector<std::string> args = { exe, "-force-glcore", "-screen-fullscreen", info.fullscreen ? "1" : "0",
		"-screen-width", std::to_string(info.width > 0 ? info.width : 1280),
		"-screen-height", std::to_string(info.height > 0 ? info.height : 720), "-logFile", work + "/player.log" };
	for (const std::string &a : split_args(info.unity_args)) args.push_back(a);
	std::vector<char *> argv, envp;
	for (const std::string &a : args) argv.push_back(const_cast<char *>(a.c_str()));
	argv.push_back(nullptr);
	for (const std::string &e : env) envp.push_back(const_cast<char *>(e.c_str()));
	envp.push_back(nullptr);
	std::string cmd;
	for (const std::string &a : args) cmd += (cmd.empty() ? "" : " ") + a;

	// the child does only system calls between fork and exec: everything it needs is made above
	const pid_t pid = fork();
	if (pid < 0) {
		close(life[0]);
		close(life[1]);
		error = std::string("the game does not start (") + strerror(errno) + ")";
		return false;
	}
	if (pid == 0) {
		setpgid(0, 0);
		fcntl(life[0], F_SETFD, 0);
		if (chdir(game.c_str()) != 0) _exit(126);
		execve(exe.c_str(), argv.data(), envp.data());
		_exit(127);
	}
	setpgid(pid, pid);   // also here, so it holds before the parent signals the group
	close(life[0]);
	{
		std::lock_guard<std::mutex> lk(g_pause.mu);
		g_proc.pid = pid;
		g_proc.ended = false;
		g_proc.status = 0;
		g_proc.lifeline = life[1];
		g_pause.suspended = false;
		g_pause.watch = true;
	}
	logf("the game runs: process %ld, %s", long(pid), cmd.c_str());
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
	}
	if (g_proc.lifeline >= 0) close(g_proc.lifeline);
	std::lock_guard<std::mutex> lk(g_pause.mu);
	g_proc = process_state();
	g_frames.close();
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
	return 0;
}

#endif // _WIN32

} // namespace

extern "C" {

void spooky_pinmame_set_log(spooky_log_fn log) { g_log = log; }

int spooky_pinmame_start(const spooky_start_info *info, char *error, int error_size)
{
	std::string why;
	g_board.reset();
	g_start = start_copy();
	g_start.set = info->set ? info->set : "";
	g_start.zip = info->zip ? info->zip : "";
	g_start.unity = info->unity ? info->unity : "";
	g_start.state = info->state ? info->state : "";
	g_start.player = info->player ? info->player : "";
	g_start.folders = info->folders ? info->folders : "";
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
		if (process_start(g_start, why)) return 1;
		link_close();
		snprintf(error, size_t(error_size), "%s", why.c_str());
		return 0;
	}
#endif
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

void spooky_pinmame_stop(void)
{
	g_unpack.stop();
	process_stop();
	link_close();
	g_board.reset();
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
	bool fresh;
	{
		std::lock_guard<std::mutex> lk(g_link.mu);
		in.swap(g_link.incoming);
		notes.swap(g_link.notes);
		fresh = g_link.fresh;
		g_link.fresh = false;
	}
	for (const std::string &n : notes) logf("%s", n.c_str());
	if (fresh) g_board.restart_link();
	if (!in.empty()) g_board.receive(in.data(), in.size(), now_ms);
	else g_board.tick(now_ms);
	const int unknown = g_board.take_unknown_opcode();
	if (unknown) logf("the board took a command it does not know: 3E %02X", unknown & 0xFF);
	std::vector<uint8_t> out;
	g_board.take_outgoing(out);
	if (!out.empty()) {
		std::lock_guard<std::mutex> lk(g_link.mu);
		if (g_link.client != INVALID_SOCKET) {
			size_t sent = 0;
			while (sent < out.size()) {
				const int n = int(send(g_link.client, reinterpret_cast<const char *>(out.data() + sent), int(out.size() - sent), SPOOKY_SEND_FLAGS));
				if (n <= 0) break;
				sent += size_t(n);
			}
			g_link.bytes_out += sent;
		}
	}
}

void spooky_pinmame_set_switch(int number, int active, double now_ms) { g_board.set_switch(number, active != 0, now_ms); }
unsigned spooky_pinmame_output(int number) { return g_board.output_level(number); }
int spooky_pinmame_output_used(int number) { return g_board.output_used(number) ? 1 : 0; }
int spooky_pinmame_servo(int number) { return g_board.servo(number); }
int spooky_pinmame_servo360(int number) { return g_board.servo360(number); }
int spooky_pinmame_stepper_mm(void) { return int(g_board.stepper_mm() + 0.5); }
int spooky_pinmame_led_count(void) { return g_board.led_count(); }
void spooky_pinmame_led(int index, unsigned char rgb[3], double now_ms) { g_board.led(index, rgb, now_ms); }
int spooky_pinmame_cabinet_lights(void) { return g_board.cabinet_lights(); }
int spooky_pinmame_flippers_enabled(void) { return g_board.flippers_enabled() ? 1 : 0; }
int spooky_pinmame_flipper_rule(int k, int *button, int *high, int *low, int *eos) { return g_board.flipper_rule(k, button, high, low, eos); }

int spooky_pinmame_frame(unsigned int *dst, int dst_pitch, int width, int height)
{
	const int r = spooky_frames::read_newest(g_frames.header(), g_frames_seen, reinterpret_cast<uint32_t *>(dst), dst_pitch, width, height);
	if (r > 0) g_frames_taken++;
	return r;
}

void spooky_pinmame_counters(char *buffer, int size)
{
	const spooky_warden::counters &c = g_board.stats();
	uint64_t bin, bout, conn, refused;
	bool up;
	{
		std::lock_guard<std::mutex> lk(g_link.mu);
		bin = g_link.bytes_in; bout = g_link.bytes_out; conn = g_link.connects; refused = g_link.refused;
		up = g_link.client != INVALID_SOCKET;
	}
	const spooky_frames::Header *fh = g_frames.header();
	snprintf(buffer, size_t(size), "link %s (%llu connects, %llu refused), %llu bytes in, %llu out; %llu commands, %llu unknown bytes, %llu messages (%llu switch changes), %llu pulses, %llu LED commands, stepper %d mm status %02X; LCD %u frames from the game, %llu shown",
		up ? "up" : "down", (unsigned long long)conn, (unsigned long long)refused, (unsigned long long)bin, (unsigned long long)bout,
		(unsigned long long)c.commands, (unsigned long long)c.unknown, (unsigned long long)c.replies, (unsigned long long)c.switch_events,
		(unsigned long long)c.pulses, (unsigned long long)c.led_commands, spooky_pinmame_stepper_mm(), g_board.stepper_status(),
		fh ? fh->frames.load() : 0u, (unsigned long long)g_frames_taken);
}

} // extern "C"
