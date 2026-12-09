// license:BSD-3-Clause

// VPMU app: where Visual Pinball X is, its settings, the VPMU copies it loads and the PinMAME folder the plugin uses,
// found the way the installers and the plugin find them (installer/windows/VPMU.iss, installer/unix/install.sh,
// src/vpx-plugin/PinMAMEPlugin.cpp)
#pragma once

#include "common.h"

#include <map>

// What VPMU's setup (Windows) or install.sh (Linux, macOS) recorded when it installed VPMU
struct SetupState
{
   fs::path file;                  // vpmu-setup.ini or installed.txt; empty if VPMU was not installed by them
   std::map<std::string, std::string> keys;
   fs::path hashes;                // the list of the files it installed, with their SHA-256
   fs::path kept;                  // its kept copy for repairs: VPMU-setup.exe, or the package folder with install.sh

   std::string get(const std::string& key) const;
   // Where it put a system script: the Windows setup names its folder, install.sh the file; empty if it names none
   fs::path script(const std::string& name) const;
};

// The folders the plugin hands the library when no table names its own
struct PinmameFolders
{
   fs::path vpm;                   // the PinMAME folder (roms, nvram, ... below it); empty if there is none
   std::string from;               // where it comes from, for the report
   std::string roms, nvram;        // Windows: Visual PinMAME's own folder settings over the vpm folder's (';' lists)

   fs::path first_roms() const;    // the roms folder new sets go to
   std::vector<fs::path> rom_folders() const;
   fs::path nvram_folder() const;
};

struct Script
{
   std::string name;               // spike2.vbs, cgc.vbs
   fs::path found;                 // the copy VPX finds first (empty: none)
   fs::path installed;             // the one the installer put in
};

struct Vpx
{
   fs::path app;                   // VPX's program folder (macOS: VPinballX.app); empty if not found
   fs::path app_root;              // where it reads its files (macOS: VPinballX.app/Contents/Resources)
   fs::path app_plugins;           // its own plugins folder
   fs::path exe;                   // Windows: the newest 64-bit VPinballX*.exe in it
   int version[3] {};              // major, minor, revision; 0.0.0 if not known
   std::string app_problem;        // why that folder is not a VPX VPMU runs in (32-bit, too old, ...)
   bool app_given = false;         // from the command line

   fs::path user;                  // VPX's user folder (%APPDATA%\VPinballX\<10.x>, ...)
   fs::path ini;                   // its VPinballX.ini; empty if VPX was never started
   bool user_given = false;

   std::vector<fs::path> plugins;  // the VPMU plugin folders, in the order VPX meets them (the first one is used)
   std::vector<fs::path> other_ids;// plugin folders with VPMU's id but no library for this system
   SetupState setup;

   std::string vpmu_enable;        // [Plugin.VPMU] Enable
   std::string vpmu_pinmame;       // [Plugin.VPMU] PinMAMEPath
   std::string vpx_pinmame;        // [Plugin.PinMAME] PinMAMEPath (VPX's own PinMAME plugin)
   PinmameFolders pinmame;

   std::vector<Script> scripts;

   fs::path plugin() const { return plugins.empty() ? fs::path() : plugins.front(); }
   std::string version_text() const;
   bool version_known() const { return version[0] > 0; }
};

struct Overrides
{
   fs::path user;                  // --vpx-user
   fs::path app;                   // --vpx-app
};

Vpx locate_vpx(const Overrides& o);

const char* library_key();         // plugin.cfg's key for this system: windows.x64, linux.x64, macos.arm64, ...
const char* library_file();        // vpmu64.dll, libvpmu.so, libvpmu.dylib
fs::path vpx_user_base();          // %APPDATA%\VPinballX, ~/.local/share/VPinballX, ~/Library/Application Support/VPinballX
bool is_vpmu_plugin(const fs::path& dir);
std::string plugin_version(const fs::path& dir);

// The setup's state file: UTF-8 key=value lines
std::map<std::string, std::string> read_keys(const fs::path& file);
