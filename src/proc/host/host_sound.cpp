// license:BSD-3-Clause
//
// VPMU's P-ROC subsystem: a Python game's sound for PinMAME's (../proc_sound_out.h), from VPMU's library in the game's own
// process (ftd2xx.dll). A plain C call, for ctypes: proc_host.py makes it for the library the game plays with (pygame's
// SDL.dll through DirectSound, SDL2.dll through Windows' device list), after that is loaded and before it looks for a sound
// device. Windows.

#ifdef _WIN32

#include "../proc_sound_dsound.h"

#include <cstdarg>
#include <psapi.h>
#include <share.h>

namespace {

FILE *g_file;
std::mutex g_file_mu;

void file_log(const char *fmt, ...)
{
	if (!g_file) return;
	SYSTEMTIME t;
	GetLocalTime(&t);
	std::lock_guard<std::mutex> l(g_file_mu);
	fprintf(g_file, "%02u:%02u:%02u.%03u ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
	va_list a;
	va_start(a, fmt);
	vfprintf(g_file, fmt, a);
	va_end(a);
	fputc('\n', g_file);
	fflush(g_file);
}

} // namespace

// 1: what the loaded library of this name (each, when there are more) plays goes into VPMU's ring of this name; 0: on this computer's sound out, as
// before. log: a file for the notes, opened at the first call
extern "C" __declspec(dllexport) int vpmu_sound_into_ring(const char *ring, const wchar_t *module, int dsound, const wchar_t *log)
{
	if (!ring || !module) return 0;
	if (!g_file && log && *log) g_file = _wfsopen(log, L"w", _SH_DENYNO);
	HMODULE all[1024];
	DWORD size = 0;
	if (!K32EnumProcessModules(GetCurrentProcess(), all, sizeof all, &size)) size = 0;
	int found = 0, ok = 0;
	for (DWORD i = 0; i < std::min<DWORD>(size / sizeof(HMODULE), 1024); i++) {
		wchar_t name[MAX_PATH] = L"";
		if (!K32GetModuleBaseNameW(GetCurrentProcess(), all[i], name, MAX_PATH) || _wcsicmp(name, module) != 0) continue;
		found++;
		ok += (dsound ? vpmu_sound_out::dsound_into_ring(all[i], ring, &file_log) : vpmu_sound_out::into_ring(all[i], ring, &file_log)) ? 1 : 0;
	}
	if (!found) file_log("[sound] %ls is not loaded", module);
	return found && ok == found ? 1 : 0;
}

#endif
