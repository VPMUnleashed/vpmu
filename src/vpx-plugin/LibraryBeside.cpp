// license:GPLv3+

#include "common.h"

#include "LibraryBeside.h"
#include "plugins/PluginStrings.h"

#include <filesystem>
#include <format>

#if defined(_WIN32) && defined(VPMU_LIBRARY_DELAYED)

#include <windows.h>
#include <delayimp.h>

namespace PinMAME
{

static HMODULE library = nullptr;

static HMODULE Load()
{
   if (library == nullptr)
      if (const std::filesystem::path folder = GetPluginPath(); !folder.empty())
         library = ::LoadLibraryExW((folder / VPMU_LIBRARY_DELAYED).c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
   return library;
}

// The linker's helper asks here first, at the first call to a function of the library
static FARPROC WINAPI OnDelayLoad(unsigned notify, PDelayLoadInfo info)
{
   return notify == dliNotePreLoadLibrary && _stricmp(info->szDll, VPMU_LIBRARY_DELAYED) == 0 ? reinterpret_cast<FARPROC>(Load()) : nullptr;
}

bool LoadLibraryBeside(std::string& why)
{
   if (Load() != nullptr)
      return true;
   const DWORD error = ::GetLastError();
   why = std::format("{} does not load from {} (Windows error {})", VPMU_LIBRARY_DELAYED, PluginStrings::PathToUTF8(GetPluginPath()), error);
   return false;
}

void UnloadLibraryBeside()
{
   if (library == nullptr)
      return;
   // the helper forgets the functions it found and frees the library; if none was called, it has nothing to free
   if (!__FUnloadDelayLoadedDLL2(VPMU_LIBRARY_DELAYED))
      ::FreeLibrary(library);
   library = nullptr;
}

}

ExternC const PfnDliHook __pfnDliNotifyHook2 = PinMAME::OnDelayLoad;

#else

namespace PinMAME
{

bool LoadLibraryBeside(std::string&) { return true; }

void UnloadLibraryBeside() { }

}

#endif
