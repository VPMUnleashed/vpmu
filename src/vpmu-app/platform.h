// license:BSD-3-Clause

// VPMU app: what differs between Windows, Linux and macOS (platform_win.cpp, platform_posix.cpp, platform_mac.mm)
#pragma once

#include "common.h"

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

// Starts a program (argv[0] its path). wait: returns when it ends, with its exit code; else it runs on its own.
// log: its output (stdout and stderr) goes to that file. hidden (Windows): no console window for it.
bool spawn(const std::vector<std::string>& argv, bool wait, int* exit_code, std::string& error,
   const fs::path& log = {}, bool hidden = false);

void* lib_open(const fs::path& file, std::string& error);
void* lib_sym(void* lib, const char* name);
void lib_close(void* lib);

// One HTTPS GET (the update check): only the User-Agent and Accept headers go with it
bool http_get(const std::string& url, const std::string& user_agent, std::string& body, int& status, std::string& error);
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
