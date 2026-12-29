// license:BSD-3-Clause

// Unity's player for Windows, for the sets of games made with Unity (Spooky Pinball's), out of Unity's own installer
// of the Windows editor of the Unity version the game was made with: UnitySetup64-<version>.exe, on Unity's
// download server. VPMU ships no part of Unity. The installer is an NSIS installer whose files are packed one by
// one, so only what is needed of it is read - its header, then the player's files - in byte ranges over HTTPS (when
// the user agrees), or from a copy of the installer the user has.
//
// What is taken: the Windows player that is not a development build and runs Mono (UnityPlayer.dll and the Mono
// runtime, MonoBleedingEdge/), and the Windows base class library's files of the names asked for (a game made for
// Linux ships Linux's in main_Data/Managed; the library serves Windows's over them, file by file).
#pragma once

#include "source.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace rombuild
{

// A file read at any place: a copy on this machine, or one on a server that answers range requests
class RangeSource
{
public:
   virtual ~RangeSource() = default;
   virtual int64_t length() const = 0;
   // n bytes at `at`; throws BuildError (EndOfStream past the end), Cancelled
   virtual std::vector<uint8_t> read(int64_t at, size_t n) = 0;
   virtual int64_t fetched() const { return 0; }   // bytes that came over the network
   virtual std::string where() const = 0;          // for the log
};

std::unique_ptr<RangeSource> open_local_range(const fs::path& path);
// Whose file it is, for the messages of a read that fails: "<maker>'s <what> could not be read from <server>"; "download
// it yourself from <maker> and give it to the ROM builder with <with>"
struct RangeServer
{
   std::string maker = "Unity", what = "installer", server = "Unity's server", with = "the game's package";
};
// The file at an HTTPS address; its length is not asked (-1). check() is called between requests and while one runs
// (it throws Cancelled to stop)
std::unique_ptr<RangeSource> open_https_range(const std::string& url, const std::string& user_agent, std::function<void()> check,
   const RangeServer& whose = {});

// Unity's installer of the Windows editor: its name and where Unity serves it
std::string unity_installer_name(const std::string& version);
std::string unity_installer_url(const std::string& version, const std::string& changeset);
bool unity_is_installer(const std::string& name);   // UnitySetup64-<version>.exe, by its name

// A file of the player, by its path below VPMU's unity/<version>/ (UnityPlayer.dll, MonoBleedingEdge/..., Managed/...)
struct PlayerFile
{
   std::string path;
   std::vector<uint8_t> data;
   bool program = false;   // one that is started: installed so that it can be (off Windows, its permission)
};

struct UnityPlayerRequest
{
   std::string version;                 // "2022.3.6f1": the installer must be that version's
   std::vector<std::string> managed;    // the game's main_Data/Managed files' names: Windows's of those names
   std::function<void(const std::string&)> log;
   std::function<void(const std::string&, double)> progress;
   std::function<void()> check;
};

// The player's files out of the installer. Throws BuildError when the installer is not the version's, or holds no
// such player
std::vector<PlayerFile> unity_player(RangeSource& installer, const UnityPlayerRequest& request);

} // namespace rombuild
