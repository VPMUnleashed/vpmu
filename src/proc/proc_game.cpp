// license:BSD-3-Clause

// VPMU's P-ROC subsystem - the game's processes (see proc_game.h)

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
#include <iphlpapi.h>
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")
#elif !defined(__APPLE__)
#include <dirent.h>
#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#endif

#include "proc_game.h"
#include "proc_av.h"
#ifndef __APPLE__
#include "proc_log.h"
#endif
#include "av/av_display.h"
#include "../spooky/spooky_frames.h"
#include "../spooky/spooky_unpack.h"
#ifdef _WIN32
#include "proc_sound_in.h"
#include "../vpmu_common/vpmu_container.h"
#endif
#if defined(_WIN32) || defined(__linux__)
#include "proc_sound_ring.h"
#endif
#include "../spooky/godot_screen_mode.h"
#include "../spooky/program_env.h"
#include "../spooky/spooky_sandbox.h"
#if defined(__APPLE__) && (defined(VPMU_MACOS_SYNTHETIC_GAME_TEST) || defined(VPMU_MACOS_EXPERIMENTAL_GAME))
#include "macos_process.h"
#include <chrono>
#include <cstdlib>
#endif
#if defined(__APPLE__) && defined(VPMU_MACOS_EXPERIMENTAL_GAME)
#include "../../ext/nlohmann/json.hpp"
#include <dlfcn.h>
#include <filesystem>
#include <fcntl.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <sstream>
#include <thread>
#include <utility>
#include <vector>

namespace vpmu_proc {

namespace {

// a game that is a Linux program of its own: its start's first word that is a path in its machine's root
// filesystem (/game/alien/pinprog), the words before it its environment, after it its arguments; empty for a Python
// game's module:function. A start can run a second program beside the first, after " ; " (Pinball Brothers':
// pinprog, then its display program vidprog, as the cabinet's init starts them)
[[maybe_unused]] std::vector<std::string> linux_parts(const std::string &start)
{
	std::vector<std::string> parts;
	for (size_t at = 0; at <= start.size();) {
		size_t end = start.find(" ; ", at);
		if (end == std::string::npos) end = start.size();
		parts.push_back(start.substr(at, end - at));
		at = end + 3;
	}
	return parts;
}
[[maybe_unused]] std::string linux_program(const std::string &start)
{
	const std::string first = linux_parts(start)[0];
	for (size_t at = 0; at < first.size();) {
		size_t end = first.find(' ', at);
		if (end == std::string::npos) end = first.size();
		if (first[at] == '/') return first.substr(at, end - at);
		at = end + 1;
	}
	return std::string();
}

} // namespace

#ifdef _WIN32

namespace {

// the machine is taken as paused once no pump has run for this long (PinMAME pumps every frame, ~17 ms)
constexpr ULONGLONG k_pause_after_ms = 250;
// how long the display has to start listening before the game starts regardless (the game then logs why)
constexpr ULONGLONG k_display_wait_ms = 60000;
// the same for the set's own display program, before VPMU's display takes its place
constexpr ULONGLONG k_makers_wait_ms = 30000;

std::wstring widen(const std::string &s)
{
	if (s.empty()) return std::wstring();
	const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
	std::wstring w(size_t(n), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &w[0], n);
	return w;
}

std::string narrow(const std::wstring &w)
{
	if (w.empty()) return std::string();
	const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
	std::string s(size_t(n), '\0');
	WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), &s[0], n, nullptr, nullptr);
	return s;
}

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

// VPMU's Python is missing: what to do
// the version VPMU's stand-in for the cabinet's display program greets the game with, and draws as, when the game's
// entry names none: Hot Wheels'
const char *const k_display_version = "1.1.3";

// VPMU's Python a game runs on, beside the library: python\ (2.7), or python<version>\ (python3.14\)
std::wstring python_folder(const std::wstring &libdir, const std::string &version)
{
	return libdir + L"\\python" + widen(version);
}

std::string no_python(const std::wstring &libdir, const std::string &version = std::string())
{
	return "VPMU's Python" + (version.empty() ? std::string() : " " + version) + " is not installed (" +
		narrow(python_folder(libdir, version)) + "): in the VPMU app, Games, its Install puts it there";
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

bool make_dirs(const std::wstring &folder)
{
	if (folder.empty() || is_dir(folder)) return true;
	const size_t k = folder.find_last_of(L"\\/");
	if (k != std::wstring::npos && k > 2 && !make_dirs(folder.substr(0, k))) return false;
	return CreateDirectoryW(folder.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
}

std::wstring slashes(std::wstring p)
{
	for (wchar_t &c : p) if (c == L'/') c = L'\\';
	return p;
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
		if (!replaced) block.insert(block.end(), e, e + wcslen(e) + 1);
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

// whether process pid listens on a TCP port (IPv4)
bool listens(DWORD pid, int port)
{
	ULONG size = 0;
	GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0);
	std::vector<uint8_t> buf(size_t(size) + 4096);
	size = ULONG(buf.size());
	if (GetExtendedTcpTable(buf.data(), &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0) != NO_ERROR) return false;
	const auto *t = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID *>(buf.data());
	for (DWORD i = 0; i < t->dwNumEntries; i++)
		if (t->table[i].dwOwningPid == pid && ntohs(u_short(t->table[i].dwLocalPort)) == port) return true;
	return false;
}

// a port of this computer's for the program that wants this one: itself, or when another program has it a free one
int free_port(int port)
{
	WSADATA d;
	if (WSAStartup(0x0202, &d)) return port;
	int got = port;
	for (const int want : { port, 0 }) {
		const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		BOOL alone = TRUE;
		setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char *>(&alone), sizeof alone);
		sockaddr_in a = {};
		a.sin_family = AF_INET;
		a.sin_port = htons(u_short(want));
		a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		int n = sizeof a;
		const bool ok = s != INVALID_SOCKET && !bind(s, reinterpret_cast<sockaddr *>(&a), sizeof a) && !getsockname(s, reinterpret_cast<sockaddr *>(&a), &n);
		if (s != INVALID_SOCKET) closesocket(s);
		if (ok) { got = ntohs(a.sin_port); break; }
	}
	WSACleanup();
	return got;
}

// a setting from the environment; empty: not set
std::string setting(const char *name)
{
	char *t = nullptr;
	size_t n = 0;
	const std::string v = _dupenv_s(&t, &n, name) == 0 && t ? t : "";
	free(t);
	return v;
}

struct child {
	HANDLE process = nullptr;
	DWORD pid = 0;
	bool alive() const { return process && WaitForSingleObject(process, 0) == WAIT_TIMEOUT; }
	DWORD exit_code() const { DWORD c = 0; if (process) GetExitCodeProcess(process, &c); return c; }
};

// a child in the job, suspended until it is in it. out (inheritable): its stdout and stderr, and no console; also: one
// more handle it gets with it (the host's log)
bool launch(HANDLE job, const std::wstring &exe, std::wstring cmd, std::vector<wchar_t> &env, const std::wstring &cwd,
	HANDLE out, child &c, DWORD &error, HANDLE also = nullptr)
{
	STARTUPINFOW si {};
	si.cb = sizeof si;
	DWORD flags = CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED;
	std::vector<HANDLE> gets;   // the logs' handles are the only ones it inherits
	if (out) {
		gets.push_back(out);
		if (also) gets.push_back(also);
		si.dwFlags = STARTF_USESTDHANDLES;
		si.hStdOutput = si.hStdError = out;
		flags |= CREATE_NO_WINDOW;
	}
	PROCESS_INFORMATION pi {};
	if (!vpmu_container::game().start(exe.c_str(), &cmd[0], flags, env.data(), cwd.c_str(), si, gets, &pi)) {
		error = GetLastError();
		return false;
	}
	if (job) AssignProcessToJobObject(job, pi.hProcess);
	ResumeThread(pi.hThread);
	CloseHandle(pi.hThread);
	c.process = pi.hProcess;
	c.pid = pi.dwProcessId;
	return true;
}

bool suspend_process(HANDLE process, bool on)
{
	using nt_process_fn = LONG(NTAPI *)(HANDLE);
	static const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
	static const auto suspend = ntdll ? reinterpret_cast<nt_process_fn>(GetProcAddress(ntdll, "NtSuspendProcess")) : nullptr;
	static const auto resume = ntdll ? reinterpret_cast<nt_process_fn>(GetProcAddress(ntdll, "NtResumeProcess")) : nullptr;
	const nt_process_fn fn = on ? suspend : resume;
	return process && fn && fn(process) >= 0;
}

} // namespace

struct game::impl {
	log_fn log;
	game_setup s;
	std::wstring code, root, work, libdir;
	// the set as one file: the game runs from <set>.zip (proc_host.py reads it) on VPMU's Python, nothing unpacked
	bool one_file = false;
	HANDLE job = nullptr;
	child display, py;
	game_log game_out, display_out, host_out;   // what they print, in game.log and display.log, and proc_host.py's own log
	enum class phase { idle, unpacking, waiting, running, failed } ph = phase::idle;
	spooky_unpack::set_unpack unpack;
	ULONGLONG display_at = 0, last_check = 0;
	ULONGLONG ended_at[2] = {};   // when a Linux program ended, to start it again (game_setup::respawn); 0 running
	uint64_t restarts = 0;
	std::string failed;

	// a game whose display program VPMU stands in for (Hot Wheels): its link, listening before the game starts
	std::unique_ptr<av_link> av;
	std::unique_ptr<av_display> avd;   // VPMU draws the game's screen (Hot Wheels): its frames into the first block

	spooky_frames::Mapping frames;
	std::string frames_name;
	uint32_t frames_seen = 0;
	uint64_t frames_shown = 0;
	// a game that draws its own windows: a block for each past the first (which is frames), and what the host is told
	std::vector<std::unique_ptr<spooky_frames::Mapping>> more_frames;
	std::vector<uint32_t> more_seen;   // the frames each of more_frames had when last read
	std::string screens_spec;
	// a Linux program's sound for PinMAME's (game_setup::sound): its ring, and how much of it played
	vpmu_proc_sound::ring sound_ring;
	std::string sound_name, sound2_name;
	std::string makers;   // the display program the game came with, run in place of VPMU's display: its start; empty: none
	int makers_port = 0;  // where it listens: display_port, or another when that one is taken
	int makers_volume = -1;      // the percent it played at, when it ended
	ULONGLONG makers_gone = 0;   // when it ended, VPMU's display not in its place yet
	std::mutex av_mu;     // avd, which the sound's thread reads, as it comes and goes
	std::atomic<uint64_t> sound_read { 0 }, sound_short { 0 };
	vpmu_proc_sound::input sound2;       // the maker's 32-bit program's that the game runs beside it (Bride of Pinbot 2.0's PinMAME)

	// the pause: a thread of ours watches the pumps
	std::mutex mu;                           // suspended, and the children's handles for the watcher
	std::atomic<ULONGLONG> last_pump { 0 };
	bool suspended = false;
	uint64_t pauses = 0;
	std::thread watcher;
	std::atomic<bool> quit { false };

	void note(const std::string &line) { if (log) log(line); }

	bool suspend(bool on)
	{
		std::lock_guard<std::mutex> lk(mu);
		if (on == suspended || (!display.process && !py.process)) return false;
		bool any = false;
		if (py.process) any |= suspend_process(py.process, on);
		if (display.process) any |= suspend_process(display.process, on);
		if (!any) return false;
		suspended = on;
		if (on) pauses++;
		return true;
	}

	bool start_display(std::string &error)
	{
		const std::wstring host = libdir + L"\\spooky_host.exe";
		const std::wstring folder = code + L"\\" + slashes(widen(s.display));
		if (!is_file(host)) { error = "spooky_host.exe is not beside the library (the game's display runs under it)"; return false; }
		// Unity's player for Windows: a set's own in its folder (player\windows\, an earlier builder's, or copied into the
		// display's folder), else VPMU's, once beside the library. From the zip the host reads the display's files itself
		std::wstring player;
		if (!one_file) {
			player = widen(s.set) + L"\\player\\windows";
			if (!is_file(player + L"\\UnityPlayer.dll")) player = folder;
			if (!is_dir(folder)) { error = "the set has no display in " + narrow(folder); return false; }
		}
		if (one_file || !is_file(player + L"\\UnityPlayer.dll")) {
			std::string at, said;
			const bool ok = spooky_unpack::unity_player(narrow(libdir), s.unity, s.zip, at, said, error);
			if (!said.empty()) note(said);
			if (!ok) return false;
			player = widen(at);
		}
		// the LCD: a block for its frames, with room for its window or 1080p, whichever is bigger
		static unsigned made = 0;
		char name[64];
		snprintf(name, sizeof name, "proc_frames_%lu_%u", GetCurrentProcessId(), ++made);
		const uint32_t w = uint32_t(std::max(s.width > 0 ? s.width : 1280, 1920));
		const uint32_t h = uint32_t(std::max(s.height > 0 ? s.height : 720, 1080));
		frames_seen = 0;
		frames_shown = 0;
		if (frames.create(name, w * h * 4, vpmu_container::game().objects())) frames_name = name;
		else note("no block for the display's frames: PinMAME's screen stays black");
		std::vector<wchar_t> env = environment({
			{ L"SPOOKY_HOST_GAME", folder },
			{ L"SPOOKY_HOST_PLAYER", player },
			{ L"SPOOKY_HOST_CODE", code },
			{ L"SPOOKY_HOST_GAME_ROOT", root },
			{ L"SPOOKY_HOST_LINKS", L"" },
			{ L"SPOOKY_HOST_LOG", work + L"\\display-host.log" },
			{ L"SPOOKY_HOST_OS", L"linux" },
			{ L"SPOOKY_HOST_FRAMES", widen(frames_name) },
			{ L"SPOOKY_HOST_ZIP", one_file ? widen(s.zip) : std::wstring() },
			{ L"SPOOKY_HOST_ZIP_WRITES", one_file ? work + L"\\zip" : std::wstring() },
			{ L"TEMP", work + L"\\temp" },
			{ L"TMP", work + L"\\temp" },
		});
		// as the cabinet starts it ("./main.x86_64 ." in its folder); the Linux build's shaders are OpenGL's
		wchar_t args[1024];
		swprintf(args, 1024, L"\"%ls\" -force-glcore -screen-fullscreen 0 -screen-width %d -screen-height %d -logFile \"%ls\\display.log\" .",
			host.c_str(), s.width > 0 ? s.width : 1280, s.height > 0 ? s.height : 720, work.c_str());
		DWORD e = 0;
		vpmu_container::game().keep_local(env, work + L"\\local");
		if (!launch(job, host, args, env, one_file ? work : folder, nullptr, display, e)) {
			char msg[96];
			snprintf(msg, sizeof msg, "the display does not start (error %lu)", e);
			error = msg;
			return false;
		}
		display_at = GetTickCount64();
		note("the display runs: process " + std::to_string(display.pid) + ", " + narrow(folder));
		return true;
	}

	// a game that draws its own windows (s.screens, "1366x768 640x480"): a block for each one's frames, the first on
	// PinMAME's screen; the host takes the frames in the game's process (VPMU_PROC_FRAMES: "<block>=<w>x<h> ...")
	void make_screens()
	{
		static unsigned made = 0;
		screens_spec.clear();
		more_frames.clear();
		more_seen.clear();
		frames_seen = 0;
		frames_shown = 0;
		for (size_t at = 0; at < s.screens.size();) {
			size_t end = s.screens.find(' ', at);
			if (end == std::string::npos) end = s.screens.size();
			const std::string size = s.screens.substr(at, end - at);
			at = end + 1;
			unsigned w = 0, h = 0;
			if (sscanf(size.c_str(), "%ux%u", &w, &h) != 2 || !w || !h || w > 8192 || h > 8192) continue;
			char name[64];
			snprintf(name, sizeof name, "proc_frames_%lu_%u", GetCurrentProcessId(), ++made);
			spooky_frames::Mapping *block = &frames;
			if (!screens_spec.empty()) {
				more_frames.emplace_back(new spooky_frames::Mapping);
				more_seen.push_back(0);
				block = more_frames.back().get();
			}
			if (!block->create(name, w * h * 4, vpmu_container::game().objects())) {
				note("no block for the game's " + size + " window's frames: it stays black");
				continue;
			}
			if (block == &frames) frames_name = name;
			screens_spec += (screens_spec.empty() ? "" : " ") + std::string(name) + "=" + size;
		}
		if (!screens_spec.empty()) note("the game's windows, taken in its process: " + screens_spec);
	}

	// a picture of the game's display (av_display) into its screen's block
	void put_frame(int screen, const uint32_t *px, int w, int h)
	{
		if (screen > int(more_frames.size())) return;   // no block: the game's entry names no such screen
		spooky_frames::Writer out((screen ? *more_frames[size_t(screen - 1)] : frames).header());
		if (uint8_t *p = out.begin(uint32_t(w), uint32_t(h), uint32_t(w) * 4, 0)) {
			memcpy(p, px, size_t(w) * size_t(h) * 4);
			out.commit();
		}
	}

	// VPMU stands in for the game's display program: it listens before the game tries it, as the cabinet's does, and
	// draws its screens from the game's assets (in the set's zip, or the set's folder), each into its block
	bool start_ours(int port, std::string &error)
	{
		av.reset(new av_link([this](const std::string &line) { note(line); }));
		std::unique_ptr<av_display> d(new av_display([this](const std::string &line) { note(line); }));
		const std::string folder = s.code.empty() ? std::string("code") : s.code;
		const std::string version = s.display_version.empty() ? std::string(k_display_version) : s.display_version;
		std::string why;
		d->maker_version(version);
		if (!d->start(one_file ? s.zip : std::string(), "game/" + folder + "/assets/",
				narrow(code + L"\\assets"), narrow(work + L"\\sound.log"),
				[this](const std::string &json) { return av && av->send(json); },
				[this](int screen, const uint32_t *px, int w, int h) { put_frame(screen, px, w, h); }, why)) {
			note("the game's screen is not drawn: " + why);
			d.reset();
		}
		av_link::message_fn to_display;
		if (d) to_display = [this](const std::string &line) { avd->message(line); };
		{
			std::lock_guard<std::mutex> lk(av_mu);
			avd = std::move(d);
		}
		const bool tracing = setting("VPMU_PROC_AV_TRACE") == "1";
		return av->start(port, version, tracing ? narrow(work + L"\\av.log") : std::string(), to_display, error);
	}

	// The set's own display program, when its game names one (game_setup::display_program) and the set has it: its start,
	// into makers. VPMU_PROC_DISPLAY_PROGRAM=0: VPMU's display regardless; /<program>: that one, whatever the game names
	void choose_display(const std::wstring &set)
	{
		makers.clear();
		makers_port = 0;
		makers_gone = 0;
		if (!s.display.empty() || s.display_port <= 0) return;
		const std::string asked = setting("VPMU_PROC_DISPLAY_PROGRAM");
		const std::string program = asked.empty() ? s.display_program : asked[0] == '/' ? asked : std::string();
		if (program.empty()) return;
		std::string why, stored;
		if (!is_file(libdir + L"\\elf_host.exe")) why = "elf_host.exe is not beside the library";
		else if (one_file ? !spooky_unpack::zip_has(s.zip, "game" + program) : !is_file(set + L"\\game" + slashes(widen(program))))
			why = "the set does not have it";
		else if (one_file && !spooky_unpack::one_file(s.set, s.zip, stored)) why = "the set's files are not stored as they are";
		if (!why.empty()) {
			note("the game's own display program " + program + " does not run (" + why + "): VPMU's display in its place");
			return;
		}
		makers_port = free_port(s.display_port);
		const std::string at = std::to_string(makers_port);
		if (makers_port != s.display_port) note("another program has port " + std::to_string(s.display_port) + ": the game's display is at " + at + " instead");
		makers = "VPMU_ELF_PORT=" + std::to_string(s.display_port) + "=" + at + " VPMU_ELF_VOLUME_PORT=" + at + " HOME=/root " +
			program + " -d /" + (s.code.empty() ? std::string("code") : s.code) + "/assets";
	}

	// the set's own display program is not to be used any more: ended if it still runs, its sound with it. The volume it
	// last played at, in percent; -1: it never heard of one
	int drop_makers(const std::string &why)
	{
		note("the game's own display program " + why + ": VPMU's display in its place");
		{
			std::lock_guard<std::mutex> lk(mu);
			if (display.process) {
				if (display.alive()) TerminateProcess(display.process, 1);
				WaitForSingleObject(display.process, 2000);
				CloseHandle(display.process);
				display = child();
			}
		}
		display_out.close();
		const int volume = sound_ring.volume();
		{
			std::lock_guard<std::mutex> lk(av_mu);
			sound_ring.close();
			sound_name.clear();
		}
		spooky_frames::writer_gone(frames.header());
		for (auto &f : more_frames) spooky_frames::writer_gone(f->header());
		makers.clear();
		return volume;
	}

	// a Linux program's sound for PinMAME's (game_setup::sound): a ring the host's /dev/dsp writes into
	void make_sound()
	{
		static unsigned made = 0;
		char name[64];
		snprintf(name, sizeof name, "proc_sound_%lu_%u", GetCurrentProcessId(), ++made);
		sound_read = 0;
		sound_short = 0;
		if (sound_ring.create(name, vpmu_container::game().objects())) {
			sound_name = name;
			note(std::string("the game's sound into PinMAME's: ") + name);
		} else {
			sound_name.clear();
			note("no block for the game's sound: it plays on this computer's sound out");
		}
	}

	// a game that is a Linux program of its own (Pinball Brothers' Alien): under the ELF host beside the library, the
	// code folder its machine's root filesystem, never written: what the program writes there goes in the state
	// folder's files\ by its path (its settings: files\opt\eeprom), /tmp in the work folder's temp\. The start's
	// words before the program are its environment (VPMU_... ones the host's own); its output and the host's log go
	// in game.log
	bool start_program(const std::string &part, child &c, const std::wstring &log_name, std::string &error)
	{
		return start_program(part, code, c, log_name, error);
	}
	// from another root filesystem than the game's code folder: of a Python game, its display program
	bool start_program(const std::string &part, const std::wstring &base, child &c, const std::wstring &log_name, std::string &error)
	{
		const std::string program = linux_program(part);
		const std::wstring host = libdir + L"\\elf_host.exe";
		if (!is_file(host)) { error = "elf_host.exe is not beside the library (the game runs under it)"; return false; }
		if (!make_dirs(root + L"\\files")) { error = "the game's state folder cannot be made: " + narrow(root); return false; }
		const size_t slash = program.find_last_of('/');
		const std::string cwd = slash ? program.substr(0, slash) : std::string("/");
		std::wstring cmd = L"\"" + host + L"\" --root \"" + base + L"\" --upper \"" + root + L"\\files\" --map \"/tmp=" + work +
			L"\\temp\" --cwd \"" + widen(cwd) + L"\"";
		std::vector<std::pair<std::wstring, std::wstring>> vars = {
			{ L"VPMU_PROC_LINK", widen(s.link) },
			{ L"VPMU_PROC_FRAMES", widen(screens_spec) },
			{ L"VPMU_PROC_SOUND", widen(sound_name) },
			{ L"VPMU_ELF_LOG", L"" },   // the host's log: the program's output's
			{ L"TEMP", work + L"\\temp" },
			{ L"TMP", work + L"\\temp" },
		};
		// the words: the environment up to the program (VPMU_... ones the host's own), then the program and its arguments
		std::wstring args;
		bool at_program = false;
		for (size_t at = 0; at < part.size();) {
			size_t end = part.find(' ', at);
			if (end == std::string::npos) end = part.size();
			const std::string word = part.substr(at, end - at);
			at = end + 1;
			if (word.empty()) continue;
			if (at_program || word[0] == '/') {
				if (at_program) args += L" \"" + widen(word) + L"\"";
				at_program = true;
				continue;
			}
			const size_t eq = word.find('=');
			if (eq == std::string::npos || eq == 0) continue;
			if (word.compare(0, 5, "VPMU_") == 0) vars.push_back({ widen(word.substr(0, eq)), widen(word.substr(eq + 1)) });
			else cmd += L" --env \"" + widen(word) + L"\"";
		}
		cmd += L" -- " + widen(program) + args;
		std::vector<wchar_t> env = environment(vars);
		const std::wstring log_path = work + L"\\" + log_name;
		const HANDLE out = (&c == &py ? game_out : display_out).begin(log_path);
		DWORD e = 0;
		vpmu_container::game().keep_local(env, work + L"\\local");
		const bool ok = launch(job, host, cmd, env, work, out, c, e);
		if (out) CloseHandle(out);
		if (!ok) {
			char msg[96];
			snprintf(msg, sizeof msg, "%s does not start (error %lu)", program.c_str(), e);
			error = msg;
			return false;
		}
		note((&c == &py ? "the game runs: process " : "its display program runs: process ") + std::to_string(c.pid) + ", " +
			program + " under elf_host.exe (its output in " + narrow(log_path) + ")");
		return true;
	}

	bool start_game(std::string &error)
	{
		if (!linux_program(s.start).empty()) {
			// the game, then the program beside it (in the display's place: it is the game's display program)
			const std::vector<std::string> parts = linux_parts(s.start);
			if (parts.size() > 2) { error = "a start runs two programs at most: " + s.start; return false; }
			if (!start_program(parts[0], py, L"game.log", error)) return false;
			return parts.size() < 2 || start_program(parts[1], display, L"display.log", error);
		}
		// the game's Python: VPMU's own beside the library, installed once by the ROM builder for every such game; an
		// older set's own in its folder (player\\windows\\python) when it has one
		const std::wstring own = widen(s.set) + L"\\player\\windows\\python";
		const std::wstring dir = s.python.empty() && !one_file && is_file(own + L"\\python.exe") ? own : python_folder(libdir, s.python);
		const std::wstring python = dir + L"\\python.exe";
		const std::wstring host = libdir + L"\\proc_host.py";
		if (!is_file(python)) { error = no_python(libdir, s.python); return false; }
		if (!is_file(host)) { error = "proc_host.py is not beside the library (the game runs under it)"; return false; }
		if (!is_file(libdir + L"\\pinproc.pyd")) note("pinproc.pyd is not beside the library: the game finds no board");
		const std::wstring log_path = work + L"\\game.log";
		const HANDLE out = game_out.begin(log_path);
		const HANDLE notes = out ? host_out.begin(work + L"\\host.log") : nullptr;
		const std::wstring sdl = dir + L"\\sdl2";
		std::vector<wchar_t> env = environment({
			{ L"VPMU_PROC_CODE", code },
			{ L"VPMU_PROC_GAME", widen(one_file ? s.zip : s.set) + L"\\game" },
			{ L"VPMU_PROC_STATE", root },
			{ L"VPMU_PROC_START", widen(s.start) },
			{ L"VPMU_PROC_PATH", libdir },
			{ L"VPMU_PROC_LOG", work + L"\\host.log" },
			{ L"VPMU_PROC_LOG_PIPE", notes ? std::to_wstring(uintptr_t(notes)) : std::wstring() },
			{ L"VPMU_PROC_LINK", widen(s.link) },
			{ L"VPMU_PROC_FRAMES", widen(screens_spec) },
			{ L"VPMU_PROC_SOUND", makers.empty() ? widen(sound_name) : std::wstring() },   // else its display program's
			{ L"VPMU_PROC_SOUND2", widen(sound2_name) },
			{ L"VPMU_PROC_CONFIG", widen(s.config) },
			// the port the game asks for, and =<port> when VPMU's display listens on another
			{ L"VPMU_PROC_DISPLAY", s.display_port <= 0 ? std::wstring() : std::to_wstring(s.display_port)
				+ (av && av->port() && av->port() != s.display_port ? L"=" + std::to_wstring(av->port())
					: !makers.empty() && makers_port != s.display_port ? L"=" + std::to_wstring(makers_port) : std::wstring()) },
			{ L"VPMU_PROC_DISPLAY_OWN", makers.empty() ? L"" : L"1" },   // it may end, and VPMU's take its place
			{ L"PYSDL2_DLL_PATH", is_dir(sdl) ? sdl : std::wstring() },
			{ L"TEMP", work + L"\\temp" },
			{ L"TMP", work + L"\\temp" },
		});
		// -E: no PYTHON* settings of the PC's; -s: no user packages; -B: no .pyc written into the set; -u: the log as it
		// comes; -X utf8 (Python 3): the game's text files are read as the cabinet reads them, not in the PC's own code
		// page (a Japanese Windows' cannot read them)
		const std::wstring cmd = L"\"" + python + L"\" -E -s -B -u " + (s.python.empty() ? L"" : L"-X utf8 ") + L"\"" + host + L"\"";
		DWORD e = 0;
		// its working folder: the code folder, or with the set as one file the state folder (the host keeps the
		// game's own in the zip)
		vpmu_container::game().keep_local(env, work + L"\\local");
		const bool ok = launch(job, python, cmd, env, one_file ? root : code, out, py, e, notes);
		if (out) CloseHandle(out);
		if (notes) CloseHandle(notes);
		if (!ok) {
			char msg[96];
			snprintf(msg, sizeof msg, "the game does not start (error %lu)", e);
			error = msg;
			return false;
		}
		note("the game runs: process " + std::to_string(py.pid) + ", " + s.start + " (its output in " + narrow(log_path) + ")");
		return true;
	}

	// game_setup::respawn: a Linux program that ended starts again a second later (the game, and its display
	// program, each on its own: the cabinet's two loops are apart)
	void respawn(ULONGLONG now)
	{
		const std::vector<std::string> parts = linux_parts(s.start);
		child *const cs[2] = { &py, &display };
		const wchar_t *const logs[2] = { L"game.log", L"display.log" };
		for (size_t i = 0; i < 2 && i < parts.size(); i++) {
			child &c = *cs[i];
			if (!c.process || c.alive()) { ended_at[i] = 0; continue; }
			if (!ended_at[i]) {
				ended_at[i] = now ? now : 1;
				note(std::string(i ? "its display program" : "the game") + " ended (exit code " + std::to_string(c.exit_code()) +
					"): it starts again in a second, as its cabinet's init has it");
				// a game that leaves by itself ends its display program too. One that crashed leaves it on the scene of
				// the game that is gone, under the new one's: it starts afresh as well
				if (i == 0 && c.exit_code() != 0 && parts.size() > 1 && display.alive()) {
					note("its display program starts again with it");
					TerminateProcess(display.process, 0);
				}
				continue;
			}
			if (now - ended_at[i] < 1000) continue;
			CloseHandle(c.process);
			c = child();
			ended_at[i] = 0;
			std::string why;
			if (!start_program(parts[i], c, logs[i], why)) { fail(why); return; }
			restarts++;
		}
	}

	// The set's own display program, as the game runs: when it ends VPMU's display goes where the game looks for it. The
	// game connects again by itself (it tries each second), and what it shows from then on is there
	void watch_makers(ULONGLONG now)
	{
		if (!makers.empty()) {
			if (display.alive() || !py.alive()) return;
			makers_volume = drop_makers("ended (exit code " + std::to_string(display.exit_code()) + ")");
			makers_gone = now;
		}
		std::string why = "another program has its port";
		if (free_port(makers_port) != makers_port) {
			if (now - makers_gone >= 10000) fail("the display ended, and VPMU's has no place: " + why);
			return;
		}
		makers_gone = 0;
		if (!start_ours(makers_port, why)) { fail(why); return; }
		if (avd && makers_volume >= 0) avd->message("{\"vpmu\": {\"masterVolume\": " + std::to_string(makers_volume / 100.0) + "}}");
	}

	void fail(const std::string &why)
	{
		ph = phase::failed;
		makers_gone = 0;
		failed = why;
		note(why);
	}
};

std::string enter_container(const game_setup &s)
{
	std::vector<std::wstring> shared;
	if (!linux_program(s.start).empty()) shared = { L"elf_host.exe" };
	else shared = { L"python" + widen(s.python), L"proc_host.py", L"pinproc.pyd", L"pinproc.cp314-win_amd64.pyd", L"ftd2xx.dll", L"ftd2xx32.dll",
		L"elf_host.exe" };   // the last for the set's own display program (choose_display)
	if (!s.display.empty()) { shared.push_back(L"spooky_host.exe"); shared.push_back(L"unity"); }
	return vpmu_container::enter(widen(s.set), widen(s.zip), widen(s.state), library_folder(), shared);
}

bool leave_container()
{
	const bool was = vpmu_container::game().is_open();
	vpmu_container::game().close();
	return was;
}

game::game(log_fn log) : m(new impl)
{
	m->log = std::move(log);
}

game::~game()
{
	stop();
}

bool game::start(const game_setup &setup, std::string &error)
{
	stop();
	m->s = setup;
	// the set as one file: a Python game runs from its zip on VPMU's Python, unless the user has a
	// folder of their own for it (one VPMU did not unpack); one with a Unity display when its Unity version is known and
	// every file in the zip is stored, which the display's host needs. A Linux program of its own (Alien's) runs from
	// its zip under the ELF host when every file in it is stored: the host reads each where it lies
	const std::wstring folder = widen(setup.set);
	const bool users_folder = is_dir(folder) && !is_file(folder + L"\\vpmu-unpacked.txt");
	m->libdir = library_folder();
	const bool elf = !linux_program(setup.start).empty();
	std::string why;
	const bool display_too = elf ? !setup.zip.empty() && !users_folder && spooky_unpack::one_file(setup.set, setup.zip, why)
		: setup.display.empty() || (!setup.unity.empty() && spooky_unpack::one_file(setup.set, setup.zip, why));
	if (!why.empty()) m->note(why);
	if (elf && display_too && !setup.state.empty()) {
		m->one_file = true;
		m->note("the set is one file: the game runs from " + setup.zip + " under elf_host.exe, nothing unpacked");
		return start_processes(error);
	}
	if (!elf && !setup.zip.empty() && display_too && !setup.state.empty() && !users_folder) {
		const std::wstring python = python_folder(m->libdir, setup.python);
		if (!is_file(python + L"\\python.exe")) { error = no_python(m->libdir, setup.python); return false; }
		m->one_file = true;
		m->note("the set is one file: the game runs from " + setup.zip + " on VPMU's Python (" + narrow(python) + "), nothing unpacked");
		return start_processes(error);
	}
	// the set: a folder of the user's own as it is; else its zip, unpacked into that folder unless it already is
	std::string note;
	const int u = m->unpack.begin(setup.set, setup.zip, note);
	if (u == spooky_unpack::set_unpack::missing) { error = note; return false; }
	if (!note.empty()) m->note(note);
	if (u == spooky_unpack::set_unpack::unpacking) {
		m->ph = impl::phase::unpacking;
		return true;
	}
	return start_processes(error);
}

// the display, then the game (or the game alone), from the set's folder
bool game::start_processes(std::string &error)
{
	const game_setup &setup = m->s;
	m->libdir = library_folder();
	// the code folder: in the set's folder, or with the set as one file inside its zip (<set>.zip\game\<code>)
	const std::wstring set = widen(m->one_file ? setup.zip : setup.set);
	m->code = set + L"\\game\\" + slashes(widen(setup.code.empty() ? std::string("code") : setup.code));
	m->root = setup.state.empty() ? set + L"\\game" : widen(setup.state);
	m->work = m->root + L"\\vpmu";
	// the start's module: its last word (the words before it are the environment the cabinet's start-up sets), a
	// module in a package as its file there
	const std::string start = setup.start.substr(setup.start.find_last_of(' ') == std::string::npos ? 0 : setup.start.find_last_of(' ') + 1);
	std::string module = start.substr(0, start.find(':'));
	std::replace(module.begin(), module.end(), '.', '\\');
	const std::string program = linux_program(setup.start);
	if (m->one_file) {
		// the host reads the zip and says what it misses
	} else if (!is_dir(m->code)) {
		error = "the set has no game in " + narrow(m->code);
		return false;
	} else if (!program.empty()) {
		for (const std::string &part : linux_parts(setup.start)) {
			const std::string p = linux_program(part);
			if (p.empty() || !is_file(m->code + slashes(widen(p)))) { error = "the set's game has no " + (p.empty() ? part : p); return false; }
		}
	} else if (!is_file(m->code + L"\\" + widen(module) + L".py") && !is_file(m->code + L"\\" + widen(module) + L".pyc")) {
		error = "the set's game has no " + module + ".py";
		return false;
	}
	if (!make_dirs(m->work + L"\\temp")) { error = "the game's state folder cannot be made: " + narrow(m->root); return false; }
	// the cabinet's folders the game writes in, as the cabinet has them before its first boot
	for (size_t at = 0; at < setup.folders.size();) {
		size_t end = setup.folders.find(' ', at);
		if (end == std::string::npos) end = setup.folders.size();
		if (end > at) make_dirs(m->root + L"\\" + slashes(widen(setup.folders.substr(at, end - at))));
		at = end + 1;
	}
	m->job = CreateJobObjectW(nullptr, nullptr);
	if (m->job) {
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION li {};
		li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		SetInformationJobObject(m->job, JobObjectExtendedLimitInformation, &li, sizeof li);
		vpmu_container::game().limit(m->job);
	}
	// what the game's Python plays comes through a ring (host_sound.cpp), but for a game whose display plays its sound:
	// its own display program, into the ring, or VPMU's display
	m->choose_display(set);
	const bool shows = setup.display.empty() && setup.display_port > 0;
	if (linux_program(setup.start).empty() ? !shows || !m->makers.empty() : setup.sound) m->make_sound();
	m->sound2_name = linux_program(setup.start).empty() && !shows ? m->sound2.make("proc_sound2") : std::string();
	if (!setup.display.empty()) {
		if (!m->start_display(error)) { stop(); return false; }
		m->ph = setup.display_port > 0 ? impl::phase::waiting : impl::phase::running;
		if (m->ph == impl::phase::running && !m->start_game(error)) { stop(); return false; }
	} else {
		if (!setup.screens.empty()) m->make_screens();
		if (!m->makers.empty()) {
			std::string why;
			if (m->start_program(m->makers, set + L"\\game", m->display, L"display.log", why)) {
				m->display_at = GetTickCount64();
				m->ph = impl::phase::waiting;   // the game starts once it listens
			} else m->drop_makers("does not start (" + why + ")");
		}
		if (m->makers.empty()) {
			if (setup.display_port > 0 && !m->start_ours(setup.display_port, error)) { stop(); return false; }
			if (!m->start_game(error)) { stop(); return false; }
			m->ph = impl::phase::running;
		}
	}
	m->quit = false;
	m->last_pump = 0;
	m->watcher = std::thread([this] {
		while (!m->quit) {
			Sleep(50);
			const ULONGLONG last = m->last_pump;
			if (last && GetTickCount64() - last > k_pause_after_ms && m->suspend(true))
				m->note("the machine is paused: the game and its display are suspended with it");
		}
	});
	return true;
}

void game::pump()
{
	const ULONGLONG now = GetTickCount64();
	if (m->ph == impl::phase::unpacking) {
		const int state = m->unpack.state();
		if (state == 1) {
			const int tenth = m->unpack.new_tenth();
			if (tenth >= 0) m->note("unpacking the set: " + std::to_string(tenth * 10) + "% of " + std::to_string(m->unpack.total() >> 20) + " MB");
			return;
		}
		m->unpack.finish();
		std::string why;
		if (state == 3) why = "the set could not be unpacked: " + m->unpack.error();
		else {
			m->note("the set is unpacked: " + std::to_string(m->unpack.total() >> 20) + " MB");
			m->ph = impl::phase::idle;
			if (start_processes(why)) return;
		}
		m->fail(why);
		return;
	}
	m->last_pump = now;
	if (m->suspend(false)) m->note("the machine runs again: the game resumed (pause " + std::to_string(m->pauses) + ")");
	if (m->ph == impl::phase::running && m->s.respawn && !linux_program(m->s.start).empty()) {
		if (now - m->last_check >= 100) { m->last_check = now; m->respawn(now); }
		return;
	}
	if (now - m->last_check < 100) return;
	if (m->ph == impl::phase::running && (!m->makers.empty() || m->makers_gone)) {
		m->last_check = now;
		m->watch_makers(now);
		return;
	}
	if (m->ph != impl::phase::waiting) return;
	m->last_check = now;
	std::string why;
	const int port = m->makers.empty() ? m->s.display_port : m->makers_port;
	const bool ready = m->display.alive() && listens(m->display.pid, port);
	if (!m->makers.empty() && !ready) {
		// the set's own display program: VPMU's display in its place, before the game looks for one
		std::string gone;
		if (!m->display.alive()) gone = "ended before it listened (exit code " + std::to_string(m->display.exit_code()) + ")";
		else if (now - m->display_at >= k_makers_wait_ms) gone = "does not listen after " + std::to_string((now - m->display_at) / 1000) + " s";
		else return;
		m->drop_makers(gone);
		if (m->start_ours(m->s.display_port, why) && m->start_game(why)) m->ph = impl::phase::running;
		else m->fail(why);
		return;
	}
	if (!m->display.alive()) {
		m->fail("the display ended before it listened (exit code " + std::to_string(m->display.exit_code()) + ")");
		return;
	}
	if (!ready && now - m->display_at < k_display_wait_ms) return;
	if (ready) m->note("the display listens on " + std::to_string(port) + " after " + std::to_string(now - m->display_at) + " ms: the game starts");
	else m->note("the display does not listen on " + std::to_string(port) + " yet: the game starts regardless");
	if (m->start_game(why)) m->ph = impl::phase::running;
	else m->fail(why);
}

void game::stop()
{
	m->unpack.stop();
	if (m->watcher.joinable()) {
		m->quit = true;
		m->watcher.join();
	}
	m->suspend(false);   // a suspended process cannot be ended cleanly
	{
		std::lock_guard<std::mutex> lk(m->mu);
		for (child *c : { &m->py, &m->display }) {
			if (!c->process) continue;
			if (c->alive()) TerminateProcess(c->process, 1);
			WaitForSingleObject(c->process, 2000);
			CloseHandle(c->process);
			*c = child();
		}
		m->suspended = false;
	}
	if (m->job) {
		TerminateJobObject(m->job, 1);   // whatever they started
		CloseHandle(m->job);
		m->job = nullptr;
	}
	m->game_out.close();
	m->display_out.close();
	m->host_out.close();
	if (m->avd) m->avd->stop();   // it sends over the link and writes the frames: first
	if (m->av) {
		m->note(m->av->describe());
		m->av.reset();
	}
	{
		std::lock_guard<std::mutex> lk(m->av_mu);
		m->avd.reset();
	}
	m->makers.clear();
	m->makers_gone = 0;
	m->frames.close();
	m->frames_name.clear();
	m->more_frames.clear();
	m->more_seen.clear();
	m->screens_spec.clear();
	if (m->sound_ring.is_open()) {
		char line[160];
		snprintf(line, sizeof line, "the game's sound: %.1f s played, %.1f s of silence where it had none ready",
			double(m->sound_read) / 44100.0, double(m->sound_short) / 44100.0);
		m->note(line);
	}
	m->sound_ring.close();
	const std::string how2 = m->sound2.close();
	if (!how2.empty()) m->note("its second program's: " + how2);
	m->sound_name.clear();
	m->ph = impl::phase::idle;
	m->failed.clear();
}

bool game::running(std::string &reason) const
{
	switch (m->ph) {
	case impl::phase::idle: reason = "not started"; return false;
	case impl::phase::unpacking: return true;
	case impl::phase::failed: reason = m->failed; return false;
	case impl::phase::waiting:
		if (m->display.alive() || !m->makers.empty()) return true;   // VPMU's display takes its own program's place (pump)
		reason = "the display ended (exit code " + std::to_string(m->display.exit_code()) + ")";
		return false;
	case impl::phase::running:
		if (m->s.respawn && !linux_program(m->s.start).empty()) return true;   // an ended program starts again (pump)
		if (m->py.process && !m->py.alive()) { reason = "the game's process ended (exit code " + std::to_string(m->py.exit_code()) + ")"; return false; }
		if (!m->makers.empty() || m->makers_gone) return true;   // VPMU's display takes the place of an ended one (pump)
		if (m->display.process && !m->display.alive()) { reason = "the display ended (exit code " + std::to_string(m->display.exit_code()) + ")"; return false; }
		return true;
	}
	return false;
}

int game::frame(uint32_t *dst, int dst_pitch, int width, int height, int screen)
{
	if (screen > 0) {
		const size_t i = size_t(screen - 1);
		if (i >= m->more_frames.size()) return -1;
		return spooky_frames::read_newest(m->more_frames[i]->header(), m->more_seen[i], dst, dst_pitch, width, height);
	}
	const int r = spooky_frames::read_newest(m->frames.header(), m->frames_seen, dst, dst_pitch, width, height);
	if (r > 0) m->frames_shown++;
	return r;
}

bool game::sound(int16_t *left, int16_t *right, int frames)
{
	std::lock_guard<std::mutex> lk(m->av_mu);
	if (m->avd) return m->avd->sound(left, right, frames);
	if (!m->sound_ring.is_open() || frames <= 0) return false;
	const size_t got = m->sound_ring.read(left, right, size_t(frames));
	m->sound_read += got;
	if (got < size_t(frames) && m->ph == impl::phase::running) m->sound_short += size_t(frames) - got;
	m->sound2.read(left, right, frames, true);
	return true;
}

int game::preparing() const
{
	return m->ph == impl::phase::unpacking && m->unpack.state() == 1 ? m->unpack.percent() : -1;
}

std::string game::describe() const
{
	const spooky_frames::Header *h = m->frames.header();
	char s[256];
	snprintf(s, sizeof s, "game %s, display %s; LCD %u frames from the display, %llu shown; %llu pauses",
		m->py.alive() ? "runs" : m->py.process ? "ended" : "not started",
		m->display.alive() ? "runs" : m->display.process ? "ended" : "none",
		h ? h->frames.load() : 0u, (unsigned long long)m->frames_shown, (unsigned long long)m->pauses);
	std::string r(s);
	if (m->restarts) r += "; " + std::to_string(m->restarts) + " programs started again (game_setup::respawn)";
	return m->av ? r + "; " + m->av->describe() : r;
}

#elif !defined(__APPLE__) // Linux: the display - Spooky's own Linux player - under libspooky_host.so, or VPMU's stand-in
// for the cabinet's display program (Hot Wheels); the game under the set's Python. Both inside bubblewrap (spooky_sandbox.h)

namespace {

// the machine is taken as paused once no pump has run for this long (PinMAME pumps every frame, ~17 ms)
constexpr uint64_t k_pause_after_ms = 250;
// how long the display has to start listening before the game starts regardless (the game then logs why)
constexpr uint64_t k_display_wait_ms = 60000;
// the version VPMU's stand-in for the cabinet's display program greets the game with: Hot Wheels'
const char *const k_display_version = "1.1.3";

uint64_t tick_ms()
{
	return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

// the folder of this library, where libspooky_host.so, proc_host.py and pinproc.so are
std::string library_folder()
{
	Dl_info di {};
	if (!dladdr(reinterpret_cast<void *>(&tick_ms), &di) || !di.dli_fname) return std::string();
	// absolute: the sandbox binds it by its path
	char *real = realpath(di.dli_fname, nullptr);
	const std::string p = real ? std::string(real) : std::string(di.dli_fname);
	free(real);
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

// the ELF interpreter a 64-bit program asks for (its PT_INTERP); empty: none, or not such a program
std::string elf_interpreter(const std::string &path)
{
	std::string interp;
	const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
	if (fd < 0) return interp;
	Elf64_Ehdr h;
	if (pread(fd, &h, sizeof h, 0) == ssize_t(sizeof h) && memcmp(h.e_ident, ELFMAG, SELFMAG) == 0 && h.e_ident[EI_CLASS] == ELFCLASS64 &&
		h.e_phentsize == sizeof(Elf64_Phdr))
		for (unsigned i = 0; i < h.e_phnum && interp.empty(); i++) {
			Elf64_Phdr ph;
			if (pread(fd, &ph, sizeof ph, off_t(h.e_phoff + i * sizeof ph)) != ssize_t(sizeof ph)) break;
			if (ph.p_type != PT_INTERP || ph.p_filesz < 2 || ph.p_filesz > 256) continue;
			std::string name(size_t(ph.p_filesz), '\0');
			if (pread(fd, &name[0], name.size(), off_t(ph.p_offset)) == ssize_t(name.size())) interp = name.c_str();
		}
	close(fd);
	return interp;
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

// the inodes of the sockets listening on a TCP port (IPv4 and IPv6)
std::vector<unsigned long> listening_inodes(int port)
{
	std::vector<unsigned long> out;
	for (const char *table : { "/proc/net/tcp", "/proc/net/tcp6" }) {
		FILE *f = fopen(table, "r");
		if (!f) continue;
		char line[512];
		if (!fgets(line, sizeof line, f)) { fclose(f); continue; }   // the header
		while (fgets(line, sizeof line, f)) {
			char local[128];
			unsigned state = 0;
			unsigned long inode = 0;
			// sl local_address rem_address st tx_queue:rx_queue tr:tm->when retrnsmt uid timeout inode
			if (sscanf(line, " %*s %127s %*s %x %*s %*s %*s %*s %*s %lu", local, &state, &inode) != 3) continue;
			const char *colon = strrchr(local, ':');
			if (state == 0x0A && colon && int(strtol(colon + 1, nullptr, 16)) == port) out.push_back(inode);
		}
		fclose(f);
	}
	return out;
}

// whether process pid has one of these sockets open
bool holds_socket(pid_t pid, const std::vector<unsigned long> &inodes)
{
	const std::string fds = "/proc/" + std::to_string(long(pid)) + "/fd";
	DIR *d = opendir(fds.c_str());
	if (!d) return false;
	bool found = false;
	while (dirent *e = readdir(d)) {
		char target[64];
		const ssize_t n = readlink((fds + "/" + e->d_name).c_str(), target, sizeof target - 1);
		if (n <= 0) continue;
		target[n] = '\0';
		unsigned long inode = 0;
		if (sscanf(target, "socket:[%lu]", &inode) == 1 && std::find(inodes.begin(), inodes.end(), inode) != inodes.end()) {
			found = true;
			break;
		}
	}
	closedir(d);
	return found;
}

// whether a process of the group `group` listens on a TCP port: one of its open files is a socket listening there.
// The group, not the process VPMU started: inside the sandbox that one is bwrap, the display its child
bool listens(pid_t group, int port)
{
	const std::vector<unsigned long> inodes = listening_inodes(port);
	if (inodes.empty()) return false;
	DIR *d = opendir("/proc");
	if (!d) return false;
	bool found = false;
	for (dirent *e; !found && (e = readdir(d));) {
		char *end = nullptr;
		const long pid = strtol(e->d_name, &end, 10);
		if (pid <= 0 || !end || *end) continue;
		char path[64], line[512];
		snprintf(path, sizeof path, "/proc/%ld/stat", pid);
		FILE *f = fopen(path, "r");
		if (!f) continue;
		const bool got = fgets(line, sizeof line, f) != nullptr;
		fclose(f);
		const char *close_paren = got ? strrchr(line, ')') : nullptr;   // the name may hold spaces and parentheses
		long pgrp = 0;
		if (close_paren && sscanf(close_paren + 1, " %*c %*d %ld", &pgrp) == 1 && pgrp == long(group))
			found = holds_socket(pid_t(pid), inodes);
	}
	closedir(d);
	return found;
}

struct child {
	pid_t pid = 0;
	bool ended = false;
	int status = 0;
	uint32_t sound_as = 0;   // a Linux program's number in the sound's ring (VPMU_PROC_SOUND_AS), its own for each start
	// reaps it if it ended; true when it has
	bool reaped()
	{
		if (!pid || ended) return true;
		int st = 0;
		const pid_t r = waitpid(pid, &st, WNOHANG);
		if (r == pid || (r < 0 && errno == ECHILD)) {
			ended = true;
			status = r == pid ? st : 0;
			return true;
		}
		return false;
	}
	bool alive() { return pid && !reaped(); }
	std::string how() const
	{
		char s[64];
		if (WIFSIGNALED(status)) snprintf(s, sizeof s, "signal %d", WTERMSIG(status));
		else snprintf(s, sizeof s, "exit code %d", WEXITSTATUS(status));
		return s;
	}
};

// a child in process group `group` (0: a group of its own), its output to `out` (-1: nowhere), in cwd; `keep`: the
// descriptors it keeps (else every one of ours marked close-on-exec closes). The child does only system calls
// between fork and exec: everything it needs is made here first
// `box`: inside bwrap (`bwrap`, spooky_sandbox.h), else raw
bool launch(const std::string &exe, const std::vector<std::string> &args, const std::vector<std::string> &env, const std::string &cwd,
	int out, pid_t group, std::initializer_list<int> keep, child &c, int &error, const spooky_sandbox::paths *box = nullptr, const std::string &bwrap = std::string())
{
	std::vector<std::string> all;
	if (box) all = spooky_sandbox::args(bwrap, *box);
	all.insert(all.end(), args.begin(), args.end());
	const std::string &program = box ? bwrap : exe;
	std::vector<char *> argv, envp;
	for (const std::string &a : all) argv.push_back(const_cast<char *>(a.c_str()));
	argv.push_back(nullptr);
	for (const std::string &e : env) envp.push_back(const_cast<char *>(e.c_str()));
	envp.push_back(nullptr);
	const int nul = open("/dev/null", O_RDWR | O_CLOEXEC);
	const pid_t pid = fork();
	if (pid < 0) {
		error = errno;
		if (nul >= 0) close(nul);
		return false;
	}
	if (pid == 0) {
		setpgid(0, group);
		if (nul >= 0) dup2(nul, 0);
		const int o = out >= 0 ? out : nul;
		if (o >= 0) { dup2(o, 1); dup2(o, 2); }
		for (const int fd : keep) if (fd >= 0) fcntl(fd, F_SETFD, 0);
		if (chdir(cwd.c_str()) != 0) _exit(126);
		execve(program.c_str(), argv.data(), envp.data());
		_exit(127);
	}
	setpgid(pid, group ? group : pid);   // also here, so it holds before we signal the group
	if (nul >= 0) close(nul);
	c = child();
	c.pid = pid;
	return true;
}

std::string joined(const std::vector<std::string> &args)
{
	std::string s;
	for (const std::string &a : args) s += (s.empty() ? "" : " ") + a;
	return s;
}

} // namespace

struct game::impl {
	log_fn log;
	game_setup s;
	std::string code, root, work, libdir;
	child display, py;
	game_log game_out, display_out, host_out;   // what the game prints, in game.log (a native one's display program: display.log), and proc_host.py's own log
	pid_t group = 0;     // the game's process group: the display's, the game joins it (one pause, one stop)
	int lifeline = -1;   // the pipe's end we hold: when it closes (we stop, or our process goes) the display's host ends the group
	enum class phase { idle, unpacking, waiting, running, failed } ph = phase::idle;
	spooky_unpack::set_unpack unpack;
	uint64_t display_at = 0, last_check = 0;
	std::string failed;
	godot_screen::choice screen;   // where the display draws (Spooky's own, on Unity: start_display)

	// a game whose display program VPMU stands in for (Hot Wheels): its link, listening before the game starts
	std::unique_ptr<av_link> av;
	std::unique_ptr<av_display> avd;   // VPMU draws the game's screen (Hot Wheels): its frames into the first block

	spooky_frames::Mapping frames;
	std::string frames_name;
	uint32_t frames_seen = 0;
	uint64_t frames_shown = 0;
	// a game that draws its own windows: a block for each past the first (which is frames), and what the host is told
	std::vector<std::unique_ptr<spooky_frames::Mapping>> more_frames;
	std::vector<uint32_t> more_seen;   // the frames each of more_frames had when last read
	std::string screens_spec;

	// a game that is a Linux program of its own (Pinball Brothers' Alien), run natively: its programs (the game in py,
	// the one beside it in display) each in a process group of its own, so that one starts again alone; their sound
	// into PinMAME's (game_setup::sound), and their restarts (game_setup::respawn)
	bool native = false;
	int life_in = -1;   // the lifeline's end each of its programs holds: they start again
	vpmu_proc_sound::ring sound_ring;
	std::string sound_name;
	uint64_t sound_read = 0, sound_short = 0;
	uint64_t ended_at[2] = { 0, 0 }, restarts = 0;
	uint32_t sound_starts = 0;   // native programs started so far: the last one's number in the sound's ring

	// the pause: a thread of ours watches the pumps
	std::mutex mu;                           // suspended, and the group for the watcher
	std::atomic<uint64_t> last_pump { 0 };
	bool suspended = false;
	uint64_t pauses = 0;
	std::thread watcher;
	std::atomic<bool> quit { false };

	void note(const std::string &line) { if (log) log(line); }

	// a signal to the game's group, and a native game's other program's (under mu)
	void signal_all(int sig)
	{
		if (!native) { if (group) kill(-group, sig); return; }
		for (child *c : { &py, &display })
			if (c->alive()) kill(-c->pid, sig);   // one that ended is reaped: its number may be another's by now
	}

	// the sandbox both programs run in (spooky_sandbox.h, as Spooky's game): of the user's files the set and VPMU's
	// folder (read-only), the state folder (read-write). False with why in error; raw is SPOOKY_SANDBOX=0
	bool sandbox(spooky_sandbox::paths &p, std::string &bwrap, const std::string &cwd, std::string &error)
	{
		bwrap = spooky_sandbox::find_on_path("bwrap");
		// on the table's display, as Spooky's: what to do first
		if (bwrap.empty()) { error = "install bubblewrap: the game runs only inside it, and its program (bwrap) is not on the PATH"; return false; }
		p.home = work + "/home";
		if (!make_dirs(p.home)) { error = "the game's home cannot be made: " + p.home; return false; }
		p.ro = { s.set, libdir };
		p.rw = { root };
		p.chdir = cwd;
		return true;
	}

	bool suspend(bool on)
	{
		std::lock_guard<std::mutex> lk(mu);
		if (on == suspended || !group) return false;
		if (native) signal_all(on ? SIGSTOP : SIGCONT);   // (one of them may be ending: nothing to say about it)
		else if (kill(-group, on ? SIGSTOP : SIGCONT) != 0) return false;
		suspended = on;
		if (on) pauses++;
		return true;
	}

	// a Linux program's sound for PinMAME's (game_setup::sound): a ring its /dev/dsp writes into (libproc_native.so)
	void make_sound()
	{
		static unsigned made = 0;
		char name[64];
		snprintf(name, sizeof name, "proc_sound_%s_%u", shm_leftovers::mine().c_str(), ++made);
		sound_read = 0;
		sound_short = 0;
		if (sound_ring.create(name)) {
			sound_name = name;
			note(std::string("the game's sound into PinMAME's: ") + name);
		} else {
			sound_name.clear();
			note("no block for the game's sound: it is not heard");
		}
	}

	// The folder the program is in, as the sandbox shows it (/game/alien, /opt/game): the set's, each entry read-only,
	// inside a folder of the work folder's (program/) that takes the new files the program writes beside itself (its log,
	// its mark of a game in play), with the state folder's own nvram/ (files/<folder>/nvram, where the ELF host keeps it
	// too), which begins as the set's. No overlay: bubblewrap has those since 0.11 only, and they need a file system that
	// can hold them. The arguments for bubblewrap; empty with why in error
	std::vector<std::string> program_folder(const std::string &folder, std::string &error)
	{
		namespace fs = std::filesystem;
		const std::string from = code + folder, own = work + "/program", saves = root + "/files" + folder + "/nvram";
		std::vector<std::string> a = { "--bind", own, folder };
		if (!make_dirs(own) || !make_dirs(saves)) { error = "the game's state folder cannot be made: " + saves; return {}; }
		std::error_code ec;
		if (is_dir(from + "/nvram"))
			fs::copy(from + "/nvram", saves, fs::copy_options::recursive | fs::copy_options::skip_existing, ec);
		if (ec) { error = "the game's first settings do not go in " + saves + ": " + ec.message(); return {}; }
		for (fs::directory_iterator i(from, ec), end; !ec && i != end; i.increment(ec)) {
			const std::string name = i->path().filename().string(), at = own + "/" + name;
			if (name == "nvram") continue;
			// where bubblewrap mounts it: made here, as two programs start at once
			if (is_dir(i->path().string())) make_dirs(at);
			else if (const int fd = open(at.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0644); fd >= 0) close(fd);
			a.insert(a.end(), { "--ro-bind", i->path().string(), folder + "/" + name });
		}
		if (ec) { error = "the set's " + from + " is not read: " + ec.message(); return {}; }
		make_dirs(own + "/nvram");
		a.insert(a.end(), { "--bind", saves, folder + "/nvram" });
		return a;
	}

	// A game that is a Linux program of its own (Pinball Brothers' Alien), natively, as its cabinet runs it: inside
	// bubblewrap, the code folder (the machine's root filesystem, game/root) never written: the program's folder is
	// program_folder's, its /opt and /var are the state folder's files/opt and files/var (its settings: files/opt/eeprom),
	// /tmp the work folder's temp/ (shared by its programs); its libraries the set's (the C library this computer's), its
	// GStreamer plugins the set's. Under libspooky_host.so (the boards' serial lines, VPMU_ELF_SERIAL, as
	// pseudo-terminals; nothing else started; the lifeline) and libproc_native.so (its windows into VPMU's blocks, its
	// /dev/dsp into VPMU's sound). It has no use for this computer's window system and sound server, so their sockets are
	// not in its sandbox. The start's words before the program are its environment; its output in <log_name>
	bool start_program(const std::string &part, child &c, const std::string &log_name, std::string &error)
	{
		const std::string program = linux_program(part);
		const std::string shim = libdir + "/libspooky_host.so", native_lib = libdir + "/libproc_native.so";
		for (const std::string &f : { shim, native_lib })
			if (!is_file(f)) { error = f.substr(libdir.size() + 1) + " is not beside the library (the game runs under it)"; return false; }
		if (!spooky_sandbox::wanted()) { error = "this game runs only inside bubblewrap (its folders are bubblewrap's): SPOOKY_SANDBOX=0 is not for it"; return false; }
		const std::string files = root + "/files", tag = log_name.substr(0, log_name.find('.'));
		for (const std::string &d : { files + "/opt", files + "/var/log", work + "/temp" })
			if (!make_dirs(d)) { error = "the game's state folder cannot be made: " + d; return false; }
		const std::string folder = program.substr(0, program.find_last_of('/'));
		std::vector<std::string> args = program_folder(folder, error);
		if (args.empty()) return false;
		spooky_sandbox::paths box;
		// VPMU and the set may be below this computer's /opt or /var themselves: bound over these
		box.system = { { files + "/opt", "/opt" }, { files + "/var", "/var" }, { work + "/temp", "/tmp" } };
		std::string bwrap;
		if (!sandbox(box, bwrap, folder, error)) return false;
		box.desktop = false;
		// a program for a system whose ELF interpreter is elsewhere than this computer's (Predator's Yocto programs:
		// /lib/ld-linux-x86-64.so.2, this computer's in /lib64) runs as an argument of this computer's, under its own
		// name; libproc_native.so tells it its path (VPMU_NATIVE_EXE)
		std::string loader;
		const std::string interp = elf_interpreter(code + program);
		if (!interp.empty() && !is_file(interp)) {
			for (const char *l : { "/lib64/ld-linux-x86-64.so.2", "/usr/lib64/ld-linux-x86-64.so.2", "/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2" })
				if (is_file(l)) { loader = l; break; }
			if (loader.empty()) { error = program + " asks for " + interp + ", and this computer has no ELF interpreter of its kind"; return false; }
		}
		// what the dynamic linker reads is set inside, never in bubblewrap's own environment: bubblewrap starts outside
		// the sandbox, and must not load a library of the set's
		std::string libs, plugins, plugins_010;
		for (const char *d : { "/lib", "/usr/lib" }) {
			if (is_dir(code + d)) libs += (libs.empty() ? "" : ":") + code + d;
			if (plugins.empty() && is_dir(code + d + "/gstreamer-1.0")) plugins = code + d + "/gstreamer-1.0";
			if (plugins_010.empty() && is_dir(code + d + "/gstreamer-0.10")) plugins_010 = code + d + "/gstreamer-0.10";
		}
		box.setenv = { { "LD_LIBRARY_PATH", libs }, { "LD_PRELOAD", shim + ":" + native_lib } };
		std::vector<std::pair<std::string, std::string>> vars = {
			{ "LD_PRELOAD", "" }, { "LD_LIBRARY_PATH", "" },
			{ "GST_PLUGIN_SYSTEM_PATH_1_0", plugins },
			{ "GST_PLUGIN_PATH_1_0", "" },
			{ "GST_REGISTRY_1_0", "/tmp/gstreamer-registry.bin" },
			{ "AUDIODEV", "/dev/dsp" },
			{ "DISPLAY", "" }, { "WAYLAND_DISPLAY", "" }, { "XAUTHORITY", "" }, { "PULSE_SERVER", "" },
			{ "SPOOKY_HOST_LOG", work + "/" + tag + "-host.log" },
			{ "SPOOKY_HOST_LIFELINE", life_in >= 0 ? std::to_string(life_in) : std::string() },
			{ "VPMU_PROC_FRAMES", screens_spec },
			{ "VPMU_PROC_SOUND", sound_name },
			{ "VPMU_PROC_SOUND_AS", std::to_string(++sound_starts) },
			{ "TMPDIR", "/tmp" },
			{ "VPMU_NATIVE_EXE", loader.empty() ? std::string() : program },
		};
		if (!plugins_010.empty())   // Heighway's Alien: GStreamer 0.10, whose names have no version
			vars.insert(vars.end(), { { "GST_PLUGIN_SYSTEM_PATH", plugins_010 }, { "GST_PLUGIN_PATH", "" }, { "GST_REGISTRY", "/tmp/gstreamer-registry-0.10.bin" } });
		// /dev/dsp a character device, as SDL2's OSS driver looks for one before it opens it (libproc_native.so's open
		// gives the program its pipe: nothing reaches /dev/null)
		args.insert(args.end(), { "--dev-bind", "/dev/null", "/dev/dsp", "--" });
		bool at_program = false;
		for (size_t at = 0; at < part.size();) {
			size_t end = part.find(' ', at);
			if (end == std::string::npos) end = part.size();
			const std::string word = part.substr(at, end - at);
			at = end + 1;
			if (word.empty()) continue;
			if (at_program || word[0] == '/') {
				if (!at_program && !loader.empty()) args.insert(args.end(), { loader, "--argv0", word });
				args.push_back(word);
				at_program = true;
				continue;
			}
			const size_t eq = word.find('=');
			if (eq == std::string::npos || eq == 0) continue;
			const std::string name = word.substr(0, eq);
			std::string value = word.substr(eq + 1);
			// a folder of the machine's libraries (Predator's GST_PLUGIN_PATH=/lib/gstreamer-1.0): the set's
			if (value.compare(0, 5, "/lib/") == 0 && is_dir(code + value)) value = code + value;
			// the boards' serial lines: the shim's pseudo-terminals, by the device's name
			vars.push_back({ name == "VPMU_ELF_SERIAL" ? std::string("SPOOKY_HOST_LINKS") : name, value });
		}
		const std::string log_path = work + "/" + log_name;
		const int out = (log_name == "game.log" ? game_out : display_out).begin(log_path);
		int e = 0;
		const bool ok = launch(program, args, environment(vars), work, out, 0, { life_in }, c, e, &box, bwrap);
		if (out >= 0) close(out);
		if (!ok) { error = program + " does not start (" + strerror(e) + ")"; return false; }
		c.sound_as = sound_starts;
		note((log_name == "game.log" ? "the game runs in bubblewrap: process " : "its display program runs in bubblewrap: process ") +
			std::to_string(long(c.pid)) + ", " + program + " (its output in " + log_path + ")");
		return true;
	}

	// a native game's program that ended starts again a second later, as its cabinet's init has it
	void respawn(uint64_t now)
	{
		const std::vector<std::string> parts = linux_parts(s.start);
		child *const cs[2] = { &py, &display };
		const char *const logs[2] = { "game.log", "display.log" };
		for (size_t i = 0; i < 2 && i < parts.size(); i++) {
			child &c = *cs[i];
			{
				std::lock_guard<std::mutex> lk(mu);
				if (!c.pid || c.alive()) { ended_at[i] = 0; continue; }
			}
			if (!ended_at[i]) {
				ended_at[i] = now ? now : 1;
				sound_ring.ended(c.sound_as);
				if (WIFEXITED(c.status) && WEXITSTATUS(c.status) == 127) {   // the dynamic linker's: it would not start the next time either
					signal_all(SIGKILL);
					fail((i ? "the game's display program" : "the game") + std::string(" does not start: a library is missing (see ") + work + "/" + logs[i] + ")");
					return;
				}
				note(std::string(i ? "its display program" : "the game") + " ended (" + c.how() + "): it starts again in a second, as its cabinet's init has it");
				// a game that leaves by itself ends its display program too. One that crashed leaves it on the scene of
				// the game that is gone, under the new one's: it starts afresh as well
				if (i == 0 && !(WIFEXITED(c.status) && WEXITSTATUS(c.status) == 0) && parts.size() > 1 && display.alive()) {
					note("its display program starts again with it");
					kill(-display.pid, SIGKILL);
				}
				continue;
			}
			if (now - ended_at[i] < 1000) continue;
			ended_at[i] = 0;
			child fresh;
			std::string why;
			if (!start_program(parts[i], fresh, logs[i], why)) { fail(why); return; }
			std::lock_guard<std::mutex> lk(mu);
			c = fresh;
			if (i == 0) group = c.pid;
			restarts++;
		}
	}

	// how the display ended, as bwrap or the shim explains it if they do
	std::string display_end() const
	{
		if (WIFEXITED(display.status) && WEXITSTATUS(display.status) != 0) {
			const std::string why = godot_screen::why_ended(work + "/display-output.log");
			if (!why.empty()) return why;
		}
		return "the display ended before it listened (" + display.how() + ")";
	}
	// whether a display that ended before the game started is to start once more, in a window (godot_screen_mode.h): it drew
	// without one, and no picture came of it
	bool display_again(godot_screen::choice &c, std::string &why) const
	{
		const spooky_frames::Header *h = frames.header();
		return h && !h->frames.load() && godot_screen::in_window_now(c, WIFSIGNALED(display.status) || WEXITSTATUS(display.status) != 0, why);
	}

	// Spooky's own Linux player, under the shim: without a window, or in one parked out of sight (godot_screen_mode.h).
	// again: in the window, after a start without one that came to nothing
	bool start_display(std::string &error, bool again = false)
	{
		const std::string folder = code + "/" + s.display;
		const std::string exe = folder + "/main.x86_64";
		const std::string shim = libdir + "/libspooky_host.so";
		if (!is_file(shim)) { error = "libspooky_host.so is not beside the library (the game's display runs under it)"; return false; }
		if (!is_dir(folder + "/main_Data")) { error = "the set has no display in " + folder; return false; }
		if (!is_file(exe)) { error = "the set has no Linux player for the display (" + exe + ")"; return false; }
		if (access(exe.c_str(), X_OK) != 0) { error = "the display's player is not executable: " + exe; return false; }
		if (!again && !godot_screen::choose(screen, error)) return false;
		// the LCD: a block for its frames, with room for its window or 1080p, whichever is bigger
		static unsigned made = 0;
		char name[64];
		snprintf(name, sizeof name, "proc_frames_%s_%u", shm_leftovers::mine().c_str(), ++made);
		const uint32_t w = uint32_t(std::max(s.width > 0 ? s.width : 1280, 1920));
		const uint32_t h = uint32_t(std::max(s.height > 0 ? s.height : 720, 1080));
		frames_seen = 0;
		frames_shown = 0;
		if (frames.create(name, w * h * 4)) frames_name = name;
		else note("no block for the display's frames: PinMAME's screen stays black");
		int life[2];
		if (pipe(life) != 0) { error = "no pipe for the game's lifeline"; return false; }
		fcntl(life[0], F_SETFD, FD_CLOEXEC);
		fcntl(life[1], F_SETFD, FD_CLOEXEC);
		char lifeline_fd[16];
		snprintf(lifeline_fd, sizeof lifeline_fd, "%d", life[0]);
		const bool apart = root != set_root();
		const char *pre = getenv("LD_PRELOAD");
		const std::string preload = shim + (pre && *pre ? std::string(":") + pre : std::string());
		// sandboxed: the shim must not load into bwrap itself (its exec hook would stop bwrap starting the display), so
		// bwrap's environment has no LD_PRELOAD and bwrap sets it for the display
		const bool sandboxed = spooky_sandbox::wanted();
		spooky_sandbox::paths box;
		std::string bwrap;
		if (sandboxed) {
			if (!sandbox(box, bwrap, folder, error)) { close(life[0]); close(life[1]); return false; }
			box.setenv = { { "LD_PRELOAD", preload } };
		}
		else
			note("SPOOKY_SANDBOX=0: the display runs raw, outside bubblewrap");
		std::vector<std::pair<std::string, std::string>> set = {
			{ "LD_PRELOAD", sandboxed ? std::string() : preload },
			{ "SPOOKY_HOST_GAME", folder },
			{ "SPOOKY_HOST_CODE", apart ? code : std::string() },
			{ "SPOOKY_HOST_GAME_ROOT", root },
			{ "SPOOKY_HOST_LINKS", "" },
			{ "SPOOKY_HOST_LOG", work + "/display-host.log" },
			{ "SPOOKY_HOST_FRAMES", frames_name },
			{ "SPOOKY_HOST_LIFELINE", lifeline_fd },
			{ "TMPDIR", work + "/temp" },
		};
		const int dw = s.width > 0 ? s.width : 1280, dh = s.height > 0 ? s.height : 720;
		if (!frames_name.empty()) {   // without a block for its pictures the window is the only place they are seen
			godot_screen::apply_unity(screen, dw, dh, set, box);
			note("the display draws " + std::string(screen.window ? "in a window out of sight" : "without a window") + ", " + std::to_string(dw) + "x"
				+ std::to_string(dh) + " (" + screen.why + ")");
		}
		const std::vector<std::string> env = environment(set);
		// as the cabinet starts it ("./main.x86_64 ." in its folder)
		const std::vector<std::string> args = { exe, "-force-glcore", "-screen-fullscreen", "0",
			"-screen-width", std::to_string(dw), "-screen-height", std::to_string(dh), "-logFile", work + "/display.log", "." };
		const int out = open((work + "/display-output.log").c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);   // this start's alone: display_end reads it
		int e = 0;
		const bool ok = launch(exe, args, env, folder, out, 0, { life[0] }, display, e, sandboxed ? &box : nullptr, bwrap);
		if (out >= 0) close(out);
		close(life[0]);
		if (!ok) {
			close(life[1]);
			error = std::string("the display does not start (") + strerror(e) + ")";
			return false;
		}
		lifeline = life[1];
		{
			std::lock_guard<std::mutex> lk(mu);
			group = display.pid;
		}
		display_at = tick_ms();
		note("the display runs" + std::string(sandboxed ? " in bubblewrap" : "") + ": process " + std::to_string(long(display.pid)) + ", " + joined(args));
		return true;
	}

	// a game that draws its own windows (s.screens, "1366x768 640x480"): a block for each one's frames, the first on
	// PinMAME's screen; the host takes the frames in the game's process (VPMU_PROC_FRAMES: "<block>=<w>x<h> ...")
	void make_screens()
	{
		static unsigned made = 0;
		screens_spec.clear();
		more_frames.clear();
		more_seen.clear();
		frames_seen = 0;
		frames_shown = 0;
		for (size_t at = 0; at < s.screens.size();) {
			size_t end = s.screens.find(' ', at);
			if (end == std::string::npos) end = s.screens.size();
			const std::string size = s.screens.substr(at, end - at);
			at = end + 1;
			unsigned w = 0, h = 0;
			if (sscanf(size.c_str(), "%ux%u", &w, &h) != 2 || !w || !h || w > 8192 || h > 8192) continue;
			char name[64];
			snprintf(name, sizeof name, "proc_frames_%s_%u", shm_leftovers::mine().c_str(), ++made);
			spooky_frames::Mapping *block = &frames;
			if (!screens_spec.empty()) {
				more_frames.emplace_back(new spooky_frames::Mapping);
				more_seen.push_back(0);
				block = more_frames.back().get();
			}
			if (!block->create(name, w * h * 4)) {
				note("no block for the game's " + size + " window's frames: it stays black");
				continue;
			}
			if (block == &frames) frames_name = name;
			screens_spec += (screens_spec.empty() ? "" : " ") + std::string(name) + "=" + size;
		}
		if (!screens_spec.empty()) note("the game's windows, taken in its process: " + screens_spec);
	}

	// a picture of the game's display (av_display) into its screen's block
	void put_frame(int screen, const uint32_t *px, int w, int h)
	{
		if (screen > int(more_frames.size())) return;   // no block: the game's entry names no such screen
		spooky_frames::Writer out((screen ? *more_frames[size_t(screen - 1)] : frames).header());
		if (uint8_t *p = out.begin(uint32_t(w), uint32_t(h), uint32_t(w) * 4, 0)) {
			memcpy(p, px, size_t(w) * size_t(h) * 4);
			out.commit();
		}
	}

	bool start_game(std::string &error)
	{
		if (native) {
			// the game, then the program beside it (in the display's place: it is the game's display program)
			const std::vector<std::string> parts = linux_parts(s.start);
			if (parts.size() > 2) { error = "a start runs two programs at most: " + s.start; return false; }
			if (life_in < 0) {
				int life[2];
				if (pipe(life) != 0) { error = "no pipe for the game's lifeline"; return false; }
				fcntl(life[0], F_SETFD, FD_CLOEXEC);
				fcntl(life[1], F_SETFD, FD_CLOEXEC);
				life_in = life[0];
				lifeline = life[1];
			}
			if (!start_program(parts[0], py, "game.log", error)) return false;
			{
				std::lock_guard<std::mutex> lk(mu);
				group = py.pid;
			}
			return parts.size() < 2 || start_program(parts[1], display, "display.log", error);
		}
		const std::string set = s.set;
		// the set's own Python, of the version the game is made for (2.7 unless it says another: Galactic Tank Force's 3.14)
		const std::string version = s.python.empty() ? "2.7" : s.python;
		const std::string in_set = "player/linux/python/bin/python" + version, python = set + "/" + in_set;
		const std::string host = libdir + "/proc_host.py";
		if (!is_file(python)) { error = "the set has no Python for Linux (" + in_set + "): it is to be made on Linux"; return false; }
		if (access(python.c_str(), X_OK) != 0) { error = "the set's Python is not executable: " + python; return false; }
		if (!is_file(host)) { error = "proc_host.py is not beside the library (the game runs under it)"; return false; }
		// Python 3 looks for its module by its own version's name (pinproc.cpython-314-x86_64-linux-gnu.so) before pinproc.so
		std::string module = "pinproc.so";
		if (!s.python.empty()) {
			std::string digits;
			for (char c : version) if (c != '.') digits += c;
			module = "pinproc.cpython-" + digits + "-x86_64-linux-gnu.so";
		}
		if (!is_file(libdir + "/" + module)) note(module + " is not beside the library: the game finds no board");
		// no display (whose host ends the group when the lifeline closes): the game's host watches the lifeline itself
		int life[2] = { -1, -1 };
		if (!group) {
			if (pipe(life) == 0) {
				fcntl(life[0], F_SETFD, FD_CLOEXEC);
				fcntl(life[1], F_SETFD, FD_CLOEXEC);
			} else {
				life[0] = life[1] = -1;
				note("no pipe for the game's lifeline: nothing ends the game if this program goes without stopping it");
			}
		}
		const bool sandboxed = spooky_sandbox::wanted();
		spooky_sandbox::paths box;
		std::string bwrap;
		if (sandboxed && !sandbox(box, bwrap, code, error)) {
			if (life[0] >= 0) { close(life[0]); close(life[1]); }
			return false;
		}
		if (!sandboxed) note("SPOOKY_SANDBOX=0: the game runs raw, outside bubblewrap");
		const std::string log_path = work + "/game.log";
		const int out = game_out.begin(log_path);
		const int notes = host_out.begin(work + "/host.log");
		const std::string sdl = set + "/player/linux/python/sdl2";
		const std::vector<std::string> env = environment({
			{ "VPMU_PROC_CODE", code },
			{ "VPMU_PROC_GAME", set + "/game" },
			{ "VPMU_PROC_STATE", root },
			{ "VPMU_PROC_START", s.start },
			{ "VPMU_PROC_PATH", libdir },
			{ "VPMU_PROC_LOG", work + "/host.log" },
			{ "VPMU_PROC_LOG_PIPE", notes >= 0 ? std::to_string(notes) : std::string() },
			{ "VPMU_PROC_LINK", s.link },
			{ "VPMU_PROC_FRAMES", screens_spec },
			{ "VPMU_PROC_CONFIG", s.config },
			// the port the game asks for, and =<port> when VPMU's display listens on another
			{ "VPMU_PROC_DISPLAY", s.display_port <= 0 ? std::string() : std::to_string(s.display_port)
				+ (av && av->port() && av->port() != s.display_port ? "=" + std::to_string(av->port()) : std::string()) },
			{ "VPMU_PROC_LIFELINE", life[0] >= 0 ? std::to_string(life[0]) : std::string() },
			{ "PYSDL2_DLL_PATH", is_dir(sdl) ? sdl : std::string() },
			{ "TMPDIR", work + "/temp" },
		});
		// -E: no PYTHON* settings of the PC's; -s: no user packages; -B: no .pyc written into the set; -u: the log as it comes
		// -X utf8 (Python 3): its text files read as on the cabinet, whatever this computer's locale
		std::vector<std::string> args = { python, "-E", "-s", "-B", "-u" };
		if (!s.python.empty()) args.insert(args.end(), { "-X", "utf8" });
		args.push_back(host);
		int e = 0;
		pid_t joins = 0;
		{
			std::lock_guard<std::mutex> lk(mu);
			joins = group;
		}
		const bool ok = launch(python, args, env, code, out, joins, { life[0], notes }, py, e, sandboxed ? &box : nullptr, bwrap);
		if (out >= 0) close(out);
		if (notes >= 0) close(notes);
		if (life[0] >= 0) close(life[0]);
		if (!ok) {
			if (life[1] >= 0) close(life[1]);
			error = std::string("the game does not start (") + strerror(e) + ")";
			return false;
		}
		if (life[1] >= 0) lifeline = life[1];
		if (!joins) {
			std::lock_guard<std::mutex> lk(mu);
			group = py.pid;
		}
		note("the game runs" + std::string(sandboxed ? " in bubblewrap" : "") + ": process " + std::to_string(long(py.pid)) + ", " + s.start + " (its output in " + log_path + ")");
		return true;
	}

	// the state folder when the game has none of its own: the set's game/, as the cabinet has it
	std::string set_root() const { return s.set + "/game"; }

	void fail(const std::string &why)
	{
		ph = phase::failed;
		failed = why;
		note(why);
	}
};

game::game(log_fn log) : m(new impl)
{
	m->log = std::move(log);
}

game::~game()
{
	stop();
}

bool game::start(const game_setup &setup, std::string &error)
{
	stop();
	m->s = setup;
	// the set: a folder of the user's own as it is; else its zip, unpacked into that folder unless it already is
	std::string note;
	const int u = m->unpack.begin(setup.set, setup.zip, note);
	if (u == spooky_unpack::set_unpack::missing) { error = note; return false; }
	if (!note.empty()) m->note(note);
	if (u == spooky_unpack::set_unpack::unpacking) {
		m->ph = impl::phase::unpacking;
		return true;
	}
	return start_processes(error);
}

// the display, then the game (or the game alone), from the set's folder
bool game::start_processes(std::string &error)
{
	const game_setup &setup = m->s;
	m->libdir = library_folder();
	// the code folder: the cabinet's /game/code, or the title's own folder there (game/houdini, game/hw/hotWheels)
	m->code = setup.set + "/game/" + (setup.code.empty() ? std::string("code") : setup.code);
	m->root = setup.state.empty() ? setup.set + "/game" : setup.state;
	m->work = m->root + "/vpmu";
	m->native = !linux_program(setup.start).empty();
	if (m->native) {
		if (!is_dir(m->code)) { error = "the set has no game in " + m->code; return false; }
		for (const std::string &part : linux_parts(setup.start)) {
			const std::string p = linux_program(part);
			if (p.empty() || !is_file(m->code + p)) { error = "the set's game has no " + (p.empty() ? part : p); return false; }
		}
		// its threads' library: the ELF host has its own, so a set made before it was in there plays on Windows alone
		bool threads = false;
		for (const char *f : { "/lib/libpthsem.so.20", "/lib/libpth.so.20", "/usr/lib/libpthsem.so.20" }) threads = threads || is_file(m->code + f);
		if (!threads) { error = "this set plays on Windows only: in the VPMU app, add the game again from its maker's software to play it on Linux"; return false; }
		if (!make_dirs(m->work + "/temp")) { error = "the game's state folder cannot be made: " + m->root; return false; }
		if (!setup.screens.empty()) m->make_screens();
		if (setup.sound) m->make_sound();
		if (!m->start_game(error)) { stop(); return false; }
		m->ph = impl::phase::running;
		m->quit = false;
		m->last_pump = 0;
		m->watcher = std::thread([this] {
			while (!m->quit) {
				usleep(50000);
				const uint64_t last = m->last_pump;
				if (last && tick_ms() - last > k_pause_after_ms && m->suspend(true))
					m->note("the machine is paused: the game and its display program are stopped with it");
			}
		});
		return true;
	}
	// the start's module: its last word (the words before it are the environment the cabinet's start-up sets), a
	// module in a package as its file there
	const size_t space = setup.start.find_last_of(' ');
	const std::string start = setup.start.substr(space == std::string::npos ? 0 : space + 1);
	std::string module = start.substr(0, start.find(':'));
	std::replace(module.begin(), module.end(), '.', '/');
	if (!is_dir(m->code)) { error = "the set has no game in " + m->code; return false; }
	// the module is in the code folder, or in one of the folders of the set's game/ the game imports from too
	// (VPMU_PROC_IMPORT of its start, by commas, '.' for game/ itself: Galactic Tank Force's procgame)
	bool found = is_file(m->code + "/" + module + ".py") || is_file(m->code + "/" + module + ".pyc");
	std::istringstream words(setup.start.substr(0, space == std::string::npos ? 0 : space));
	for (std::string word; !found && words >> word;) {
		const std::string key = "VPMU_PROC_IMPORT=";
		if (word.compare(0, key.size(), key) != 0) continue;
		std::istringstream list(word.substr(key.size()));
		for (std::string folder; !found && std::getline(list, folder, ',');) {
			if (folder.empty()) continue;
			const std::string at = setup.set + "/game/" + (folder == "." ? std::string() : folder + "/") + module;
			found = is_file(at + ".py") || is_file(at + ".pyc");
		}
	}
	if (!found) {
		error = "the set's game has no " + module + ".py";
		return false;
	}
	if (!make_dirs(m->work + "/temp")) { error = "the game's state folder cannot be made: " + m->root; return false; }
	// the cabinet's folders the game writes in, as the cabinet has them before its first boot
	for (size_t at = 0; at < setup.folders.size();) {
		size_t end = setup.folders.find(' ', at);
		if (end == std::string::npos) end = setup.folders.size();
		if (end > at) make_dirs(m->root + "/" + setup.folders.substr(at, end - at));
		at = end + 1;
	}
	if (!setup.display.empty()) {
		if (!m->start_display(error)) { stop(); return false; }
		m->ph = setup.display_port > 0 ? impl::phase::waiting : impl::phase::running;
		if (m->ph == impl::phase::running && !m->start_game(error)) { stop(); return false; }
	} else {
		if (!setup.screens.empty()) m->make_screens();
		if (setup.display_port > 0) {
			// VPMU stands in for the game's display program: it listens before the game tries it, as the cabinet's does,
			// and draws its screens from the game's assets (in the set's folder), each into its block
			m->av.reset(new av_link([this](const std::string &line) { m->note(line); }));
			m->avd.reset(new av_display([this](const std::string &line) { m->note(line); }));
			const std::string version = setup.display_version.empty() ? std::string(k_display_version) : setup.display_version;
			m->avd->maker_version(version);
			std::string why;
			const bool drawn = m->avd->start(std::string(), "game/" + (setup.code.empty() ? std::string("code") : setup.code) + "/assets/",
				m->code + "/assets", m->work + "/sound.log",
				[this](const std::string &json) { return m->av && m->av->send(json); },
				[this](int screen, const uint32_t *px, int w, int h) { m->put_frame(screen, px, w, h); }, why);
			if (!drawn) {
				m->note("the game's screen is not drawn: " + why);
				m->avd.reset();
			}
			const char *t = getenv("VPMU_PROC_AV_TRACE");
			const bool tracing = t && std::string(t) == "1";
			av_link::message_fn to_display;
			if (m->avd) to_display = [this](const std::string &line) { m->avd->message(line); };
			if (!m->av->start(setup.display_port, version, tracing ? m->work + "/av.log" : std::string(), to_display, error)) {
				stop();
				return false;
			}
		}
		if (!m->start_game(error)) { stop(); return false; }
		m->ph = impl::phase::running;
	}
	m->quit = false;
	m->last_pump = 0;
	m->watcher = std::thread([this] {
		while (!m->quit) {
			usleep(50000);
			const uint64_t last = m->last_pump;
			if (last && tick_ms() - last > k_pause_after_ms && m->suspend(true))
				m->note("the machine is paused: the game and its display are stopped with it");
		}
	});
	return true;
}

void game::pump()
{
	const uint64_t now = tick_ms();
	if (m->ph == impl::phase::unpacking) {
		const int state = m->unpack.state();
		if (state == 1) {
			const int tenth = m->unpack.new_tenth();
			if (tenth >= 0) m->note("unpacking the set: " + std::to_string(tenth * 10) + "% of " + std::to_string(m->unpack.total() >> 20) + " MB");
			return;
		}
		m->unpack.finish();
		std::string why;
		if (state == 3) why = "the set could not be unpacked: " + m->unpack.error();
		else {
			m->note("the set is unpacked: " + std::to_string(m->unpack.total() >> 20) + " MB");
			m->ph = impl::phase::idle;
			if (start_processes(why)) return;
		}
		m->fail(why);
		return;
	}
	m->last_pump = now;
	if (m->suspend(false)) m->note("the machine runs again: the game resumed (pause " + std::to_string(m->pauses) + ")");
	if (m->ph == impl::phase::running && m->native && m->s.respawn) {
		if (now - m->last_check >= 100) { m->last_check = now; m->respawn(now); }
		return;
	}
	if (m->ph != impl::phase::waiting || now - m->last_check < 100) return;
	m->last_check = now;
	if (!m->display.alive()) {
		std::string why = m->display_end();
		if (m->display_again(m->screen, why)) {
			m->note(why + ": the display starts once more, in a window");
			{
				std::lock_guard<std::mutex> lk(m->mu);
				m->group = 0;
			}
			if (m->lifeline >= 0) close(m->lifeline);   // what is left of the first ends with it
			m->lifeline = -1;
			m->frames.close();
			m->frames_name.clear();
			if (m->start_display(why, true)) return;
		}
		m->fail(why);
		return;
	}
	const bool ready = listens(m->display.pid, m->s.display_port);
	if (!ready && now - m->display_at < k_display_wait_ms) return;
	if (ready) m->note("the display listens on " + std::to_string(m->s.display_port) + " after " + std::to_string(now - m->display_at) + " ms: the game starts");
	else m->note("the display does not listen on " + std::to_string(m->s.display_port) + " yet: the game starts regardless");
	std::string why;
	if (m->start_game(why)) m->ph = impl::phase::running;
	else m->fail(why);
}

void game::stop()
{
	m->unpack.stop();
	if (m->watcher.joinable()) {
		m->quit = true;
		m->watcher.join();
	}
	m->suspend(false);   // a stopped process cannot close
	pid_t group = 0;
	{
		std::lock_guard<std::mutex> lk(m->mu);
		group = m->group;
	}
	if (group) {
		// asked first, as the cabinet's power button would; then the whole group is ended
		if (m->py.alive() || m->display.alive()) {
			{
				std::lock_guard<std::mutex> lk(m->mu);
				m->signal_all(SIGTERM);
			}
			const uint64_t until = tick_ms() + 3000;
			while ((m->py.alive() || m->display.alive()) && tick_ms() < until) usleep(20000);
			if (m->py.alive() || m->display.alive()) m->note("the game did not close: stopped");
		}
		{
			std::lock_guard<std::mutex> lk(m->mu);
			m->signal_all(SIGKILL);   // whatever of its group is left
		}
		for (child *c : { &m->py, &m->display })
			if (c->pid && !c->ended) {
				int st = 0;
				if (waitpid(c->pid, &st, 0) == c->pid) c->status = st;
				c->ended = true;
			}
	}
	if (m->lifeline >= 0) {
		close(m->lifeline);
		m->lifeline = -1;
	}
	if (m->life_in >= 0) {
		close(m->life_in);
		m->life_in = -1;
	}
	{
		std::lock_guard<std::mutex> lk(m->mu);
		m->py = child();
		m->display = child();
		m->group = 0;
		m->suspended = false;
	}
	m->game_out.close();
	m->display_out.close();
	m->host_out.close();
	if (m->sound_ring.is_open()) {
		char line[160];
		snprintf(line, sizeof line, "the game's sound: %.1f s played, %.1f s of silence where it had none ready",
			double(m->sound_read) / 44100.0, double(m->sound_short) / 44100.0);
		m->note(line);
	}
	m->sound_ring.close();
	m->sound_name.clear();
	m->ended_at[0] = m->ended_at[1] = 0;
	if (m->avd) m->avd->stop();   // it sends over the link and writes the frames: first
	if (m->av) {
		m->note(m->av->describe());
		m->av.reset();
	}
	m->avd.reset();
	m->frames.close();
	m->frames_name.clear();
	m->more_frames.clear();
	m->more_seen.clear();
	m->screens_spec.clear();
	m->ph = impl::phase::idle;
	m->failed.clear();
}

bool game::running(std::string &reason) const
{
	switch (m->ph) {
	case impl::phase::idle: reason = "not started"; return false;
	case impl::phase::unpacking: return true;
	case impl::phase::failed: reason = m->failed; return false;
	case impl::phase::waiting:
		if (m->display.alive()) return true;
		reason = m->display_end();
		{
			godot_screen::choice next = m->screen;
			std::string why = reason;
			return m->display_again(next, why);   // the next pump starts it
		}
	case impl::phase::running:
		if (m->native && m->s.respawn) return true;   // an ended program starts again (pump)
		if (m->py.pid && !m->py.alive()) { reason = "the game's process ended (" + m->py.how() + ")"; return false; }
		if (m->display.pid && !m->display.alive()) { reason = "the display ended (" + m->display.how() + ")"; return false; }
		return true;
	}
	return false;
}

int game::frame(uint32_t *dst, int dst_pitch, int width, int height, int screen)
{
	if (screen > 0) {
		const size_t i = size_t(screen - 1);
		if (i >= m->more_frames.size()) return -1;
		return spooky_frames::read_newest(m->more_frames[i]->header(), m->more_seen[i], dst, dst_pitch, width, height);
	}
	const int r = spooky_frames::read_newest(m->frames.header(), m->frames_seen, dst, dst_pitch, width, height);
	if (r > 0) m->frames_shown++;
	return r;
}

bool game::sound(int16_t *left, int16_t *right, int frames)
{
	if (m->avd) return m->avd->sound(left, right, frames);
	if (!m->sound_ring.is_open() || frames <= 0) return false;
	const size_t got = m->sound_ring.read(left, right, size_t(frames));
	m->sound_read += got;
	if (got < size_t(frames) && m->ph == impl::phase::running) m->sound_short += size_t(frames) - got;
	return true;
}

int game::preparing() const
{
	return m->ph == impl::phase::unpacking && m->unpack.state() == 1 ? m->unpack.percent() : -1;
}

std::string game::describe() const
{
	const spooky_frames::Header *h = m->frames.header();
	char s[256];
	snprintf(s, sizeof s, "game %s, display %s; LCD %u frames from the display, %llu shown; %llu pauses",
		m->py.alive() ? "runs" : m->py.pid ? "ended" : "not started",
		m->display.alive() ? "runs" : m->display.pid ? "ended" : "none",
		h ? h->frames.load() : 0u, (unsigned long long)m->frames_shown, (unsigned long long)m->pauses);
	return m->av ? std::string(s) + "; " + m->av->describe() : std::string(s);
}

#elif defined(VPMU_MACOS_SYNTHETIC_GAME_TEST)

// Test executable only: connects the real host, simulated board and display.
// It is not a security boundary or an implementation for actual game software.
struct game::impl {
	log_fn log;
	std::unique_ptr<av_link> link;
	std::unique_ptr<av_display> display;
	macos_process child;
	mutable std::mutex child_mu, frame_mu;
	std::vector<uint32_t> pixels;
	int width = 0, height = 0;
	uint64_t frame_count = 0, frame_seen = 0;
	std::thread watcher;
	std::atomic<bool> quit { false };
	std::chrono::steady_clock::time_point last_pump;
	bool suspended = false;
	std::string failure;
	void note(const std::string &line) { if (log) log(line); }
};

game::game(log_fn log) : m(new impl) { m->log = std::move(log); }
game::~game() { stop(); }

bool game::start(const game_setup &s, std::string &error)
{
	stop();
	error.clear();
	const char *python = std::getenv("VPMU_SYNTH_TEST_PYTHON");
	const char *host = std::getenv("VPMU_SYNTH_TEST_HOST");
	const char *module = std::getenv("VPMU_SYNTH_TEST_MODULE");
	const char *profile = std::getenv("VPMU_SYNTH_TEST_PROFILE");
	if (s.start != "synthetic_game:run" || s.code != "code" || !s.zip.empty() || !s.display.empty()
		|| s.state.empty() || s.set.empty() || s.link.empty() || !python || !host || !module || !profile) {
		error = "the test-only starter accepts only the synthetic fixture and explicit test paths";
		return false;
	}
	const std::string code = s.set + "/game/code";
	m->link.reset(new av_link([this](const std::string &line) { m->note(line); }));
	m->display.reset(new av_display([this](const std::string &line) { m->note(line); }));
	m->display->maker_version("1.7.1");
	if (!m->display->start("", "", code + "/assets", "",
		[this](const std::string &line) { return m->link && m->link->send(line); },
		[this](int screen, const uint32_t *pixels, int width, int height) {
			if (screen != 0) return;
			std::lock_guard<std::mutex> lock(m->frame_mu);
			m->pixels.assign(pixels, pixels + size_t(width) * size_t(height));
			m->width = width;
			m->height = height;
			++m->frame_count;
		}, error)) { stop(); return false; }
	if (!m->link->start(0, "1.7.1", "", [this](const std::string &line) {
		if (m->display) m->display->message(line);
	}, error)) { stop(); return false; }
	const std::vector<std::string> env = {
		"HOME=" + s.state, "PATH=/usr/bin:/bin", "PYTHONDONTWRITEBYTECODE=1",
		"VPMU_PROC_CODE=" + code, "VPMU_PROC_GAME=" + s.set + "/game", "VPMU_PROC_STATE=" + s.state,
		"VPMU_PROC_START=synthetic_game:run", "VPMU_PROC_PATH=" + std::string(module),
		"VPMU_PROC_LINK=" + s.link, "VPMU_SYNTH_TEST_DISPLAY_PORT=" + std::to_string(m->link->port())
	};
	if (!m->child.start("/usr/bin/sandbox-exec", {"-f", profile, python, "-B", "-u", host}, env, code, error)) {
		stop();
		return false;
	}
	m->quit = false;
	m->last_pump = std::chrono::steady_clock::now();
	m->watcher = std::thread([this] {
		while (!m->quit) {
			std::this_thread::sleep_for(std::chrono::milliseconds(25));
			std::lock_guard<std::mutex> lock(m->child_mu);
			if (!m->suspended && std::chrono::steady_clock::now() - m->last_pump > std::chrono::milliseconds(250)) {
				std::string why;
				if (m->child.pause(why)) { m->suspended = true; m->note("synthetic game paused"); }
			}
		}
	});
	return true;
}

void game::pump()
{
	std::lock_guard<std::mutex> lock(m->child_mu);
	m->last_pump = std::chrono::steady_clock::now();
	if (m->suspended) {
		std::string error;
		if (m->child.resume(error)) { m->suspended = false; m->note("synthetic game resumed"); }
		else { m->failure = error; m->note("synthetic game resume failed: " + error); }
	}
}

void game::stop()
{
	m->quit = true;
	if (m->watcher.joinable()) m->watcher.join();
	{
		std::lock_guard<std::mutex> lock(m->child_mu);
		std::string error;
		if (!m->child.stop(error)) m->note("synthetic child stop: " + error);
		if (m->child.cleanup_uncertain()) m->note("synthetic child group cleanup not confirmed");
		m->suspended = false;
		m->failure.clear();
	}
	if (m->display) m->display->stop();
	if (m->link) m->link->stop();
	m->link.reset();
	m->display.reset();
	std::lock_guard<std::mutex> lock(m->frame_mu);
	m->pixels.clear();
	m->width = m->height = 0;
	m->frame_count = m->frame_seen = 0;
}

bool game::running(std::string &reason) const
{
	std::lock_guard<std::mutex> lock(m->child_mu);
	if (!m->failure.empty()) { reason = m->failure; return false; }
	bool live = false;
	int status = 0;
	if (!m->child.poll(live, status, reason)) return false;
	if (!live) reason = "synthetic game process is not running";
	return live;
}

int game::frame(uint32_t *dst, int pitch, int width, int height, int screen)
{
	if (!dst || width <= 0 || height <= 0 || pitch < width || screen != 0) return -1;
	std::lock_guard<std::mutex> lock(m->frame_mu);
	if (m->pixels.empty()) return -1;
	if (m->frame_seen == m->frame_count) return 0;
	for (int y = 0; y < height; ++y)
		for (int x = 0; x < width; ++x)
			dst[size_t(y) * pitch + x] = m->pixels[size_t(y) * m->height / height * m->width + size_t(x) * m->width / width];
	m->frame_seen = m->frame_count;
	return 1;
}

bool game::sound(int16_t *left, int16_t *right, int frames)
{
	return m->display && m->display->sound(left, right, frames);
}
std::string game::describe() const { return "synthetic macOS starter (test only)"; }
int game::preparing() const { return -1; }
bool game::start_processes(std::string &error) { error = "not used by synthetic test"; return false; }

#elif defined(VPMU_MACOS_EXPERIMENTAL_GAME)

// Local, opt-in Galactic Tank Force experiment. This is not a distributable
// runtime or a complete security boundary; run it only with isolated VPX data.
namespace {
namespace fs = std::filesystem;

// Resolve beside the library actually loaded by VPX, not beside the source or build tree.
bool runtime_folder(fs::path &folder, std::string &error)
{
	Dl_info info {};
	if (!dladdr(reinterpret_cast<const void *>(&runtime_folder), &info) || !info.dli_fname) {
		error = "cannot locate the VPMU library's runtime folder";
		return false;
	}
	std::error_code ec;
	const fs::path library = fs::canonical(info.dli_fname, ec);
	if (ec || library.empty()) {
		error = "cannot resolve the VPMU library's runtime folder";
		return false;
	}
	folder = library.parent_path();
	return true;
}

bool make_folder(const std::string &path, std::string &error)
{
	std::error_code ec;
	fs::create_directories(path, ec);
	if (ec || !fs::is_directory(path, ec)) {
		error = "cannot create the isolated state folder: " + path;
		return false;
	}
	return true;
}

int board_port(const std::string &link)
{
	const std::string prefix = "tcp:127.0.0.1:";
	if (link.compare(0, prefix.size(), prefix) != 0) return 0;
	const size_t end = link.find('#', prefix.size());
	const std::string digits = link.substr(prefix.size(), end - prefix.size());
	if (digits.empty() || digits.size() > 5 || digits.find_first_not_of("0123456789") != std::string::npos) return 0;
	const int port = std::atoi(digits.c_str());
	return port > 0 && port <= 65535 ? port : 0;
}
}

struct game::impl {
	log_fn log;
	game_setup setup;
	spooky_unpack::set_unpack unpack;
	std::unique_ptr<av_link> link;
	std::unique_ptr<av_display> display;
	macos_process child;
	mutable std::mutex child_mu, frame_mu;
	std::vector<uint32_t> pixels;
	int width = 0, height = 0;
	uint64_t frame_count = 0, frame_seen = 0;
	std::thread watcher;
	std::atomic<bool> quit { false };
	std::chrono::steady_clock::time_point last_pump;
	bool suspended = false;
	enum class phase { idle, unpacking, running, failed } ph = phase::idle;
	std::string failure, profile;
	int lifeline = -1;
	void note(const std::string &line) { if (log) log(line); }
};

game::game(log_fn log) : m(new impl) { m->log = std::move(log); }
game::~game() { stop(); }

bool game::start(const game_setup &s, std::string &error)
{
	stop();
	error.clear();
	// Other American/Spooky titles need different Python runtimes and hosts.
	if (s.code != "tank") { error = "experimental macOS starter expects the tank game folder (got " + s.code + ")"; return false; }
	if (s.python != "3.14") { error = "experimental macOS starter expects Python 3.14 (got " + s.python + ")"; return false; }
	if (!s.display.empty()) { error = "experimental macOS starter does not support a separate display process"; return false; }
	if (s.state.empty()) { error = "experimental macOS starter needs a separate NVRAM state folder"; return false; }
	if (s.set.empty()) { error = "experimental macOS starter needs a set folder"; return false; }
	if (s.display_port <= 0) { error = "experimental macOS starter needs a display port"; return false; }
	if (!board_port(s.link)) { error = "experimental macOS starter needs a local P3-ROC link"; return false; }
	m->setup = s;
	std::string note;
	const int result = m->unpack.begin(s.set, s.zip, note);
	if (result == spooky_unpack::set_unpack::missing) { error = note; return false; }
	if (!note.empty()) m->note(note);
	if (result == spooky_unpack::set_unpack::unpacking) { m->ph = impl::phase::unpacking; return true; }
	return start_processes(error);
}

bool game::start_processes(std::string &error)
{
	const game_setup &s = m->setup;
	const std::string code = s.set + "/game/tank";
	if (!fs::is_directory(code)) { error = "the set has no game/tank folder"; return false; }
	if (!make_folder(s.state + "/vpmu/temp", error)) return false;
	std::error_code ec;
	const std::string state = fs::canonical(s.state, ec).string();
	if (ec) { error = "cannot resolve the state folder"; return false; }
	const std::string work = state + "/vpmu";
	if (!make_folder(state + "/local_config", error)) return false;
	fs::path runtime;
	if (!runtime_folder(runtime, error)) return false;
	const std::string python = (runtime / "python3.14/bin/python").string();
	const std::string host = (runtime / "proc_host.py").string();
	const std::string module = (runtime / "pinproc.cpython-314-darwin.so").string();
	if (!fs::is_regular_file(host) || !fs::is_regular_file(module) || access(python.c_str(), X_OK) != 0) {
		error = "the macOS runtime beside VPMU is incomplete: Python 3.14 environment, proc_host.py or pinproc module missing in " + runtime.string();
		return false;
	}
	m->link.reset(new av_link([this](const std::string &line) { m->note(line); }));
	m->display.reset(new av_display([this](const std::string &line) { m->note(line); }));
	m->display->maker_version(s.display_version);
	if (!m->display->start("", "", code + "/assets", "",
		[this](const std::string &line) { return m->link && m->link->send(line); },
		[this](int screen, const uint32_t *pixels, int width, int height) {
			if (screen != 0) return;
			std::lock_guard<std::mutex> lock(m->frame_mu);
			m->pixels.assign(pixels, pixels + size_t(width) * size_t(height));
			m->width = width;
			m->height = height;
			++m->frame_count;
		}, error)) { stop(); return false; }
	if (!m->link->start(s.display_port, s.display_version.empty() ? "1.7.1" : s.display_version, "",
		[this](const std::string &line) { if (m->display) m->display->message(line); }, error)) {
		stop(); return false;
	}
	// An explicitly sandboxed VPX test process cannot apply another profile on
	// macOS. This override is only for the documented isolated launcher, which
	// supplies the parent sandbox; the environment flag itself proves nothing.
	const char *parent_sandbox = std::getenv("VPMU_MACOS_PARENT_SANDBOX");
	const bool outer = parent_sandbox && std::string(parent_sandbox) == "1";
	if (!outer) {
		// Focused protection only: broad reads and other OS interfaces remain.
		std::vector<char> filename;
		const std::string pattern = work + "/sandbox-XXXXXX";
		filename.assign(pattern.begin(), pattern.end());
		filename.push_back('\0');
		const int fd = mkstemp(filename.data());
		if (fd < 0) { error = "cannot create the sandbox profile"; stop(); return false; }
		m->profile = filename.data();
		FILE *out = fdopen(fd, "w");
		if (!out) { close(fd); error = "cannot open the sandbox profile"; stop(); return false; }
		const std::string quoted = nlohmann::json(state).dump();
		const int written = fprintf(out, "(version 1)\n(allow default)\n(deny file-write*)\n"
			"(allow file-write* (subpath %s))\n(deny network*)\n"
			"(allow network-outbound (remote ip \"localhost:%d\"))\n"
			"(allow network-outbound (remote ip \"localhost:%d\"))\n",
			quoted.c_str(), board_port(s.link), m->link->port());
		const int closed = fclose(out);
		if (written < 0 || closed != 0) { error = "cannot write the sandbox profile"; stop(); return false; }
	}
	const std::string original_port = std::to_string(s.display_port);
	const std::string target_port = std::to_string(m->link->port());
	int life[2] = {-1, -1};
	if (pipe(life) != 0) { error = "cannot create the game lifeline"; stop(); return false; }
	if (fcntl(life[0], F_SETFD, FD_CLOEXEC) < 0 || fcntl(life[1], F_SETFD, FD_CLOEXEC) < 0) {
		close(life[0]); close(life[1]); error = "cannot protect the game lifeline"; stop(); return false;
	}
	const std::vector<std::string> env = {
		"HOME=" + state, "PATH=/usr/bin:/bin", "PYTHONDONTWRITEBYTECODE=1", "TMPDIR=" + work + "/temp",
		"VPMU_PROC_CODE=" + code, "VPMU_PROC_GAME=" + s.set + "/game", "VPMU_PROC_STATE=" + state,
		"VPMU_PROC_START=" + s.start, "VPMU_PROC_PATH=" + runtime.string(),
		"VPMU_PROC_LINK=" + s.link, "VPMU_PROC_CONFIG=" + s.config,
		"VPMU_PROC_DISPLAY=" + original_port + (original_port == target_port ? std::string() : "=" + target_port),
		"VPMU_PROC_LOG=" + work + "/host.log", "VPMU_PROC_LIFELINE=" + std::to_string(life[0])
	};
	const std::string executable = outer ? python : "/usr/bin/sandbox-exec";
	const std::vector<std::string> arguments = outer
		? std::vector<std::string>{"-B", "-u", host}
		: std::vector<std::string>{"-f", m->profile, python, "-B", "-u", host};
	const bool started = m->child.start(executable, arguments, env, code, error, work + "/game.log", life[0]);
	close(life[0]);
	if (!started) { close(life[1]); stop(); return false; }
	m->lifeline = life[1];
	if (outer) m->note("using the caller's sandbox for the experimental host");
	m->ph = impl::phase::running;
	m->quit = false;
	m->last_pump = std::chrono::steady_clock::now();
	m->watcher = std::thread([this] {
		while (!m->quit) {
			std::this_thread::sleep_for(std::chrono::milliseconds(25));
			std::lock_guard<std::mutex> lock(m->child_mu);
			if (!m->suspended && std::chrono::steady_clock::now() - m->last_pump > std::chrono::milliseconds(250)) {
				std::string why;
				if (m->child.pause(why)) m->suspended = true;
			}
		}
	});
	m->note("experimental macOS Galactic Tank Force host started; logs in " + work);
	return true;
}

void game::pump()
{
	if (m->ph == impl::phase::unpacking) {
		const int state = m->unpack.state();
		if (state == 1) return;
		m->unpack.finish();
		std::string why;
		if (state == 3) why = "the set could not be unpacked: " + m->unpack.error();
		else if (start_processes(why)) return;
		m->failure = why;
		m->ph = impl::phase::failed;
		m->note(why);
		return;
	}
	std::lock_guard<std::mutex> lock(m->child_mu);
	m->last_pump = std::chrono::steady_clock::now();
	if (m->suspended) {
		std::string error;
		if (m->child.resume(error)) m->suspended = false;
		else m->failure = error;
	}
}

void game::stop()
{
	m->unpack.stop();
	m->quit = true;
	if (m->watcher.joinable()) m->watcher.join();
	{
		std::lock_guard<std::mutex> lock(m->child_mu);
		std::string error;
		if (!m->child.stop(error)) m->note("game process stop: " + error);
		if (m->child.cleanup_uncertain()) m->note("warning: macOS could not confirm process group cleanup");
		m->suspended = false;
		m->failure.clear();
	}
	if (m->lifeline >= 0) { close(m->lifeline); m->lifeline = -1; }
	if (m->display) m->display->stop();
	if (m->link) m->link->stop();
	m->link.reset();
	m->display.reset();
	if (!m->profile.empty()) { unlink(m->profile.c_str()); m->profile.clear(); }
	{
		std::lock_guard<std::mutex> lock(m->frame_mu);
		m->pixels.clear();
		m->width = m->height = 0;
		m->frame_count = m->frame_seen = 0;
	}
	m->ph = impl::phase::idle;
}

bool game::running(std::string &reason) const
{
	if (m->ph == impl::phase::unpacking) return true;
	if (m->ph == impl::phase::failed) { reason = m->failure; return false; }
	if (m->ph != impl::phase::running) { reason = "not started"; return false; }
	std::lock_guard<std::mutex> lock(m->child_mu);
	if (!m->failure.empty()) { reason = m->failure; return false; }
	bool live = false;
	int status = 0;
	if (!m->child.poll(live, status, reason)) return false;
	if (!live) reason = "the experimental game host ended; see vpmu/game.log";
	return live;
}

int game::frame(uint32_t *dst, int pitch, int width, int height, int screen)
{
	if (!dst || width <= 0 || height <= 0 || pitch < width || screen != 0) return -1;
	std::lock_guard<std::mutex> lock(m->frame_mu);
	if (m->pixels.empty()) return -1;
	if (m->frame_seen == m->frame_count) return 0;
	for (int y = 0; y < height; ++y)
		for (int x = 0; x < width; ++x)
			dst[size_t(y) * pitch + x] = m->pixels[size_t(y) * m->height / height * m->width + size_t(x) * m->width / width];
	m->frame_seen = m->frame_count;
	return 1;
}

bool game::sound(int16_t *left, int16_t *right, int frames)
{
	return m->display && m->display->sound(left, right, frames);
}
std::string game::describe() const { return "experimental macOS Galactic Tank Force host"; }
int game::preparing() const { return m->ph == impl::phase::unpacking && m->unpack.state() == 1 ? m->unpack.percent() : -1; }

#else // macOS: the board and its link run here; the game's processes are started on Windows and Linux only for now

struct game::impl {
	log_fn log;
};

game::game(log_fn log) : m(new impl) { m->log = std::move(log); }
game::~game() {}
bool game::start(const game_setup &, std::string &error)
{
	error = "P-ROC games are started on Windows and Linux only for now (the board and its link run here)";
	return false;
}
void game::pump() {}
void game::stop() {}
bool game::running(std::string &reason) const { reason = "not supported here yet"; return false; }
int game::frame(uint32_t *, int, int, int, int) { return -1; }
bool game::sound(int16_t *, int16_t *, int) { return false; }
std::string game::describe() const { return "no game"; }
int game::preparing() const { return -1; }
bool game::start_processes(std::string &error) { error = "not supported here yet"; return false; }

#endif


#ifndef _WIN32
std::string enter_container(const game_setup &) { return std::string(); }
bool leave_container() { return false; }
#endif

} // namespace vpmu_proc
