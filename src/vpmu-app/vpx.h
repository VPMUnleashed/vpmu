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

// A table of VPX's (a folder holding a .vpx). VPX 10.9's layout keeps a table's PinMAME files with it,
// <table folder>/pinmame/roms: VPMU's plugin then loads that table's sets from there and from nowhere else
struct TableFolder
{
   fs::path dir;                   // the folder holding the table's .vpx
   fs::path roms;                  // its pinmame/roms; empty if it has none
   std::vector<std::string> sets;  // the sets in roms: <set>.zip, <set>.7z or a <set> folder (lower case)
   std::string name() const { return u8(dir.filename()); }
   bool has(const std::string& set) const;
};

// The folder the user chose in the app for the sets Add a game makes (remembered for this user)
struct SetsFolder
{
   fs::path dir;                   // empty: none chosen, the sets go as the user's setup has them
   bool there = false;
   std::string loads;              // who loads sets from it, a sentence; empty: VPMU does not look there
};

struct Script
{
   std::string name;               // spike2.vbs, cgc.vbs
   fs::path found;                 // the copy VPX finds first (empty: none)
   fs::path installed;             // the one the installer put in
};

// A Visual Pinball X found on this computer
struct VpxInstall
{
   fs::path dir;                   // its program folder (macOS: VPinballX.app)
   fs::path exe;                   // Windows: its newest 64-bit VPinballX*.exe
   int version[4] {};              // major, minor, build, revision; 0 if not known
   std::string problem;            // why VPMU can not run in it (32-bit, too old, no VPX); empty if it can
   int recency = 1 << 30;          // -1: it is running; 0, 1, ...: VPX's recent tables are in it (0 the last one); else not used lately
   std::string found_by;           // how it was found, for the list and the report

   std::string version_text() const;   // "10.9.0", empty if not known
};

// Where the app's VPX comes from
enum class VpxFrom { None, CommandLine, Chosen, Setup, Found };

// Where VPX's settings files come from: VPX's own VPinballX.ini alone; named on the command line (--vpx-ini); chosen
// in the app; found: the files VPX's shortcuts or a running VPX name with -ini, then VPX's own
enum class IniFrom { Vpx, CommandLine, Chosen, Found };

// A settings file VPX starts with: its own VPinballX.ini, or the file VPX's -ini option names (a front-end's, a
// shortcut's). VPMU's plugin reads its settings from the one VPX was started with. A folder in it may be relative to
// VPX's program folder
struct SettingsFile
{
   fs::path file;
   std::string from;               // how it was found, in words ("you chose it", "a shortcut starts VPX with it: ...")
   bool exists = false;
   std::string error;              // why it could not be read (it is there)
   std::string vpmu_enable;        // [Plugin.VPMU] Enable
   std::string vpmu_pinmame;       // [Plugin.VPMU] PinMAMEPath
   std::string vpx_pinmame;        // [Plugin.PinMAME] PinMAMEPath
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
   VpxFrom app_from = VpxFrom::None;
   std::string app_why;            // why this one (Found: what made it the one; Chosen: the remembered choice is gone, ...)
   bool searched = false;          // this computer was searched for VPX: installs and not_looked are what came of it
   std::vector<VpxInstall> installs;   // every VPX found on this computer, the one VPMU would pick first
   std::vector<std::string> not_looked;   // where the search did not look, and why (VpxSearch)

   fs::path user;                  // VPX's user folder (%APPDATA%\VPinballX\<10.x>, ...)
   fs::path ini;                   // the settings file VPMU goes by (the first of settings that is there); empty if none
   fs::path vpx_ini;               // VPX's own VPinballX.ini (its user folder's, else the one beside it: a portable VPX); empty if VPX was never started
   bool user_given = false;
   // every settings file VPX starts with, the one VPMU goes by first: the files named on the command line, else the
   // ones chosen in the app, else the ones VPX's shortcuts and a running VPX name (-ini), and VPX's own
   std::vector<SettingsFile> settings;
   IniFrom ini_from = IniFrom::Vpx;

   std::vector<fs::path> plugins;  // the VPMU plugin folders, in the order VPX meets them (the first one is used)
   std::vector<fs::path> plugin_entries;   // the folders in VPX's plugins each of those was met by: the same, or one whose plugin.cfg names the library in another folder (the one the user picked in the setup)
   std::vector<fs::path> other_ids;// plugin folders with VPMU's id but no library for this system
   SetupState setup;

   std::string vpmu_enable;        // [Plugin.VPMU] Enable (in ini)
   std::string vpmu_pinmame;       // [Plugin.VPMU] PinMAMEPath
   std::string vpx_pinmame;        // [Plugin.PinMAME] PinMAMEPath (VPX's own PinMAME plugin)
   PinmameFolders pinmame;
   // VPX's tables: in its Tables folder and in the folders and tables its settings name (a few levels down)
   std::vector<TableFolder> tables;
   std::vector<std::string> tables_not_looked;   // of those folders, the ones that did not answer

   SetsFolder sets;

   std::vector<Script> scripts;

   fs::path plugin() const { return plugins.empty() ? fs::path() : plugins.front(); }
   // the folder VPX meets it by
   fs::path plugin_entry() const { return plugin_entries.empty() ? plugin() : plugin_entries.front(); }
   // VPX goes by the VPinballX.ini beside its program
   bool portable() const;
   // The settings files that are there (the ones VPMU reads and its fixes change)
   std::vector<fs::path> setting_files() const;
   // The user keeps the sets with the tables (VPX 10.9's layout): most tables found have a roms folder of their own
   bool sets_with_tables() const;
   int tables_with_roms() const;
   std::string version_text() const;
   bool version_known() const { return version[0] > 0; }
};

struct Overrides
{
   fs::path user;                  // --vpx-user
   fs::path app;                   // --vpx-app
   std::vector<fs::path> inis;     // --vpx-ini (each)
};

// The computer is searched for VPX only when no folder of its is known (the command line's, the one chosen, the setup's);
// others: also then, for the others on it (Vpx::installs)
Vpx locate_vpx(const Overrides& o, bool others = false);
// Why the app uses that VPX, in words ("you chose it", "found: VPX's last table is in it", ...)
std::string vpx_from_text(const Vpx& x);
// VPX's tables (Vpx::tables): under the program folder's and user folder's Tables, and the folders and tables named
// by its settings (VPinballX.ini's recent tables, LoadDir, TableFolders); a folder holding a .vpx is a table's and is
// not looked into further. not_looked: those that did not answer (a server that is gone)
std::vector<TableFolder> find_tables(const fs::path& app, const fs::path& user, const std::vector<fs::path>& inis, std::vector<std::string>* not_looked = nullptr);

// The settings file VPX's -ini option names in its arguments (split_command_line, common.h; VPX takes -ini and /ini,
// any letter case, the last one counts), relative to the folder it starts in; empty if none
fs::path ini_option(const std::vector<std::string>& args, const fs::path& start_dir);
// The settings files VPX is started with besides its own: those its shortcuts (desktop, Start menu, applications
// menu) and a running VPX name with -ini, when they start the VPX in app; each with how it was found
std::vector<std::pair<fs::path, std::string>> started_with_ini(const fs::path& app);

// Every Visual Pinball X on this computer, the best first: one VPMU runs in, the newest, then the one used last (it
// is running, or VPX's recent tables are in it). Windows: the .vpx file association, Visual PinMAME, shortcuts on
// the desktop and in the Start menu, a running VPX, VPX's recent tables (its VPinballX.ini) and the usual folders
// on every fixed drive; Linux: the PATH, the applications menu, the home folder and /opt; macOS: the Applications
// folders; and on both a running VPX and VPX's recent tables. It ends within half a minute whatever these are on: each
// place is looked at by itself (looks.h), one that does not answer is left out, and so are folders on other computers
struct VpxSearch
{
   std::vector<VpxInstall> found;
   std::vector<std::string> not_looked;   // "<folder> (on the network)", "<folder> (no answer)"
};
VpxSearch find_vpx_installs();
// What that search is given, so that a test can give its own
struct VpxClues
{
   std::vector<std::pair<fs::path, std::string>> places;   // folders VPX may be in (and their subfolders), how found
   std::vector<fs::path> running;                          // running VPX programs
   std::vector<fs::path> recent;                           // VPX's recent tables and folders, the last one first
   std::vector<std::string> not_looked;                    // what these could not be read from
};
VpxClues vpx_clues();
VpxSearch find_vpx_installs(const VpxClues& clues);
// The VPX folder VPMU's Windows setup offers (VPMU --find-vpx, which it runs): the one chosen in the app; else the one
// the setup installed for before (state: its state file); else the best one found, and before the last two when VPMU does
// not run in them. log: how, a line each. installs: all that were found, when it searched: the setup asks which one when
// there are more
fs::path vpx_for_setup(const fs::path& state, std::vector<std::string>& log, std::vector<VpxInstall>* installs = nullptr);
// VPX's own VPinballX.ini: its user folder's, else (Windows) the one beside its program, when VPX goes by that (a
// portable VPX); empty if there is neither. version: VPX's (VpxInstall::version)
fs::path own_ini(const fs::path& app, const fs::path& user, const int version[4]);
// A folder the user names as VPX's: the VPX in it (macOS: the VPinballX*.app it is or holds), else false and why
bool vpx_in_folder(const fs::path& dir, VpxInstall& found, std::string& why);

// The VPX folder the user chose in the app (remembered for this user, in settings_file()); empty if none
fs::path chosen_vpx();
bool choose_vpx(const fs::path& dir, std::string& error);   // an empty dir forgets the choice
// The settings files the user chose in the app (VPX's -ini files), the same way; none chosen: VPMU finds them
std::vector<fs::path> chosen_inis();
bool choose_inis(const std::vector<fs::path>& files, std::string& error);   // none forgets the choice
// The folder the user chose for Add a game's sets, the same way; empty if none
fs::path chosen_sets();
bool choose_sets(const fs::path& dir, std::string& error);   // an empty dir forgets the choice
// That folder as VPMU sees it: whether it is there, and who loads sets from it (a table found, the shared roms folder's)
SetsFolder sets_folder(const Vpx& x, const fs::path& dir);
// The PinMAME folder VPMU needs to load its sets from a folder the user names: the library looks for them in its "roms"
// folder, so the folder that holds dir when dir is called that, or dir itself when it holds one, or is a PinMAME folder
// that has none yet. False and why if neither
bool pinmame_for_roms(const fs::path& dir, fs::path& pinmame, std::string& why);
// A file the user names as VPX's settings: false and why if it is not one (a folder, not there, not UTF-8 text)
bool settings_file_ok(const fs::path& file, std::string& why);
// The settings files VPMU's Windows setup turns VPMU on in, for the VPX in app (VPMU --find-vpx): the ones the app
// uses for it that are there (chosen, else found with -ini, and VPX's own)
std::vector<fs::path> settings_for_setup(const fs::path& app);
fs::path settings_file();          // %LOCALAPPDATA%\VPMU\settings.ini, ~/.config/VPMU/settings.ini, ~/Library/Application Support/VPMU/settings.ini

const char* library_key();         // plugin.cfg's key for this system: windows.x64, linux.x64, macos.arm64, ...
const char* library_file();        // vpmu64.dll, libvpmu.so, libvpmu.dylib
fs::path vpx_user_base();          // %APPDATA%\VPinballX, ~/.local/share/VPinballX, ~/Library/Application Support/VPinballX
bool is_vpmu_plugin(const fs::path& dir);
// The folder VPMU is in, of a plugin folder VPX takes for it: dir, or the one its plugin.cfg names with a full path
fs::path vpmu_folder(const fs::path& dir);
// A PinMAME folder in VPX's program folder (VPinMAME, as all-in-one installs have it) with a roms folder; empty if none
fs::path pinmame_in(const fs::path& app);
std::string plugin_version(const fs::path& dir);

// The setup's state file: UTF-8 key=value lines
std::map<std::string, std::string> read_keys(const fs::path& file);
