// license:BSD-3-Clause

// VPX's plugins that draw a controller's displays, when one of them is older than the frame formats VPX shows

#pragma once

#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace display_plugins {

#if defined(_WIN32)

// When a loaded library was built (seconds since 1970, UTC), as the linker wrote it into the file; 0 if it says none: a
// reproducible build has a hash in its place, and says so in its debug directory
inline unsigned int BuildTime(HMODULE module)
{
	const BYTE* const base = reinterpret_cast<const BYTE*>(module);
	const IMAGE_NT_HEADERS* const nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
	const IMAGE_DATA_DIRECTORY& debug = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
	const IMAGE_DEBUG_DIRECTORY* const entries = reinterpret_cast<const IMAGE_DEBUG_DIRECTORY*>(base + debug.VirtualAddress);
	for (DWORD i = 0; debug.VirtualAddress && i < debug.Size / sizeof(IMAGE_DEBUG_DIRECTORY); i++)
		if (entries[i].Type == 16) // IMAGE_DEBUG_TYPE_REPRO
			return 0;
	return nt->FileHeader.TimeDateStamp;
}

// The file name of a loaded plugin that draws displays and does not know SBGRA8888 frames; "" if there is none. VPX answers
// for the plugins of its package which formats it shows, but each is a file of its own, and one left from an older package
// takes such a frame for SRGB888 (Nixie: three pictures side by side in the ScoreView) or shows nothing. Their version
// numbers did not change with the format, so the build date tells. Without a date, or with one no such plugin can have (a
// hash), the plugin counts as knowing it. Called on VPX's message API thread, the one that loads and unloads plugins
inline std::string WithoutBGRA()
{
	constexpr unsigned int first_date = 1735689600u; // 2025-01-01: before it there were no such plugins
	constexpr unsigned int known_from = 1797942705u; // 2026-12-22 12:31:45 UTC: the format came to VPX's plugins
	for (const char* const plugin : { "nixie", "b2s", "pup", "dmdutil", "upscaledmd" })
		for (const char* const end : { "64.dll", ".dll" })
		{
			const std::string file = std::string("plugin-") + plugin + end;
			const HMODULE module = GetModuleHandleA(file.c_str());
			if (module == nullptr)
				continue;
			const unsigned int built = BuildTime(module);
			if (built >= first_date && built < known_from)
				return file;
		}
	return std::string();
}

#else

inline std::string WithoutBGRA() { return std::string(); } // no date in the file

#endif

} // namespace display_plugins
