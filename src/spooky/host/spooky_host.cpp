// spooky_host -- runs a Spooky Pinball Unity game, byte for byte as Spooky ships it, under Unity's own
// Windows player. The host loads UnityPlayer.dll into its own process and answers, BELOW the game, the few
// things a Windows player cannot answer the way the cabinet's Linux does:
//
//   1. Mono's OS name. RuntimeInformation asks the internal call GetOSName; the host registers its own
//      answer ("linux") with mono_add_internal_call, which Mono consults before its built-in table. Older
//      Monos (Unity 2019's), whose RuntimeInformation has no GetOSName, ask Environment.OSVersion instead,
//      made once and cached: the host has it made first and says Unix in it, while Mono's own Windows
//      switch (Environment::get_Platform) stays Windows. Newer Monos are left alone.
//   2. The board's serial device. Mono's WinSerialStream reaches kernel32 by name (P/Invoke through
//      GetProcAddress); for "\\.\/dev/<name>" the host hands back a port of its own that carries the bytes
//      over TCP (bench) and behaves like a Win32 comm handle with Mono's timeouts.
//   3. /bin/bash. Mono's Process.Start ends in CreateProcessW; the host runs itself as an inert shell, which
//      answers only what SPOOKY_HOST_SHELL lists (the cabinet's "uname -r").
//   4. The cabinet's /game. The game names its files by absolute /game paths; Windows sees them as
//      X:\game\... (current drive added) or \\game\... (Unity reads file:////game/... as a share).
//      The host maps every form onto the real folder, so no drive letter or folder link is needed.
//   5. The data folder. Unity finds <exe>_Data from GetModuleFileNameW(NULL); the host answers main.exe's path
//      (a second program of the game's: <its name>.exe's).
//   6. Unity's Windows player beside the game, not in it. The game's folder is Spooky's as shipped (main_Data
//      and the Linux player); the Windows player's UnityPlayer.dll, MonoBleedingEdge\ and its Windows base
//      class library (Managed\, over main_Data\Managed's Linux one, file by file) are served from a folder
//      of their own, so no file of the game's is replaced.
//   7. The cabinet's LCD. The game draws in a window of its own; at each buffer swap (UnityPlayer.dll's
//      SwapBuffers) the host reads the frame into the block the library shares (spooky_grab_gl.h,
//      ../spooky_frames.h), and PinMAME shows it on its screen. The window itself is then parked: left of every
//      monitor, out of the taskbar and never active, so the table keeps the keyboard.
//   8. Joysticks: there are none, as on the cabinet, whose buttons come in through the board. Unity's menus move their
//      selection by any joystick's stick, seen by a program in the background too: a pinball controller's nudge
//      or plunger axes would choose for the player.
//   9. The cabinet's speech program. Beetlejuice opens a line to one on 127.0.0.1:12346; the host takes that connection to
//      the library's link, so the port is never used, and the library starts a second process of this program for it
//      (spooky_host.exe --listen, spooky_listen.h).
//
// Settings come from the environment, so Unity's command line stays exactly what the caller passed:
//   SPOOKY_HOST_GAME       the game's folder, holding main_Data (default: the current directory)
//   SPOOKY_HOST_NAME       the program's name in it, <name>_Data's: "main" when not set
//   SPOOKY_HOST_PLAYER     Unity's Windows player: UnityPlayer.dll, MonoBleedingEdge\, Managed\ (default: the
//                          game's folder, the player copied in)
//   SPOOKY_HOST_CODE       the folder that is /game/code, when it is not <game root>\code (the game's files apart
//                          from what it writes)
//   SPOOKY_HOST_CODE_WRITES  "config;...": folders (or files) of /game/code the game writes in, which are <game root>\code\...
//                          all the same
//   SPOOKY_HOST_SHELL      "uname -r=5.10.0-19-amd64;...": a shell command that holds the text gets the answer
//   SPOOKY_HOST_LINKS      "/dev/WARDEN=tcp:127.0.0.1:49070@11520#token;..."  (@bps = UART pacing, optional;
//                          #token = the first line sent on the link, which the board's end checks, optional). "tcp:12346"
//                          for a device is a port of this computer the game connects to
//   SPOOKY_HOST_GAME_ROOT  the folder that is /game on the cabinet (default: two folders above the player)
//   SPOOKY_HOST_OS         answer for GetOSName (default linux; "-" leaves Mono's own answer)
//   SPOOKY_HOST_LOG        log file;  SPOOKY_HOST_TRACE=1 also logs every new path and P/Invoke name
//   SPOOKY_HOST_CRASH_HANDLER=1  lets Unity start its crash handler (UnityCrashHandler64.exe); by default it
//                          is not started, so the game is one process the caller can stop
//   SPOOKY_HOST_FRAMES     the name of the library's frame block (spooky_frames.h); none: no frames
//   SPOOKY_HOST_WINDOW     "show" leaves the game's window as Unity makes it; by default it is parked while
//                          there is a frame block
//   SPOOKY_HOST_JOYSTICKS=1  leaves this computer's joysticks to the game (a bench)
//   SPOOKY_HOST_SOUND      the name of the library's sound ring (../proc/proc_sound_ring.h): what the game plays goes there, for
//                          PinMAME's sound (../proc/proc_sound_out.h); none: Windows' default sound device
//   SPOOKY_HOST_LOADED     a text of the line the game logs once it has loaded (the library's, from the game's entry in
//                          spooky.c): until then its frames run at the loading rate, not the slower one it asks for
//                          (Application.targetFrameRate); 300 s after the start at the latest. None: its own rate
//   SPOOKY_HOST_LOAD_FPS   the loading rate: 240 frames a second when not given, -1 as many as it can, 0 the game's own
//   SPOOKY_HOST_SCREEN_HZ  the refresh rate of the game's screen: the cabinet's 60 when not given, 0 the user's screen's.
//                          A game that follows its screen (QualitySettings.vSyncCount) draws at this rate, or at a half
//                          or less of it as it asks; one that sets its own rate keeps that. Only with a frame block
//   SPOOKY_HOST_FPS_LOG=1  a line each second: the frames the game showed in it and the set's files it opened
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <dbt.h>
#include <winternl.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "../../proc/proc_sound_out.h"
#include "spooky_grab_gl.h"
#include "spooky_listen.h"
#include "spooky_zip_fs.h"

#pragma comment(lib, "ws2_32.lib")

namespace {

// ------------------------------------------------------------------------------------------------ log
FILE* g_log = nullptr;
bool g_trace = false;
std::mutex g_log_mu;
LARGE_INTEGER g_t0, g_freq;

void logf(const char* fmt, ...) {
    if (!g_log) return;
    DWORD saved = GetLastError();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    double s = double(t.QuadPart - g_t0.QuadPart) / double(g_freq.QuadPart);
    {
        std::lock_guard<std::mutex> lk(g_log_mu);
        fprintf(g_log, "%9.3f [%5lu] ", s, GetCurrentThreadId());
        va_list ap;
        va_start(ap, fmt);
        vfprintf(g_log, fmt, ap);
        va_end(ap);
        fputc('\n', g_log);
        fflush(g_log);
    }
    SetLastError(saved);
}

std::string u8(const wchar_t* w) {
    if (!w) return "(null)";
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 1 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    return s;
}

std::wstring env(const wchar_t* name) {
    wchar_t buf[4096];
    DWORD n = GetEnvironmentVariableW(name, buf, 4096);
    return (n && n < 4096) ? std::wstring(buf, n) : std::wstring();
}

std::wstring basename_lower(const wchar_t* p) {
    std::wstring s = p ? p : L"";
    size_t k = s.find_last_of(L"\\/");
    if (k != std::wstring::npos) s = s.substr(k + 1);
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

std::wstring module_path(HMODULE m) {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(m, buf, MAX_PATH * 2);
    return std::wstring(buf, n);
}

// ------------------------------------------------------------------------------------------- settings
struct Link {
    std::string dev;    // "/dev/WARDEN"
    std::string host;   // "127.0.0.1"
    int port = 0;
    double bps = 0;     // 0 = no UART pacing
    std::string token;  // sent as the link's first line, "" for none
};

std::wstring g_self;        // this exe
std::wstring g_game_dir;    // ...\uptest (main_Data)
std::wstring g_player_dir;  // Unity's Windows player (UnityPlayer.dll, MonoBleedingEdge, Managed)
std::wstring g_fake_exe;    // g_game_dir\main.exe
std::wstring g_managed_dir; // g_game_dir\main_Data\Managed, its last slash with it
std::wstring g_game_root;   // where /game is, for \\game\ paths
std::wstring g_code_dir;    // where /game/code is, when it is not g_game_root\code
std::vector<std::wstring> g_code_writes; // folders of /game/code that are g_game_root\code\...
std::set<std::wstring> g_managed_over;   // the player's Managed\ files, lower case: served over main_Data\Managed
std::string g_os_name = "linux";
std::vector<Link> g_links;
HMODULE g_kernel32 = nullptr;
HMODULE g_unity = nullptr;
HMODULE g_mono = nullptr;

void parse_links(const std::wstring& w) {
    std::string s = u8(w.c_str());
    size_t i = 0;
    while (i < s.size()) {
        size_t j = s.find(';', i);
        if (j == std::string::npos) j = s.size();
        std::string item = s.substr(i, j - i);
        i = j + 1;
        size_t eq = item.find('=');
        if (eq == std::string::npos) continue;
        Link L;
        L.dev = item.substr(0, eq);
        std::string rest = item.substr(eq + 1);
        size_t hash = rest.find('#');
        if (hash != std::string::npos) {
            L.token = rest.substr(hash + 1);
            rest = rest.substr(0, hash);
        }
        size_t at = rest.find('@');
        if (at != std::string::npos) {
            L.bps = atof(rest.substr(at + 1).c_str());
            rest = rest.substr(0, at);
        }
        if (rest.rfind("tcp:", 0) == 0) rest = rest.substr(4);
        size_t colon = rest.rfind(':');
        if (colon == std::string::npos) continue;
        L.host = rest.substr(0, colon);
        L.port = atoi(rest.substr(colon + 1).c_str());
        g_links.push_back(L);
    }
}

// ------------------------------------------------------------------------------------- import patching
// Points one module's import of `func` (from any DLL) at `repl`. Returns true if the module imports it.
bool patch_import(HMODULE mod, const char* func, void* repl) {
    auto base = reinterpret_cast<BYTE*>(mod);
    auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return false;
    bool hit = false;
    for (auto imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
        auto names = reinterpret_cast<IMAGE_THUNK_DATA*>(
            base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        auto addrs = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++addrs) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            auto ibn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
            if (strcmp(reinterpret_cast<const char*>(ibn->Name), func) != 0) continue;
            DWORD old;
            VirtualProtect(&addrs->u1.Function, sizeof(void*), PAGE_READWRITE, &old);
            addrs->u1.Function = reinterpret_cast<ULONG_PTR>(repl);
            VirtualProtect(&addrs->u1.Function, sizeof(void*), old, &old);
            hit = true;
        }
    }
    return hit;
}

// The same for a function a module may import by its number alone (Winsock's): every place that holds its address.
bool patch_import_of(HMODULE mod, void* real, void* repl) {
    auto base = reinterpret_cast<BYTE*>(mod);
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress || !real) return false;
    bool hit = false;
    for (auto imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp)
        for (auto at = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk); at->u1.Function; ++at) {
            if (at->u1.Function != reinterpret_cast<ULONG_PTR>(real)) continue;
            DWORD old;
            VirtualProtect(&at->u1.Function, sizeof(void*), PAGE_READWRITE, &old);
            at->u1.Function = reinterpret_cast<ULONG_PTR>(repl);
            VirtualProtect(&at->u1.Function, sizeof(void*), old, &old);
            hit = true;
        }
    return hit;
}

template <class F> F k32(const char* name) {
    return reinterpret_cast<F>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), name));
}

// The real kernel32 entry points (resolved once; never through a patched table).
decltype(&CreateFileW) real_CreateFileW;
decltype(&CreateFileA) real_CreateFileA;
decltype(&GetFileAttributesW) real_GetFileAttributesW;
decltype(&GetFileAttributesExW) real_GetFileAttributesExW;
decltype(&FindFirstFileW) real_FindFirstFileW;
decltype(&FindFirstFileExW) real_FindFirstFileExW;
decltype(&CreateDirectoryW) real_CreateDirectoryW;
decltype(&RemoveDirectoryW) real_RemoveDirectoryW;
decltype(&DeleteFileW) real_DeleteFileW;
decltype(&SetFileAttributesW) real_SetFileAttributesW;
decltype(&MoveFileW) real_MoveFileW;
decltype(&MoveFileExW) real_MoveFileExW;
decltype(&CopyFileW) real_CopyFileW;
decltype(&ReplaceFileW) real_ReplaceFileW;
decltype(&GetDiskFreeSpaceExW) real_GetDiskFreeSpaceExW;
decltype(&CreateProcessW) real_CreateProcessW;
decltype(&CopyFileExW) real_CopyFileExW;
decltype(&CreateDirectoryExW) real_CreateDirectoryExW;
decltype(&GetModuleFileNameW) real_GetModuleFileNameW;
decltype(&LoadLibraryW) real_LoadLibraryW;
decltype(&LoadLibraryExW) real_LoadLibraryExW;
decltype(&ReadFile) real_ReadFile;
decltype(&WriteFile) real_WriteFile;
decltype(&GetOverlappedResult) real_GetOverlappedResult;
decltype(&CloseHandle) real_CloseHandle;
decltype(&SetupComm) real_SetupComm;
decltype(&PurgeComm) real_PurgeComm;
decltype(&SetCommTimeouts) real_SetCommTimeouts;
decltype(&GetCommState) real_GetCommState;
decltype(&SetCommState) real_SetCommState;
decltype(&ClearCommError) real_ClearCommError;
decltype(&GetCommModemStatus) real_GetCommModemStatus;
decltype(&EscapeCommFunction) real_EscapeCommFunction;
// the handle calls a file of the set's zip answers (the host's own handles: see "the set's zip")
decltype(&FindNextFileW) real_FindNextFileW;
decltype(&FindClose) real_FindClose;
decltype(&SetFilePointer) real_SetFilePointer;
decltype(&SetFilePointerEx) real_SetFilePointerEx;
decltype(&GetFileSize) real_GetFileSize;
decltype(&GetFileSizeEx) real_GetFileSizeEx;
decltype(&GetFileType) real_GetFileType;
decltype(&GetFileInformationByHandle) real_GetFileInformationByHandle;
decltype(&GetFileInformationByHandleEx) real_GetFileInformationByHandleEx;
decltype(&FlushFileBuffers) real_FlushFileBuffers;
decltype(&SetEndOfFile) real_SetEndOfFile;
decltype(&SetFileTime) real_SetFileTime;
decltype(&GetFileTime) real_GetFileTime;
decltype(&LockFile) real_LockFile;
decltype(&UnlockFile) real_UnlockFile;
decltype(&LockFileEx) real_LockFileEx;
decltype(&UnlockFileEx) real_UnlockFileEx;
decltype(&CancelIo) real_CancelIo;
decltype(&CancelIoEx) real_CancelIoEx;
decltype(&DuplicateHandle) real_DuplicateHandle;
decltype(&CreateFileMappingW) real_CreateFileMappingW;
decltype(&GetFileAttributesA) real_GetFileAttributesA;

void resolve_real() {
    g_kernel32 = GetModuleHandleW(L"kernel32.dll");
    real_CreateFileW = k32<decltype(real_CreateFileW)>("CreateFileW");
    real_CreateFileA = k32<decltype(real_CreateFileA)>("CreateFileA");
    real_GetFileAttributesW = k32<decltype(real_GetFileAttributesW)>("GetFileAttributesW");
    real_GetFileAttributesExW = k32<decltype(real_GetFileAttributesExW)>("GetFileAttributesExW");
    real_FindFirstFileW = k32<decltype(real_FindFirstFileW)>("FindFirstFileW");
    real_FindFirstFileExW = k32<decltype(real_FindFirstFileExW)>("FindFirstFileExW");
    real_CreateDirectoryW = k32<decltype(real_CreateDirectoryW)>("CreateDirectoryW");
    real_RemoveDirectoryW = k32<decltype(real_RemoveDirectoryW)>("RemoveDirectoryW");
    real_DeleteFileW = k32<decltype(real_DeleteFileW)>("DeleteFileW");
    real_SetFileAttributesW = k32<decltype(real_SetFileAttributesW)>("SetFileAttributesW");
    real_MoveFileW = k32<decltype(real_MoveFileW)>("MoveFileW");
    real_MoveFileExW = k32<decltype(real_MoveFileExW)>("MoveFileExW");
    real_CopyFileW = k32<decltype(real_CopyFileW)>("CopyFileW");
    real_ReplaceFileW = k32<decltype(real_ReplaceFileW)>("ReplaceFileW");
    real_GetDiskFreeSpaceExW = k32<decltype(real_GetDiskFreeSpaceExW)>("GetDiskFreeSpaceExW");
    real_CreateProcessW = k32<decltype(real_CreateProcessW)>("CreateProcessW");
    real_CopyFileExW = k32<decltype(real_CopyFileExW)>("CopyFileExW");
    real_CreateDirectoryExW = k32<decltype(real_CreateDirectoryExW)>("CreateDirectoryExW");
    real_GetModuleFileNameW = k32<decltype(real_GetModuleFileNameW)>("GetModuleFileNameW");
    real_LoadLibraryW = k32<decltype(real_LoadLibraryW)>("LoadLibraryW");
    real_LoadLibraryExW = k32<decltype(real_LoadLibraryExW)>("LoadLibraryExW");
    real_ReadFile = k32<decltype(real_ReadFile)>("ReadFile");
    real_WriteFile = k32<decltype(real_WriteFile)>("WriteFile");
    real_GetOverlappedResult = k32<decltype(real_GetOverlappedResult)>("GetOverlappedResult");
    real_CloseHandle = k32<decltype(real_CloseHandle)>("CloseHandle");
    real_SetupComm = k32<decltype(real_SetupComm)>("SetupComm");
    real_PurgeComm = k32<decltype(real_PurgeComm)>("PurgeComm");
    real_SetCommTimeouts = k32<decltype(real_SetCommTimeouts)>("SetCommTimeouts");
    real_GetCommState = k32<decltype(real_GetCommState)>("GetCommState");
    real_SetCommState = k32<decltype(real_SetCommState)>("SetCommState");
    real_ClearCommError = k32<decltype(real_ClearCommError)>("ClearCommError");
    real_GetCommModemStatus = k32<decltype(real_GetCommModemStatus)>("GetCommModemStatus");
    real_EscapeCommFunction = k32<decltype(real_EscapeCommFunction)>("EscapeCommFunction");
    real_FindNextFileW = k32<decltype(real_FindNextFileW)>("FindNextFileW");
    real_FindClose = k32<decltype(real_FindClose)>("FindClose");
    real_SetFilePointer = k32<decltype(real_SetFilePointer)>("SetFilePointer");
    real_SetFilePointerEx = k32<decltype(real_SetFilePointerEx)>("SetFilePointerEx");
    real_GetFileSize = k32<decltype(real_GetFileSize)>("GetFileSize");
    real_GetFileSizeEx = k32<decltype(real_GetFileSizeEx)>("GetFileSizeEx");
    real_GetFileType = k32<decltype(real_GetFileType)>("GetFileType");
    real_GetFileInformationByHandle = k32<decltype(real_GetFileInformationByHandle)>("GetFileInformationByHandle");
    real_GetFileInformationByHandleEx = k32<decltype(real_GetFileInformationByHandleEx)>("GetFileInformationByHandleEx");
    real_FlushFileBuffers = k32<decltype(real_FlushFileBuffers)>("FlushFileBuffers");
    real_SetEndOfFile = k32<decltype(real_SetEndOfFile)>("SetEndOfFile");
    real_SetFileTime = k32<decltype(real_SetFileTime)>("SetFileTime");
    real_GetFileTime = k32<decltype(real_GetFileTime)>("GetFileTime");
    real_LockFile = k32<decltype(real_LockFile)>("LockFile");
    real_UnlockFile = k32<decltype(real_UnlockFile)>("UnlockFile");
    real_LockFileEx = k32<decltype(real_LockFileEx)>("LockFileEx");
    real_UnlockFileEx = k32<decltype(real_UnlockFileEx)>("UnlockFileEx");
    real_CancelIo = k32<decltype(real_CancelIo)>("CancelIo");
    real_CancelIoEx = k32<decltype(real_CancelIoEx)>("CancelIoEx");
    real_DuplicateHandle = k32<decltype(real_DuplicateHandle)>("DuplicateHandle");
    real_CreateFileMappingW = k32<decltype(real_CreateFileMappingW)>("CreateFileMappingW");
    real_GetFileAttributesA = k32<decltype(real_GetFileAttributesA)>("GetFileAttributesA");
}

// ---------------------------------------------------------------------------------------------- paths
std::mutex g_seen_mu;
std::set<std::wstring> g_seen;

void trace_path(const char* fn, LPCWSTR p) {
    if (!g_trace || !p) return;
    std::lock_guard<std::mutex> lk(g_seen_mu);
    if (g_seen.size() > 20000 || !g_seen.insert(p).second) return;
    logf("[path] %s %s", fn, u8(p).c_str());
}

// The game's absolute /game paths, in every form Windows sees them, -> <game root>:
//   X:\game\..  (Mono and Unity put the current drive X in front of "/game")   \game\..  (drive-relative)
//   \\game\..  //game/..  \\?\UNC\game\..  (Unity reads "file:////game/..." as a share named "game")
//   \\?\X:\game\..
// On the cabinet all of these are the local /game. X is the drive of the start folder (g_game_drive).
wchar_t g_game_drive = 0;

bool map_game(LPCWSTR p, std::wstring& out) {
    if (!p || g_game_root.empty()) return false;
    auto sep = [](wchar_t c) { return c == L'\\' || c == L'/'; };
    auto game_at = [&](const wchar_t* q) {   // "game" then a separator or the end
        return _wcsnicmp(q, L"game", 4) == 0 && (q[4] == 0 || sep(q[4]));
    };
    const wchar_t* rest = nullptr;
    const wchar_t* q = p;
    if (_wcsnicmp(q, L"\\\\?\\UNC\\", 8) == 0) {
        if (game_at(q + 8)) rest = q + 12;
    } else {
        if (_wcsnicmp(q, L"\\\\?\\", 4) == 0) q += 4;
        if (sep(q[0]) && sep(q[1]) && game_at(q + 2)) rest = q + 6;                         // \\game\..
        else if (sep(q[0]) && !sep(q[1]) && game_at(q + 1)) rest = q + 5;                   // \game\..
        else if (g_game_drive && towupper(q[0]) == g_game_drive && q[1] == L':' && sep(q[2]) && game_at(q + 3))
            rest = q + 7;                                                                    // X:\game\..
    }
    if (!rest) return false;
    out = g_game_root;
    if (!g_code_dir.empty() && sep(rest[0]) && _wcsnicmp(rest + 1, L"code", 4) == 0 && (rest[5] == 0 || sep(rest[5]))) {
        bool own = false;
        for (const std::wstring& w : g_code_writes) {   // either slash, as the game has them
            size_t n = 0;
            while (rest[5] && n < w.size() && rest[6 + n] && (sep(w[n]) ? sep(rest[6 + n]) : towlower(w[n]) == towlower(rest[6 + n]))) ++n;
            if (rest[5] && n == w.size() && (rest[6 + n] == 0 || sep(rest[6 + n]))) own = true;
        }
        if (!own) {
            out = g_code_dir;
            rest += 5;
        }
    }
    while (!out.empty() && out.back() == L'\\') out.pop_back();
    for (; *rest; ++rest) out += (*rest == L'/') ? L'\\' : *rest;
    return true;
}

std::wstring lower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

// The player's files where the game's folder would have them: UnityPlayer.dll, MonoBleedingEdge\.., and the
// player's Managed\ files over main_Data\Managed's of the same name. Either slash, with or without \\?\.
bool overlay(std::wstring& path) {
    if (g_player_dir.empty() || _wcsicmp(g_player_dir.c_str(), g_game_dir.c_str()) == 0) return false;
    size_t pre = 0;
    if (_wcsnicmp(path.c_str(), L"\\\\?\\", 4) == 0 && _wcsnicmp(path.c_str(), L"\\\\?\\UNC\\", 8) != 0) pre = 4;
    std::wstring n = path.substr(pre);
    for (auto& c : n) if (c == L'/') c = L'\\';
    auto under = [&n](const std::wstring& base) {
        return n.size() >= base.size() && _wcsnicmp(n.c_str(), base.c_str(), base.size()) == 0 &&
               (n.size() == base.size() || n[base.size()] == L'\\');
    };
    const std::wstring head = path.substr(0, pre);
    const std::wstring mono = g_game_dir + L"\\MonoBleedingEdge";
    if (under(mono)) {
        path = head + g_player_dir + L"\\MonoBleedingEdge" + n.substr(mono.size());
        return true;
    }
    if (_wcsicmp(n.c_str(), (g_game_dir + L"\\UnityPlayer.dll").c_str()) == 0) {
        path = head + g_player_dir + L"\\UnityPlayer.dll";
        return true;
    }
    const std::wstring& managed = g_managed_dir;
    if (n.size() > managed.size() && _wcsnicmp(n.c_str(), managed.c_str(), managed.size()) == 0) {
        const std::wstring name = n.substr(managed.size());
        if (name.find(L'\\') == std::wstring::npos && g_managed_over.count(lower(name))) {
            path = head + g_player_dir + L"\\Managed\\" + name;
            return true;
        }
    }
    return false;
}

bool map_path(LPCWSTR p, std::wstring& out) {
    if (!p) return false;
    std::wstring m;
    bool hit = map_game(p, m);
    if (!hit) m = p;
    if (overlay(m)) hit = true;
    if (hit) out = m;
    return hit;
}

LPCWSTR mapped(const char* fn, LPCWSTR p, std::wstring& keep) {
    if (map_path(p, keep)) {
        if (g_trace) {
            std::lock_guard<std::mutex> lk(g_seen_mu);
            if (g_seen.size() <= 20000 && g_seen.insert(std::wstring(L"map:") + p).second)
                logf("[map] %s %s -> %s", fn, u8(p).c_str(), u8(keep.c_str()).c_str());
        }
        return keep.c_str();
    }
    trace_path(fn, p);
    return p;
}

// ------------------------------------------------------------------------------------------- the set's zip
// SPOOKY_HOST_ZIP: the set as one file, nothing of it unpacked. Its files are read where they lie in
// the zip (spooky_zip_fs.h). A path into it is the zip's own path, then the file's below the zip's top
// (<zip>\game\code\uptest\main_Data\..), as SPOOKY_HOST_GAME and SPOOKY_HOST_CODE name it. Nothing in the zip is
// changed: what the game writes in that tree goes in the same place below SPOOKY_HOST_ZIP_WRITES (a file of the
// zip's copied there first), and what it removes is listed there (.vpmu-removed.txt) and left out from then on.
// A file opened in the zip is a handle of the host's own; the calls that take a handle answer for it (below the
// serial port's). Without SPOOKY_HOST_ZIP none of this is in the way.
spooky_zip::index g_zip;
bool g_zip_on = false;
std::wstring g_zip_path;              // the zip, as paths into it begin (no \\?\, '\' between parts)
std::wstring g_zip_writes;            // where the game's writes into the zip's tree go
std::set<std::wstring> g_zip_gone;    // lower-case paths below the top that the game removed
std::mutex g_zip_mu;
std::atomic<uint64_t> g_zip_opens{0}, g_zip_bytes{0}, g_zip_copies{0}, g_zip_maps{0};

constexpr NTSTATUS kStSuccess = 0;
constexpr NTSTATUS kStBufferOverflow = (NTSTATUS)0x80000005L;
constexpr NTSTATUS kStNoMoreFiles = (NTSTATUS)0x80000006L;
constexpr NTSTATUS kStInvalidParameter = (NTSTATUS)0xC000000DL;
constexpr NTSTATUS kStNoSuchFile = (NTSTATUS)0xC000000FL;
constexpr NTSTATUS kStEndOfFile = (NTSTATUS)0xC0000011L;
constexpr NTSTATUS kStAccessDenied = (NTSTATUS)0xC0000022L;
constexpr NTSTATUS kStNameNotFound = (NTSTATUS)0xC0000034L;
constexpr NTSTATUS kStNameCollision = (NTSTATUS)0xC0000035L;
constexpr NTSTATUS kStPathNotFound = (NTSTATUS)0xC000003AL;
constexpr NTSTATUS kStNoResources = (NTSTATUS)0xC000009AL;
constexpr NTSTATUS kStIsADirectory = (NTSTATUS)0xC00000BAL;
constexpr NTSTATUS kStNotADirectory = (NTSTATUS)0xC0000103L;
constexpr NTSTATUS kStInvalidInfoClass = (NTSTATUS)0xC0000003L;

std::wstring from_acp(LPCSTR s) {
    const int n = MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0);
    std::wstring w(size_t(n > 0 ? n : 1), L'\0');
    if (n > 0) MultiByteToWideChar(CP_ACP, 0, s, -1, &w[0], n);
    w.resize(wcslen(w.c_str()));
    return w;
}

// p -> its path below the zip's top ("" for the top), "." and ".." taken as Windows takes them; false: p is not in
// the zip's tree
bool zip_rel(const wchar_t* p, std::wstring& rel) {
    if (!g_zip_on || !p) return false;
    std::wstring s = p;
    if (s.compare(0, 4, L"\\\\?\\") == 0 && _wcsnicmp(s.c_str(), L"\\\\?\\UNC\\", 8) != 0) s.erase(0, 4);
    for (auto& c : s) if (c == L'/') c = L'\\';
    const size_t n = g_zip_path.size();
    if (s.size() < n || _wcsnicmp(s.c_str(), g_zip_path.c_str(), n) != 0 || (s.size() > n && s[n] != L'\\')) return false;
    std::vector<std::wstring> parts;
    size_t at = n;
    while (at < s.size()) {
        while (at < s.size() && s[at] == L'\\') ++at;
        size_t k = s.find(L'\\', at);
        if (k == std::wstring::npos) k = s.size();
        std::wstring part = s.substr(at, k - at);
        at = k;
        if (part != L"." && part != L"..")   // Windows drops a part's trailing dots and spaces
            while (!part.empty() && (part.back() == L' ' || part.back() == L'.')) part.pop_back();
        if (part.empty() || part == L".") continue;
        if (part == L"..") {
            if (parts.empty()) return false;
            parts.pop_back();
            continue;
        }
        parts.push_back(part);
    }
    rel.clear();
    for (auto& q : parts) {
        if (!rel.empty()) rel += L'\\';
        rel += q;
    }
    return true;
}

// rel, or a folder above it, removed by the game
bool zip_gone(const std::wstring& rel) {
    std::lock_guard<std::mutex> lk(g_zip_mu);
    if (g_zip_gone.empty()) return false;
    const std::wstring k = spooky_zip::lower(rel);
    for (size_t at = 0;; ++at) {
        at = k.find(L'\\', at);
        if (g_zip_gone.count(at == std::wstring::npos ? k : k.substr(0, at))) return true;
        if (at == std::wstring::npos) return false;
    }
}

void zip_save_gone() {   // g_zip_mu held
    const std::wstring path = g_zip_writes + L"\\.vpmu-removed.txt";
    CreateDirectoryW(g_zip_writes.c_str(), nullptr);
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) {
        logf("[zip] the list of removed files cannot be written (%s)", u8(path.c_str()).c_str());
        return;
    }
    for (auto& g : g_zip_gone) fprintf(f, "%s\n", u8(g.c_str()).c_str());
    fclose(f);
}

void zip_set_gone(const std::wstring& rel, bool gone) {
    std::lock_guard<std::mutex> lk(g_zip_mu);
    const std::wstring k = spooky_zip::lower(rel);
    const bool changed = gone ? g_zip_gone.insert(k).second : g_zip_gone.erase(k) != 0;
    if (changed) {
        logf("[zip] %s %s", gone ? "removed" : "back:", u8(rel.c_str()).c_str());
        zip_save_gone();
    }
}

void zip_load_gone() {
    FILE* f = _wfopen((g_zip_writes + L"\\.vpmu-removed.txt").c_str(), L"rb");
    if (!f) return;
    char line[4096];
    while (fgets(line, sizeof line, f)) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        if (!n) continue;
        const int w = MultiByteToWideChar(CP_UTF8, 0, line, int(n), nullptr, 0);
        std::wstring s(size_t(w > 0 ? w : 0), L'\0');
        if (w > 0) MultiByteToWideChar(CP_UTF8, 0, line, int(n), &s[0], w);
        g_zip_gone.insert(spooky_zip::lower(s));
    }
    fclose(f);
}

enum class zk { none, file, dir, over };
struct zres {
    zk k = zk::none;                        // none: not in the zip's tree; over: where the game's writes go
    const spooky_zip::entry* e = nullptr;   // file, dir: the zip's
    std::wstring rel;                       // below the zip's top
    std::wstring real;                      // where a write of it goes
};

// what p is in the zip's tree: a file of the game's own (written there), the zip's file or folder (a folder the game
// wrote in too is still the zip's: its listing has both), or nothing yet
zres zip_resolve(const wchar_t* p) {
    zres r;
    if (!zip_rel(p, r.rel)) return r;
    r.real = r.rel.empty() ? g_zip_writes : g_zip_writes + L"\\" + r.rel;
    const DWORD a = real_GetFileAttributesW(r.real.c_str());
    const spooky_zip::entry* e = zip_gone(r.rel) ? nullptr : g_zip.find(r.rel);
    if (a != INVALID_FILE_ATTRIBUTES && (!(a & FILE_ATTRIBUTE_DIRECTORY) || !e || !e->dir)) {
        r.k = zk::over;
        return r;
    }
    r.e = e;
    r.k = !e ? zk::over : e->dir ? zk::dir : zk::file;
    return r;
}

// the folders above rel where the writes go, as far as the zip's tree has them (the rest stays missing: Windows'
// answer for a path whose folder is not there)
void zip_parents(const std::wstring& rel) {
    real_CreateDirectoryW(g_zip_writes.c_str(), nullptr);
    for (size_t at = rel.find(L'\\'); at != std::wstring::npos; at = rel.find(L'\\', at + 1)) {
        const std::wstring part = rel.substr(0, at), real = g_zip_writes + L"\\" + part;
        if (real_GetFileAttributesW(real.c_str()) != INVALID_FILE_ATTRIBUTES) continue;
        const spooky_zip::entry* e = zip_gone(part) ? nullptr : g_zip.find(part);
        if (!e || !e->dir || !real_CreateDirectoryW(real.c_str(), nullptr)) return;
    }
}

// a path the zip's tree has not: "the file is not found" when its folder is the zip's (as Windows says), not "the
// path is not found" (the folder is not where the writes go, yet)
void zip_missing(const zres& r) {
    if (GetLastError() != ERROR_PATH_NOT_FOUND) return;
    const size_t cut = r.rel.find_last_of(L'\\');
    const std::wstring parent = cut == std::wstring::npos ? std::wstring() : r.rel.substr(0, cut);
    const spooky_zip::entry* e = zip_gone(parent) ? nullptr : g_zip.find(parent);
    if (e && e->dir) SetLastError(ERROR_FILE_NOT_FOUND);
}

// a file of the zip's as a file of its own at `to` (before the game changes it, or moves or copies it out)
bool zip_copy_out(const spooky_zip::entry& e, const std::wstring& to) {
    const std::wstring part = to + L".vpmu-part";
    HANDLE h = real_CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        logf("[zip] %s cannot be copied to %s (error %lu)", u8(e.rel.c_str()).c_str(), u8(to.c_str()).c_str(), GetLastError());
        return false;
    }
    std::vector<char> buf(1 << 20);
    bool ok = true;
    for (uint64_t off = 0; ok && off < e.size;) {
        DWORD got = 0, put = 0;
        ok = g_zip.read(e, off, buf.data(), DWORD(buf.size()), got) && got > 0 &&
             real_WriteFile(h, buf.data(), got, &put, nullptr) && put == got;
        off += got;
    }
    real_SetFileTime(h, nullptr, nullptr, &e.time);
    real_CloseHandle(h);
    if (!ok || !real_MoveFileExW(part.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        logf("[zip] %s cannot be copied to %s (error %lu)", u8(e.rel.c_str()).c_str(), u8(to.c_str()).c_str(), GetLastError());
        real_DeleteFileW(part.c_str());
        return false;
    }
    ++g_zip_copies;
    logf("[zip] %s copied to %s", u8(e.rel.c_str()).c_str(), u8(to.c_str()).c_str());
    return true;
}

DWORD zip_attrs(const spooky_zip::entry& e) { return e.dir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE; }

void zip_find_data(const spooky_zip::entry& e, const wchar_t* name, WIN32_FIND_DATAW& d) {
    memset(&d, 0, sizeof d);
    d.dwFileAttributes = zip_attrs(e);
    d.ftCreationTime = d.ftLastAccessTime = d.ftLastWriteTime = e.time;
    d.nFileSizeHigh = DWORD(e.size >> 32);
    d.nFileSizeLow = DWORD(e.size);
    wcsncpy_s(d.cFileName, name, _TRUNCATE);
}

// a folder of the zip's tree, as Windows lists one: "." and "..", the zip's files and folders there but those the
// game removed, and what the game wrote there (over the zip's of the same name); those matching pat
std::vector<WIN32_FIND_DATAW> zip_list(const zres& r, const wchar_t* pat) {
    std::vector<WIN32_FIND_DATAW> out;
    std::map<std::wstring, size_t> at;
    auto put = [&](const WIN32_FIND_DATAW& d) {
        if (!spooky_zip::match(pat, d.cFileName)) return;
        const std::wstring k = spooky_zip::lower(d.cFileName);
        auto it = at.find(k);
        if (it != at.end()) {
            out[it->second] = d;
            return;
        }
        at[k] = out.size();
        out.push_back(d);
    };
    WIN32_FIND_DATAW d;
    zip_find_data(*r.e, L".", d);
    put(d);
    zip_find_data(*r.e, L"..", d);
    put(d);
    for (uint32_t i : r.e->kids) {
        const spooky_zip::entry& k = g_zip.at(i);
        if (zip_gone(k.rel)) continue;
        zip_find_data(k, k.name.c_str(), d);
        put(d);
    }
    HANDLE h = real_FindFirstFileW((r.real + L"\\*").c_str(), &d);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(d.cFileName, L".") == 0 || wcscmp(d.cFileName, L"..") == 0) continue;
            if (r.rel.empty() && _wcsicmp(d.cFileName, L".vpmu-removed.txt") == 0) continue;
            const size_t len = wcslen(d.cFileName);
            if (len > 10 && _wcsicmp(d.cFileName + len - 10, L".vpmu-part") == 0) continue;
            put(d);
        } while (real_FindNextFileW(h, &d));
        real_FindClose(h);
    }
    return out;
}

// the host's handles for the zip's files and folders: events (signalled, so a wait on one returns at once), each
// with a handle of its own on the zip. Mono passes handles as int: the low 32 bits are the key
struct zopen {
    const spooky_zip::entry* e = nullptr;
    std::wstring rel, real;
    HANDLE zip = INVALID_HANDLE_VALUE;
    std::mutex mu;
    uint64_t pos = 0;
    std::vector<WIN32_FIND_DATAW> items;   // a folder's, for NtQueryDirectoryFile: from its first call
    std::wstring pattern = L"*";
    size_t next = 0;
    bool listed = false;
    ~zopen() { if (zip != INVALID_HANDLE_VALUE) CloseHandle(zip); }
};
struct zfind {
    std::vector<WIN32_FIND_DATAW> items;
    size_t next = 0;
};
std::mutex g_zh_mu;
std::map<uint32_t, std::shared_ptr<zopen>> g_zh;
std::map<uint32_t, std::shared_ptr<zfind>> g_zf;

uint32_t key_of(HANDLE h) { return (uint32_t)(uintptr_t)h; }

std::shared_ptr<zopen> zh_of(HANDLE h) {
    if (!g_zip_on || !h || h == INVALID_HANDLE_VALUE) return nullptr;
    std::lock_guard<std::mutex> lk(g_zh_mu);
    if (g_zh.empty()) return nullptr;
    auto it = g_zh.find(key_of(h));
    return it == g_zh.end() ? nullptr : it->second;
}

HANDLE zh_new(const zres& r) {
    auto o = std::make_shared<zopen>();
    o->e = r.e;
    o->rel = r.rel;
    o->real = r.real;
    if (!r.e->dir) {
        o->zip = g_zip.reopen();
        if (o->zip == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;
    }
    HANDLE t = CreateEventW(nullptr, TRUE, TRUE, nullptr);
    if (!t) return INVALID_HANDLE_VALUE;
    {
        std::lock_guard<std::mutex> lk(g_zh_mu);
        g_zh[key_of(t)] = o;
    }
    ++g_zip_opens;
    if (g_trace) trace_path("zip open", r.rel.c_str());
    return t;
}

bool writes(DWORD a) {
    return (a & (GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES |
                 DELETE | WRITE_DAC | WRITE_OWNER)) != 0;
}

// CreateFileW into the zip's tree. handled false: p is not in it
HANDLE zip_create(LPCWSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t, bool& handled) {
    const zres r = zip_resolve(p);
    handled = r.k != zk::none;
    if (!handled) return INVALID_HANDLE_VALUE;
    if (r.k == zk::file) {
        if (c == CREATE_NEW) {
            SetLastError(ERROR_FILE_EXISTS);
            return INVALID_HANDLE_VALUE;
        }
        if (writes(a) || c == CREATE_ALWAYS || c == TRUNCATE_EXISTING || (f & FILE_FLAG_DELETE_ON_CLOSE)) {
            // the game changes a file of the zip's: from now on its own copy, where the writes go
            zip_parents(r.rel);
            if (c != CREATE_ALWAYS && c != TRUNCATE_EXISTING && !zip_copy_out(*r.e, r.real)) {
                SetLastError(ERROR_ACCESS_DENIED);
                return INVALID_HANDLE_VALUE;
            }
            HANDLE h = real_CreateFileW(r.real.c_str(), a, s, sa, c == TRUNCATE_EXISTING ? CREATE_ALWAYS : c, f, t);
            if (h != INVALID_HANDLE_VALUE) SetLastError(c == OPEN_ALWAYS || c == CREATE_ALWAYS ? ERROR_ALREADY_EXISTS : ERROR_SUCCESS);
            return h;
        }
        HANDLE h = zh_new(r);
        if (h == INVALID_HANDLE_VALUE) SetLastError(ERROR_TOO_MANY_OPEN_FILES);
        else SetLastError(c == OPEN_ALWAYS ? ERROR_ALREADY_EXISTS : ERROR_SUCCESS);
        return h;
    }
    if (r.k == zk::dir) {
        // a folder opens with backup semantics only, as on Windows; it is never made again or emptied
        if (c == CREATE_NEW) {
            SetLastError(ERROR_FILE_EXISTS);
            return INVALID_HANDLE_VALUE;
        }
        if (!(f & FILE_FLAG_BACKUP_SEMANTICS) || c == CREATE_ALWAYS || c == TRUNCATE_EXISTING) {
            SetLastError(ERROR_ACCESS_DENIED);
            return INVALID_HANDLE_VALUE;
        }
        HANDLE h = zh_new(r);
        if (h == INVALID_HANDLE_VALUE) SetLastError(ERROR_TOO_MANY_OPEN_FILES);
        else SetLastError(c == OPEN_ALWAYS ? ERROR_ALREADY_EXISTS : ERROR_SUCCESS);
        return h;
    }
    // a file of the game's own there, or none yet
    if (c != OPEN_EXISTING && c != TRUNCATE_EXISTING) zip_parents(r.rel);
    HANDLE h = real_CreateFileW(r.real.c_str(), a, s, sa, c, f, t);
    if (h == INVALID_HANDLE_VALUE) zip_missing(r);
    else if (c != OPEN_EXISTING && c != TRUNCATE_EXISTING) {
        const DWORD e = GetLastError();
        zip_set_gone(r.rel, false);
        SetLastError(e);
    }
    return h;
}

// GetFileAttributes(Ex)W into the zip's tree: -1 p is not in it; 0 it has no such file (the last error says so); 1
// found (d filled)
int zip_attributes(LPCWSTR p, WIN32_FILE_ATTRIBUTE_DATA& d) {
    const zres r = zip_resolve(p);
    if (r.k == zk::none) return -1;
    if (r.k == zk::over) {
        if (real_GetFileAttributesExW(r.real.c_str(), GetFileExInfoStandard, &d)) return 1;
        zip_missing(r);
        return 0;
    }
    memset(&d, 0, sizeof d);
    d.dwFileAttributes = zip_attrs(*r.e);
    d.ftCreationTime = d.ftLastAccessTime = d.ftLastWriteTime = r.e->time;
    d.nFileSizeHigh = DWORD(r.e->size >> 32);
    d.nFileSizeLow = DWORD(r.e->size);
    SetLastError(ERROR_SUCCESS);
    return 1;
}

// FindFirstFile(Ex)W into the zip's tree. handled false: p's folder is not in it
HANDLE zip_find_first(LPCWSTR p, LPWIN32_FIND_DATAW d, bool& handled) {
    handled = false;
    if (!g_zip_on || !p) return INVALID_HANDLE_VALUE;
    const std::wstring s = p;
    const size_t cut = s.find_last_of(L"\\/");
    if (cut == std::wstring::npos) return INVALID_HANDLE_VALUE;
    const zres r = zip_resolve(s.substr(0, cut).c_str());
    if (r.k == zk::none) return INVALID_HANDLE_VALUE;
    handled = true;
    const std::wstring pat = s.substr(cut + 1);
    if (r.k == zk::over) return real_FindFirstFileW((r.real + L"\\" + pat).c_str(), d);
    if (r.k == zk::file || pat.empty()) {
        SetLastError(r.k == zk::file ? ERROR_PATH_NOT_FOUND : ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    auto z = std::make_shared<zfind>();
    z->items = zip_list(r, pat.c_str());
    if (z->items.empty()) {
        SetLastError(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    HANDLE t = CreateEventW(nullptr, TRUE, TRUE, nullptr);
    if (!t) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return INVALID_HANDLE_VALUE;
    }
    *d = z->items[0];
    z->next = 1;
    {
        std::lock_guard<std::mutex> lk(g_zh_mu);
        g_zf[key_of(t)] = z;
    }
    SetLastError(ERROR_SUCCESS);
    return t;
}

// MoveFileExW with either end in the zip's tree. A file of the zip's that moves is copied where it goes and left
// out of the tree from then on; a folder of the zip's stays where it is
BOOL zip_move(LPCWSTR a, LPCWSTR b, DWORD f, bool& handled) {
    const zres ra = zip_resolve(a), rb = zip_resolve(b);
    handled = ra.k != zk::none || rb.k != zk::none;
    if (!handled) return FALSE;
    if (ra.k == zk::dir || rb.k == zk::dir) {
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    const std::wstring to = rb.k != zk::none ? rb.real : std::wstring(b);
    const bool replace = (f & MOVEFILE_REPLACE_EXISTING) != 0;
    if (!replace && (rb.k == zk::file || real_GetFileAttributesW(to.c_str()) != INVALID_FILE_ATTRIBUTES)) {
        SetLastError(ERROR_ALREADY_EXISTS);
        return FALSE;
    }
    if (rb.k != zk::none) zip_parents(rb.rel);
    if (ra.k == zk::file) {
        if (!zip_copy_out(*ra.e, to)) {
            SetLastError(ERROR_ACCESS_DENIED);
            return FALSE;
        }
        zip_set_gone(ra.rel, true);
    } else {
        if (!real_MoveFileExW(ra.k == zk::over ? ra.real.c_str() : a, to.c_str(), f)) {
            if (ra.k == zk::over) zip_missing(ra);
            return FALSE;
        }
        if (ra.k == zk::over && g_zip.find(ra.rel)) zip_set_gone(ra.rel, true);
    }
    if (rb.k != zk::none) zip_set_gone(rb.rel, false);
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

// CopyFile(Ex)W with either end in the zip's tree
BOOL zip_copy(LPCWSTR a, LPCWSTR b, bool fail_if_there, bool& handled) {
    const zres ra = zip_resolve(a), rb = zip_resolve(b);
    handled = ra.k != zk::none || rb.k != zk::none;
    if (!handled) return FALSE;
    if (ra.k == zk::dir || rb.k == zk::dir) {
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    const std::wstring to = rb.k != zk::none ? rb.real : std::wstring(b);
    if (fail_if_there && (rb.k == zk::file || real_GetFileAttributesW(to.c_str()) != INVALID_FILE_ATTRIBUTES)) {
        SetLastError(ERROR_FILE_EXISTS);
        return FALSE;
    }
    if (rb.k != zk::none) zip_parents(rb.rel);
    const BOOL ok = ra.k == zk::file ? zip_copy_out(*ra.e, to)
                                     : real_CopyFileW(ra.k == zk::over ? ra.real.c_str() : a, to.c_str(), fail_if_there);
    if (!ok) {
        if (ra.k == zk::over) zip_missing(ra);
        else if (ra.k == zk::file) SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    if (rb.k != zk::none) zip_set_gone(rb.rel, false);
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

HANDLE WINAPI h_CreateFileW(LPCWSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t) {
    std::wstring k;
    LPCWSTR m = mapped("CreateFileW", p, k);
    bool handled = false;
    HANDLE h = zip_create(m, a, s, sa, c, f, t, handled);
    return handled ? h : real_CreateFileW(m, a, s, sa, c, f, t);
}
// a device the game's links name (/dev/<name>, \dev\<name>, X:\dev\<name>): it is there, as on the cabinet
bool dev_linked(LPCWSTR p) {
    if (!p) return false;
    if (wcsncmp(p, L"\\\\?\\", 4) == 0) p += 4;
    if (p[0] && p[1] == L':') p += 2;
    std::string n = u8(p);
    for (char& c : n)
        if (c == '\\') c = '/';
    if (n.compare(0, 5, "/dev/") != 0) return false;
    for (const Link& L : g_links)
        if (_stricmp(L.dev.c_str(), n.c_str()) == 0) return true;
    return false;
}

DWORD WINAPI h_GetFileAttributesW(LPCWSTR p) {
    if (dev_linked(p)) return FILE_ATTRIBUTE_NORMAL;
    std::wstring k;
    LPCWSTR m = mapped("GetFileAttributesW", p, k);
    WIN32_FILE_ATTRIBUTE_DATA d{};
    const int z = g_zip_on ? zip_attributes(m, d) : -1;
    if (z >= 0) return z ? d.dwFileAttributes : INVALID_FILE_ATTRIBUTES;
    return real_GetFileAttributesW(m);
}
BOOL WINAPI h_GetFileAttributesExW(LPCWSTR p, GET_FILEEX_INFO_LEVELS l, LPVOID d) {
    if (l == GetFileExInfoStandard && d && dev_linked(p)) {
        WIN32_FILE_ATTRIBUTE_DATA x{};
        x.dwFileAttributes = FILE_ATTRIBUTE_NORMAL;
        *static_cast<WIN32_FILE_ATTRIBUTE_DATA*>(d) = x;
        return TRUE;
    }
    std::wstring k;
    LPCWSTR m = mapped("GetFileAttributesExW", p, k);
    if (g_zip_on && l == GetFileExInfoStandard && d) {
        WIN32_FILE_ATTRIBUTE_DATA x;
        const int z = zip_attributes(m, x);
        if (z > 0) *static_cast<WIN32_FILE_ATTRIBUTE_DATA*>(d) = x;
        if (z >= 0) return z > 0;
    }
    return real_GetFileAttributesExW(m, l, d);
}
// A listing of the cabinet's /dev (X:\dev\<pattern>, \dev\.., /dev/..; Mono's SerialPort on its Unix branch looks
// for tty*): an empty folder. The devices the game opens by name are the host's ports (pi_CreateFileW, ux_open_serial)
bool dev_search(LPCWSTR p) {
    if (!p) return false;
    if (wcsncmp(p, L"\\\\?\\", 4) == 0) p += 4;
    auto sep = [](wchar_t c) { return c == L'\\' || c == L'/'; };
    if (g_game_drive && towupper(p[0]) == g_game_drive && p[1] == L':') p += 2;
    if (!sep(p[0]) || _wcsnicmp(p + 1, L"dev", 3) != 0 || !sep(p[4])) return false;
    for (const wchar_t* q = p + 5; *q; ++q)
        if (sep(*q)) return false;
    return true;
}

HANDLE WINAPI h_FindFirstFileW(LPCWSTR p, LPWIN32_FIND_DATAW d) {
    if (dev_search(p)) {
        SetLastError(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    std::wstring k;
    LPCWSTR m = mapped("FindFirstFileW", p, k);
    bool handled = false;
    HANDLE h = zip_find_first(m, d, handled);
    return handled ? h : real_FindFirstFileW(m, d);
}
HANDLE WINAPI h_FindFirstFileExW(LPCWSTR p, FINDEX_INFO_LEVELS l, LPVOID d, FINDEX_SEARCH_OPS o, LPVOID f, DWORD x) {
    if (dev_search(p)) {
        SetLastError(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    std::wstring k;
    LPCWSTR m = mapped("FindFirstFileExW", p, k);
    if (g_zip_on && (l == FindExInfoStandard || l == FindExInfoBasic) && d) {
        bool handled = false;
        HANDLE h = zip_find_first(m, static_cast<LPWIN32_FIND_DATAW>(d), handled);
        if (handled) return h;
    }
    return real_FindFirstFileExW(m, l, d, o, f, x);
}
BOOL WINAPI h_CreateDirectoryW(LPCWSTR p, LPSECURITY_ATTRIBUTES sa) {
    std::wstring k;
    LPCWSTR m = mapped("CreateDirectoryW", p, k);
    const zres r = zip_resolve(m);
    if (r.k == zk::none) return real_CreateDirectoryW(m, sa);
    if (r.k != zk::over) {
        SetLastError(ERROR_ALREADY_EXISTS);
        return FALSE;
    }
    zip_parents(r.rel);
    if (!real_CreateDirectoryW(r.real.c_str(), sa)) {
        zip_missing(r);
        return FALSE;
    }
    zip_set_gone(r.rel, false);
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}
BOOL WINAPI h_RemoveDirectoryW(LPCWSTR p) {
    std::wstring k;
    LPCWSTR m = mapped("RemoveDirectoryW", p, k);
    const zres r = zip_resolve(m);
    if (r.k == zk::none) return real_RemoveDirectoryW(m);
    if (r.k == zk::file) {
        SetLastError(ERROR_DIRECTORY);
        return FALSE;
    }
    if (r.k == zk::dir) {
        if (zip_list(r, L"*").size() > 2) {
            SetLastError(ERROR_DIR_NOT_EMPTY);
            return FALSE;
        }
        real_RemoveDirectoryW(r.real.c_str());
        zip_set_gone(r.rel, true);
        SetLastError(ERROR_SUCCESS);
        return TRUE;
    }
    if (!real_RemoveDirectoryW(r.real.c_str())) {
        zip_missing(r);
        return FALSE;
    }
    return TRUE;
}
BOOL WINAPI h_DeleteFileW(LPCWSTR p) {
    std::wstring k;
    LPCWSTR m = mapped("DeleteFileW", p, k);
    const zres r = zip_resolve(m);
    if (r.k == zk::none) return real_DeleteFileW(m);
    if (r.k == zk::dir) {
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    if (r.k == zk::over && !real_DeleteFileW(r.real.c_str())) {
        zip_missing(r);
        return FALSE;
    }
    // the zip's copy (under the game's own, or alone) is left out from now on
    if (g_zip.find(r.rel)) zip_set_gone(r.rel, true);
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}
BOOL WINAPI h_SetFileAttributesW(LPCWSTR p, DWORD a) {
    std::wstring k;
    LPCWSTR m = mapped("SetFileAttributesW", p, k);
    const zres r = zip_resolve(m);
    if (r.k == zk::none) return real_SetFileAttributesW(m, a);
    if (r.k == zk::over) {
        if (real_SetFileAttributesW(r.real.c_str(), a)) return TRUE;
        zip_missing(r);
        return FALSE;
    }
    SetLastError(ERROR_SUCCESS);   // the zip's files keep theirs
    return TRUE;
}
BOOL WINAPI h_MoveFileExW(LPCWSTR a, LPCWSTR b, DWORD f) {
    std::wstring k1, k2;
    LPCWSTR m1 = mapped("MoveFileExW", a, k1), m2 = mapped("MoveFileExW", b, k2);
    bool handled = false;
    const BOOL ok = g_zip_on && m2 ? zip_move(m1, m2, f, handled) : FALSE;
    return handled ? ok : real_MoveFileExW(m1, m2, f);
}
BOOL WINAPI h_MoveFileW(LPCWSTR a, LPCWSTR b) {
    if (g_zip_on) return h_MoveFileExW(a, b, MOVEFILE_COPY_ALLOWED);
    std::wstring k1, k2;
    return real_MoveFileW(mapped("MoveFileW", a, k1), mapped("MoveFileW", b, k2));
}
BOOL WINAPI h_CopyFileW(LPCWSTR a, LPCWSTR b, BOOL f) {
    std::wstring k1, k2;
    LPCWSTR m1 = mapped("CopyFileW", a, k1), m2 = mapped("CopyFileW", b, k2);
    bool handled = false;
    const BOOL ok = g_zip_on ? zip_copy(m1, m2, f != FALSE, handled) : FALSE;
    return handled ? ok : real_CopyFileW(m1, m2, f);
}
BOOL WINAPI h_ReplaceFileW(LPCWSTR a, LPCWSTR b, LPCWSTR c, DWORD f, LPVOID x, LPVOID y) {
    std::wstring k1, k2, k3;
    LPCWSTR m1 = mapped("ReplaceFileW", a, k1), m2 = mapped("ReplaceFileW", b, k2), m3 = mapped("ReplaceFileW", c, k3);
    std::wstring rel;
    if (g_zip_on && (zip_rel(m1, rel) || zip_rel(m2, rel) || zip_rel(m3, rel))) {
        // the zip's tree: the backup first (a copy of the file replaced), then the replacement moved over it
        bool handled = false;
        if (m3 && !zip_copy(m1, m3, false, handled)) return FALSE;
        return zip_move(m2, m1, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED, handled);
    }
    return real_ReplaceFileW(m1, m2, m3, f, x, y);
}
BOOL WINAPI h_GetDiskFreeSpaceExW(LPCWSTR p, PULARGE_INTEGER a, PULARGE_INTEGER b, PULARGE_INTEGER c) {
    std::wstring k;
    LPCWSTR m = mapped("GetDiskFreeSpaceExW", p, k);
    std::wstring rel;
    if (g_zip_on && zip_rel(m, rel)) return real_GetDiskFreeSpaceExW(g_zip_writes.c_str(), a, b, c);
    return real_GetDiskFreeSpaceExW(m, a, b, c);
}

BOOL WINAPI h_CopyFileExW(LPCWSTR a, LPCWSTR b, LPPROGRESS_ROUTINE r, LPVOID d, LPBOOL c, DWORD f) {
    std::wstring k1, k2;
    LPCWSTR m1 = mapped("CopyFileExW", a, k1), m2 = mapped("CopyFileExW", b, k2);
    bool handled = false;
    const BOOL ok = g_zip_on ? zip_copy(m1, m2, (f & COPY_FILE_FAIL_IF_EXISTS) != 0, handled) : FALSE;
    return handled ? ok : real_CopyFileExW(m1, m2, r, d, c, f);
}
BOOL WINAPI h_CreateDirectoryExW(LPCWSTR t, LPCWSTR p, LPSECURITY_ATTRIBUTES sa) {
    std::wstring k1, k2;
    LPCWSTR m1 = mapped("CreateDirectoryExW", t, k1), m2 = mapped("CreateDirectoryExW", p, k2);
    std::wstring rel;
    if (g_zip_on && (zip_rel(m1, rel) || zip_rel(m2, rel))) return h_CreateDirectoryW(m2, sa);
    return real_CreateDirectoryExW(m1, m2, sa);
}

// Every path-taking import the host answers for, in UnityPlayer.dll and mono-2.0-bdwgc.dll alike.
void patch_paths(HMODULE m) {
    patch_import(m, "CreateFileW", reinterpret_cast<void*>(&h_CreateFileW));
    patch_import(m, "GetFileAttributesW", reinterpret_cast<void*>(&h_GetFileAttributesW));
    patch_import(m, "GetFileAttributesExW", reinterpret_cast<void*>(&h_GetFileAttributesExW));
    patch_import(m, "FindFirstFileW", reinterpret_cast<void*>(&h_FindFirstFileW));
    patch_import(m, "FindFirstFileExW", reinterpret_cast<void*>(&h_FindFirstFileExW));
    patch_import(m, "CreateDirectoryW", reinterpret_cast<void*>(&h_CreateDirectoryW));
    patch_import(m, "RemoveDirectoryW", reinterpret_cast<void*>(&h_RemoveDirectoryW));
    patch_import(m, "DeleteFileW", reinterpret_cast<void*>(&h_DeleteFileW));
    patch_import(m, "SetFileAttributesW", reinterpret_cast<void*>(&h_SetFileAttributesW));
    patch_import(m, "MoveFileW", reinterpret_cast<void*>(&h_MoveFileW));
    patch_import(m, "MoveFileExW", reinterpret_cast<void*>(&h_MoveFileExW));
    patch_import(m, "CopyFileW", reinterpret_cast<void*>(&h_CopyFileW));
    patch_import(m, "ReplaceFileW", reinterpret_cast<void*>(&h_ReplaceFileW));
    patch_import(m, "GetDiskFreeSpaceExW", reinterpret_cast<void*>(&h_GetDiskFreeSpaceExW));
}

// --------------------------------------------------------------------------------- the data folder
DWORD WINAPI h_GetModuleFileNameW(HMODULE h, LPWSTR buf, DWORD n) {
    if (h != nullptr && h != GetModuleHandleW(nullptr)) return real_GetModuleFileNameW(h, buf, n);
    const std::wstring& p = g_fake_exe;
    if (n == 0) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }
    if (p.size() >= n) {
        wmemcpy(buf, p.c_str(), n - 1);
        buf[n - 1] = 0;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return n;
    }
    wmemcpy(buf, p.c_str(), p.size() + 1);
    SetLastError(ERROR_SUCCESS);
    return (DWORD)p.size();
}

// --------------------------------------------------------------------------------------- /bin/bash
bool is_bash(const std::wstring& s) {
    std::wstring l = s;
    for (auto& c : l) c = (wchar_t)towlower(c == L'/' ? L'\\' : c);
    auto ends = [&](const wchar_t* suf) {
        size_t n = wcslen(suf);
        return l.size() >= n && l.compare(l.size() - n, n, suf) == 0;
    };
    return ends(L"\\bin\\bash") || ends(L"\\bin\\bash.exe") || ends(L"\\bin\\sh") || ends(L"\\bin\\sh.exe");
}

// The command line without its first token (quoted or not).
std::wstring args_of(const std::wstring& cmd) {
    size_t i = 0;
    while (i < cmd.size() && iswspace(cmd[i])) ++i;
    if (i < cmd.size() && cmd[i] == L'"') {
        size_t j = cmd.find(L'"', i + 1);
        i = (j == std::wstring::npos) ? cmd.size() : j + 1;
    } else {
        while (i < cmd.size() && !iswspace(cmd[i])) ++i;
    }
    return cmd.substr(i);
}

std::wstring first_token(const std::wstring& cmd) {
    size_t i = 0;
    while (i < cmd.size() && iswspace(cmd[i])) ++i;
    if (i < cmd.size() && cmd[i] == L'"') {
        size_t j = cmd.find(L'"', i + 1);
        return cmd.substr(i + 1, (j == std::wstring::npos ? cmd.size() : j) - i - 1);
    }
    size_t j = i;
    while (j < cmd.size() && !iswspace(cmd[j])) ++j;
    return cmd.substr(i, j - i);
}

BOOL WINAPI h_CreateProcessW(LPCWSTR app, LPWSTR cmd, LPSECURITY_ATTRIBUTES pa, LPSECURITY_ATTRIBUTES ta,
                             BOOL inh, DWORD fl, LPVOID envp, LPCWSTR cwd, LPSTARTUPINFOW si,
                             LPPROCESS_INFORMATION pi) {
    std::wstring a = app ? app : L"", c = cmd ? cmd : L"";
    if (is_bash(a) || is_bash(first_token(c))) {
        logf("[shell] %s", u8(args_of(c).c_str()).c_str());
        std::wstring line = L"\"" + g_self + L"\" --shell" + args_of(c);
        std::vector<wchar_t> buf(line.begin(), line.end());
        buf.push_back(0);
        return real_CreateProcessW(g_self.c_str(), buf.data(), pa, ta, inh, fl | CREATE_NO_WINDOW, envp, cwd, si, pi);
    }
    // Unity's crash handler: a second process that outlives the game. Not started unless asked for; Unity
    // carries on without it
    if (env(L"SPOOKY_HOST_CRASH_HANDLER") != L"1" &&
        (a.find(L"UnityCrashHandler") != std::wstring::npos || first_token(c).find(L"UnityCrashHandler") != std::wstring::npos)) {
        logf("[proc] not started: %s", u8(cmd).c_str());
        SetLastError(ERROR_FILE_NOT_FOUND);
        return FALSE;
    }
    logf("[proc] app=%s cmd=%s", u8(app).c_str(), u8(cmd).c_str());
    return real_CreateProcessW(app, cmd, pa, ta, inh, fl, envp, cwd, si, pi);
}

// The class library lists folders by opening them with ntdll's NtCreateFile: NT names, "\??\X:\game\..".
// Names relative to an open folder (RootDirectory set) already sit on the real folder and pass through.
using NtCreateFile_t = NTSTATUS(NTAPI*)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, PLARGE_INTEGER,
                                        ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
NtCreateFile_t real_NtCreateFile;

// NtCreateFile into the zip's tree (w: a Windows path). handled false: w is not in it
NTSTATUS zip_nt_create(const std::wstring& w, PHANDLE h, ACCESS_MASK a, POBJECT_ATTRIBUTES oa, PIO_STATUS_BLOCK io,
                       PLARGE_INTEGER sz, ULONG attr, ULONG share, ULONG disp, ULONG opt, PVOID ea, ULONG eal, bool& handled) {
    const zres r = zip_resolve(w.c_str());
    handled = r.k != zk::none;
    if (!handled) return kStSuccess;
    auto at_real = [&](ULONG d) {
        std::wstring nt = L"\\??\\" + r.real;
        UNICODE_STRING us;
        us.Buffer = &nt[0];
        us.Length = USHORT(nt.size() * sizeof(wchar_t));
        us.MaximumLength = us.Length;
        OBJECT_ATTRIBUTES copy = *oa;
        copy.RootDirectory = nullptr;
        copy.ObjectName = &us;
        return real_NtCreateFile(h, a, &copy, io, sz, attr, share, d, opt, ea, eal);
    };
    const bool open = disp == FILE_OPEN || disp == FILE_OPEN_IF;
    if (r.k == zk::file || r.k == zk::dir) {
        if (disp == FILE_CREATE) return kStNameCollision;
        if (r.k == zk::dir && (opt & FILE_NON_DIRECTORY_FILE)) return kStIsADirectory;
        if (r.k == zk::file && (opt & FILE_DIRECTORY_FILE)) return kStNotADirectory;
        if (r.k == zk::file && (writes(a) || !open || (opt & FILE_DELETE_ON_CLOSE))) {
            zip_parents(r.rel);
            if (open && !zip_copy_out(*r.e, r.real)) return kStAccessDenied;
            return at_real(open ? disp : FILE_OVERWRITE_IF);
        }
        if (r.k == zk::dir && !open) return kStAccessDenied;
        HANDLE t = zh_new(r);
        if (t == INVALID_HANDLE_VALUE) return kStNoResources;
        *h = t;
        io->Status = kStSuccess;
        io->Information = FILE_OPENED;
        return kStSuccess;
    }
    if (disp != FILE_OPEN && disp != FILE_OVERWRITE) zip_parents(r.rel);
    const NTSTATUS st = at_real(disp);
    if (st == kStPathNotFound) {
        SetLastError(ERROR_PATH_NOT_FOUND);
        zip_missing(r);
        if (GetLastError() == ERROR_FILE_NOT_FOUND) return kStNameNotFound;
    } else if (st >= 0 && disp != FILE_OPEN && disp != FILE_OVERWRITE) {
        zip_set_gone(r.rel, false);
    }
    return st;
}

NTSTATUS NTAPI h_NtCreateFile(PHANDLE h, ACCESS_MASK a, POBJECT_ATTRIBUTES oa, PIO_STATUS_BLOCK io, PLARGE_INTEGER sz,
                              ULONG attr, ULONG share, ULONG disp, ULONG opt, PVOID ea, ULONG eal) {
    // a name below a folder of the zip's that the host opened (the class library walks a tree so): that name's place
    // in the zip's tree
    if (g_zip_on && oa && oa->RootDirectory && oa->ObjectName && oa->ObjectName->Buffer) {
        if (auto o = zh_of(oa->RootDirectory)) {
            std::wstring full = o->rel.empty() ? g_zip_path : g_zip_path + L"\\" + o->rel;
            const std::wstring name(oa->ObjectName->Buffer, oa->ObjectName->Length / sizeof(wchar_t));
            if (!name.empty()) full += L"\\" + name;
            OBJECT_ATTRIBUTES copy = *oa;
            copy.RootDirectory = nullptr;
            bool handled = false;
            const NTSTATUS st = zip_nt_create(full, h, a, &copy, io, sz, attr, share, disp, opt, ea, eal, handled);
            if (handled) return st;
            return kStNameNotFound;
        }
    }
    if (oa && !oa->RootDirectory && oa->ObjectName && oa->ObjectName->Buffer && oa->ObjectName->Length >= 8) {
        std::wstring nt(oa->ObjectName->Buffer, oa->ObjectName->Length / sizeof(wchar_t));
        if (nt.compare(0, 4, L"\\??\\") == 0) {
            std::wstring win = L"\\\\?\\" + nt.substr(4), out;
            if (g_zip_on) {
                bool handled = false;
                const NTSTATUS st = zip_nt_create(map_path(win.c_str(), out) ? out : win, h, a, oa, io, sz, attr, share, disp,
                                                  opt, ea, eal, handled);
                if (handled) return st;
            }
            if (map_path(win.c_str(), out)) {
                if (g_trace) {
                    std::lock_guard<std::mutex> lk(g_seen_mu);
                    if (g_seen.size() <= 20000 && g_seen.insert(L"map:" + nt).second)
                        logf("[map] NtCreateFile %s -> %s", u8(nt.c_str()).c_str(), u8(out.c_str()).c_str());
                }
                std::wstring mapped_nt = L"\\??\\" + out;
                UNICODE_STRING us;
                us.Buffer = &mapped_nt[0];
                us.Length = (USHORT)(mapped_nt.size() * sizeof(wchar_t));
                us.MaximumLength = us.Length;
                OBJECT_ATTRIBUTES copy = *oa;
                copy.ObjectName = &us;
                return real_NtCreateFile(h, a, &copy, io, sz, attr, share, disp, opt, ea, eal);
            }
            trace_path("NtCreateFile", nt.c_str());
        }
    }
    return real_NtCreateFile(h, a, oa, io, sz, attr, share, disp, opt, ea, eal);
}

// ------------------------------------------------------------------------------------------ serial
// A comm handle of our own: a real (event) handle as the token Mono keeps, the bytes over TCP.
struct Port {
    HANDLE token = nullptr;
    SOCKET s = INVALID_SOCKET;
    std::string dev;
    COMMTIMEOUTS to{};
    double bps = 0;
    double backlog = 0;           // bytes "still in the UART" (pacing model, 4 KB driver buffer)
    LARGE_INTEGER stamp{};
    DWORD last = 0;               // bytes of the last transfer, for GetOverlappedResult
    std::mutex wmu;
};

std::mutex g_ports_mu;
std::map<uint32_t, std::shared_ptr<Port>> g_ports;

// Mono passes these handles as int: compare the low 32 bits only.
std::shared_ptr<Port> port_of(HANDLE h) {
    std::lock_guard<std::mutex> lk(g_ports_mu);
    auto it = g_ports.find((uint32_t)(uintptr_t)h);
    return it == g_ports.end() ? nullptr : it->second;
}

const Link* find_link(const char* dev) {
    for (auto& L : g_links)
        if (_stricmp(L.dev.c_str(), dev) == 0) return &L;
    return nullptr;
}

HANDLE open_port(const char* dev) {
    const Link* L = find_link(dev);
    if (!L) {
        logf("[serial] open %s: no link (not fitted)", dev);
        SetLastError(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons((u_short)L->port);
    inet_pton(AF_INET, L->host.c_str(), &a.sin_addr);
    if (s == INVALID_SOCKET || connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
        logf("[serial] open %s: tcp %s:%d refused (wsa %d)", dev, L->host.c_str(), L->port, WSAGetLastError());
        if (s != INVALID_SOCKET) closesocket(s);
        SetLastError(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    BOOL nd = TRUE;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nd), sizeof nd);
    if (!L->token.empty()) {
        const std::string line = L->token + "\n";
        if (send(s, line.data(), (int)line.size(), 0) != (int)line.size()) {
            logf("[serial] open %s: the token was not sent (wsa %d)", dev, WSAGetLastError());
            closesocket(s);
            SetLastError(ERROR_FILE_NOT_FOUND);
            return INVALID_HANDLE_VALUE;
        }
    }
    auto p = std::make_shared<Port>();
    p->token = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    p->s = s;
    p->dev = dev;
    p->bps = L->bps;
    QueryPerformanceCounter(&p->stamp);
    {
        std::lock_guard<std::mutex> lk(g_ports_mu);
        g_ports[(uint32_t)(uintptr_t)p->token] = p;
    }
    logf("[serial] open %s -> tcp %s:%d, handle %p, pacing %.0f B/s", dev, L->host.c_str(), L->port, p->token, p->bps);
    SetLastError(ERROR_SUCCESS);
    return p->token;
}

// The game's connections to this computer's own ports: one that has a link ("tcp:12346") goes there, its token first
decltype(&connect) real_connect;

int WSAAPI h_connect(SOCKET s, const sockaddr* name, int len) {
    const auto* to = reinterpret_cast<const sockaddr_in*>(name);
    const Link* L = nullptr;
    if (to && len >= int(sizeof *to) && to->sin_family == AF_INET && to->sin_addr.s_addr == htonl(INADDR_LOOPBACK))
        L = find_link(("tcp:" + std::to_string(ntohs(to->sin_port))).c_str());
    if (!L) return real_connect(s, name, len);
    sockaddr_in a = *to;
    a.sin_port = htons(u_short(L->port));
    int rc = real_connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a);
    if (rc != 0 && WSAGetLastError() == WSAEWOULDBLOCK) {   // a socket that does not wait: it is there in a moment
        fd_set up;
        FD_ZERO(&up);
        FD_SET(s, &up);
        const timeval tv{ 2, 0 };
        rc = select(0, nullptr, &up, nullptr, &tv) == 1 ? 0 : -1;
    }
    const std::string line = L->token + "\n";
    if (rc == 0 && send(s, line.data(), int(line.size()), 0) != int(line.size())) rc = -1;
    logf("[net] the game's connection to %s -> %s:%d%s", L->dev.c_str(), L->host.c_str(), L->port, rc ? ": refused" : "");
    if (rc) WSASetLastError(WSAECONNREFUSED);
    else WSASetLastError(0);
    return rc;
}

// Mono's connect, when a link stands for a port
void hook_connect(HMODULE mono) {
    bool any = false;
    for (auto& L : g_links) any = any || L.dev.compare(0, 4, "tcp:") == 0;
    if (!any) return;
    real_connect = reinterpret_cast<decltype(real_connect)>(GetProcAddress(GetModuleHandleW(L"ws2_32.dll"), "connect"));
    if (!patch_import_of(mono, reinterpret_cast<void*>(real_connect), reinterpret_cast<void*>(&h_connect)))
        logf("[net] mono does not import connect: the game's ports are this computer's");
}

u_long pending_in(Port& p) {
    u_long n = 0;
    if (ioctlsocket(p.s, FIONREAD, &n) != 0) return 0;
    return n;
}

double pacing_backlog(Port& p) {
    if (p.bps <= 0) return 0;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    double dt = double(now.QuadPart - p.stamp.QuadPart) / double(g_freq.QuadPart);
    p.stamp = now;
    p.backlog = std::max(0.0, p.backlog - dt * p.bps);
    return p.backlog;
}

// COM<n>: the game's Windows names for its devices. Only linked ones open; the game never reaches a real port.
bool is_com(const char* n) {
    if (_strnicmp(n, "COM", 3) != 0 || !n[3]) return false;
    for (const char* c = n + 3; *c; ++c)
        if (*c < '0' || *c > '9') return false;
    return true;
}

HANDLE WINAPI pi_CreateFileA(LPCSTR name, DWORD a, DWORD sh, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t) {
    const char* n = name;
    if (n && strncmp(n, "\\\\.\\", 4) == 0) n += 4;
    if (n && (strncmp(n, "/dev/", 5) == 0 || is_com(n))) return open_port(n);
    if (g_zip_on && name) {   // a path into the zip's tree (or /game): as the W form takes it
        const std::wstring w = from_acp(name);
        std::wstring m, rel;
        if (map_path(w.c_str(), m) || zip_rel(w.c_str(), rel)) return h_CreateFileW(w.c_str(), a, sh, sa, c, f, t);
    }
    return real_CreateFileA(name, a, sh, sa, c, f, t);
}

HANDLE WINAPI pi_CreateFileW(LPCWSTR name, DWORD a, DWORD sh, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t) {
    const wchar_t* n = name;
    if (n && wcsncmp(n, L"\\\\.\\", 4) == 0) n += 4;
    if (n && (wcsncmp(n, L"/dev/", 5) == 0 || is_com(u8(n).c_str()))) return open_port(u8(n).c_str());
    return h_CreateFileW(name, a, sh, sa, c, f, t);
}

BOOL WINAPI pi_ReadFile(HANDLE h, LPVOID buf, DWORD n, LPDWORD got, LPOVERLAPPED ov) {
    auto p = port_of(h);
    if (!p) return real_ReadFile(h, buf, n, got, ov);
    // Mono's timeouts: interval = multiplier = MAXDWORD, constant = T -> return at once with what is there,
    // else wait up to T ms for the first byte. Other settings: wait the total, or not at all.
    const COMMTIMEOUTS& t = p->to;
    DWORD wait_ms;
    if (t.ReadIntervalTimeout == MAXDWORD && t.ReadTotalTimeoutMultiplier == 0 && t.ReadTotalTimeoutConstant == 0)
        wait_ms = 0;
    else if (t.ReadTotalTimeoutMultiplier == 0 && t.ReadTotalTimeoutConstant == 0)
        wait_ms = INFINITE;
    else if (t.ReadTotalTimeoutMultiplier == MAXDWORD)
        wait_ms = (t.ReadTotalTimeoutConstant >= MAXDWORD - 1) ? INFINITE : t.ReadTotalTimeoutConstant;
    else
        wait_ms = t.ReadTotalTimeoutMultiplier * n + t.ReadTotalTimeoutConstant;

    DWORD r = 0;
    bool broken = false;
    if (n > 0) {
        if (pending_in(*p) == 0 && wait_ms != 0) {
            fd_set rs;
            FD_ZERO(&rs);
            FD_SET(p->s, &rs);
            timeval tv{(long)(wait_ms / 1000), (long)((wait_ms % 1000) * 1000)};
            int sel = select(0, &rs, nullptr, nullptr, wait_ms == INFINITE ? nullptr : &tv);
            if (sel < 0) broken = true;
        }
        if (!broken && (pending_in(*p) > 0 || wait_ms != 0)) {
            // Readable: data, or the far end closed (recv == 0).
            fd_set rs;
            FD_ZERO(&rs);
            FD_SET(p->s, &rs);
            timeval zero{0, 0};
            if (select(0, &rs, nullptr, nullptr, &zero) > 0) {
                int k = recv(p->s, static_cast<char*>(buf), (int)n, 0);
                if (k <= 0) broken = true;
                else r = (DWORD)k;
            }
        }
    }
    p->last = r;
    if (got) *got = r;
    if (ov) {
        ov->Internal = 0;
        ov->InternalHigh = r;
    }
    if (broken) {
        logf("[serial] %s: board link closed (read)", p->dev.c_str());
        if (got) *got = 0;
        SetLastError(ERROR_DEVICE_NOT_CONNECTED);
        return FALSE;
    }
    if (r == 0 && ov && wait_ms != 0) {
        // A timed-out overlapped read: pending, then GetOverlappedResult reports 0 bytes (Mono: TimeoutException).
        SetLastError(ERROR_IO_PENDING);
        return FALSE;
    }
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI pi_WriteFile(HANDLE h, LPCVOID buf, DWORD n, LPDWORD put, LPOVERLAPPED ov) {
    auto p = port_of(h);
    if (!p) return real_WriteFile(h, buf, n, put, ov);
    std::lock_guard<std::mutex> lk(p->wmu);
    if (p->bps > 0) {
        // A UART with a 4 KB driver buffer: a write returns once its bytes fit in the buffer.
        double over = pacing_backlog(*p) + n - 4096.0;
        if (over > 0) Sleep((DWORD)(over * 1000.0 / p->bps));
        pacing_backlog(*p);
        p->backlog += n;
    }
    const char* c = static_cast<const char*>(buf);
    DWORD sent = 0;
    while (sent < n) {
        int k = send(p->s, c + sent, (int)(n - sent), 0);
        if (k <= 0) {
            logf("[serial] %s: board link closed (write)", p->dev.c_str());
            if (put) *put = sent;
            SetLastError(ERROR_DEVICE_NOT_CONNECTED);
            return FALSE;
        }
        sent += (DWORD)k;
    }
    p->last = sent;
    if (put) *put = sent;
    if (ov) {
        ov->Internal = 0;
        ov->InternalHigh = sent;
    }
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI pi_GetOverlappedResult(HANDLE h, LPOVERLAPPED ov, LPDWORD n, BOOL wait) {
    auto p = port_of(h);
    if (!p) return real_GetOverlappedResult(h, ov, n, wait);
    if (n) *n = 0;   // only reached after a timed-out read
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI pi_CloseHandle(HANDLE h) {
    std::shared_ptr<Port> p;
    {
        std::lock_guard<std::mutex> lk(g_ports_mu);
        auto it = g_ports.find((uint32_t)(uintptr_t)h);
        if (it != g_ports.end()) {
            p = it->second;
            g_ports.erase(it);
        }
    }
    if (!p) return real_CloseHandle(h);
    logf("[serial] close %s", p->dev.c_str());
    shutdown(p->s, SD_BOTH);
    closesocket(p->s);
    real_CloseHandle(p->token);
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI pi_SetupComm(HANDLE h, DWORD in, DWORD out) {
    if (!port_of(h)) return real_SetupComm(h, in, out);
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI pi_PurgeComm(HANDLE h, DWORD flags) {
    auto p = port_of(h);
    if (!p) return real_PurgeComm(h, flags);
    if (flags & PURGE_RXCLEAR) {
        char junk[4096];
        u_long k;
        while ((k = pending_in(*p)) > 0) {
            int got = recv(p->s, junk, (int)std::min<u_long>(k, sizeof junk), 0);
            if (got <= 0) break;
        }
    }
    if (flags & PURGE_TXCLEAR) p->backlog = 0;
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI pi_SetCommTimeouts(HANDLE h, LPCOMMTIMEOUTS t) {
    auto p = port_of(h);
    if (!p) return real_SetCommTimeouts(h, t);
    p->to = *t;
    logf("[serial] %s timeouts: interval %lu, read %lu x n + %lu, write %lu x n + %lu", p->dev.c_str(),
         t->ReadIntervalTimeout, t->ReadTotalTimeoutMultiplier, t->ReadTotalTimeoutConstant,
         t->WriteTotalTimeoutMultiplier, t->WriteTotalTimeoutConstant);
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI pi_GetCommState(HANDLE h, LPDCB d) {
    if (!port_of(h)) return real_GetCommState(h, d);
    memset(d, 0, sizeof(DCB));
    d->DCBlength = sizeof(DCB);
    d->BaudRate = 115200;
    d->fBinary = 1;
    d->ByteSize = 8;
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI pi_SetCommState(HANDLE h, LPDCB d) {
    auto p = port_of(h);
    if (!p) return real_SetCommState(h, d);
    logf("[serial] %s line: %lu baud, %u data bits, parity %u, stop %u", p->dev.c_str(), d->BaudRate,
         d->ByteSize, d->Parity, d->StopBits);
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI pi_ClearCommError(HANDLE h, LPDWORD err, LPCOMSTAT st) {
    auto p = port_of(h);
    if (!p) return real_ClearCommError(h, err, st);
    if (err) *err = 0;
    if (st) {
        memset(st, 0, sizeof(COMSTAT));
        st->cbInQue = pending_in(*p);
        std::lock_guard<std::mutex> lk(p->wmu);
        st->cbOutQue = (DWORD)pacing_backlog(*p);
    }
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI pi_GetCommModemStatus(HANDLE h, LPDWORD st) {
    if (!port_of(h)) return real_GetCommModemStatus(h, st);
    if (st) *st = MS_CTS_ON | MS_DSR_ON;
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI pi_EscapeCommFunction(HANDLE h, DWORD f) {
    if (!port_of(h)) return real_EscapeCommFunction(h, f);
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

// --------------------------------------------------------------------------- the zip's files, by handle
// The host's handles (zh_new) answer here; any other goes on to the serial port's answers, then Windows'.
uint64_t zh_size(const zopen& o) { return o.e->dir ? 0 : o.e->size; }

// an overlapped call that is done at once: its block says so, its event is set
void zh_done(LPOVERLAPPED ov, NTSTATUS st, DWORD n) {
    if (!ov) return;
    ov->Internal = (ULONG_PTR)st;
    ov->InternalHigh = n;
    if (HANDLE e = reinterpret_cast<HANDLE>(reinterpret_cast<uintptr_t>(ov->hEvent) & ~uintptr_t(1))) SetEvent(e);
}

BOOL WINAPI h_ReadFile(HANDLE h, LPVOID buf, DWORD n, LPDWORD got, LPOVERLAPPED ov) {
    auto o = zh_of(h);
    if (!o) return pi_ReadFile(h, buf, n, got, ov);
    if (got) *got = 0;
    if (o->e->dir) {
        SetLastError(ERROR_INVALID_FUNCTION);
        return FALSE;
    }
    uint64_t off;
    {
        std::lock_guard<std::mutex> lk(o->mu);
        off = ov ? (uint64_t(ov->OffsetHigh) << 32 | ov->Offset) : o->pos;
    }
    DWORD r = 0;
    if (n && !g_zip.read(*o->e, off, buf, n, r, o->zip)) {
        zh_done(ov, kStAccessDenied, 0);
        SetLastError(ERROR_READ_FAULT);
        return FALSE;
    }
    {
        std::lock_guard<std::mutex> lk(o->mu);
        o->pos = off + r;
    }
    g_zip_bytes += r;
    if (got) *got = r;
    if (ov && n && r == 0) {
        // an overlapped read at the end: Windows' answer
        zh_done(ov, kStEndOfFile, 0);
        SetLastError(ERROR_HANDLE_EOF);
        return FALSE;
    }
    zh_done(ov, kStSuccess, r);
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI h_WriteFile(HANDLE h, LPCVOID buf, DWORD n, LPDWORD put, LPOVERLAPPED ov) {
    if (!zh_of(h)) return pi_WriteFile(h, buf, n, put, ov);
    if (put) *put = 0;
    SetLastError(ERROR_ACCESS_DENIED);   // opened for reading only (a write opens the game's own copy)
    return FALSE;
}

BOOL WINAPI h_GetOverlappedResult(HANDLE h, LPOVERLAPPED ov, LPDWORD n, BOOL wait) {
    if (!zh_of(h)) return pi_GetOverlappedResult(h, ov, n, wait);
    if (n) *n = ov ? DWORD(ov->InternalHigh) : 0;
    if (ov && NTSTATUS(ov->Internal) == kStEndOfFile) {
        SetLastError(ERROR_HANDLE_EOF);
        return FALSE;
    }
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI h_CloseHandle(HANDLE h) {
    std::shared_ptr<zopen> o;
    if (g_zip_on && h && h != INVALID_HANDLE_VALUE) {
        std::lock_guard<std::mutex> lk(g_zh_mu);
        auto it = g_zh.find(key_of(h));
        if (it != g_zh.end()) {
            o = it->second;
            g_zh.erase(it);
        }
    }
    if (!o) return pi_CloseHandle(h);
    real_CloseHandle(h);
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

DWORD WINAPI h_SetFilePointer(HANDLE h, LONG lo, PLONG hi, DWORD how) {
    auto o = zh_of(h);
    if (!o) return real_SetFilePointer(h, lo, hi, how);
    const int64_t by = hi ? int64_t(uint64_t(uint32_t(*hi)) << 32 | uint32_t(lo)) : int64_t(lo);
    std::lock_guard<std::mutex> lk(o->mu);
    const int64_t from = how == FILE_BEGIN ? 0 : how == FILE_CURRENT ? int64_t(o->pos) : int64_t(zh_size(*o));
    if (how > FILE_END || from + by < 0) {
        SetLastError(how > FILE_END ? ERROR_INVALID_PARAMETER : ERROR_NEGATIVE_SEEK);
        return INVALID_SET_FILE_POINTER;
    }
    o->pos = uint64_t(from + by);
    if (hi) *hi = LONG(o->pos >> 32);
    SetLastError(ERROR_SUCCESS);
    return DWORD(o->pos);
}

BOOL WINAPI h_SetFilePointerEx(HANDLE h, LARGE_INTEGER by, PLARGE_INTEGER now, DWORD how) {
    auto o = zh_of(h);
    if (!o) return real_SetFilePointerEx(h, by, now, how);
    std::lock_guard<std::mutex> lk(o->mu);
    const int64_t from = how == FILE_BEGIN ? 0 : how == FILE_CURRENT ? int64_t(o->pos) : int64_t(zh_size(*o));
    if (how > FILE_END || from + by.QuadPart < 0) {
        SetLastError(how > FILE_END ? ERROR_INVALID_PARAMETER : ERROR_NEGATIVE_SEEK);
        return FALSE;
    }
    o->pos = uint64_t(from + by.QuadPart);
    if (now) now->QuadPart = int64_t(o->pos);
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

DWORD WINAPI h_GetFileSize(HANDLE h, LPDWORD hi) {
    auto o = zh_of(h);
    if (!o) return real_GetFileSize(h, hi);
    if (hi) *hi = DWORD(zh_size(*o) >> 32);
    SetLastError(ERROR_SUCCESS);
    return DWORD(zh_size(*o));
}

BOOL WINAPI h_GetFileSizeEx(HANDLE h, PLARGE_INTEGER n) {
    auto o = zh_of(h);
    if (!o) return real_GetFileSizeEx(h, n);
    if (n) n->QuadPart = int64_t(zh_size(*o));
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

DWORD WINAPI h_GetFileType(HANDLE h) {
    if (!zh_of(h)) return real_GetFileType(h);
    SetLastError(ERROR_SUCCESS);
    return FILE_TYPE_DISK;
}

// the file id the host gives a file of the zip's: its number, marked as the host's
constexpr DWORD kZipIdHigh = 0x56504D55;   // "VPMU"

BOOL WINAPI h_GetFileInformationByHandle(HANDLE h, LPBY_HANDLE_FILE_INFORMATION i) {
    auto o = zh_of(h);
    if (!o) return real_GetFileInformationByHandle(h, i);
    memset(i, 0, sizeof *i);
    i->dwFileAttributes = zip_attrs(*o->e);
    i->ftCreationTime = i->ftLastAccessTime = i->ftLastWriteTime = o->e->time;
    i->dwVolumeSerialNumber = g_zip.volume_serial();
    i->nFileSizeHigh = DWORD(zh_size(*o) >> 32);
    i->nFileSizeLow = DWORD(zh_size(*o));
    i->nNumberOfLinks = 1;
    i->nFileIndexHigh = kZipIdHigh;
    i->nFileIndexLow = o->e->index;
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI h_GetFileInformationByHandleEx(HANDLE h, FILE_INFO_BY_HANDLE_CLASS c, LPVOID buf, DWORD n) {
    auto o = zh_of(h);
    if (!o) return real_GetFileInformationByHandleEx(h, c, buf, n);
    auto room = [&](size_t need) {
        if (n >= need) return true;
        SetLastError(ERROR_BAD_LENGTH);
        return false;
    };
    LARGE_INTEGER t;
    t.LowPart = o->e->time.dwLowDateTime;
    t.HighPart = LONG(o->e->time.dwHighDateTime);
    switch (c) {
    case FileBasicInfo: {
        if (!room(sizeof(FILE_BASIC_INFO))) return FALSE;
        auto* b = static_cast<FILE_BASIC_INFO*>(buf);
        b->CreationTime = b->LastAccessTime = b->LastWriteTime = b->ChangeTime = t;
        b->FileAttributes = zip_attrs(*o->e);
        break;
    }
    case FileStandardInfo: {
        if (!room(sizeof(FILE_STANDARD_INFO))) return FALSE;
        auto* s = static_cast<FILE_STANDARD_INFO*>(buf);
        s->EndOfFile.QuadPart = int64_t(zh_size(*o));
        s->AllocationSize.QuadPart = int64_t((zh_size(*o) + 4095) & ~uint64_t(4095));
        s->NumberOfLinks = 1;
        s->DeletePending = FALSE;
        s->Directory = o->e->dir;
        break;
    }
    case FileAttributeTagInfo: {
        if (!room(sizeof(FILE_ATTRIBUTE_TAG_INFO))) return FALSE;
        auto* a = static_cast<FILE_ATTRIBUTE_TAG_INFO*>(buf);
        a->FileAttributes = zip_attrs(*o->e);
        a->ReparseTag = 0;
        break;
    }
    case FileIdInfo: {
        if (!room(sizeof(FILE_ID_INFO))) return FALSE;
        auto* d = static_cast<FILE_ID_INFO*>(buf);
        memset(d, 0, sizeof *d);
        d->VolumeSerialNumber = g_zip.volume_serial();
        const uint64_t id = uint64_t(kZipIdHigh) << 32 | o->e->index;
        memcpy(d->FileId.Identifier, &id, sizeof id);
        break;
    }
    case FileNameInfo: {
        // its path on its volume, as Windows gives it: no drive
        std::wstring p = o->rel.empty() ? g_zip_path : g_zip_path + L"\\" + o->rel;
        if (p.size() > 2 && p[1] == L':') p.erase(0, 2);
        const DWORD bytes = DWORD(p.size() * sizeof(wchar_t));
        if (!room(sizeof(DWORD) + sizeof(wchar_t))) return FALSE;
        auto* f = static_cast<FILE_NAME_INFO*>(buf);
        f->FileNameLength = bytes;
        const size_t fits = (n - sizeof(DWORD)) / sizeof(wchar_t);
        wmemcpy(f->FileName, p.c_str(), std::min(fits, p.size()));
        if (fits < p.size()) {
            SetLastError(ERROR_MORE_DATA);
            return FALSE;
        }
        break;
    }
    default:
        logf("[zip] GetFileInformationByHandleEx class %d on a file of the zip's: not answered", int(c));
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI h_GetFileTime(HANDLE h, LPFILETIME c, LPFILETIME a, LPFILETIME w) {
    auto o = zh_of(h);
    if (!o) return real_GetFileTime(h, c, a, w);
    if (c) *c = o->e->time;
    if (a) *a = o->e->time;
    if (w) *w = o->e->time;
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI h_SetFileTime(HANDLE h, const FILETIME* c, const FILETIME* a, const FILETIME* w) {
    if (!zh_of(h)) return real_SetFileTime(h, c, a, w);
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}

BOOL WINAPI h_SetEndOfFile(HANDLE h) {
    if (!zh_of(h)) return real_SetEndOfFile(h);
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}

BOOL WINAPI h_FlushFileBuffers(HANDLE h) {
    if (!zh_of(h)) return real_FlushFileBuffers(h);
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI h_LockFile(HANDLE h, DWORD a, DWORD b, DWORD c, DWORD d) {
    if (!zh_of(h)) return real_LockFile(h, a, b, c, d);
    SetLastError(ERROR_SUCCESS);   // nothing writes the zip's files: a lock changes nothing
    return TRUE;
}

BOOL WINAPI h_UnlockFile(HANDLE h, DWORD a, DWORD b, DWORD c, DWORD d) {
    if (!zh_of(h)) return real_UnlockFile(h, a, b, c, d);
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI h_LockFileEx(HANDLE h, DWORD f, DWORD r, DWORD lo, DWORD hi, LPOVERLAPPED ov) {
    if (!zh_of(h)) return real_LockFileEx(h, f, r, lo, hi, ov);
    zh_done(ov, kStSuccess, 0);
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI h_UnlockFileEx(HANDLE h, DWORD r, DWORD lo, DWORD hi, LPOVERLAPPED ov) {
    if (!zh_of(h)) return real_UnlockFileEx(h, r, lo, hi, ov);
    zh_done(ov, kStSuccess, 0);
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI h_CancelIo(HANDLE h) {
    if (!zh_of(h)) return real_CancelIo(h);
    SetLastError(ERROR_SUCCESS);   // every call on it is done at once: nothing to cancel
    return TRUE;
}

BOOL WINAPI h_CancelIoEx(HANDLE h, LPOVERLAPPED ov) {
    if (!zh_of(h)) return real_CancelIoEx(h, ov);
    SetLastError(ERROR_NOT_FOUND);
    return FALSE;
}

BOOL WINAPI h_DuplicateHandle(HANDLE sp, HANDLE sh, HANDLE tp, LPHANDLE th, DWORD acc, BOOL inh, DWORD opt) {
    auto o = zh_of(sh);
    const DWORD me = GetCurrentProcessId();
    if (!o || GetProcessId(sp) != me || GetProcessId(tp) != me) return real_DuplicateHandle(sp, sh, tp, th, acc, inh, opt);
    HANDLE t = nullptr;
    if (!real_DuplicateHandle(sp, sh, tp, &t, 0, inh, (opt & DUPLICATE_CLOSE_SOURCE) | DUPLICATE_SAME_ACCESS)) return FALSE;
    {
        std::lock_guard<std::mutex> lk(g_zh_mu);
        if (opt & DUPLICATE_CLOSE_SOURCE) g_zh.erase(key_of(sh));
        g_zh[key_of(t)] = o;   // the same open file: one place in it, as Windows shares it
    }
    if (th) *th = t;
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

// A mapping of a file of the zip's: memory of its own holding the file's bytes (the zip's are not where a view of
// the zip could start). Mono maps the game's assemblies this way.
HANDLE WINAPI h_CreateFileMappingW(HANDLE fh, LPSECURITY_ATTRIBUTES sa, DWORD prot, DWORD hi, DWORD lo, LPCWSTR name) {
    auto o = zh_of(fh);
    if (!o) return real_CreateFileMappingW(fh, sa, prot, hi, lo, name);
    if (o->e->dir || (prot & SEC_IMAGE)) {
        logf("[zip] CreateFileMappingW of %s (protect %#lx): not answered", u8(o->rel.c_str()).c_str(), prot);
        SetLastError(o->e->dir ? ERROR_ACCESS_DENIED : ERROR_BAD_EXE_FORMAT);
        return nullptr;
    }
    uint64_t want = uint64_t(hi) << 32 | lo;
    if (want == 0) want = o->e->size;
    if (want == 0) {
        SetLastError(ERROR_FILE_INVALID);   // as Windows: an empty file has no mapping
        return nullptr;
    }
    // writable so it can be filled; executable only when the caller asked for that
    const bool exec = (prot & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
    HANDLE m = real_CreateFileMappingW(INVALID_HANDLE_VALUE, sa, (exec ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE) | SEC_COMMIT,
                                       DWORD(want >> 32), DWORD(want), name);
    if (!m) return nullptr;
    if (GetLastError() == ERROR_ALREADY_EXISTS) return m;   // a named one already made: as Windows
    void* v = MapViewOfFile(m, FILE_MAP_WRITE, 0, 0, 0);
    bool ok = v != nullptr;
    for (uint64_t off = 0; ok && off < o->e->size && off < want;) {
        DWORD got = 0;
        const uint64_t left = std::min(o->e->size, want) - off;
        ok = g_zip.read(*o->e, off, static_cast<char*>(v) + off, DWORD(std::min<uint64_t>(left, 1u << 30)), got, o->zip) && got > 0;
        off += got;
    }
    if (v) UnmapViewOfFile(v);
    if (!ok) {
        logf("[zip] %s cannot be mapped (error %lu)", u8(o->rel.c_str()).c_str(), GetLastError());
        real_CloseHandle(m);
        SetLastError(ERROR_READ_FAULT);
        return nullptr;
    }
    ++g_zip_maps;
    if (g_trace) trace_path("zip map", o->rel.c_str());
    SetLastError(ERROR_SUCCESS);
    return m;
}

BOOL WINAPI h_FindNextFileW(HANDLE h, LPWIN32_FIND_DATAW d) {
    std::shared_ptr<zfind> z;
    if (g_zip_on) {
        std::lock_guard<std::mutex> lk(g_zh_mu);
        auto it = g_zf.find(key_of(h));
        if (it != g_zf.end()) z = it->second;
    }
    if (!z) return real_FindNextFileW(h, d);
    if (z->next >= z->items.size()) {
        SetLastError(ERROR_NO_MORE_FILES);
        return FALSE;
    }
    *d = z->items[z->next++];
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI h_FindClose(HANDLE h) {
    bool mine = false;
    if (g_zip_on) {
        std::lock_guard<std::mutex> lk(g_zh_mu);
        mine = g_zf.erase(key_of(h)) != 0;
    }
    if (!mine) return real_FindClose(h);
    real_CloseHandle(h);
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

// the A forms Unity imports: a path into the zip's tree (or the game's /game) as the W form takes it
bool zip_or_game(const std::wstring& w) {
    std::wstring m, rel;
    return map_path(w.c_str(), m) || zip_rel(w.c_str(), rel);
}

HANDLE WINAPI h_CreateFileA(LPCSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t) {
    if (g_zip_on && p) {
        const std::wstring w = from_acp(p);
        if (zip_or_game(w)) return h_CreateFileW(w.c_str(), a, s, sa, c, f, t);
    }
    return real_CreateFileA(p, a, s, sa, c, f, t);
}

DWORD WINAPI h_GetFileAttributesA(LPCSTR p) {
    if (g_zip_on && p) {
        const std::wstring w = from_acp(p);
        if (zip_or_game(w)) return h_GetFileAttributesW(w.c_str());
    }
    return real_GetFileAttributesA(p);
}

// The class library lists a folder with NtQueryDirectoryFile on the handle CreateFileW (or NtCreateFile) gave it.
// The classes it and Windows' own use: their entries' fixed parts, and where each puts the name.
using NtQueryDirectoryFile_t = NTSTATUS(NTAPI*)(HANDLE, HANDLE, PVOID, PVOID, PIO_STATUS_BLOCK, PVOID, ULONG, ULONG,
                                                BOOLEAN, PUNICODE_STRING, BOOLEAN);
NtQueryDirectoryFile_t real_NtQueryDirectoryFile;

NTSTATUS NTAPI h_NtQueryDirectoryFile(HANDLE fh, HANDLE ev, PVOID apc, PVOID ctx, PIO_STATUS_BLOCK io, PVOID info, ULONG len,
                                      ULONG cls, BOOLEAN single, PUNICODE_STRING name, BOOLEAN restart) {
    auto o = zh_of(fh);
    if (!o) return real_NtQueryDirectoryFile(fh, ev, apc, ctx, io, info, len, cls, single, name, restart);
    // 1 FileDirectoryInformation, 2 Full, 3 Both, 12 Names, 37 IdBoth, 38 IdFull
    size_t name_at;
    switch (cls) {
    case 1: name_at = 64; break;
    case 2: name_at = 68; break;
    case 3: name_at = 94; break;
    case 12: name_at = 12; break;
    case 37: name_at = 104; break;
    case 38: name_at = 80; break;
    default:
        logf("[zip] NtQueryDirectoryFile class %lu on a folder of the zip's: not answered", cls);
        return kStInvalidInfoClass;
    }
    if (!o->e->dir) return kStInvalidParameter;
    auto finish = [&](NTSTATUS st, ULONG n) {
        io->Status = st;
        io->Information = n;
        if (ev) SetEvent(ev);
        return st;
    };
    std::lock_guard<std::mutex> lk(o->mu);
    bool first = false;
    if (!o->listed || restart) {
        if (name && name->Buffer && name->Length) o->pattern.assign(name->Buffer, name->Length / sizeof(wchar_t));
        zres r;
        r.k = zk::dir;
        r.e = o->e;
        r.rel = o->rel;
        r.real = o->real;
        o->items = zip_list(r, o->pattern.c_str());
        o->next = 0;
        o->listed = true;
        first = true;
    }
    if (o->next >= o->items.size()) return finish(first && o->items.empty() ? kStNoSuchFile : kStNoMoreFiles, 0);
    uint8_t* out = static_cast<uint8_t*>(info);
    ULONG used = 0, last = ULONG_MAX;
    auto put32 = [&](ULONG at, uint32_t v) { memcpy(out + at, &v, 4); };
    auto put64 = [&](ULONG at, uint64_t v) { memcpy(out + at, &v, 8); };
    while (o->next < o->items.size()) {
        const WIN32_FIND_DATAW& d = o->items[o->next];
        const ULONG nl = ULONG(wcslen(d.cFileName) * sizeof(wchar_t));
        const ULONG at = (used + 7) & ~ULONG(7);
        if (at + name_at + nl > len) {
            if (last == ULONG_MAX) return finish(kStBufferOverflow, 0);
            break;
        }
        memset(out + at, 0, name_at);
        const uint64_t size = uint64_t(d.nFileSizeHigh) << 32 | d.nFileSizeLow;
        const uint64_t when = uint64_t(d.ftLastWriteTime.dwHighDateTime) << 32 | d.ftLastWriteTime.dwLowDateTime;
        if (cls == 12) {
            put32(at + 8, nl);
        } else {
            put64(at + 8, uint64_t(d.ftCreationTime.dwHighDateTime) << 32 | d.ftCreationTime.dwLowDateTime);
            put64(at + 16, uint64_t(d.ftLastAccessTime.dwHighDateTime) << 32 | d.ftLastAccessTime.dwLowDateTime);
            put64(at + 24, when);
            put64(at + 32, when);
            put64(at + 40, size);
            put64(at + 48, (size + 4095) & ~uint64_t(4095));
            put32(at + 56, d.dwFileAttributes);
            put32(at + 60, nl);
            if (cls == 37 || cls == 38) {
                const spooky_zip::entry* e = g_zip.find(o->rel.empty() ? std::wstring(d.cFileName) : o->rel + L"\\" + d.cFileName);
                put64(at + (cls == 37 ? 96 : 72), uint64_t(kZipIdHigh) << 32 | (e ? e->index : 0));
            }
        }
        memcpy(out + at + name_at, d.cFileName, nl);
        if (last != ULONG_MAX) put32(last, at - last);
        last = at;
        used = at + ULONG(name_at) + nl;
        ++o->next;
        if (single) break;
    }
    return finish(kStSuccess, used);
}

// the handle calls of the zip's files, in a module that imports them (UnityPlayer.dll, Mono)
// shlwapi's: how Unity 2019's player looks for main_Data beside the program
BOOL WINAPI h_PathFileExistsW(LPCWSTR p) { return p && h_GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES; }

void patch_zip(HMODULE m) {
    if (!g_zip_on) return;
    patch_import(m, "PathFileExistsW", reinterpret_cast<void*>(&h_PathFileExistsW));
    patch_import(m, "CreateFileA", reinterpret_cast<void*>(&h_CreateFileA));
    patch_import(m, "GetFileAttributesA", reinterpret_cast<void*>(&h_GetFileAttributesA));
    patch_import(m, "FindNextFileW", reinterpret_cast<void*>(&h_FindNextFileW));
    patch_import(m, "FindClose", reinterpret_cast<void*>(&h_FindClose));
    patch_import(m, "ReadFile", reinterpret_cast<void*>(&h_ReadFile));
    patch_import(m, "WriteFile", reinterpret_cast<void*>(&h_WriteFile));
    patch_import(m, "GetOverlappedResult", reinterpret_cast<void*>(&h_GetOverlappedResult));
    patch_import(m, "CloseHandle", reinterpret_cast<void*>(&h_CloseHandle));
    patch_import(m, "SetFilePointer", reinterpret_cast<void*>(&h_SetFilePointer));
    patch_import(m, "SetFilePointerEx", reinterpret_cast<void*>(&h_SetFilePointerEx));
    patch_import(m, "GetFileSize", reinterpret_cast<void*>(&h_GetFileSize));
    patch_import(m, "GetFileSizeEx", reinterpret_cast<void*>(&h_GetFileSizeEx));
    patch_import(m, "GetFileType", reinterpret_cast<void*>(&h_GetFileType));
    patch_import(m, "GetFileInformationByHandle", reinterpret_cast<void*>(&h_GetFileInformationByHandle));
    patch_import(m, "GetFileInformationByHandleEx", reinterpret_cast<void*>(&h_GetFileInformationByHandleEx));
    patch_import(m, "GetFileTime", reinterpret_cast<void*>(&h_GetFileTime));
    patch_import(m, "SetFileTime", reinterpret_cast<void*>(&h_SetFileTime));
    patch_import(m, "SetEndOfFile", reinterpret_cast<void*>(&h_SetEndOfFile));
    patch_import(m, "FlushFileBuffers", reinterpret_cast<void*>(&h_FlushFileBuffers));
    patch_import(m, "LockFile", reinterpret_cast<void*>(&h_LockFile));
    patch_import(m, "UnlockFile", reinterpret_cast<void*>(&h_UnlockFile));
    patch_import(m, "LockFileEx", reinterpret_cast<void*>(&h_LockFileEx));
    patch_import(m, "UnlockFileEx", reinterpret_cast<void*>(&h_UnlockFileEx));
    patch_import(m, "CancelIo", reinterpret_cast<void*>(&h_CancelIo));
    patch_import(m, "CancelIoEx", reinterpret_cast<void*>(&h_CancelIoEx));
    patch_import(m, "DuplicateHandle", reinterpret_cast<void*>(&h_DuplicateHandle));
    patch_import(m, "CreateFileMappingW", reinterpret_cast<void*>(&h_CreateFileMappingW));
}

// ------------------------------------------------------------------------------------- Mono's OS name
using mono_jit_init_version_t = void* (*)(const char*, const char*);
using mono_jit_init_t = void* (*)(const char*);
using mono_add_internal_call_t = void (*)(const char*, const void*);
using mono_string_new_t = void* (*)(void*, const char*);
using mono_domain_get_t = void* (*)();

mono_jit_init_version_t real_mono_jit_init_version;
mono_jit_init_t real_mono_jit_init;
mono_string_new_t p_mono_string_new;
mono_domain_get_t p_mono_domain_get;
LONG g_os_asked = 0;

void* fake_GetOSName() {
    if (InterlockedIncrement(&g_os_asked) == 1) logf("[os] GetOSName -> \"%s\"", g_os_name.c_str());
    return p_mono_string_new(p_mono_domain_get(), g_os_name.c_str());
}

void install_icalls() {
    if (g_os_name.empty()) {
        logf("[os] GetOSName left to Mono");
        return;
    }
    auto add = reinterpret_cast<mono_add_internal_call_t>(GetProcAddress(g_mono, "mono_add_internal_call"));
    p_mono_string_new = reinterpret_cast<mono_string_new_t>(GetProcAddress(g_mono, "mono_string_new"));
    p_mono_domain_get = reinterpret_cast<mono_domain_get_t>(GetProcAddress(g_mono, "mono_domain_get"));
    if (!add || !p_mono_string_new || !p_mono_domain_get) {
        logf("[os] ERROR: Mono lacks mono_add_internal_call/mono_string_new/mono_domain_get");
        return;
    }
    add("System.Runtime.InteropServices.RuntimeInformation::GetOSName", reinterpret_cast<const void*>(&fake_GetOSName));
    logf("[os] registered GetOSName = \"%s\"", g_os_name.c_str());
}

// ------------------------------------------------------------------------------ the frame rate while loading
// A game that loads its files one a frame (Evil Dead: a coroutine for its voices and one for its effects, each
// waiting for every WAV it loads) loads as fast as its frame rate goes, which it caps (30). With SPOOKY_HOST_LOADED the
// rate the game asks for is kept and the loading rate used until the line it logs once loaded; then the game's own.
// The game's logic runs on Unity's fixed time step (FixedUpdate), which does not follow the frame rate, so its time
// runs as before; only what it does once a frame runs more often while it loads. Both calls are Unity's internal
// calls, which UnityPlayer.dll registers with Mono by name: the host registers its own in their place and calls
// Unity's. Called on Unity's main thread only: the rate is set from the thread the game set it from.
using set_int_t = void (*)(int);
using internal_log_t = void (*)(int, int, void*, void*);
using mono_string_to_utf8_t = char* (*)(void*);
using mono_free_t = void (*)(void*);
mono_add_internal_call_t real_add_icall;
set_int_t real_set_target_fps;
internal_log_t real_internal_log;
mono_string_to_utf8_t p_mono_string_to_utf8;
mono_free_t p_mono_free;
bool g_load_fast = false;               // the loading rate is used: the game has a line that ends its loading
std::atomic<bool> g_loading{false};     // and it has not loaded yet
constexpr int k_load_fps = 240;
int g_load_fps = k_load_fps;
std::string g_load_end;                 // SPOOKY_HOST_LOADED
std::atomic<int> g_wanted_fps{-2};      // the rate the game asked for; -2: none yet
std::atomic<DWORD> g_main_thread{0};    // the thread that asked: Unity's main one
constexpr double k_load_max_s = 300;
bool g_fps_log = false;

double host_s() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return double(t.QuadPart - g_t0.QuadPart) / double(g_freq.QuadPart);
}

// the rate while loading for the one the game asks for: the loading rate, unless the game's is as fast already
int loading_rate(int want) {
    if (want <= 0) return want;   // as many as it can (-1), or Unity's own (0)
    return g_load_fps < 0 ? -1 : std::max(want, g_load_fps);
}

// the game's own rate from now; on Unity's main thread
void load_done(const char* why) {
    if (!g_loading.exchange(false)) return;
    const int want = g_wanted_fps;
    if (real_set_target_fps && want != -2) real_set_target_fps(want);
    logf("[fps] loaded (%s) at %.1f s: the game's own %d frames a second from now", why, host_s(), want);
}

void h_set_target_fps(int fps) {
    g_wanted_fps = fps;
    DWORD none = 0;
    g_main_thread.compare_exchange_strong(none, GetCurrentThreadId());
    if (g_loading && GetCurrentThreadId() == g_main_thread) {
        if (host_s() > k_load_max_s) load_done("time");
        else {
            logf("[fps] the game asks for %d frames a second: %d while it loads", fps, loading_rate(fps));
            real_set_target_fps(loading_rate(fps));
            return;
        }
    }
    real_set_target_fps(fps);
}

void h_internal_log(int type, int options, void* msg, void* obj) {
    if (g_loading && GetCurrentThreadId() == g_main_thread) {
        if (host_s() > k_load_max_s) load_done("time");
        else if (msg && p_mono_string_to_utf8 && p_mono_free) {
            char* s = p_mono_string_to_utf8(msg);
            const bool end = s && strstr(s, g_load_end.c_str());
            if (s) p_mono_free(s);
            if (end) load_done("the game's log");
        }
    } else if (g_loading && !g_main_thread && host_s() > k_load_max_s) {
        g_loading = false;   // the game never set a rate: nothing to give back
    }
    real_internal_log(type, options, msg, obj);
}

void h_add_icall(const char* name, const void* fn) {
    if (name && fn && strcmp(name, "UnityEngine.Application::set_targetFrameRate") == 0) {
        real_set_target_fps = reinterpret_cast<set_int_t>(const_cast<void*>(fn));
        fn = reinterpret_cast<const void*>(&h_set_target_fps);
        logf("[fps] Application.targetFrameRate: %d frames a second (or the game's, when faster) until it logs \"%s\"",
             g_load_fps, g_load_end.c_str());
    } else if (name && fn && strcmp(name, "UnityEngine.DebugLogHandler::Internal_Log") == 0) {
        p_mono_string_to_utf8 = reinterpret_cast<mono_string_to_utf8_t>(GetProcAddress(g_mono, "mono_string_to_utf8"));
        p_mono_free = reinterpret_cast<mono_free_t>(GetProcAddress(g_mono, "mono_free"));
        real_internal_log = reinterpret_cast<internal_log_t>(const_cast<void*>(fn));
        fn = reinterpret_cast<const void*>(&h_internal_log);
    }
    real_add_icall(name, fn);
}

// Older Monos (Unity 2019's) answer RuntimeInformation.IsOSPlatform from Environment.OSVersion.Platform, not
// from GetOSName. OSVersion is made once, from the internal call Environment::get_Platform, and kept in the
// static field Environment.os, while the class library's own "is this Windows" asks get_Platform every time.
// So the host has Mono make that one object and sets its platform to Unix: the game sees the cabinet's answer
// and Mono keeps its Windows paths.
using mono_get_corlib_t = void* (*)();
using mono_class_from_name_t = void* (*)(void*, const char*, const char*);
using mono_class_get_method_from_name_t = void* (*)(void*, const char*, int);
using mono_runtime_invoke_t = void* (*)(void*, void*, void**, void**);
using mono_object_get_class_t = void* (*)(void*);
using mono_class_get_field_from_name_t = void* (*)(void*, const char*);
using mono_field_set_value_t = void (*)(void*, void*, void*);

void answer_os_version() {
    if (g_os_name != "linux") return;
    auto corlib = reinterpret_cast<mono_get_corlib_t>(GetProcAddress(g_mono, "mono_get_corlib"));
    auto class_from_name = reinterpret_cast<mono_class_from_name_t>(GetProcAddress(g_mono, "mono_class_from_name"));
    auto method_from_name = reinterpret_cast<mono_class_get_method_from_name_t>(GetProcAddress(g_mono, "mono_class_get_method_from_name"));
    auto invoke = reinterpret_cast<mono_runtime_invoke_t>(GetProcAddress(g_mono, "mono_runtime_invoke"));
    auto class_of = reinterpret_cast<mono_object_get_class_t>(GetProcAddress(g_mono, "mono_object_get_class"));
    auto field_from_name = reinterpret_cast<mono_class_get_field_from_name_t>(GetProcAddress(g_mono, "mono_class_get_field_from_name"));
    auto set_value = reinterpret_cast<mono_field_set_value_t>(GetProcAddress(g_mono, "mono_field_set_value"));
    if (!corlib || !class_from_name || !method_from_name || !invoke || !class_of || !field_from_name || !set_value) {
        logf("[os] ERROR: Mono lacks what answering Environment.OSVersion takes: left as Mono makes it");
        return;
    }
    // Only for a Mono whose RuntimeInformation has no GetOSName: a newer one is answered by the icall above.
    void* ri = class_from_name(corlib(), "System.Runtime.InteropServices", "RuntimeInformation");
    if (!ri || method_from_name(ri, "GetOSName", 0)) {
        logf("[os] Environment.OSVersion left as Mono makes it (%s)", ri ? "GetOSName answers" : "no RuntimeInformation in corlib");
        return;
    }
    void* env = class_from_name(corlib(), "System", "Environment");
    void* getter = env ? method_from_name(env, "get_OSVersion", 0) : nullptr;
    void* exc = nullptr;
    void* os = getter ? invoke(getter, nullptr, nullptr, &exc) : nullptr;
    void* platform = os && !exc ? field_from_name(class_of(os), "_platform") : nullptr;
    if (!platform) {
        logf("[os] Environment.OSVersion not answered (%s): left as Mono makes it", !getter ? "no getter" : exc ? "it threw" : "no _platform field");
        return;
    }
    int unix = 4;   // PlatformID.Unix
    set_value(os, platform, &unix);
    logf("[os] Environment.OSVersion -> Unix (Mono's own platform stays Windows)");
}

void* my_mono_jit_init_version(const char* name, const char* ver) {
    void* d = real_mono_jit_init_version(name, ver);
    logf("[mono] jit_init_version(%s, %s)", name ? name : "", ver ? ver : "");
    install_icalls();
    answer_os_version();
    return d;
}

void* my_mono_jit_init(const char* name) {
    void* d = real_mono_jit_init(name);
    logf("[mono] jit_init(%s)", name ? name : "");
    install_icalls();
    answer_os_version();
    return d;
}

void* zip_proc(HMODULE m, FARPROC f, LPCSTR name);

// ------------------------------------------------------------------------------------------ joysticks
// Unity's player finds them in four places: the HID devices, which it opens itself (from the setup API's list or raw
// input's, and one plugged in later from Windows' notice of it), raw input's reports, XInput and Windows.Gaming.Input.
// All answer that there is none. Keyboards and mice are left as they are: they come in as raw input and window messages.
bool g_joysticks = false;   // SPOOKY_HOST_JOYSTICKS: the game gets them all the same
using SetupDiEnumDeviceInterfaces_t = BOOL(WINAPI*)(void* list, void* info, const GUID* cls, DWORD index, void* out);
SetupDiEnumDeviceInterfaces_t real_SetupDiEnumDeviceInterfaces;
decltype(&RegisterDeviceNotificationW) real_RegisterDeviceNotificationW;
decltype(&RegisterRawInputDevices) real_RegisterRawInputDevices;
decltype(&GetRawInputDeviceList) real_GetRawInputDeviceList;

// GUID_DEVINTERFACE_HID
constexpr GUID HID_CLASS = { 0x4d1e55b2, 0xf16f, 0x11cf, { 0x88, 0xcb, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30 } };

// the list of HID devices: empty
BOOL WINAPI h_SetupDiEnumDeviceInterfaces(void* list, void* info, const GUID* cls, DWORD index, void* out) {
    if (!cls || *cls != HID_CLASS) return real_SetupDiEnumDeviceInterfaces(list, info, cls, index, out);
    if (g_trace) logf("[input] the list of HID devices: empty");
    SetLastError(ERROR_NO_MORE_ITEMS);
    return FALSE;
}

// the player asks to be told of new devices, and of those it looks at the HID ones alone: it is not told
HDEVNOTIFY WINAPI h_RegisterDeviceNotificationW(HANDLE to, LPVOID filter, DWORD flags) {
    const auto* const f = static_cast<const DEV_BROADCAST_HDR*>(filter);
    if (!f || f->dbch_devicetype != DBT_DEVTYP_DEVICEINTERFACE) return real_RegisterDeviceNotificationW(to, filter, flags);
    if (g_trace) logf("[input] new devices: not told");
    return nullptr;
}

// the game asks for the reports of a kind of device: a joystick, a gamepad, a multi-axis controller are left out
BOOL WINAPI h_RegisterRawInputDevices(PCRAWINPUTDEVICE d, UINT n, UINT size) {
    if (!d || size != sizeof(RAWINPUTDEVICE)) return real_RegisterRawInputDevices(d, n, size);
    std::vector<RAWINPUTDEVICE> keep;
    for (UINT i = 0; i < n; i++) {
        const bool stick = d[i].usUsagePage == 1 && (d[i].usUsage == 4 || d[i].usUsage == 5 || d[i].usUsage == 8);
        if (!stick) keep.push_back(d[i]);
        if (g_trace) logf("[input] raw input, page %u usage %u, flags %lx%s", d[i].usUsagePage, d[i].usUsage, d[i].dwFlags, stick ? ": left out" : "");
    }
    return keep.empty() ? TRUE : real_RegisterRawInputDevices(keep.data(), UINT(keep.size()), size);
}

// the list of devices: keyboards and mice alone. Asked for the count (no list), Windows' own: the list may be shorter
UINT WINAPI h_GetRawInputDeviceList(PRAWINPUTDEVICELIST list, PUINT n, UINT size) {
    const UINT got = real_GetRawInputDeviceList(list, n, size);
    if (!list || got == UINT(-1) || size != sizeof(RAWINPUTDEVICELIST)) return got;
    return UINT(std::remove_if(list, list + got, [](const RAWINPUTDEVICELIST& d) { return d.dwType == RIM_TYPEHID; }) - list);
}

DWORD WINAPI no_XInputGetState(DWORD, void*) { return ERROR_DEVICE_NOT_CONNECTED; }   // XInputSetState's too
DWORD WINAPI no_XInputGetCapabilities(DWORD, DWORD, void*) { return ERROR_DEVICE_NOT_CONNECTED; }

using RoGetActivationFactory_t = HRESULT(WINAPI*)(void* cls, REFIID iid, void** factory);
using WindowsGetStringRawBuffer_t = PCWSTR(WINAPI*)(void* s, UINT32* length);
RoGetActivationFactory_t real_RoGetActivationFactory;
HRESULT WINAPI h_RoGetActivationFactory(void* cls, REFIID iid, void** factory) {
    static const auto text = reinterpret_cast<WindowsGetStringRawBuffer_t>(GetProcAddress(GetModuleHandleW(L"combase.dll"), "WindowsGetStringRawBuffer"));
    const wchar_t* const name = text ? text(cls, nullptr) : nullptr;
    if (name && wcsncmp(name, L"Windows.Gaming.Input.", 21) == 0) {
        logf("[input] %s: answered that there is none", u8(name).c_str());
        if (factory) *factory = nullptr;
        return REGDB_E_CLASSNOTREG;   // as a Windows without it: Unity goes on with XInput
    }
    return real_RoGetActivationFactory(cls, iid, factory);
}

// a function Unity looks up by name (or number) that would find a joystick: ours, or null
FARPROC joystick_proc(HMODULE m, FARPROC f, LPCSTR name) {
    if (g_joysticks || !m || !f) return nullptr;
    const bool numbered = !HIWORD(reinterpret_cast<uintptr_t>(name));
    if (numbered ? LOWORD(reinterpret_cast<uintptr_t>(name)) == 100 : strncmp(name, "XInput", 6) == 0) {   // 100: XInputGetState with the guide button
        if (basename_lower(module_path(m).c_str()).compare(0, 6, L"xinput") != 0) return nullptr;
        if (numbered || strcmp(name, "XInputGetState") == 0 || strcmp(name, "XInputSetState") == 0) return reinterpret_cast<FARPROC>(&no_XInputGetState);
        return strcmp(name, "XInputGetCapabilities") == 0 ? reinterpret_cast<FARPROC>(&no_XInputGetCapabilities) : nullptr;
    }
    if (!numbered && strcmp(name, "RoGetActivationFactory") == 0) {
        real_RoGetActivationFactory = reinterpret_cast<RoGetActivationFactory_t>(f);
        return reinterpret_cast<FARPROC>(&h_RoGetActivationFactory);
    }
    return nullptr;
}

void hook_joysticks(HMODULE m) {
    if (g_joysticks) {
        logf("[input] this computer's joysticks are left to the game");
        return;
    }
    HMODULE user = GetModuleHandleW(L"user32.dll");
    real_RegisterRawInputDevices = reinterpret_cast<decltype(real_RegisterRawInputDevices)>(GetProcAddress(user, "RegisterRawInputDevices"));
    real_GetRawInputDeviceList = reinterpret_cast<decltype(real_GetRawInputDeviceList)>(GetProcAddress(user, "GetRawInputDeviceList"));
    real_RegisterDeviceNotificationW = reinterpret_cast<decltype(real_RegisterDeviceNotificationW)>(GetProcAddress(user, "RegisterDeviceNotificationW"));
    HMODULE setup = GetModuleHandleW(L"setupapi.dll");
    real_SetupDiEnumDeviceInterfaces = setup ? reinterpret_cast<SetupDiEnumDeviceInterfaces_t>(GetProcAddress(setup, "SetupDiEnumDeviceInterfaces")) : nullptr;
    const bool a = real_SetupDiEnumDeviceInterfaces && patch_import(m, "SetupDiEnumDeviceInterfaces", reinterpret_cast<void*>(&h_SetupDiEnumDeviceInterfaces));
    const bool b = patch_import(m, "RegisterDeviceNotificationW", reinterpret_cast<void*>(&h_RegisterDeviceNotificationW));
    const bool c = patch_import(m, "RegisterRawInputDevices", reinterpret_cast<void*>(&h_RegisterRawInputDevices));
    const bool d = patch_import(m, "GetRawInputDeviceList", reinterpret_cast<void*>(&h_GetRawInputDeviceList));
    if (!a || !b || !c || !d) logf("[input] UnityPlayer.dll does not look for joysticks as expected (%d %d %d %d): the game may see this computer's", a, b, c, d);
}

// ------------------------------------------------------------------------------- GetProcAddress hooks
// Unity resolves Mono's API by name: wrap the two init entry points.
FARPROC WINAPI unity_GetProcAddress(HMODULE m, LPCSTR name) {
    FARPROC f = GetProcAddress(m, name);
    if (void* z = zip_proc(m, f, name)) return reinterpret_cast<FARPROC>(z);
    if (FARPROC j = joystick_proc(m, f, name)) return j;
    if (m && m == g_mono && f && HIWORD(reinterpret_cast<uintptr_t>(name))) {
        if (strcmp(name, "mono_jit_init_version") == 0) {
            real_mono_jit_init_version = reinterpret_cast<mono_jit_init_version_t>(f);
            return reinterpret_cast<FARPROC>(&my_mono_jit_init_version);
        }
        if (strcmp(name, "mono_jit_init") == 0) {
            real_mono_jit_init = reinterpret_cast<mono_jit_init_t>(f);
            return reinterpret_cast<FARPROC>(&my_mono_jit_init);
        }
        if (g_load_fast && strcmp(name, "mono_add_internal_call") == 0) {
            real_add_icall = reinterpret_cast<mono_add_internal_call_t>(f);
            return reinterpret_cast<FARPROC>(&h_add_icall);
        }
    }
    return f;
}

struct Repl { const char* name; void* fn; };
// The class library's own file I/O is P/Invoke into kernel32 (and ntdll): the same path answers as the imports.
const Repl kPinvokePaths[] = {
    {"GetFileAttributesW", reinterpret_cast<void*>(&h_GetFileAttributesW)},
    {"GetFileAttributesExW", reinterpret_cast<void*>(&h_GetFileAttributesExW)},
    {"FindFirstFileW", reinterpret_cast<void*>(&h_FindFirstFileW)},
    {"FindFirstFileExW", reinterpret_cast<void*>(&h_FindFirstFileExW)},
    {"CreateDirectoryW", reinterpret_cast<void*>(&h_CreateDirectoryW)},
    {"CreateDirectoryExW", reinterpret_cast<void*>(&h_CreateDirectoryExW)},
    {"RemoveDirectoryW", reinterpret_cast<void*>(&h_RemoveDirectoryW)},
    {"DeleteFileW", reinterpret_cast<void*>(&h_DeleteFileW)},
    {"SetFileAttributesW", reinterpret_cast<void*>(&h_SetFileAttributesW)},
    {"MoveFileW", reinterpret_cast<void*>(&h_MoveFileW)},
    {"MoveFileExW", reinterpret_cast<void*>(&h_MoveFileExW)},
    {"CopyFileW", reinterpret_cast<void*>(&h_CopyFileW)},
    {"CopyFileExW", reinterpret_cast<void*>(&h_CopyFileExW)},
    {"ReplaceFileW", reinterpret_cast<void*>(&h_ReplaceFileW)},
    {"GetDiskFreeSpaceExW", reinterpret_cast<void*>(&h_GetDiskFreeSpaceExW)},
};
const Repl kPinvoke[] = {
    {"CreateFileA", reinterpret_cast<void*>(&pi_CreateFileA)},
    {"CreateFileW", reinterpret_cast<void*>(&pi_CreateFileW)},
    {"ReadFile", reinterpret_cast<void*>(&pi_ReadFile)},
    {"WriteFile", reinterpret_cast<void*>(&pi_WriteFile)},
    {"GetOverlappedResult", reinterpret_cast<void*>(&pi_GetOverlappedResult)},
    {"CloseHandle", reinterpret_cast<void*>(&pi_CloseHandle)},
    {"SetupComm", reinterpret_cast<void*>(&pi_SetupComm)},
    {"PurgeComm", reinterpret_cast<void*>(&pi_PurgeComm)},
    {"SetCommTimeouts", reinterpret_cast<void*>(&pi_SetCommTimeouts)},
    {"GetCommState", reinterpret_cast<void*>(&pi_GetCommState)},
    {"SetCommState", reinterpret_cast<void*>(&pi_SetCommState)},
    {"ClearCommError", reinterpret_cast<void*>(&pi_ClearCommError)},
    {"GetCommModemStatus", reinterpret_cast<void*>(&pi_GetCommModemStatus)},
    {"EscapeCommFunction", reinterpret_cast<void*>(&pi_EscapeCommFunction)},
};
// With the set as one file, the handle calls answer for the zip's files too (then the serial port's, then Windows')
const Repl kPinvokeZip[] = {
    {"GetFileAttributesA", reinterpret_cast<void*>(&h_GetFileAttributesA)},
    {"ReadFile", reinterpret_cast<void*>(&h_ReadFile)},
    {"WriteFile", reinterpret_cast<void*>(&h_WriteFile)},
    {"GetOverlappedResult", reinterpret_cast<void*>(&h_GetOverlappedResult)},
    {"CloseHandle", reinterpret_cast<void*>(&h_CloseHandle)},
    {"FindNextFileW", reinterpret_cast<void*>(&h_FindNextFileW)},
    {"FindClose", reinterpret_cast<void*>(&h_FindClose)},
    {"SetFilePointer", reinterpret_cast<void*>(&h_SetFilePointer)},
    {"SetFilePointerEx", reinterpret_cast<void*>(&h_SetFilePointerEx)},
    {"GetFileSize", reinterpret_cast<void*>(&h_GetFileSize)},
    {"GetFileSizeEx", reinterpret_cast<void*>(&h_GetFileSizeEx)},
    {"GetFileType", reinterpret_cast<void*>(&h_GetFileType)},
    {"GetFileInformationByHandle", reinterpret_cast<void*>(&h_GetFileInformationByHandle)},
    {"GetFileInformationByHandleEx", reinterpret_cast<void*>(&h_GetFileInformationByHandleEx)},
    {"GetFileTime", reinterpret_cast<void*>(&h_GetFileTime)},
    {"SetFileTime", reinterpret_cast<void*>(&h_SetFileTime)},
    {"SetEndOfFile", reinterpret_cast<void*>(&h_SetEndOfFile)},
    {"FlushFileBuffers", reinterpret_cast<void*>(&h_FlushFileBuffers)},
    {"LockFile", reinterpret_cast<void*>(&h_LockFile)},
    {"UnlockFile", reinterpret_cast<void*>(&h_UnlockFile)},
    {"LockFileEx", reinterpret_cast<void*>(&h_LockFileEx)},
    {"UnlockFileEx", reinterpret_cast<void*>(&h_UnlockFileEx)},
    {"CancelIo", reinterpret_cast<void*>(&h_CancelIo)},
    {"CancelIoEx", reinterpret_cast<void*>(&h_CancelIoEx)},
    {"DuplicateHandle", reinterpret_cast<void*>(&h_DuplicateHandle)},
    {"CreateFileMappingW", reinterpret_cast<void*>(&h_CreateFileMappingW)},
};

// With the set as one file, a file call looked up by name is ours, as the imports are. The C library inside Unity's
// and Mono's DLLs looks some of its own up so, in kernelbase (Unity 2019's Mono: GetFileInformationByHandleEx, for the
// size of mscorlib.dll). Null: not one of them
void* zip_proc(HMODULE m, FARPROC f, LPCSTR name) {
    static const HMODULE kernelbase = GetModuleHandleW(L"kernelbase.dll");
    if (!g_zip_on || !f || !m || !HIWORD(reinterpret_cast<uintptr_t>(name)) || (m != g_kernel32 && m != kernelbase)) return nullptr;
    for (auto& r : kPinvokeZip)
        if (strcmp(name, r.name) == 0) return r.fn;
    for (auto& r : kPinvokePaths)
        if (strcmp(name, r.name) == 0) return r.fn;
    return nullptr;
}

// ------------------------------------------------------------------------- the board through Mono's Unix serial
// An older Mono (Unity 2019's) told the platform is Unix (answer_os_version) takes SerialPort's Unix branch: its
// stream calls MonoPosixHelper's serial functions, which Windows' MonoPosixHelper.dll does not have, and
// SerialPort's default name lists /dev. The host answers both: the functions here, on its own port (open_port: the
// same link, pacing and token as Mono's Windows stream gets), the descriptor being the port's handle; /dev as an
// empty folder (dev_search). Signatures as Mono's SerialPortStream declares them (bool = a 4-byte BOOL)
std::shared_ptr<Port> port_of_fd(int fd) { return port_of(reinterpret_cast<HANDLE>(static_cast<uintptr_t>(static_cast<uint32_t>(fd)))); }

int ux_fail(DWORD e) {
    SetLastError(e);
    return -1;
}

int ux_open_serial(const char* name) {
    HANDLE h = name ? open_port(name) : INVALID_HANDLE_VALUE;
    if (h == INVALID_HANDLE_VALUE) return ux_fail(ERROR_FILE_NOT_FOUND);
    return static_cast<int>(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(h)));
}

int ux_close_serial(int fd) {
    if (!port_of_fd(fd)) return ux_fail(ERROR_INVALID_HANDLE);
    pi_CloseHandle(reinterpret_cast<HANDLE>(static_cast<uintptr_t>(static_cast<uint32_t>(fd))));
    return 0;
}

// readable within timeout ms (-1: no limit): data there, or the far end closed (the read then says so)
BOOL ux_poll_serial(int fd, int* error, int timeout) {
    if (error) *error = 0;
    auto p = port_of_fd(fd);
    if (!p) {
        if (error) *error = -1;
        return FALSE;
    }
    if (pending_in(*p) > 0) return TRUE;
    fd_set rs;
    FD_ZERO(&rs);
    FD_SET(p->s, &rs);
    timeval tv{timeout / 1000, (timeout % 1000) * 1000};
    const int sel = select(0, &rs, nullptr, nullptr, timeout < 0 ? nullptr : &tv);
    if (sel < 0) {
        if (error) *error = -1;
        return FALSE;
    }
    return sel > 0;
}

int ux_read_serial(int fd, uint8_t* buffer, int offset, int count) {
    auto p = port_of_fd(fd);
    if (!p || !buffer || count < 0) return ux_fail(ERROR_INVALID_HANDLE);
    if (count == 0) return 0;
    fd_set rs;
    FD_ZERO(&rs);
    FD_SET(p->s, &rs);
    timeval zero{0, 0};
    if (select(0, &rs, nullptr, nullptr, &zero) <= 0) return ux_fail(ERROR_NO_DATA);   // EAGAIN: nothing there
    const int k = recv(p->s, reinterpret_cast<char*>(buffer + offset), count, 0);
    if (k < 0) {
        logf("[serial] %s: board link closed (read)", p->dev.c_str());
        return ux_fail(ERROR_DEVICE_NOT_CONNECTED);
    }
    return k;   // 0: the link closed
}

int ux_write_serial(int fd, const uint8_t* buffer, int offset, int count, int /*timeout*/) {
    if (!port_of_fd(fd) || !buffer || count < 0) return ux_fail(ERROR_INVALID_HANDLE);
    DWORD put = 0;
    if (!pi_WriteFile(reinterpret_cast<HANDLE>(static_cast<uintptr_t>(static_cast<uint32_t>(fd))), buffer + offset, DWORD(count), &put, nullptr))
        return ux_fail(GetLastError());
    return int(put);
}

BOOL ux_set_attributes(int fd, int /*baud*/, int /*parity*/, int /*bits*/, int /*stop*/, int /*handshake*/) {
    return port_of_fd(fd) ? TRUE : FALSE;   // the link's own pacing stands for the line's speed
}

int ux_get_bytes_in_buffer(int fd, int input) {
    auto p = port_of_fd(fd);
    if (!p) return ux_fail(ERROR_INVALID_HANDLE);
    if (input) return int(pending_in(*p));
    std::lock_guard<std::mutex> lk(p->wmu);
    return int(pacing_backlog(*p));
}

int ux_discard_buffer(int fd, BOOL input) {
    HANDLE h = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(static_cast<uint32_t>(fd)));
    if (!port_of_fd(fd)) return ux_fail(ERROR_INVALID_HANDLE);
    pi_PurgeComm(h, input ? PURGE_RXCLEAR : PURGE_TXCLEAR);
    return 0;
}

int ux_get_signals(int fd, int* error) {   // the board is there: carrier, clear to send, data set ready
    if (error) *error = port_of_fd(fd) ? 0 : -1;
    return 1 | 2 | 4;
}

int ux_set_signal(int fd, int /*signal*/, BOOL /*value*/) { return port_of_fd(fd) ? 1 : ux_fail(ERROR_INVALID_HANDLE); }
int ux_breakprop(int fd) { return port_of_fd(fd) ? 0 : ux_fail(ERROR_INVALID_HANDLE); }
BOOL ux_is_baud_rate_legal(int baud) { return baud > 0; }

const Repl kPosixSerial[] = {
    {"open_serial", reinterpret_cast<void*>(&ux_open_serial)},
    {"close_serial", reinterpret_cast<void*>(&ux_close_serial)},
    {"poll_serial", reinterpret_cast<void*>(&ux_poll_serial)},
    {"read_serial", reinterpret_cast<void*>(&ux_read_serial)},
    {"write_serial", reinterpret_cast<void*>(&ux_write_serial)},
    {"set_attributes", reinterpret_cast<void*>(&ux_set_attributes)},
    {"get_bytes_in_buffer", reinterpret_cast<void*>(&ux_get_bytes_in_buffer)},
    {"discard_buffer", reinterpret_cast<void*>(&ux_discard_buffer)},
    {"get_signals", reinterpret_cast<void*>(&ux_get_signals)},
    {"set_signal", reinterpret_cast<void*>(&ux_set_signal)},
    {"breakprop", reinterpret_cast<void*>(&ux_breakprop)},
    {"is_baud_rate_legal", reinterpret_cast<void*>(&ux_is_baud_rate_legal)},
};

// ------------------------------------------------------------------------------ the game's own libc calls
// A game whose code calls the Linux C library itself (DllImport "libc": Beetlejuice saves its settings with open,
// fsync, close and rename) finds it in the host: the host's own module answers as libc (unity_LoadLibraryW), and
// these names in it (mono_GetProcAddress); the paths are the cabinet's, as the file calls take them. A descriptor is
// the host's own, nothing is read or written through it; rename replaces what is there, as on Linux. A name not here
// is not in it: that call fails as it did without this
std::mutex g_libc_mu;
std::set<int> g_libc_fds;
int g_libc_next = 3;

bool is_libc(LPCWSTR n) {
    if (!n) return false;
    const std::wstring b = basename_lower(n);
    return b == L"libc" || b == L"libc.dll" || b == L"libc.so" || b == L"libc.so.6";
}

std::wstring libc_path(const char* p) {
    std::wstring w;
    const int n = p ? MultiByteToWideChar(CP_UTF8, 0, p, -1, nullptr, 0) : 0;
    if (n > 1) {
        w.resize(size_t(n) - 1);
        MultiByteToWideChar(CP_UTF8, 0, p, -1, &w[0], n);
    }
    return w;
}

int libc_fail(int e) {
    _set_errno(e);
    SetLastError(e == ENOENT ? ERROR_FILE_NOT_FOUND : e == EBADF ? ERROR_INVALID_HANDLE : ERROR_ACCESS_DENIED);
    return -1;
}

int libc_open(const char* path, int flags, int /*mode*/) {
    const std::wstring p = libc_path(path);
    if (p.empty()) return libc_fail(ENOENT);
    if (h_GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (!(flags & 0100)) return libc_fail(ENOENT);   // O_CREAT: made, empty
        HANDLE h = h_CreateFileW(p.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return libc_fail(EACCES);
        h_CloseHandle(h);
    }
    std::lock_guard<std::mutex> lk(g_libc_mu);
    const int fd = g_libc_next++;
    g_libc_fds.insert(fd);
    return fd;
}

int libc_fsync(int fd) {
    std::lock_guard<std::mutex> lk(g_libc_mu);
    return g_libc_fds.count(fd) ? 0 : libc_fail(EBADF);
}

int libc_close(int fd) {
    std::lock_guard<std::mutex> lk(g_libc_mu);
    return g_libc_fds.erase(fd) ? 0 : libc_fail(EBADF);
}

int libc_rename(const char* from, const char* to) {
    const std::wstring a = libc_path(from), b = libc_path(to);
    if (a.empty() || b.empty()) return libc_fail(ENOENT);
    if (h_MoveFileExW(a.c_str(), b.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) return 0;
    const DWORD e = GetLastError();
    return libc_fail(e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? ENOENT : EACCES);
}

char* libc_strerror(int e) { return strerror(e); }   // Mono's Unix serial stream words its errors with it

const Repl kLibc[] = {
    {"strerror", reinterpret_cast<void*>(&libc_strerror)},
    {"open", reinterpret_cast<void*>(&libc_open)},
    {"fsync", reinterpret_cast<void*>(&libc_fsync)},
    {"close", reinterpret_cast<void*>(&libc_close)},
    {"rename", reinterpret_cast<void*>(&libc_rename)},
};

// Mono resolves P/Invoke targets by name: for kernel32's comm set, hand out the port-aware versions.
FARPROC WINAPI mono_GetProcAddress(HMODULE m, LPCSTR name) {
    if (m && m == GetModuleHandleW(nullptr) && HIWORD(reinterpret_cast<uintptr_t>(name)))   // the game's libc
        for (auto& r : kLibc)
            if (strcmp(name, r.name) == 0) {
                logf("[libc] %s", name);
                return reinterpret_cast<FARPROC>(r.fn);
            }
    if (m && m == GetModuleHandleW(L"MonoPosixHelper.dll") && HIWORD(reinterpret_cast<uintptr_t>(name)))   // Mono's Unix serial
        for (auto& r : kPosixSerial)
            if (strcmp(name, r.name) == 0) {
                logf("[serial] Mono's Unix serial: %s", name);
                return reinterpret_cast<FARPROC>(r.fn);
            }
    FARPROC f = GetProcAddress(m, name);
    if (!f || !HIWORD(reinterpret_cast<uintptr_t>(name))) return f;
    if (g_trace && m != g_mono) {
        std::lock_guard<std::mutex> lk(g_seen_mu);
        std::wstring key = L"pinvoke:" + basename_lower(module_path(m).c_str()) + L"!";
        for (const char* c = name; *c; ++c) key += (wchar_t)*c;
        if (g_seen.insert(key).second) logf("[pinvoke] %s", u8(key.c_str() + 8).c_str());
    }
    if (void* z = zip_proc(m, f, name)) return reinterpret_cast<FARPROC>(z);
    if (m == g_kernel32) {
        for (auto& r : kPinvoke)
            if (strcmp(name, r.name) == 0) return reinterpret_cast<FARPROC>(r.fn);
        for (auto& r : kPinvokePaths)
            if (strcmp(name, r.name) == 0) return reinterpret_cast<FARPROC>(r.fn);
    }
    if (m == GetModuleHandleW(L"ntdll.dll") && strcmp(name, "NtCreateFile") == 0) {
        real_NtCreateFile = reinterpret_cast<NtCreateFile_t>(f);
        return reinterpret_cast<FARPROC>(&h_NtCreateFile);
    }
    if (g_zip_on && m == GetModuleHandleW(L"ntdll.dll") && strcmp(name, "NtQueryDirectoryFile") == 0) {
        real_NtQueryDirectoryFile = reinterpret_cast<NtQueryDirectoryFile_t>(f);
        return reinterpret_cast<FARPROC>(&h_NtQueryDirectoryFile);
    }
    return f;
}

// ------------------------------------------------------------------------------------- the game's LCD
spooky_frames::Mapping g_frames;
spooky_grab::Grabber g_grab;
int g_grab_state = 0;   // 0 not tried, 1 grabbing, -1 cannot
uint64_t g_swaps = 0;
bool g_park = false;
HWND g_parked = nullptr;
decltype(&SwapBuffers) real_SwapBuffers;
decltype(&CreateWindowExW) real_CreateWindowExW;
decltype(&SetWindowPos) real_SetWindowPos;
decltype(&MoveWindow) real_MoveWindow;
decltype(&ShowWindow) real_ShowWindow;
decltype(&SetWindowLongPtrW) real_SetWindowLongPtrW;

using wglGetProcAddress_t = PROC(WINAPI *)(LPCSTR);

void *gl_proc(const char *name) {
    static HMODULE gl = GetModuleHandleW(L"opengl32.dll");
    static auto wgl = gl ? reinterpret_cast<wglGetProcAddress_t>(GetProcAddress(gl, "wglGetProcAddress")) : nullptr;
    // GL 1.1's functions are opengl32's own exports; wglGetProcAddress answers the rest (and, on some drivers,
    // 1, 2 or 3 instead of NULL for a name it lacks)
    void *p = wgl ? reinterpret_cast<void *>(wgl(name)) : nullptr;
    if (reinterpret_cast<uintptr_t>(p) <= 3 || p == reinterpret_cast<void *>(-1)) p = nullptr;
    if (!p && gl) p = reinterpret_cast<void *>(GetProcAddress(gl, name));
    return p;
}

// The screen's rate. A game may follow its screen: a picture at each refresh, or at every 2nd (Unity's
// QualitySettings.vSyncCount). It means the cabinet's screen, 60 Hz. Here its window is parked, and Windows would hold it
// to the user's screen: at 240 Hz Beetlejuice, which asks for every 2nd refresh, draws 120 pictures a second, not its
// 30. Unity hands the number to OpenGL (wglSwapIntervalEXT, which it finds by name): the host keeps it, asks OpenGL not
// to wait, and holds the swaps to the cabinet's screen itself. While a game with a loading rate loads, to that rate.
int g_screen_hz = 60;                // 0: the user's screen's own
std::atomic<int> g_every{0};         // a picture every this many refreshes; 0: the game does not follow the screen
using wglSwapInterval_t = BOOL(WINAPI *)(int);
wglGetProcAddress_t real_wglGetProcAddress;
wglSwapInterval_t real_wglSwapInterval;

BOOL WINAPI h_wglSwapInterval(int every) {
    const int n = every < 0 ? -every : every;   // below 0: the same, but a late picture is not held to the next refresh
    if (g_every.exchange(n) != n && n)
        logf("[fps] the game follows its screen, a picture every %d refresh%s: %d Hz, the cabinet's", n, n == 1 ? "" : "es", g_screen_hz);
    return real_wglSwapInterval(0);
}

PROC WINAPI h_wglGetProcAddress(LPCSTR name) {
    PROC f = real_wglGetProcAddress(name);
    if (f && name && HIWORD(reinterpret_cast<uintptr_t>(name)) && strcmp(name, "wglSwapIntervalEXT") == 0) {
        real_wglSwapInterval = reinterpret_cast<wglSwapInterval_t>(f);
        return reinterpret_cast<PROC>(&h_wglSwapInterval);
    }
    return f;
}

// after a swap (the game's render thread): waits for the refresh the picture is due at
void screen_wait() {
    const int every = g_every;
    static LONGLONG due = 0;
    const double hz = g_loading ? double(g_load_fps) : every ? double(g_screen_hz) / every : 0;
    if (!every || hz <= 0) { due = 0; return; }
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
    static HANDLE timer = [] {
        HANDLE h = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        return h ? h : CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);   // before Windows 10 1803
    }();
    static const LONGLONG second = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f.QuadPart; }();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const LONGLONG one = LONGLONG(double(second) / hz);
    if (!due || now.QuadPart > due + one) due = now.QuadPart;   // the first, or later than a whole picture: from here on
    else if (now.QuadPart < due && timer) {
        LARGE_INTEGER t;
        t.QuadPart = -std::max<LONGLONG>(1, (due - now.QuadPart) * 10000000 / second);
        if (SetWaitableTimer(timer, &t, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 1000);
    }
    due += one;
}

// SPOOKY_HOST_FPS_LOG: the frames shown and the set's files opened, each second
void fps_tick() {
    static double next = 0;
    static uint64_t frames = 0, opens = 0;
    ++frames;
    const double now = host_s();
    if (now < next) return;
    const uint64_t o = g_zip_opens.load();
    if (next > 0) logf("[fps] %llu frames, %llu files opened", (unsigned long long)frames, (unsigned long long)(o - opens));
    frames = 0;
    opens = o;
    next = now + 1.0;
}

BOOL WINAPI h_SwapBuffers(HDC dc) {
    if (g_fps_log) fps_tick();
    if (g_frames.header() && g_grab_state >= 0) {
        RECT r {};
        HWND w = WindowFromDC(dc);
        if (w && GetClientRect(w, &r) && r.right > 0 && r.bottom > 0) {
            if (g_grab_state == 0) {
                g_grab_state = g_grab.init(&gl_proc) ? 1 : -1;
                if (g_grab_state < 0) logf("[lcd] no frames: OpenGL has no %s", g_grab.missing());
            }
            if (g_grab_state > 0) {
                g_grab.grab(r.right, r.bottom, g_frames.header());
                if (++g_swaps == 1 || g_swaps == 300)
                    logf("[lcd] frame %llu: %ldx%ld, %u in the block, %u GL errors at the start", (unsigned long long)g_swaps,
                         r.right, r.bottom, g_frames.header()->frames.load(), g_grab.errors());
            }
        }
    }
    const BOOL ok = real_SwapBuffers(dc);
    if (g_frames.header()) screen_wait();
    return ok;
}

// the parked window's place: left of every monitor, at the top of the desktop
void park_xy(int outer_width, int& x, int& y) {
    x = GetSystemMetrics(SM_XVIRTUALSCREEN) - (outer_width > 0 && outer_width < 16384 ? outer_width : 4096) - 64;
    y = GetSystemMetrics(SM_YVIRTUALSCREEN);
}
constexpr DWORD kParkedEx = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;

HWND WINAPI h_CreateWindowExW(DWORD ex, LPCWSTR cls, LPCWSTR name, DWORD style, int x, int y, int w, int h, HWND parent,
                              HMENU menu, HINSTANCE inst, LPVOID param) {
    const bool unity = g_park && !g_parked && !parent && HIWORD(reinterpret_cast<uintptr_t>(cls))
                       && wcscmp(cls, L"UnityWndClass") == 0;
    if (unity) {
        ex = (ex | kParkedEx) & ~DWORD(WS_EX_APPWINDOW);
        park_xy(w == CW_USEDEFAULT ? 0 : w, x, y);
    }
    HWND r = real_CreateWindowExW(ex, cls, name, style, x, y, w, h, parent, menu, inst, param);
    if (unity && r) {
        g_parked = r;
        logf("[lcd] the game's window parked at %d,%d (%dx%d)", x, y, w, h);
    }
    return r;
}

BOOL WINAPI h_SetWindowPos(HWND hw, HWND after, int x, int y, int cx, int cy, UINT flags) {
    if (hw && hw == g_parked) {
        if (!(flags & SWP_NOMOVE)) {
            RECT r {};
            GetWindowRect(hw, &r);
            park_xy((flags & SWP_NOSIZE) ? int(r.right - r.left) : cx, x, y);
        }
        flags |= SWP_NOACTIVATE;
        if (after == HWND_TOP || after == HWND_TOPMOST) flags |= SWP_NOZORDER;
    }
    return real_SetWindowPos(hw, after, x, y, cx, cy, flags);
}

BOOL WINAPI h_MoveWindow(HWND hw, int x, int y, int w, int h, BOOL repaint) {
    if (hw && hw == g_parked) park_xy(w, x, y);
    return real_MoveWindow(hw, x, y, w, h, repaint);
}

BOOL WINAPI h_ShowWindow(HWND hw, int cmd) {
    if (hw && hw == g_parked && (cmd == SW_SHOW || cmd == SW_SHOWNORMAL || cmd == SW_SHOWDEFAULT || cmd == SW_RESTORE))
        cmd = SW_SHOWNOACTIVATE;
    return real_ShowWindow(hw, cmd);
}

LONG_PTR WINAPI h_SetWindowLongPtrW(HWND hw, int index, LONG_PTR v) {
    if (hw && hw == g_parked && index == GWL_EXSTYLE) v = (v | kParkedEx) & ~LONG_PTR(WS_EX_APPWINDOW);
    return real_SetWindowLongPtrW(hw, index, v);
}

void hook_lcd(HMODULE m) {
    if (!g_frames.header()) return;
    HMODULE gdi = GetModuleHandleW(L"gdi32.dll"), user = GetModuleHandleW(L"user32.dll");
    real_SwapBuffers = reinterpret_cast<decltype(real_SwapBuffers)>(GetProcAddress(gdi, "SwapBuffers"));
    if (real_SwapBuffers && !patch_import(m, "SwapBuffers", reinterpret_cast<void*>(&h_SwapBuffers)))
        logf("[lcd] UnityPlayer.dll does not import SwapBuffers: no frames");
    HMODULE gl = GetModuleHandleW(L"opengl32.dll");
    real_wglGetProcAddress = gl ? reinterpret_cast<wglGetProcAddress_t>(GetProcAddress(gl, "wglGetProcAddress")) : nullptr;
    if (g_screen_hz > 0 && real_SwapBuffers
        && !(real_wglGetProcAddress && patch_import(m, "wglGetProcAddress", reinterpret_cast<void*>(&h_wglGetProcAddress))))
        logf("[fps] UnityPlayer.dll does not import wglGetProcAddress: a game that follows its screen follows the user's");
    if (!g_park) return;
    real_CreateWindowExW = reinterpret_cast<decltype(real_CreateWindowExW)>(GetProcAddress(user, "CreateWindowExW"));
    real_SetWindowPos = reinterpret_cast<decltype(real_SetWindowPos)>(GetProcAddress(user, "SetWindowPos"));
    real_MoveWindow = reinterpret_cast<decltype(real_MoveWindow)>(GetProcAddress(user, "MoveWindow"));
    real_ShowWindow = reinterpret_cast<decltype(real_ShowWindow)>(GetProcAddress(user, "ShowWindow"));
    real_SetWindowLongPtrW = reinterpret_cast<decltype(real_SetWindowLongPtrW)>(GetProcAddress(user, "SetWindowLongPtrW"));
    patch_import(m, "CreateWindowExW", reinterpret_cast<void*>(&h_CreateWindowExW));
    patch_import(m, "SetWindowPos", reinterpret_cast<void*>(&h_SetWindowPos));
    patch_import(m, "MoveWindow", reinterpret_cast<void*>(&h_MoveWindow));
    patch_import(m, "ShowWindow", reinterpret_cast<void*>(&h_ShowWindow));
    patch_import(m, "SetWindowLongPtrW", reinterpret_cast<void*>(&h_SetWindowLongPtrW));
}

// ---------------------------------------------------------------------------------- module loading
HMODULE WINAPI unity_LoadLibraryW(LPCWSTR n);
HMODULE WINAPI unity_LoadLibraryExW(LPCWSTR n, HANDLE f, DWORD fl);

void hook_mono(HMODULE m) {
    g_mono = m;
    logf("[load] mono %s", u8(module_path(m).c_str()).c_str());
    patch_import(m, "GetProcAddress", reinterpret_cast<void*>(&mono_GetProcAddress));
    patch_import(m, "CreateProcessW", reinterpret_cast<void*>(&h_CreateProcessW));
    patch_import(m, "GetModuleFileNameW", reinterpret_cast<void*>(&h_GetModuleFileNameW));
    patch_import(m, "LoadLibraryW", reinterpret_cast<void*>(&unity_LoadLibraryW));
    patch_import(m, "LoadLibraryExW", reinterpret_cast<void*>(&unity_LoadLibraryExW));
    patch_paths(m);
    patch_zip(m);
    hook_connect(m);
}

void on_loaded(HMODULE m) {
    if (!m || g_mono) return;
    if (basename_lower(module_path(m).c_str()) == L"mono-2.0-bdwgc.dll") hook_mono(m);
}

// a library in the zip's tree: Windows loads only a file of its own, so the zip's is copied out (once) to where the
// game's writes go, at the same place below the top, and loaded there
LPCWSTR zip_loadable(LPCWSTR p, std::wstring& keep) {
    if (!g_zip_on || !p) return p;
    const zres r = zip_resolve(p);
    if (r.k == zk::none || r.k == zk::dir) return p;
    if (r.k == zk::file) {
        zip_parents(r.rel);
        if (!zip_copy_out(*r.e, r.real)) return p;
    }
    keep = r.real;
    return keep.c_str();
}

// A library named bare (Unity 2019 loads MonoPosixHelper.dll so, having found it beside the game): where the game's
// folder has the player's runtime, it is in the player's own (MonoBleedingEdge\EmbedRuntime\, beside VPMU)
std::wstring runtime_library(LPCWSTR n) {
    if (!n || !*n || wcschr(n, L'\\') || wcschr(n, L'/') || wcschr(n, L':') || g_player_dir.empty()) return std::wstring();
    std::wstring p = g_player_dir + L"\\MonoBleedingEdge\\EmbedRuntime\\" + n;
    if (real_GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) p += L".dll";
    return real_GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES ? std::wstring() : p;
}

HMODULE WINAPI unity_LoadLibraryW(LPCWSTR n) {
    if (is_libc(n)) {
        SetLastError(ERROR_SUCCESS);
        return GetModuleHandleW(nullptr);
    }
    std::wstring k, z;
    HMODULE m = real_LoadLibraryW(zip_loadable(mapped("LoadLibraryW", n, k), z));
    if (!m) {
        const std::wstring r = runtime_library(n);
        if (!r.empty() && (m = real_LoadLibraryExW(r.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH)) != nullptr)
            logf("[load] %s from the player's runtime", u8(n).c_str());
    }
    DWORD e = GetLastError();
    on_loaded(m);
    SetLastError(e);
    return m;
}

HMODULE WINAPI unity_LoadLibraryExW(LPCWSTR n, HANDLE f, DWORD fl) {
    if (is_libc(n)) {
        SetLastError(ERROR_SUCCESS);
        return GetModuleHandleW(nullptr);
    }
    std::wstring k, z;
    HMODULE m = real_LoadLibraryExW(zip_loadable(mapped("LoadLibraryExW", n, k), z), f, fl);
    if (!m) {
        const std::wstring r = runtime_library(n);
        if (!r.empty() && (m = real_LoadLibraryExW(r.c_str(), f, LOAD_WITH_ALTERED_SEARCH_PATH)) != nullptr)
            logf("[load] %s from the player's runtime", u8(n).c_str());
    }
    DWORD e = GetLastError();
    on_loaded(m);
    SetLastError(e);
    return m;
}

void hook_unity(HMODULE m) {
    patch_import(m, "GetModuleFileNameW", reinterpret_cast<void*>(&h_GetModuleFileNameW));
    patch_import(m, "LoadLibraryW", reinterpret_cast<void*>(&unity_LoadLibraryW));
    patch_import(m, "LoadLibraryExW", reinterpret_cast<void*>(&unity_LoadLibraryExW));
    patch_import(m, "GetProcAddress", reinterpret_cast<void*>(&unity_GetProcAddress));
    patch_import(m, "CreateProcessW", reinterpret_cast<void*>(&h_CreateProcessW));
    patch_paths(m);
    patch_zip(m);
}

// SPOOKY_HOST_ZIP: the set's zip, read where it lies; SPOOKY_HOST_ZIP_WRITES: where the game's writes into it go
// (the library gives a folder of the set's state). False with why: the host does not start
bool open_zip(std::wstring& why) {
    const std::wstring z = env(L"SPOOKY_HOST_ZIP");
    if (z.empty()) return true;
    auto full = [](const std::wstring& p) {
        wchar_t buf[MAX_PATH * 4];
        const DWORD n = GetFullPathNameW(p.c_str(), DWORD(_countof(buf)), buf, nullptr);
        std::wstring f = n && n < _countof(buf) ? std::wstring(buf, n) : p;
        if (f.compare(0, 4, L"\\\\?\\") == 0) f.erase(0, 4);
        for (auto& c : f) if (c == L'/') c = L'\\';
        while (f.size() > 3 && f.back() == L'\\') f.pop_back();
        return f;
    };
    g_zip_path = full(z);
    const std::wstring w = env(L"SPOOKY_HOST_ZIP_WRITES");
    if (w.empty()) {
        why = L"SPOOKY_HOST_ZIP_WRITES is not given: the game's writes would have nowhere to go";
        return false;
    }
    g_zip_writes = full(w);
    std::string error;
    if (!g_zip.open(g_zip_path, error)) {
        why = L"the set " + g_zip_path + L": " + std::wstring(error.begin(), error.end());
        return false;
    }
    if (!CreateDirectoryW(g_zip_writes.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        why = L"the folder for the game's writes " + g_zip_writes + L" cannot be made";
        return false;
    }
    zip_load_gone();
    g_zip_on = true;
    logf("[zip] the set %s: %zu files, %llu bytes, read where they lie; writes to %s (%zu removed)",
         u8(g_zip_path.c_str()).c_str(), g_zip.files(), (unsigned long long)g_zip.bytes(), u8(g_zip_writes.c_str()).c_str(),
         g_zip_gone.size());
    if (g_zip.packed())
        logf("[zip] %zu files in it are compressed and are not served: the ROM builder stores every file", g_zip.packed());
    return true;
}

int fail(const wchar_t* what) {
    logf("ERROR: %s (error %lu)", u8(what).c_str(), GetLastError());
    MessageBoxW(nullptr, what, L"spooky_host", MB_ICONERROR);
    return 1;
}

}  // namespace

// The inert shell: what the game's /bin/bash calls run as. Nothing is run; the output is the answer SPOOKY_HOST_SHELL
// has for a command with that text in it, else nothing. Exit 0
int inert_shell(const wchar_t* command) {
    const std::wstring answers = env(L"SPOOKY_HOST_SHELL");
    for (size_t at = 0; at < answers.size();) {
        size_t end = answers.find(L';', at);
        if (end == std::wstring::npos) end = answers.size();
        const std::wstring item = answers.substr(at, end - at);
        const size_t eq = item.find(L'=');
        if (eq != std::wstring::npos && eq > 0 && wcsstr(command, item.substr(0, eq).c_str())) {
            const std::string out = u8(item.c_str() + eq + 1);
            DWORD n;
            WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), out.data(), DWORD(out.size()), &n, nullptr);
            break;
        }
        at = end + 1;
    }
    return 0;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR cmdline, int show) {
    if (cmdline && wcsncmp(cmdline, L"--shell", 7) == 0) return inert_shell(cmdline + 7);

    QueryPerformanceFrequency(&g_freq);
    QueryPerformanceCounter(&g_t0);
    g_self = module_path(nullptr);

    std::wstring logp = env(L"SPOOKY_HOST_LOG");
    if (!logp.empty()) g_log = _wfopen(logp.c_str(), L"w");
    g_trace = env(L"SPOOKY_HOST_TRACE") == L"1";
    if (cmdline && wcsncmp(cmdline, L"--listen", 8) == 0) {   // not a game: what listens to the player for one
        WSADATA wsa;
        WSAStartup(MAKEWORD(2, 2), &wsa);
        return spooky_listen::run(&logf, g_trace);
    }
    g_fps_log = env(L"SPOOKY_HOST_FPS_LOG") == L"1";
    g_joysticks = env(L"SPOOKY_HOST_JOYSTICKS") == L"1";
    {
        const std::wstring lf = env(L"SPOOKY_HOST_LOAD_FPS");
        if (!lf.empty()) g_load_fps = _wtoi(lf.c_str());
        g_load_end = u8(env(L"SPOOKY_HOST_LOADED").c_str());
        g_load_fast = g_loading = !g_load_end.empty() && g_load_fps != 0;
        const std::wstring hz = env(L"SPOOKY_HOST_SCREEN_HZ");
        if (!hz.empty()) g_screen_hz = _wtoi(hz.c_str());
    }

    wchar_t cwd[MAX_PATH];
    GetCurrentDirectoryW(MAX_PATH, cwd);
    g_game_dir = env(L"SPOOKY_HOST_GAME");
    if (g_game_dir.empty()) g_game_dir = cwd;
    auto folder = [](std::wstring f) {
        for (auto& c : f) if (c == L'/') c = L'\\';
        while (!f.empty() && f.back() == L'\\') f.pop_back();
        return f;
    };
    g_game_dir = folder(g_game_dir);
    std::wstring name = env(L"SPOOKY_HOST_NAME");
    if (name.empty()) name = L"main";
    g_fake_exe = g_game_dir + L"\\" + name + L".exe";
    g_managed_dir = g_game_dir + L"\\" + name + L"_Data\\Managed\\";
    g_player_dir = folder(env(L"SPOOKY_HOST_PLAYER"));
    if (g_player_dir.empty()) g_player_dir = g_game_dir;
    g_code_dir = folder(env(L"SPOOKY_HOST_CODE"));
    {
        const std::wstring w = env(L"SPOOKY_HOST_CODE_WRITES");
        for (size_t at = 0; at < w.size();) {
            size_t end = w.find(L';', at);
            if (end == std::wstring::npos) end = w.size();
            if (end > at) g_code_writes.push_back(w.substr(at, end - at));
            at = end + 1;
        }
    }
    if (_wcsicmp(g_player_dir.c_str(), g_game_dir.c_str()) != 0) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((g_player_dir + L"\\Managed\\*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) g_managed_over.insert(lower(fd.cFileName));
            while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    // /game is two folders above the player (game\code\uptest), unless told otherwise.
    g_game_root = env(L"SPOOKY_HOST_GAME_ROOT");
    if (g_game_root.empty()) {
        std::wstring r = g_game_dir;
        for (int up = 0; up < 2; ++up) {
            size_t k = r.find_last_of(L"\\/");
            if (k != std::wstring::npos) r.resize(k);
        }
        g_game_root = r;
    }
    while (!g_game_root.empty() && (g_game_root.back() == L'\\' || g_game_root.back() == L'/')) g_game_root.pop_back();
    // "/game" on the cabinet = <start drive>:\game here (Mono and Unity add the current drive).
    if (cwd[0] && cwd[1] == L':') g_game_drive = (wchar_t)towupper(cwd[0]);
    if (g_code_dir.empty() && _wcsicmp(g_game_root.c_str(), (std::wstring(1, g_game_drive) + L":\\game").c_str()) == 0)
        g_game_drive = 0;   // /game already is <drive>:\game: nothing to map for that form
    std::wstring os = env(L"SPOOKY_HOST_OS");
    if (os == L"-") g_os_name.clear();
    else if (!os.empty()) g_os_name = u8(os.c_str());
    parse_links(env(L"SPOOKY_HOST_LINKS"));
    // the LCD's frames, when the library shares a block for them
    const std::wstring frames = env(L"SPOOKY_HOST_FRAMES");
    if (!frames.empty()) {
        if (g_frames.open(u8(frames.c_str()))) g_park = env(L"SPOOKY_HOST_WINDOW") != L"show";
        else logf("[lcd] the frame block %s does not open (error %lu): no frames", u8(frames.c_str()).c_str(), GetLastError());
    }

    logf("spooky_host: game %s, /game -> %s, os %s, cwd %s", u8(g_game_dir.c_str()).c_str(),
         u8(g_game_root.c_str()).c_str(), g_os_name.empty() ? "(Mono's)" : g_os_name.c_str(), u8(cwd).c_str());
    if (!g_code_dir.empty()) logf("/game/code -> %s", u8(g_code_dir.c_str()).c_str());
    if (_wcsicmp(g_player_dir.c_str(), g_game_dir.c_str()) != 0)
        logf("player %s (%zu files over main_Data\\Managed)", u8(g_player_dir.c_str()).c_str(), g_managed_over.size());
    for (auto& L : g_links)
        logf("link %s -> %s:%d @%.0f%s", L.dev.c_str(), L.host.c_str(), L.port, L.bps, L.token.empty() ? "" : " (with a token)");
    logf("unity args: %s", u8(cmdline).c_str());
    if (g_frames.header())
        logf("[lcd] frames into %s (%u bytes a slot); the window %s", u8(frames.c_str()).c_str(),
             g_frames.header()->slot_bytes, g_park ? "parked" : "shown");

    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    resolve_real();
    std::wstring why;
    if (!open_zip(why)) return fail(why.c_str());
    {
        std::wstring rel;
        if (zip_rel(g_player_dir.c_str(), rel))
            return fail(L"Unity's player is in the set's zip: Windows loads it only from a folder of its own");
    }

    SetDllDirectoryW(g_player_dir.c_str());
    std::wstring up = g_player_dir + L"\\UnityPlayer.dll";
    g_unity = LoadLibraryExW(up.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!g_unity) return fail((L"cannot load " + up).c_str());
    hook_unity(g_unity);
    if (HMODULE m = GetModuleHandleW(L"mono-2.0-bdwgc.dll")) hook_mono(m);
    hook_lcd(g_unity);
    hook_joysticks(g_unity);
    if (const std::wstring ring = env(L"SPOOKY_HOST_SOUND"); !ring.empty()) vpmu_sound_out::into_ring(g_unity, u8(ring.c_str()), &logf);

    using UnityMain_t = int (*)(HINSTANCE, HINSTANCE, LPWSTR, int);
    auto unity_main = reinterpret_cast<UnityMain_t>(GetProcAddress(g_unity, "UnityMain"));
    if (!unity_main) return fail(L"UnityPlayer.dll has no UnityMain");
    logf("UnityMain start");
    int rc = unity_main(inst, nullptr, cmdline, show);
    logf("UnityMain returned %d", rc);
    if (g_zip_on)
        logf("[zip] %llu opens, %llu bytes read, %llu files copied out, %llu mapped", (unsigned long long)g_zip_opens.load(),
             (unsigned long long)g_zip_bytes.load(), (unsigned long long)g_zip_copies.load(), (unsigned long long)g_zip_maps.load());
    if (g_frames.header()) logf("[lcd] %llu swaps, %u frames in the block", (unsigned long long)g_swaps, g_frames.header()->frames.load());
    if (g_log) fclose(g_log);
    return rc;
}
