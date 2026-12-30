// license:BSD-3-Clause

// VPMU's ftd2xx.dll: one FTDI device, the P-ROC VPMU models (ftd2xx.h says why).
//
// The device is there when VPMU started the game: VPMU_PROC_LINK=tcp:127.0.0.1:<port>#<token> in the
// environment. Opening it connects to VPMU and sends the token as the first line; after that the link carries
// the board's bytes as they are, both ways (libpinproc's 32-bit words, most significant byte first). Without
// VPMU_PROC_LINK there is no device, so P-ROC software reports the board missing, as it would with none plugged
// in. VPMU_PROC_LINK_LOG=<file> logs each call and the byte counts.
//
// Pacing: a game's loop polls its board as fast as it can, and on the machine the USB link is what holds it back:
// each pass's round trip takes about a USB frame. So the first write after a read (a pass of the loop: it reads its
// events, then writes) starts at least VPMU_PROC_LINK_PACE_US microseconds (default 1000, 0 for none) after the last
// such write started, which keeps the game's loop near the machine's ~1000 a second instead of spinning a core. The
// writes that follow it with no read between are one burst and go at once, as the bus carries them: a light show
// writes each LED channel on its own (Hot Wheels' 154 RGB LEDs over I2C, a write each), and a millisecond for each
// would hold the game's loop back far more than the machine does.
//
// Answers: the board answers a request at once, VPMU when the machine next runs a frame. P-ROC software gives an answer
// about 100 ms, then asks again, and the late one is taken for another request's: the game ends. So a look at what is
// there waits for an answer that is still due, up to k_answer_wait_ms, as long as a hitch of the table may last.

#if defined(_M_IX86)
#include "../proc_sound_dsound.h"   // before windows.h: no min and max of its own
#endif
#define FTD2XX_EXPORTS
#include "ftd2xx.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

#pragma comment(lib, "ws2_32.lib")

namespace {

const char *const k_serial = "VPMU0001";
const char *const k_description = "VPMU P-ROC";

struct link_address {
	std::string host, port, token;
};

bool parse_link(link_address &a)
{
	const char *v = getenv("VPMU_PROC_LINK");
	if (!v || strncmp(v, "tcp:", 4) != 0) return false;
	std::string s(v + 4);
	const size_t hash = s.find('#'), colon = s.rfind(':', hash);
	if (hash == std::string::npos || colon == std::string::npos) return false;
	a.host = s.substr(0, colon);
	a.port = s.substr(colon + 1, hash - colon - 1);
	a.token = s.substr(hash + 1);
	return !a.host.empty() && !a.port.empty();
}

std::mutex g_log_mu;
FILE *g_log = nullptr;
void logf(const char *fmt, ...)
{
	std::lock_guard<std::mutex> lk(g_log_mu);
	static bool tried = false;
	if (!tried) {
		tried = true;
		if (const char *p = getenv("VPMU_PROC_LINK_LOG")) g_log = fopen(p, "a");
	}
	if (!g_log) return;
	va_list ap;
	va_start(ap, fmt);
	vfprintf(g_log, fmt, ap);
	va_end(ap);
	fputc('\n', g_log);
	fflush(g_log);
}

constexpr int k_answer_wait_ms = 500;

// the words that go by, one way: a header, then as many words of data as it says (proc_board.cpp's header() and event())
struct word_stream {
	uint32_t word = 0, data = 0;   // the word that is coming in; the data still to come
	unsigned bytes = 0;            // the bytes of it that are here
	bool counts = false;           // what the data belongs to is counted at its end
};

struct device {
	SOCKET s = INVALID_SOCKET;
	std::mutex mu;
	std::vector<uint8_t> rx;   // received, not yet read
	uint64_t in = 0, out = 0;
	// pacing: performance-counter ticks between writes, when the last one started, and a high-resolution timer
	// to wait on (Windows 10 1803 and later; without one the wait yields until it is time)
	LONGLONG pace = 0, last_write = 0;
	HANDLE timer = nullptr;
	uint64_t paced = 0, burst = 0;
	// a read (FT_GetQueueStatus, FT_Read) since the last write: the next write starts a pass, and is paced
	std::atomic<bool> read_since_write { true };
	word_stream to_board, to_game;
	uint64_t asked = 0, answered = 0;   // the requests, and the answers that are here whole
	uint64_t waits = 0;                 // the times it waited for an answer longer than 100 ms
};

LONGLONG counter()
{
	LARGE_INTEGER t;
	QueryPerformanceCounter(&t);
	return t.QuadPart;
}

LONGLONG counter_hz()
{
	LARGE_INTEGER f;
	QueryPerformanceFrequency(&f);
	return f.QuadPart;
}

void pace_setup(device *d)
{
	long us = 1000;
	if (const char *v = getenv("VPMU_PROC_LINK_PACE_US")) us = strtol(v, nullptr, 10);
	if (us <= 0) return;
	d->pace = counter_hz() * us / 1000000;
	constexpr DWORD k_high_resolution = 0x00000002;   // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
	d->timer = CreateWaitableTimerExW(nullptr, nullptr, k_high_resolution, TIMER_ALL_ACCESS);
	logf("pacing: a write at most every %ld us (%s)", us, d->timer ? "high-resolution timer" : "yielding");
}

void pace_wait(device *d)
{
	if (!d->pace) return;
	if (!d->read_since_write.exchange(false)) {   // a write of the burst a pass's first write began
		d->burst++;
		return;
	}
	const LONGLONG due = d->last_write + d->pace;
	LONGLONG now = counter();
	if (d->last_write && now < due) {
		d->paced++;
		if (d->timer) {
			LARGE_INTEGER rel;
			rel.QuadPart = -((due - now) * 10000000 / counter_hz());   // 100 ns units, relative
			if (rel.QuadPart < 0 && SetWaitableTimer(d->timer, &rel, 0, nullptr, nullptr, FALSE))
				WaitForSingleObject(d->timer, 50);
		}
		while ((now = counter()) < due) SwitchToThread();
	}
	d->last_write = now;
}

// the requests among the bytes to the board, and the answers among those from it. A header's top bit: a write to the
// board, an event from it; else it is a request, or its answer
void count_words(word_stream &w, const uint8_t *p, size_t n, bool from_board, uint64_t &count)
{
	for (size_t i = 0; i < n; i++) {
		w.word = w.word << 8 | p[i];
		if (++w.bytes < 4) continue;
		w.bytes = 0;
		if (w.data) {
			if (!--w.data && w.counts) count++;
			continue;
		}
		const uint32_t length = (w.word >> 20) & 0x7ff;
		const bool other = (w.word >> 31) != 0;
		if (!other && !(from_board && length)) count++;   // a request is whole with its header, an answer with its data
		w.counts = from_board && !other;
		w.data = from_board || other ? length : 0;
	}
}

// what is waiting on the socket, into rx; false when the link is gone
bool pull(device *d)
{
	for (;;) {
		u_long n = 0;
		if (ioctlsocket(d->s, FIONREAD, &n) != 0) return false;
		if (n == 0) {
			// a closed link reads as ready with nothing to read
			fd_set rd;
			FD_ZERO(&rd);
			FD_SET(d->s, &rd);
			timeval tv { 0, 0 };
			if (select(0, &rd, nullptr, nullptr, &tv) > 0) {
				char c;
				if (recv(d->s, &c, 1, MSG_PEEK) <= 0) return false;
				continue;
			}
			return true;
		}
		const size_t at = d->rx.size();
		d->rx.resize(at + n);
		const int got = recv(d->s, reinterpret_cast<char *>(d->rx.data() + at), int(n), 0);
		if (got <= 0) { d->rx.resize(at); return false; }
		d->rx.resize(at + size_t(got));
		d->in += unsigned(got);
		count_words(d->to_game, d->rx.data() + at, size_t(got), true, d->answered);
	}
}

// as pull(), and when there is nothing, a wait for more: for the answer that is due, else for idle_us. False when the link is gone
bool pull_wait(device *d, long idle_us)
{
	if (!pull(d)) return false;
	const bool due = d->asked > d->answered;
	if (!d->rx.empty() || (!due && !idle_us)) return true;
	fd_set rd;
	FD_ZERO(&rd);
	FD_SET(d->s, &rd);
	timeval tv { 0, due ? k_answer_wait_ms * 1000 : idle_us };
	const LONGLONG from = counter();
	const bool alive = select(0, &rd, nullptr, nullptr, &tv) <= 0 || pull(d);
	const long long ms = (counter() - from) * 1000 / counter_hz();
	if (due && ms > 100) {
		d->waits++;
		logf("waited %lld ms for an answer%s", ms, d->rx.empty() ? ": none" : "");
	}
	if (due && ms >= k_answer_wait_ms && d->rx.empty()) d->answered = d->asked;   // not waited for again
	return alive;
}

device *as_device(FT_HANDLE h) { return static_cast<device *>(h); }

#if defined(_M_IX86)
// The 32-bit library is loaded by a maker's 32-bit program only (Bride of Pinbot 2.0's PinMAME, pinmamep.exe), on a
// machine with no PC keyboard. That PinMAME reads the keyboard with DirectInput while its window is in front, and
// with GetAsyncKeyState otherwise, which sees every key pressed on the computer, those pressed for VPX too: in a
// Williams game from before Fliptronics its right flipper key works the flipper relay (the core's right flipper
// solenoid, which its P-ROC code takes for the relay, driver 79), so each release of it turned the flippers off.
// Its GetAsyncKeyState (its import, in its own module) sees no key down, as on the machine. Done when the library
// loads, and again at its first call (idempotent), in case the program's imports were bound after this one's start.
SHORT WINAPI no_key_down(int) { return 0; }

// 0: the program imports no GetAsyncKeyState; 1: its import made to see no key down now; 2: it already was
int hide_pc_keyboard()
{
	int done = 0;
	BYTE *const base = reinterpret_cast<BYTE *>(GetModuleHandleW(nullptr));
	const IMAGE_DOS_HEADER *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
	if (!base || dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
	const IMAGE_NT_HEADERS *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
	if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
	const IMAGE_DATA_DIRECTORY &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
	if (!dir.VirtualAddress) return 0;
	for (const IMAGE_IMPORT_DESCRIPTOR *imp = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(base + dir.VirtualAddress);
	     imp->Name; imp++) {
		if (_stricmp(reinterpret_cast<const char *>(base + imp->Name), "user32.dll") != 0 || !imp->OriginalFirstThunk) continue;
		const IMAGE_THUNK_DATA *name = reinterpret_cast<const IMAGE_THUNK_DATA *>(base + imp->OriginalFirstThunk);
		IMAGE_THUNK_DATA *slot = reinterpret_cast<IMAGE_THUNK_DATA *>(base + imp->FirstThunk);
		for (; name->u1.AddressOfData; name++, slot++) {
			if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) continue;
			const IMAGE_IMPORT_BY_NAME *by = reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(base + name->u1.AddressOfData);
			if (strcmp(reinterpret_cast<const char *>(by->Name), "GetAsyncKeyState") != 0) continue;
			const DWORD stub = DWORD(reinterpret_cast<uintptr_t>(&no_key_down));
			if (slot->u1.Function == stub) { if (!done) done = 2; continue; }
			DWORD was;
			if (VirtualProtect(&slot->u1.Function, sizeof slot->u1.Function, PAGE_READWRITE, &was)) {
				slot->u1.Function = stub;
				VirtualProtect(&slot->u1.Function, sizeof slot->u1.Function, was, &was);
				done = 1;
			}
		}
	}
	return done;
}

// what the program plays (DirectSound), into the PinMAME VPMU is: ../proc_sound_dsound.h, the ring's name in
// VPMU_PROC_SOUND2. Again when it loads, and at its first call, which can say how it went
void sound_into_pinmame(vpmu_sound_out::log_fn log)
{
	if (const char *ring = getenv("VPMU_PROC_SOUND2")) vpmu_sound_out::dsound_into_ring(GetModuleHandleW(nullptr), ring, log);
}

std::atomic<bool> g_keyboard_hidden {false};
void hide_pc_keyboard_once()
{
	if (g_keyboard_hidden.exchange(true)) return;
	static const char *const said[] = { "the program imports no GetAsyncKeyState",
		"the program's GetAsyncKeyState made to see no key down at its first call (no PC keyboard on the machine)",
		"the program's GetAsyncKeyState sees no key down since this library loaded (no PC keyboard on the machine)" };
	logf("%s", said[hide_pc_keyboard()]);
	sound_into_pinmame(&logf);
}
#else
void hide_pc_keyboard_once() {}
#endif

} // namespace

#if defined(_M_IX86)
BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID)
{
	if (reason == DLL_PROCESS_ATTACH) {
		hide_pc_keyboard();
		sound_into_pinmame(nullptr);
	}
	return TRUE;
}
#endif

extern "C" {

FT_STATUS FTD2XX_API_CALL FT_ListDevices(PVOID pArg1, PVOID pArg2, DWORD Flags)
{
	hide_pc_keyboard_once();
	link_address a;
	const DWORD devices = parse_link(a) ? 1 : 0;
	logf("FT_ListDevices flags %08lx: %lu", (unsigned long)Flags, (unsigned long)devices);
	if (Flags & FT_LIST_NUMBER_ONLY) {
		if (!pArg1) return FT_INVALID_PARAMETER;
		*static_cast<DWORD *>(pArg1) = devices;
		return FT_OK;
	}
	const char *what = (Flags & FT_OPEN_BY_DESCRIPTION) ? k_description : k_serial;
	if (Flags & FT_LIST_BY_INDEX) {
		if (reinterpret_cast<uintptr_t>(pArg1) >= devices || !pArg2) return FT_DEVICE_NOT_FOUND;
		strcpy(static_cast<char *>(pArg2), what);
		return FT_OK;
	}
	if (Flags & FT_LIST_ALL) {
		char **list = static_cast<char **>(pArg1);
		if (!list || !pArg2) return FT_INVALID_PARAMETER;
		if (devices && list[0]) strcpy(list[0], what);
		*static_cast<DWORD *>(pArg2) = devices;
		return FT_OK;
	}
	return FT_INVALID_PARAMETER;
}

FT_STATUS FTD2XX_API_CALL FT_CreateDeviceInfoList(LPDWORD lpdwNumDevs)
{
	hide_pc_keyboard_once();
	link_address a;
	if (!lpdwNumDevs) return FT_INVALID_PARAMETER;
	*lpdwNumDevs = parse_link(a) ? 1 : 0;
	return FT_OK;
}

FT_STATUS FTD2XX_API_CALL FT_GetDeviceInfoList(FT_DEVICE_LIST_INFO_NODE *pDest, LPDWORD lpdwNumDevs)
{
	link_address a;
	if (!lpdwNumDevs) return FT_INVALID_PARAMETER;
	*lpdwNumDevs = parse_link(a) ? 1 : 0;
	if (*lpdwNumDevs && pDest) {
		memset(pDest, 0, sizeof *pDest);
		pDest->Type = 5;          // FT232R, the P-ROC's FT245R family
		pDest->ID = 0x04036001;   // FTDI's vendor ID, the FT245R's product ID
		strcpy(pDest->SerialNumber, k_serial);
		strcpy(pDest->Description, k_description);
	}
	return FT_OK;
}

FT_STATUS FTD2XX_API_CALL FT_OpenEx(PVOID pArg1, DWORD Flags, FT_HANDLE *pHandle)
{
	hide_pc_keyboard_once();
	(void)pArg1;
	(void)Flags;
	if (!pHandle) return FT_INVALID_PARAMETER;
	*pHandle = nullptr;
	link_address a;
	if (!parse_link(a)) return FT_DEVICE_NOT_FOUND;
	WSADATA wsa;
	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return FT_OTHER_ERROR;
	addrinfo hints {}, *res = nullptr;
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(a.host.c_str(), a.port.c_str(), &hints, &res) != 0 || !res) return FT_DEVICE_NOT_FOUND;
	SOCKET s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
	const bool up = s != INVALID_SOCKET && connect(s, res->ai_addr, int(res->ai_addrlen)) == 0;
	freeaddrinfo(res);
	if (!up) {
		if (s != INVALID_SOCKET) closesocket(s);
		logf("FT_OpenEx: VPMU does not answer on %s:%s", a.host.c_str(), a.port.c_str());
		return FT_DEVICE_NOT_OPENED;
	}
	BOOL nd = TRUE;
	setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&nd), sizeof nd);
	const std::string hello = a.token + "\n";
	send(s, hello.c_str(), int(hello.size()), 0);
	device *d = new device;
	d->s = s;
	pace_setup(d);
	*pHandle = d;
	logf("FT_OpenEx: linked to %s:%s", a.host.c_str(), a.port.c_str());
	return FT_OK;
}

FT_STATUS FTD2XX_API_CALL FT_Open(int deviceNumber, FT_HANDLE *pHandle)
{
	if (deviceNumber != 0) return FT_DEVICE_NOT_FOUND;
	return FT_OpenEx(const_cast<char *>(k_serial), FT_OPEN_BY_SERIAL_NUMBER, pHandle);
}

FT_STATUS FTD2XX_API_CALL FT_Close(FT_HANDLE ftHandle)
{
	device *d = as_device(ftHandle);
	if (!d) return FT_INVALID_HANDLE;
	logf("FT_Close: %llu bytes in, %llu out, %llu writes paced, %llu in bursts; %llu requests, %llu answered, %llu late",
		(unsigned long long)d->in, (unsigned long long)d->out, (unsigned long long)d->paced, (unsigned long long)d->burst,
		(unsigned long long)d->asked, (unsigned long long)d->answered, (unsigned long long)d->waits);
	closesocket(d->s);
	if (d->timer) CloseHandle(d->timer);
	delete d;
	return FT_OK;
}

FT_STATUS FTD2XX_API_CALL FT_GetQueueStatus(FT_HANDLE ftHandle, DWORD *dwRxBytes)
{
	device *d = as_device(ftHandle);
	if (!d || !dwRxBytes) return FT_INVALID_HANDLE;
	d->read_since_write = true;
	std::lock_guard<std::mutex> lk(d->mu);
	if (!pull_wait(d, 0) && d->rx.empty()) return FT_IO_ERROR;
	*dwRxBytes = DWORD(d->rx.size());
	return FT_OK;
}

FT_STATUS FTD2XX_API_CALL FT_GetStatus(FT_HANDLE ftHandle, DWORD *dwRxBytes, DWORD *dwTxBytes, DWORD *dwEventDWord)
{
	if (dwTxBytes) *dwTxBytes = 0;
	if (dwEventDWord) *dwEventDWord = 0;
	return FT_GetQueueStatus(ftHandle, dwRxBytes);
}

// FTDI's read waits for the bytes asked for, up to the read timeout; P-ROC software asks only for what
// FT_GetQueueStatus reported, so this returns what is there, and waits only when there is none: a moment, or for the
// answer that is due
FT_STATUS FTD2XX_API_CALL FT_Read(FT_HANDLE ftHandle, LPVOID lpBuffer, DWORD dwBytesToRead, LPDWORD lpBytesReturned)
{
	device *d = as_device(ftHandle);
	if (!d || !lpBuffer || !lpBytesReturned) return FT_INVALID_HANDLE;
	d->read_since_write = true;
	std::lock_guard<std::mutex> lk(d->mu);
	const bool alive = dwBytesToRead ? pull_wait(d, 2000) : pull(d);
	const DWORD n = DWORD(d->rx.size()) < dwBytesToRead ? DWORD(d->rx.size()) : dwBytesToRead;
	memcpy(lpBuffer, d->rx.data(), n);
	d->rx.erase(d->rx.begin(), d->rx.begin() + n);
	*lpBytesReturned = n;
	return (alive || n) ? FT_OK : FT_IO_ERROR;
}

FT_STATUS FTD2XX_API_CALL FT_Write(FT_HANDLE ftHandle, LPVOID lpBuffer, DWORD dwBytesToWrite, LPDWORD lpBytesWritten)
{
	device *d = as_device(ftHandle);
	if (!d || !lpBuffer || !lpBytesWritten) return FT_INVALID_HANDLE;
	const char *p = static_cast<const char *>(lpBuffer);
	pace_wait(d);
	DWORD done = 0;
	while (done < dwBytesToWrite) {
		const int n = send(d->s, p + done, int(dwBytesToWrite - done), 0);
		if (n <= 0) break;
		done += DWORD(n);
	}
	{
		std::lock_guard<std::mutex> lk(d->mu);
		d->out += done;
		count_words(d->to_board, static_cast<const uint8_t *>(lpBuffer), done, false, d->asked);
	}
	*lpBytesWritten = done;
	return done == dwBytesToWrite ? FT_OK : FT_IO_ERROR;
}

FT_STATUS FTD2XX_API_CALL FT_Purge(FT_HANDLE ftHandle, ULONG Mask)
{
	device *d = as_device(ftHandle);
	if (!d) return FT_INVALID_HANDLE;
	if (Mask & FT_PURGE_RX) {
		std::lock_guard<std::mutex> lk(d->mu);
		pull(d);
		d->rx.clear();
	}
	return FT_OK;
}

FT_STATUS FTD2XX_API_CALL FT_ResetDevice(FT_HANDLE ftHandle) { return as_device(ftHandle) ? FT_OK : FT_INVALID_HANDLE; }
FT_STATUS FTD2XX_API_CALL FT_SetBaudRate(FT_HANDLE ftHandle, ULONG) { return as_device(ftHandle) ? FT_OK : FT_INVALID_HANDLE; }
FT_STATUS FTD2XX_API_CALL FT_SetTimeouts(FT_HANDLE ftHandle, ULONG, ULONG) { return as_device(ftHandle) ? FT_OK : FT_INVALID_HANDLE; }
FT_STATUS FTD2XX_API_CALL FT_SetLatencyTimer(FT_HANDLE ftHandle, UCHAR) { return as_device(ftHandle) ? FT_OK : FT_INVALID_HANDLE; }
FT_STATUS FTD2XX_API_CALL FT_GetLatencyTimer(FT_HANDLE ftHandle, UCHAR *pucLatency)
{
	if (!as_device(ftHandle) || !pucLatency) return FT_INVALID_HANDLE;
	*pucLatency = 2;
	return FT_OK;
}
FT_STATUS FTD2XX_API_CALL FT_SetUSBParameters(FT_HANDLE ftHandle, ULONG, ULONG) { return as_device(ftHandle) ? FT_OK : FT_INVALID_HANDLE; }
FT_STATUS FTD2XX_API_CALL FT_SetBitMode(FT_HANDLE ftHandle, UCHAR, UCHAR) { return as_device(ftHandle) ? FT_OK : FT_INVALID_HANDLE; }
FT_STATUS FTD2XX_API_CALL FT_SetFlowControl(FT_HANDLE ftHandle, USHORT, UCHAR, UCHAR) { return as_device(ftHandle) ? FT_OK : FT_INVALID_HANDLE; }

} // extern "C"
