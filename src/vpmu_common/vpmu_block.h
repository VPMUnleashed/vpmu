// license:BSD-3-Clause

// VPMU, Windows: a block of memory the library shares with a game's program, by name.
//
// A program in a container (vpmu_container.h) has names of its own beside the session's. One that opens a block by name
// finds the session's as well; one that creates it by name, which is how Python's mmap opens one, looks only among its
// own and gets a new, empty block. So for a game in a container the block is made among the container's names, where both
// find it as Local\<name>.
#pragma once
#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <string>

namespace vpmu_container {

struct block_place {
	SECURITY_ATTRIBUTES access {};   // who may open it
	std::wstring folder;             // the container's names
};

// at: a block_place, or null for the session's names and Windows' own access list. The caller closes the handle
inline HANDLE make_block(void *at, const std::string &name, uint64_t size)
{
	auto *const place = static_cast<block_place *>(at);
	const std::wstring full = (place ? place->folder : std::wstring(L"Local")) + L"\\" + std::wstring(name.begin(), name.end());
	return CreateFileMappingW(INVALID_HANDLE_VALUE, place ? &place->access : nullptr, PAGE_READWRITE, DWORD(size >> 32), DWORD(size), full.c_str());
}

} // namespace vpmu_container

#endif
