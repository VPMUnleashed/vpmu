// license:BSD-3-Clause

// vpmu_unity.exe: runs a Spooky Pinball game made with Unity as the Windows program its own code already knows how
// to be. It loads the UnityPlayer.dll of the game's Unity version from the set and starts it, with these differences
// to Unity's own WindowsPlayer.exe:
//   - the folders the game uses on Windows (C:\MT_game, C:\GameEngine_Pinball_MT) are the set's and VPMU's;
//   - the board's port (COM5) is a named pipe to VPMU, and no real serial port can be opened;
//   - each picture goes to VPMU through shared memory, and so does the sound (spooky_player_audio.cpp).
//
//   vpmu_unity --uptest <folder of UnityPlayer.dll and main_Data> --assets <folder> --game <folder>
//              --pipe <name> --video <name> --parent <process id> -- <Unity's arguments>

#ifndef UNICODE
#define UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <objbase.h>
#include <GL/gl.h>

#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "spooky_video.h"

HRESULT spooky_audio_create(REFCLSID what, REFIID iid, void **out, spooky_video *shared); // spooky_player_audio.cpp

// as Unity's own player: the fast GPU on a PC with two
extern "C" { __declspec(dllexport) DWORD NvOptimusEnablement = 1; __declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1; }

namespace {

std::wstring g_uptest, g_assets, g_game, g_pipe;
HANDLE g_board = INVALID_HANDLE_VALUE;
spooky_video *g_video;

// ---- paths

bool starts(const std::wstring &s, const wchar_t *with)
{
	const size_t n = wcslen(with);
	return _wcsnicmp(s.c_str(), with, n) == 0 && (s.size() == n || s[n] == L'\\');
}

// The game's own folders, whatever the drive, to where VPMU keeps them
std::wstring mapped(const wchar_t *path)
{
	std::wstring s(path);
	for (wchar_t &c : s) if (c == L'/') c = L'\\';
	std::wstring r = s;
	if (r.compare(0, 4, L"\\\\?\\") == 0) r.erase(0, 4);
	if (r.size() > 2 && r[1] == L':') r.erase(0, 2);
	if (starts(r, L"\\MT_game")) return g_game + r.substr(8);
	if (starts(r, L"\\GameEngine_Pinball_MT\\assets")) return g_assets + r.substr(29);
	return path;
}

bool is_port(const wchar_t *path, int &number)
{
	std::wstring s(path);
	if (s.compare(0, 4, L"\\\\.\\") == 0 || s.compare(0, 4, L"\\\\?\\") == 0) s.erase(0, 4);
	if (_wcsnicmp(s.c_str(), L"COM", 3) || s.size() < 4 || s.size() > 6) return false;
	number = _wtoi(s.c_str() + 3);
	return number > 0;
}

HANDLE WINAPI my_CreateFileW(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD how, DWORD flags, HANDLE like)
{
	int port = 0;
	if (path && is_port(path, port)) {
		if (port != 5) { SetLastError(ERROR_FILE_NOT_FOUND); return INVALID_HANDLE_VALUE; }
		g_board = CreateFileW(g_pipe.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
		return g_board;
	}
	return CreateFileW(path ? mapped(path).c_str() : nullptr, access, share, sa, how, flags, like);
}
HANDLE WINAPI my_CreateFileA(LPCSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD how, DWORD flags, HANDLE like) // Mono's serial port
{
	std::wstring wide(path ? size_t(MultiByteToWideChar(CP_ACP, 0, path, -1, nullptr, 0)) : 0, L'\0');
	if (path) MultiByteToWideChar(CP_ACP, 0, path, -1, wide.data(), int(wide.size()));
	return my_CreateFileW(path ? wide.c_str() : nullptr, access, share, sa, how, flags, like);
}
DWORD WINAPI my_GetFileAttributesW(LPCWSTR p) { return GetFileAttributesW(mapped(p).c_str()); }
BOOL WINAPI my_GetFileAttributesExW(LPCWSTR p, GET_FILEEX_INFO_LEVELS l, LPVOID i) { return GetFileAttributesExW(mapped(p).c_str(), l, i); }
BOOL WINAPI my_SetFileAttributesW(LPCWSTR p, DWORD a) { return SetFileAttributesW(mapped(p).c_str(), a); }
BOOL WINAPI my_CreateDirectoryW(LPCWSTR p, LPSECURITY_ATTRIBUTES sa) { return CreateDirectoryW(mapped(p).c_str(), sa); }
BOOL WINAPI my_RemoveDirectoryW(LPCWSTR p) { return RemoveDirectoryW(mapped(p).c_str()); }
BOOL WINAPI my_DeleteFileW(LPCWSTR p) { return DeleteFileW(mapped(p).c_str()); }
BOOL WINAPI my_MoveFileW(LPCWSTR a, LPCWSTR b) { return MoveFileW(mapped(a).c_str(), mapped(b).c_str()); }
BOOL WINAPI my_MoveFileExW(LPCWSTR a, LPCWSTR b, DWORD f) { return MoveFileExW(mapped(a).c_str(), b ? mapped(b).c_str() : nullptr, f); }
BOOL WINAPI my_CopyFileW(LPCWSTR a, LPCWSTR b, BOOL f) { return CopyFileW(mapped(a).c_str(), mapped(b).c_str(), f); }
HANDLE WINAPI my_FindFirstFileW(LPCWSTR p, LPWIN32_FIND_DATAW d) { return FindFirstFileW(mapped(p).c_str(), d); }
HANDLE WINAPI my_FindFirstFileExW(LPCWSTR p, FINDEX_INFO_LEVELS l, LPVOID d, FINDEX_SEARCH_OPS o, LPVOID f, DWORD x)
{
	return FindFirstFileExW(mapped(p).c_str(), l, d, o, f, x);
}

// Unity finds its data folder by the program's name: main.exe beside the set's UnityPlayer.dll
DWORD WINAPI my_GetModuleFileNameW(HMODULE module, LPWSTR out, DWORD size)
{
	if (module && module != GetModuleHandleW(nullptr)) return GetModuleFileNameW(module, out, size);
	const std::wstring name = g_uptest + L"\\main.exe";
	if (size <= name.size()) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return size; }
	wcscpy(out, name.c_str());
	return DWORD(name.size());
}

// ---- the serial port's calls, on the pipe

bool board(HANDLE h) { return h != INVALID_HANDLE_VALUE && h == g_board; }

BOOL WINAPI my_GetCommState(HANDLE h, LPDCB d)
{
	if (!board(h)) return GetCommState(h, d);
	memset(d, 0, sizeof(*d));
	d->DCBlength = sizeof(*d); d->BaudRate = 115200; d->fBinary = 1; d->ByteSize = 8;
	return TRUE;
}
BOOL WINAPI my_SetCommState(HANDLE h, LPDCB d) { return board(h) ? TRUE : SetCommState(h, d); }
BOOL WINAPI my_SetCommTimeouts(HANDLE h, LPCOMMTIMEOUTS t) { return board(h) ? TRUE : SetCommTimeouts(h, t); }
BOOL WINAPI my_GetCommTimeouts(HANDLE h, LPCOMMTIMEOUTS t)
{
	if (!board(h)) return GetCommTimeouts(h, t);
	memset(t, 0, sizeof(*t));
	return TRUE;
}
BOOL WINAPI my_SetupComm(HANDLE h, DWORD i, DWORD o) { return board(h) ? TRUE : SetupComm(h, i, o); }
BOOL WINAPI my_PurgeComm(HANDLE h, DWORD f) { return board(h) ? TRUE : PurgeComm(h, f); }
BOOL WINAPI my_EscapeCommFunction(HANDLE h, DWORD f) { return board(h) ? TRUE : EscapeCommFunction(h, f); }
BOOL WINAPI my_GetCommModemStatus(HANDLE h, LPDWORD s)
{
	if (!board(h)) return GetCommModemStatus(h, s);
	*s = MS_CTS_ON | MS_DSR_ON | MS_RLSD_ON;
	return TRUE;
}
BOOL WINAPI my_GetCommProperties(HANDLE h, LPCOMMPROP p)
{
	if (!board(h)) return GetCommProperties(h, p);
	memset(p, 0, sizeof(*p));
	p->wPacketLength = sizeof(*p); p->dwMaxBaud = BAUD_USER; p->dwSettableBaud = 0xffffffff;
	return TRUE;
}
BOOL WINAPI my_ClearCommError(HANDLE h, LPDWORD e, LPCOMSTAT s)
{
	if (!board(h)) return ClearCommError(h, e, s);
	DWORD waiting = 0;
	if (!PeekNamedPipe(h, nullptr, 0, nullptr, &waiting, nullptr)) return FALSE;
	if (e) *e = 0;
	if (s) { memset(s, 0, sizeof(*s)); s->cbInQue = waiting; }
	return TRUE;
}

// ---- the picture: read back through two pixel buffers, a frame behind, so the game never waits for it

#define GL_PIXEL_PACK_BUFFER 0x88EB
#define GL_PIXEL_PACK_BUFFER_BINDING 0x88ED
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#define GL_STREAM_READ 0x88E1
#define GL_READ_ONLY 0x88B8
#define GL_BGRA 0x80E1

struct
{
	void (APIENTRY *GenBuffers)(GLsizei, GLuint *);
	void (APIENTRY *BindBuffer)(GLenum, GLuint);
	void (APIENTRY *BufferData)(GLenum, ptrdiff_t, const void *, GLenum);
	void *(APIENTRY *MapBuffer)(GLenum, GLenum);
	GLboolean (APIENTRY *UnmapBuffer)(GLenum);
	void (APIENTRY *BindFramebuffer)(GLenum, GLuint);
	GLuint buffer[2];
	int w = 0, h = 0, at = 0, filled = 0;
	bool ready = false, failed = false;
} gl;

template <typename F> bool get(F &f, const char *name) { f = reinterpret_cast<F>(reinterpret_cast<void *>(wglGetProcAddress(name))); return f != nullptr; }

void capture(HDC dc)
{
	if (!g_video || gl.failed || !wglGetCurrentContext()) return;
	if (!gl.ready) {
		gl.ready = get(gl.GenBuffers, "glGenBuffers") && get(gl.BindBuffer, "glBindBuffer") && get(gl.BufferData, "glBufferData")
			&& get(gl.MapBuffer, "glMapBuffer") && get(gl.UnmapBuffer, "glUnmapBuffer") && get(gl.BindFramebuffer, "glBindFramebuffer");
		gl.failed = !gl.ready;
		if (gl.failed) return;
		gl.GenBuffers(2, gl.buffer);
	}
	RECT r;
	const HWND window = WindowFromDC(dc);
	if (!window || !GetClientRect(window, &r)) return;
	const int w = r.right, h = r.bottom;
	if (w <= 0 || h <= 0 || w > int(spooky_video::MAX_W) || h > int(spooky_video::MAX_H)) return;
	GLint pack = 0, frame = 0, align = 4, row = 0, source = 0;
	glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack);
	glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &frame);
	glGetIntegerv(GL_PACK_ALIGNMENT, &align);
	glGetIntegerv(GL_PACK_ROW_LENGTH, &row);
	gl.BindFramebuffer(GL_READ_FRAMEBUFFER, 0);
	glGetIntegerv(GL_READ_BUFFER, &source);
	glReadBuffer(GL_BACK);
	glPixelStorei(GL_PACK_ALIGNMENT, 4);
	glPixelStorei(GL_PACK_ROW_LENGTH, 0);
	const size_t size = size_t(w) * size_t(h) * 4;
	if (w != gl.w || h != gl.h) {
		for (const GLuint b : gl.buffer) {
			gl.BindBuffer(GL_PIXEL_PACK_BUFFER, b);
			gl.BufferData(GL_PIXEL_PACK_BUFFER, ptrdiff_t(size), nullptr, GL_STREAM_READ);
		}
		gl.w = w; gl.h = h; gl.filled = 0;
	}
	if (gl.filled == 2) {
		gl.BindBuffer(GL_PIXEL_PACK_BUFFER, gl.buffer[gl.at]);
		if (const uint8_t *p = static_cast<const uint8_t *>(gl.MapBuffer(GL_PIXEL_PACK_BUFFER, GL_READ_ONLY))) {
			const uint32_t n = g_video->frames.load(std::memory_order_relaxed);
			uint8_t *to = g_video->pixels[n % 3];
			for (int y = 0; y < h; y++) memcpy(to + size_t(y) * w * 4, p + size_t(h - 1 - y) * w * 4, size_t(w) * 4);
			g_video->width = uint32_t(w);
			g_video->height = uint32_t(h);
			g_video->frames.store(n + 1, std::memory_order_release);
			gl.UnmapBuffer(GL_PIXEL_PACK_BUFFER);
		}
	} else
		gl.filled++;
	gl.BindBuffer(GL_PIXEL_PACK_BUFFER, gl.buffer[gl.at]);
	glReadPixels(0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, nullptr);
	gl.at ^= 1;
	glReadBuffer(GLenum(source));
	glPixelStorei(GL_PACK_ALIGNMENT, align);
	glPixelStorei(GL_PACK_ROW_LENGTH, row);
	gl.BindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(frame));
	gl.BindBuffer(GL_PIXEL_PACK_BUFFER, GLuint(pack));
}

BOOL WINAPI my_SwapBuffers(HDC dc) { capture(dc); return SwapBuffers(dc); }

// ---- the sound: Unity's one output device is VPMU

HRESULT WINAPI my_CoCreateInstance(REFCLSID what, LPUNKNOWN outer, DWORD context, REFIID iid, LPVOID *out)
{
	const HRESULT r = g_video ? spooky_audio_create(what, iid, out, g_video) : S_FALSE;
	return r == S_FALSE ? CoCreateInstance(what, outer, context, iid, out) : r;
}

// ---- the hooks: the import tables of Unity's player and of Mono, and what Mono looks up by name

#define HOOK(name) { #name, reinterpret_cast<void *>(&my_##name) }
FARPROC WINAPI my_GetProcAddress(HMODULE module, LPCSTR name);
const std::map<std::string, void *> g_hooks = {
	HOOK(CreateFileA), HOOK(CreateFileW), HOOK(GetFileAttributesW), HOOK(GetFileAttributesExW), HOOK(SetFileAttributesW), HOOK(CreateDirectoryW),
	HOOK(RemoveDirectoryW), HOOK(DeleteFileW), HOOK(MoveFileW), HOOK(MoveFileExW), HOOK(CopyFileW), HOOK(FindFirstFileW),
	HOOK(FindFirstFileExW), HOOK(GetModuleFileNameW), HOOK(GetProcAddress), HOOK(SwapBuffers), HOOK(CoCreateInstance), HOOK(GetCommState), HOOK(SetCommState),
	HOOK(SetCommTimeouts), HOOK(GetCommTimeouts), HOOK(SetupComm), HOOK(PurgeComm), HOOK(EscapeCommFunction),
	HOOK(GetCommModemStatus), HOOK(GetCommProperties), HOOK(ClearCommError),
};

FARPROC WINAPI my_GetProcAddress(HMODULE module, LPCSTR name)
{
	const FARPROC real = GetProcAddress(module, name);
	if (!real || !HIWORD(reinterpret_cast<ULONG_PTR>(name)) || module != GetModuleHandleW(L"kernel32.dll")) return real;
	const auto h = g_hooks.find(name);
	return h == g_hooks.end() || !strcmp(name, "GetProcAddress") ? real : reinterpret_cast<FARPROC>(h->second);
}

void hook_imports(HMODULE module)
{
	uint8_t *base = reinterpret_cast<uint8_t *>(module);
	const auto *nt = reinterpret_cast<IMAGE_NT_HEADERS *>(base + reinterpret_cast<IMAGE_DOS_HEADER *>(base)->e_lfanew);
	const DWORD at = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
	if (!at) return;
	for (auto *d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + at); d->Name; d++) {
		if (!d->OriginalFirstThunk) continue;
		auto *name = reinterpret_cast<IMAGE_THUNK_DATA *>(base + d->OriginalFirstThunk);
		auto *slot = reinterpret_cast<IMAGE_THUNK_DATA *>(base + d->FirstThunk);
		for (; name->u1.AddressOfData; name++, slot++) {
			if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) continue;
			const auto h = g_hooks.find(reinterpret_cast<char *>(reinterpret_cast<IMAGE_IMPORT_BY_NAME *>(base + name->u1.AddressOfData)->Name));
			if (h == g_hooks.end()) continue;
			DWORD old;
			VirtualProtect(&slot->u1.Function, sizeof(void *), PAGE_READWRITE, &old);
			slot->u1.Function = reinterpret_cast<ULONG_PTR>(h->second);
			VirtualProtect(&slot->u1.Function, sizeof(void *), old, &old);
		}
	}
}

DWORD WINAPI watch_parent(void *process)
{
	WaitForSingleObject(process, INFINITE);
	TerminateProcess(GetCurrentProcess(), 0);
	return 0;
}

int fail(const char *what) { std::fprintf(stderr, "vpmu_unity: %s (error %lu)\n", what, GetLastError()); return 2; }

} // namespace

int WINAPI wWinMain(HINSTANCE self, HINSTANCE, LPWSTR, int show)
{
	int argc = 0, i = 1;
	wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	std::wstring video, args, parent;
	for (; i + 1 < argc && wcscmp(argv[i], L"--"); i += 2) {
		const std::wstring k = argv[i], v = argv[i + 1];
		if (k == L"--uptest") g_uptest = v;
		else if (k == L"--assets") g_assets = v;
		else if (k == L"--game") g_game = v;
		else if (k == L"--pipe") g_pipe = v;
		else if (k == L"--video") video = v;
		else if (k == L"--parent") parent = v;
	}
	for (i++; i < argc; i++) args += std::wstring(args.empty() ? L"" : L" ") + L"\"" + argv[i] + L"\"";
	if (g_uptest.empty() || g_assets.empty() || g_game.empty() || g_pipe.empty()) return fail("missing arguments");
	if (!parent.empty()) // VPMU's process: the game ends with it, however it ends
		if (const HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, DWORD(_wtoi(parent.c_str())))) CloseHandle(CreateThread(nullptr, 0, watch_parent, p, 0, nullptr));
	if (!video.empty())
		if (const HANDLE m = OpenFileMappingW(FILE_MAP_WRITE, FALSE, video.c_str())) {
			g_video = static_cast<spooky_video *>(MapViewOfFile(m, FILE_MAP_WRITE, 0, 0, sizeof(spooky_video)));
			if (g_video && g_video->magic != spooky_video::MAGIC) g_video = nullptr;
		}
	SetCurrentDirectoryW(g_uptest.c_str());
	SetDllDirectoryW(g_uptest.c_str());
	const HMODULE player = LoadLibraryExW((g_uptest + L"\\UnityPlayer.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
	if (!player) return fail("no UnityPlayer.dll");
	const HMODULE mono = LoadLibraryExW((g_uptest + L"\\MonoBleedingEdge\\EmbedRuntime\\mono-2.0-bdwgc.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
	if (!mono) return fail("no mono-2.0-bdwgc.dll");
	hook_imports(player);
	hook_imports(mono);
	using unity_main = int (WINAPI *)(HINSTANCE, HINSTANCE, LPWSTR, int);
	const auto run = reinterpret_cast<unity_main>(reinterpret_cast<void *>(GetProcAddress(player, "UnityMain")));
	if (!run) return fail("UnityPlayer.dll has no UnityMain");
	return run(self, nullptr, args.data(), show);
}
