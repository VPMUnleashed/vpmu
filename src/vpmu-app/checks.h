// license:BSD-3-Clause

// VPMU app: the Check page's checks, their fixes, and the report for a support post
#pragma once

#include "common.h"

struct Vpx;
struct GameRow;

enum class Level { Ok, Info, Warn, Problem };

struct Check
{
   std::string id;          // stable, for the report and the tests: vpx, settings, plugin, files, ...
   Level level = Level::Ok;
   std::string title;       // what is checked
   std::string text;        // what was found
   std::string fix;         // the fix's id ("" if none): enable, pinmame, roms, choose-roms, repair, move, download, unquarantine
   std::string fix_label;   // its button
   std::string other_fix;   // a second one ("" if none), and its button
   std::string other_label;
};

struct LibraryState
{
   bool tried = false;
   bool loaded = false;
   std::string error;
   fs::path file;
};

std::vector<Check> run_checks(const Vpx& x, const LibraryState& lib);
int problems(const std::vector<Check>& checks);   // checks at Warn or Problem

// The fixes the app makes itself (repair starts the installer: repair_command()). False and why if it could not
bool apply_fix(const std::string& fix, const Vpx& x, std::string& message);
// The roms folder VPMU loads its sets from, chosen: pinmame (pinmame_for_roms, vpx.h) as [Plugin.VPMU] PinMAMEPath in each
// settings file VPX starts with. What that changes, in words, for the question before it; then the change
std::string pinmame_change_text(const fs::path& pinmame, const Vpx& x);
bool use_pinmame_folder(const fs::path& pinmame, const Vpx& x, std::string& message);
// The command that repairs VPMU from the installer's kept copy; empty if there is none. Windows: the setup replaces
// this app, so the app quits once it started it; from the window its progress shows and it opens the app again,
// from the command line nothing shows. Its log: repair_log()
std::vector<std::string> repair_command(const Vpx& x, bool from_window);
// Windows: VPMU's plugin is in VPX's settings folder, and the kept setup can move it to VPX's program folder. Why it
// cannot do that now ("" if it can: VPX closed, that folder writable), and the setup's command for it, as a repair's
bool can_move_plugin(const Vpx& x);
std::string move_problem(const Vpx& x);
std::vector<std::string> move_command(const Vpx& x, bool from_window);
// The installers' options for this VPX (a repair's, an update's): its user and program folders, and its settings
// files when they are not VPX's own alone (Windows: /VPXUSER=, /VPXAPP=, /VPXINI=<file>|<file>; install.sh:
// --vpx-user, --vpx-app, --vpx-ini each)
void add_installer_folders(std::vector<std::string>& cmd, const Vpx& x);
fs::path repair_log();
bool vpx_running(std::string& which);

// The viewer (vpmu_view.exe, Windows): beside the app (app_dir), where the setup and the package put it; else in the
// plugin folder VPX loads, where VPMU 1.2.6 and older put it. Empty if neither has it
fs::path viewer_path(const Vpx& x, const fs::path& app_dir);

// All of it as text, paths written as %APPDATA%, ~ and the like: no user name in it
std::string make_report(const Vpx& x, const std::vector<Check>& checks, const std::vector<GameRow>* games);
std::string anonymize(std::string text);
const char* level_tag(Level l);   // ok, info, warn, problem

constexpr const char* releases_url = "https://github.com/VPMUnleashed/vpmu/releases/latest";
