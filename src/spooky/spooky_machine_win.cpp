// license:BSD-3-Clause

// spooky_machine on Windows: the game in vpmu_unity.exe on a desktop of its own (no window on the player's, no
// focus taken), its serial line a named pipe, its picture in shared memory, its life tied to ours by a job.

#include "spooky_machine.h"
#include "spooky_video.h"

#ifndef UNICODE
#define UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstring>

namespace fs = std::filesystem;

struct spooky_machine::process
{
	HANDLE pipe = INVALID_HANDLE_VALUE, mapping = nullptr, job = nullptr, child = nullptr;
	HDESK desktop = nullptr;
	spooky_video *video = nullptr;
	OVERLAPPED connect{}, read{}, write{};
	bool connecting = false, connected = false, reading = false, writing = false;
	uint8_t in[4096];
	std::vector<uint8_t> sending, waiting;

	~process()
	{
		if (child) { TerminateProcess(child, 0); WaitForSingleObject(child, 5000); CloseHandle(child); }
		if (pipe != INVALID_HANDLE_VALUE) { CancelIo(pipe); CloseHandle(pipe); }
		for (const HANDLE e : { connect.hEvent, read.hEvent, write.hEvent }) if (e) CloseHandle(e);
		if (video) UnmapViewOfFile(video);
		if (mapping) CloseHandle(mapping);
		if (job) CloseHandle(job);
		if (desktop) CloseDesktop(desktop);
	}

	void listen()
	{
		connected = reading = writing = false;
		waiting.clear();
		ResetEvent(connect.hEvent);
		connecting = true;
		if (!ConnectNamedPipe(pipe, &connect) && GetLastError() == ERROR_PIPE_CONNECTED) SetEvent(connect.hEvent);
	}

	void dropped() // the game closed its port: it opens it again after a comms error
	{
		CancelIo(pipe);
		DisconnectNamedPipe(pipe);
		listen();
	}
};

spooky_machine::spooky_machine(std::function<void (const std::string &)> log) : m_log(std::move(log)), m_board(m_log) {}
spooky_machine::~spooky_machine() { stop(); }
void spooky_machine::stop() { m_process.reset(); }

bool spooky_machine::start(const setup &s, std::string &error)
{
	stop();
	const auto fail = [&](const char *what) {
		error = std::string(what) + " (Windows error " + std::to_string(GetLastError()) + ")";
		m_process.reset();
		return false;
	};
	std::error_code ec;
	if (!fs::exists(s.uptest / "UnityPlayer.dll", ec)) { error = "the set has no UnityPlayer.dll"; return false; }
	if (!fs::exists(s.player, ec)) { error = "vpmu_unity.exe is missing"; return false; }
	for (const char *d : { "logs", "audits", "game_settings", "media", "tmp", "update", "settings" }) fs::create_directories(s.game / d, ec);

	m_process = std::make_unique<process>();
	m_heard = 0;
	process &p = *m_process;
	const std::wstring id = std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
	const std::wstring pipe = L"\\\\.\\pipe\\vpmu-spooky-" + id, video = L"Local\\vpmu-spooky-" + id;
	p.pipe = CreateNamedPipeW(pipe.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
		PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 16, 1 << 16, 0, nullptr);
	if (p.pipe == INVALID_HANDLE_VALUE) return fail("no pipe for the board");
	for (OVERLAPPED *o : { &p.connect, &p.read, &p.write }) o->hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	p.mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, DWORD(sizeof(spooky_video)), video.c_str());
	p.video = p.mapping ? static_cast<spooky_video *>(MapViewOfFile(p.mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(spooky_video))) : nullptr;
	if (!p.video) return fail("no shared memory for the picture");
	p.video->magic = spooky_video::MAGIC;
	p.job = CreateJobObjectW(nullptr, nullptr);
	JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
	limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
	SetInformationJobObject(p.job, JobObjectExtendedLimitInformation, &limit, sizeof(limit));
	const std::wstring desktop = L"vpmu-spooky-" + id;
	p.desktop = CreateDesktopW(desktop.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
	if (!p.desktop) return fail("no desktop for the game");
	p.listen();

	const auto q = [](const fs::path &path) { return L" \"" + path.wstring() + L"\""; };
	std::wstring cmd = L"\"" + s.player.wstring() + L"\" --uptest" + q(s.uptest) + L" --assets" + q(s.assets) + L" --game" + q(s.game)
		+ L" --pipe " + pipe + L" --video " + video + L" --parent " + std::to_wstring(GetCurrentProcessId())
		+ L" -- -force-glcore -screen-fullscreen 0 -screen-width " + std::to_wstring(s.width) + L" -screen-height " + std::to_wstring(s.height)
		+ L" -logFile" + q(s.game / "logs" / "player.log");
	std::wstring where = L"winsta0\\" + desktop;
	STARTUPINFOW si{};
	si.cb = sizeof(si);
	si.lpDesktop = where.data();
	PROCESS_INFORMATION pi{};
	if (!CreateProcessW(s.player.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, s.uptest.c_str(), &si, &pi))
		return fail("the game's player does not start");
	p.child = pi.hProcess;
	AssignProcessToJobObject(p.job, pi.hProcess);
	ResumeThread(pi.hThread);
	CloseHandle(pi.hThread);
	if (m_log) m_log("the game runs as process " + std::to_string(pi.dwProcessId));
	return true;
}

bool spooky_machine::connected() const { return m_process && m_process->connected; }

bool spooky_machine::running(std::string &reason) const
{
	if (!m_process) { reason = "not started"; return false; }
	DWORD code = 0;
	if (WaitForSingleObject(m_process->child, 0) == WAIT_TIMEOUT) return true;
	GetExitCodeProcess(m_process->child, &code);
	reason = "it ended with code " + std::to_string(code);
	return false;
}

void spooky_machine::poll(uint64_t now)
{
	m_board.tick(now);
	if (!m_process) return;
	process &p = *m_process;
	if (p.connecting) {
		if (WaitForSingleObject(p.connect.hEvent, 0) != WAIT_OBJECT_0) return;
		p.connecting = false;
		p.connected = true;
		m_board.take_output(); // what moved before the game listened: it asks for every switch itself
		if (m_log) m_log("the game opened its board");
	}
	for (int rounds = 0; rounds < 64; rounds++) { // the game's messages
		DWORD n = 0;
		if (!p.reading) {
			ResetEvent(p.read.hEvent);
			if (!ReadFile(p.pipe, p.in, sizeof(p.in), nullptr, &p.read) && GetLastError() != ERROR_IO_PENDING) { p.dropped(); return; }
			p.reading = true;
		}
		if (!GetOverlappedResult(p.pipe, &p.read, &n, FALSE)) {
			if (GetLastError() == ERROR_IO_INCOMPLETE) break;
			p.dropped();
			return;
		}
		p.reading = false;
		m_board.host_bytes(p.in, n, now);
	}
	const std::vector<uint8_t> out = m_board.take_output(); // the board's
	p.waiting.insert(p.waiting.end(), out.begin(), out.end());
	if (p.writing) {
		DWORD n = 0;
		if (!GetOverlappedResult(p.pipe, &p.write, &n, FALSE)) {
			if (GetLastError() != ERROR_IO_INCOMPLETE) p.dropped();
			return;
		}
		p.writing = false;
	}
	if (!p.waiting.empty()) {
		p.sending.swap(p.waiting);
		p.waiting.clear();
		ResetEvent(p.write.hEvent);
		if (!WriteFile(p.pipe, p.sending.data(), DWORD(p.sending.size()), nullptr, &p.write) && GetLastError() != ERROR_IO_PENDING) { p.dropped(); return; }
		p.writing = true;
	}
}

uint32_t spooky_machine::picture(uint32_t have, std::vector<uint8_t> &pixels, int &width, int &height) const
{
	if (!m_process || !m_process->video) return 0;
	const spooky_video &v = *m_process->video;
	const uint32_t n = v.frames.load(std::memory_order_acquire);
	if (!n || n == have) return n;
	width = int(v.width);
	height = int(v.height);
	if (width <= 0 || height <= 0 || width > int(spooky_video::MAX_W) || height > int(spooky_video::MAX_H)) return 0;
	pixels.resize(size_t(width) * size_t(height) * 4);
	memcpy(pixels.data(), v.pixels[(n - 1) % 3], pixels.size());
	return n;
}

unsigned spooky_machine::sound(int16_t *to, unsigned frames)
{
	if (!m_process || !m_process->video) return 0;
	const spooky_video &v = *m_process->video;
	const uint32_t end = v.audio.load(std::memory_order_acquire);
	if (end - m_heard > spooky_video::AUDIO_FRAMES / 2) m_heard = end - spooky_video::AUDIO_HZ / 20; // far behind: go on from now
	const unsigned n = std::min<uint32_t>(frames, end - m_heard);
	for (unsigned i = 0; i < n; i++, to += 2) memcpy(to, v.sound[(m_heard + i) % spooky_video::AUDIO_FRAMES], 4);
	m_heard += n;
	return n;
}
