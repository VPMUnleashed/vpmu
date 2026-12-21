// license:BSD-3-Clause

// VPMU app: what differs between Windows, Linux and macOS (platform_win.cpp, platform_posix.cpp, platform_mac.mm)
#pragma once

#include "common.h"

#include <atomic>
#include <functional>

namespace plat
{

enum class Os { Windows, Linux, MacOS };
#if defined(_WIN32)
constexpr Os os = Os::Windows;
#elif defined(__APPLE__)
constexpr Os os = Os::MacOS;
#else
constexpr Os os = Os::Linux;
#endif

const char* os_name();             // "Windows", "Linux", "macOS"
std::string os_description();      // name, version and CPU, for the report
std::string cpu();                 // "x64", "aarch64" (Linux), "arm64" (macOS)
fs::path exe_path();
fs::path home();                   // the user's home folder (Windows: %USERPROFILE%)
fs::path roaming();                // Windows: %APPDATA%; elsewhere empty
fs::path local_appdata();          // Windows: %LOCALAPPDATA%; elsewhere empty
std::string user_name();           // to keep it out of the report
std::string env(const char* name);
fs::path temp_dir();

// Windows registry (empty elsewhere): root 'U' (HKCU), 'M' (HKLM), 'C' (HKCR); view 0, 32 or 64
std::string reg_string(char root, const std::string& key, const std::string& value, int view = 0);
// Windows: the version resource of an exe (major, minor, build, revision); false if none
bool file_version(const fs::path& exe, int v[4]);

// Running Visual Pinball X processes (their exe, or their name when the path can not be read)
std::vector<std::string> running_vpx();
// Windows: the roots of the fixed drives (C:\, D:\, ...); elsewhere none
std::vector<fs::path> fixed_drives();
// Windows: a path on another computer (\\server\..., or a drive letter that stands for one), by its name alone:
// nothing is asked of the other computer. Elsewhere false
bool on_network(const fs::path& p);
// A running VPX's command line (its arguments; argv[0] the program) and the folder it started in (empty if not known)
struct Started
{
   std::vector<std::string> args;
   fs::path dir;
};
// The command lines of the running VPX programs that can be read (Windows: the user's own; Linux: /proc; macOS: none)
std::vector<Started> running_vpx_commands();

// A shortcut: the program it starts, its arguments, the folder it starts in, and its own name
struct Shortcut
{
   fs::path link;                  // the .lnk or .desktop file
   fs::path target;
   std::vector<std::string> args;  // its arguments, split as the program gets them
   fs::path dir;                   // its working folder; empty if it names none
   bool named_for_vpx = false;     // its name mentions pinball or VPX
};
// The shortcuts on the desktops and in the menus. Windows: the .lnk files on the desktops and in the Start menus
// (two folders down); Linux: the applications menus' and the desktop's .desktop entries (their Exec); macOS: none
std::vector<Shortcut> shortcuts();
// The same for some shortcut files (.lnk; .desktop), any name; the ones that can not be read are left out
std::vector<Shortcut> shortcuts_in(const std::vector<fs::path>& files);
// The programs that shortcuts start, for the shortcuts whose name mentions pinball or VPX
std::vector<fs::path> shortcut_targets();

// Starts a program (argv[0] its path). wait: returns when it ends, with its exit code; else it runs on its own.
// log: its output (stdout and stderr) goes to that file. hidden (Windows): no console window for it.
bool spawn(const std::vector<std::string>& argv, bool wait, int* exit_code, std::string& error,
   const fs::path& log = {}, bool hidden = false);

void* lib_open(const fs::path& file, std::string& error);
void* lib_sym(void* lib, const char* name);
void lib_close(void* lib);

// A download's progress, and its stop, shared with the thread that runs it
struct Transfer
{
   std::atomic<uint64_t> got { 0 }, total { 0 };   // total: 0 while not known
   std::atomic<bool> cancel { false };
};
// One HTTPS GET (the update check and the update's download, parts of a platform piece's installer for the ROM
// builder), redirects followed to HTTPS only; the body goes to `sink` as it arrives (false from it stops the
// transfer). Only the User-Agent and Accept headers go with it, and Range when one is asked for ("<first>-<last>",
// bytes; the server answers 206): no cookies, no credentials. timeout: seconds for all of it; 0: none, but it stops
// when nothing arrives for 30 s
bool http_fetch(const std::string& url, const std::string& user_agent, const std::string& accept,
   const std::function<bool(const char*, size_t)>& sink, int& status, std::string& error, Transfer* transfer = nullptr, int timeout = 0,
   const std::string& range = {});
bool http_available();             // Linux: libcurl was found; Windows and macOS: always

// The H.264 decoder the library uses for the games' video clips (Windows: Media Foundation's; Linux: FFmpeg's
// libavcodec). what: which one, or why there is none
bool h264_decoder(std::string& what);
// Linux: a shared library loads (libEGL.so.1, ...)
bool so_loads(const char* soname, std::string& error);

// macOS: a file carries the download mark (com.apple.quarantine), and taking it off
bool quarantined(const fs::path& p);
bool unquarantine(const fs::path& p, std::string& error);

// Command line use on Windows (a GUI program): print to the console it was started from
void attach_console();
// Windows: the mutex the setup waits on (AppMutex) while the app runs
void hold_app_mutex();
void release_app_mutex();

} // namespace plat
