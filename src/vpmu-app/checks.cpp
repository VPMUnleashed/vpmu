// license:BSD-3-Clause

#include "checks.h"

#include "ini.h"
#include "library.h"
#include "platform.h"
#include "sha256.h"
#include "vpx.h"

#include <algorithm>
#include <functional>

namespace
{

std::string P(const fs::path& p) { return u8(p); }

// Two paths name the same folder: the file system says so, else their text (letter case ignored where the system
// ignores it)
bool same_path(const fs::path& a, const fs::path& b)
{
   if (a.empty() || b.empty())
      return a.empty() && b.empty();
   std::error_code ec;
   if (fs::exists(a, ec) && fs::exists(b, ec) && fs::equivalent(a, b, ec))
      return true;
   std::string x = u8(a.lexically_normal()), y = u8(b.lexically_normal());
   while (x.size() > 1 && (x.back() == '/' || x.back() == '\\'))
      x.pop_back();
   while (y.size() > 1 && (y.back() == '/' || y.back() == '\\'))
      y.pop_back();
   if constexpr (plat::os == plat::Os::Linux)
      return x == y;
   else
      return iequals(x, y);
}

struct HashEntry
{
   std::string hash, path;
};

// sha256sum's lines: "<hash>  <path>" (or "<hash> *<path>")
std::vector<HashEntry> read_hashes(const fs::path& file)
{
   std::vector<HashEntry> out;
   std::string text;
   if (!read_file(file, text))
      return out;
   for (std::string line : split(text, '\n'))
   {
      if (!line.empty() && line.back() == '\r')
         line.pop_back();
      if (line.size() < 67 || line[64] != ' ')
         continue;
      HashEntry e { lower(line.substr(0, 64)), line.substr(66) };
      if (line[65] != ' ' && line[65] != '*')
         continue;
      out.push_back(e);
   }
   return out;
}

// Where the installer put a file of its hash list: plugins/vpmu/<file> in its plugin folder, scripts/<name> where its
// state file says, a name alone (vpmu_view.exe) in VPMU's own folder, beside its state file
fs::path hashed_target(const Vpx& x, const std::string& rel)
{
   if (rel.find('/') == std::string::npos)
      return x.setup.file.empty() ? fs::path() : x.setup.file.parent_path() / path_u8(rel);
   if (rel.rfind("plugins/vpmu/", 0) == 0)
   {
      const std::string s = x.setup.get("plugin");
      const fs::path dir = s.empty() ? x.plugin() : path_u8(s);
      return dir.empty() ? fs::path() : dir / path_u8(rel.substr(13));
   }
   if (rel.rfind("scripts/", 0) == 0)
      return x.setup.script(rel.substr(8));
   return {};
}

std::string expected_hash(const Vpx& x, const std::string& rel)
{
   for (const HashEntry& e : read_hashes(x.setup.hashes))
      if (e.path == rel)
         return e.hash;
   (void)x;
   return {};
}

std::string join(const std::vector<std::string>& v, const char* sep)
{
   std::string s;
   for (size_t i = 0; i < v.size(); i++)
      s += (i ? sep : "") + v[i];
   return s;
}

void add(std::vector<Check>& out, const char* id, Level l, const char* title, std::string text, const char* fix = "", const char* fix_label = "")
{
   out.push_back({ id, l, title, std::move(text), fix, fix_label });
}

bool has_kept_copy(const Vpx& x)
{
   if constexpr (plat::os == plat::Os::Windows)
      return is_file(x.setup.kept);
   else
      return is_file(x.setup.kept / "install.sh");
}

// The fix for files that are missing or wrong: a repair from the installer's copy, else the latest release installed
// (downloaded and checked by the app: the update's window)
void add_repair(std::vector<Check>& out, const Vpx& x, const char* id, Level l, const char* title, std::string text)
{
   if (has_kept_copy(x))
      add(out, id, l, title, std::move(text), "repair", "Repair VPMU");
   else
      add(out, id, l, title, std::move(text), "download", "Install VPMU...");
}

} // namespace

const char* level_tag(Level l)
{
   switch (l)
   {
   case Level::Ok: return "ok";
   case Level::Info: return "info";
   case Level::Warn: return "warn";
   default: return "problem";
   }
}

bool vpx_running(std::string& which)
{
   const std::vector<std::string> r = plat::running_vpx();
   which = join(r, ", ");
   return !r.empty();
}

fs::path viewer_path(const Vpx& x, const fs::path& app_dir)
{
   for (const fs::path& dir : { app_dir, x.plugin() })
      if (!dir.empty() && is_file(dir / "vpmu_view.exe"))
         return dir / "vpmu_view.exe";
   return {};
}

std::vector<Check> run_checks(const Vpx& x, const LibraryState& lib)
{
   std::vector<Check> out;
   std::string running;
   if (vpx_running(running))
      add(out, "running", Level::Info, "Visual Pinball X is running", running + ": the fixes that change its settings wait until it is closed");

   // Visual Pinball X: which one, and why that one; another can be chosen (not one the command line names)
   const bool can_choose = x.app_from != VpxFrom::CommandLine;
   const char* choose = can_choose ? "choose-vpx" : "";
   const char* choose_label = can_choose ? (x.app.empty() ? "Choose..." : "Change...") : "";
   const std::string from = vpx_from_text(x);
   if (!x.app.empty() && !x.app_problem.empty())
      add(out, "vpx", Level::Problem, "Visual Pinball X", P(x.app) + ": " + x.app_problem + (from.empty() ? "" : " (" + from + ")"), choose, choose_label);
   else if (!x.app.empty())
   {
      std::string t = "Visual Pinball X";
      if (plat::os == plat::Os::Windows || plat::os == plat::Os::MacOS)
         t += x.version_known() ? " " + x.version_text() : "";
      t += " in " + P(x.app) + (from.empty() ? "" : " (" + from + ")");
      if (plat::os == plat::Os::MacOS && x.version_known() && (x.version[0] < 10 || (x.version[0] == 10 && x.version[1] < 9)))
         add(out, "vpx", Level::Problem, "Visual Pinball X", t + ": VPMU needs 10.9 or newer", choose, choose_label);
      else
         add(out, "vpx", x.app_why.rfind("the folder you chose", 0) == 0 ? Level::Warn : Level::Ok, "Visual Pinball X", t, choose, choose_label);
   }
   else if (plat::os == plat::Os::Windows)
      add(out, "vpx", Level::Warn, "Visual Pinball X", "its program folder was not found (VPMU works without it: only the copies in it are not checked)"
         + (x.app_why.empty() ? std::string() : ". " + x.app_why), choose, choose_label);
   else
      add(out, "vpx", Level::Info, "Visual Pinball X", "its program folder was not found: only its settings folder is checked"
         + (x.app_why.empty() ? std::string() : ". " + x.app_why), choose, choose_label);

   // its settings: the files VPX starts with (its own VPinballX.ini, or the ones -ini names); others can be chosen
   // (not when the command line names them)
   const char* ini_fix = x.ini_from == IniFrom::CommandLine ? "" : "choose-ini";
   std::vector<std::string> listed, missing;
   for (const SettingsFile& sf : x.settings)
   {
      listed.push_back(P(sf.file) + " (" + sf.from + ")");
      if (!sf.exists)
         missing.push_back(P(sf.file));
   }
   if (x.ini.empty())
   {
      std::string t = x.settings.empty()
         ? "there is no VPinballX.ini" + (x.user.empty() ? std::string() : " in " + P(x.user)) + ". Start Visual Pinball X once and close it: it makes its settings folder on its first start"
         : join(missing, "; ") + (missing.size() > 1 ? " are" : " is") + " not there";
      if (x.ini_from != IniFrom::CommandLine)
         t += ". If you start Visual Pinball X with -ini <file> (a front-end or a shortcut does), choose that file";
      add(out, "settings", Level::Problem, "Visual Pinball X's settings", t, ini_fix, "Choose...");
      return out;
   }
   std::string s = "Settings: " + join(listed, "; ");
   if (plat::os != plat::Os::Windows && x.version_known() && (x.version[0] < 10 || (x.version[0] == 10 && x.version[1] < 9)))
      add(out, "settings", Level::Problem, "Visual Pinball X's settings", s + ": a version before 10.9: VPMU needs 10.9 or newer", ini_fix, "Change...");
   else if (!missing.empty())
      add(out, "settings", Level::Warn, "Visual Pinball X's settings",
         s + ". Not there: " + join(missing, "; ") + " (Visual Pinball X makes the file -ini names when it quits)", ini_fix, "Change...");
   else
      add(out, "settings", Level::Ok, "Visual Pinball X's settings", s, ini_fix, "Change...");
   // a file's name in a check: its path when there are several
   const bool several = x.setting_files().size() > 1;
   auto name_of = [several](const SettingsFile& sf) { return several ? P(sf.file) : u8(sf.file.filename()); };

   // the VPMU copy VPX loads first
   const std::string want = VPMU_VERSION;
   if (x.plugins.empty())
   {
      std::string t = "VPMU is not installed for this Visual Pinball X (no plugins folder holds it)";
      for (const fs::path& d : x.other_ids)
         if (const std::string lib = cfg_value(d / "plugin.cfg", "libraries", library_key()); path_u8(lib).is_absolute())
            t = P(d / "plugin.cfg") + " says VPMU is in " + P(path_u8(lib).parent_path()) + ", and it is not there (is its drive connected?)";
      add_repair(out, x, "plugin", Level::Problem, "VPMU plugin", t);
   }
   else
   {
      const std::string v = plugin_version(x.plugin());
      // in a folder of the user's own: VPX finds it by the plugin.cfg in its plugins folder
      const std::string by = same_path(x.plugin(), x.plugin_entry()) ? std::string() : " (Visual Pinball X finds it by " + P(x.plugin_entry() / "plugin.cfg") + ")";
      if (v == want)
         add(out, "plugin", Level::Ok, "VPMU plugin", "VPMU " + v + " in " + P(x.plugin()) + by);
      else
         add_repair(out, x, "plugin", Level::Problem, "VPMU plugin",
            "VPX loads VPMU " + (v.empty() ? std::string("(no version)") : v) + " from " + P(x.plugin()) + by + ": this app is VPMU " + want);
   }

   // the files the installer put in, by its hash list: when it installed them for this VPX (the user may have chosen
   // another one in the app)
   const std::string setup_vpx = x.setup.get("vpx");
   const bool setup_here = setup_vpx.empty() || x.app.empty() || same_path(path_u8(setup_vpx), x.app);
   if (!setup_here)
      add(out, "files", Level::Info, "VPMU's files", "not checked: VPMU's setup installed VPMU for the Visual Pinball X in " + setup_vpx + ", not this one");
   else if (x.setup.file.empty() || !is_file(x.setup.hashes))
      add(out, "files", Level::Info, "VPMU's files", x.setup.file.empty() ? "not checked: VPMU was not installed by its setup here"
                                                                            : "not checked: the setup left no list of its files");
   else
   {
      std::vector<std::string> bad;
      int n = 0;
      for (const HashEntry& e : read_hashes(x.setup.hashes))
      {
         const fs::path f = hashed_target(x, e.path);
         if (f.empty())
            continue;
         n++;
         if (!is_file(f))
            bad.push_back(e.path + " is missing");
         else if (sha256_file(f) != e.hash)
            bad.push_back(e.path + " is not the one VPMU " + x.setup.get("version") + " installed");
      }
      if (bad.empty())
         add(out, "files", Level::Ok, "VPMU's files", std::to_string(n) + " files as the setup installed them");
      else
         add_repair(out, x, "files", Level::Problem, "VPMU's files", join(bad, "; "));
   }

   // another copy VPX loads before the setup's
   const std::string setup_plugin = x.setup.get("plugin");
   if (setup_here && !setup_plugin.empty() && !x.plugins.empty() && !same_path(path_u8(setup_plugin), x.plugin()))
      add_repair(out, x, "shadow", Level::Problem, "Other VPMU copies",
         "VPX loads the copy in " + P(x.plugin()) + " first, not the one the setup installed in " + setup_plugin);
   else if (x.plugins.size() > 1)
   {
      std::vector<std::string> others;
      for (size_t i = 1; i < x.plugins.size(); i++)
         others.push_back(P(x.plugins[i]));
      add(out, "shadow", Level::Info, "Other VPMU copies", "not used by VPX (it loads the first one): " + join(others, "; "));
   }
   else
      add(out, "shadow", Level::Ok, "Other VPMU copies", "none");

   // [Plugin.VPMU] Enable, in each settings file
   std::vector<std::string> off;
   for (const SettingsFile& sf : x.settings)
   {
      if (!sf.exists)
         continue;
      if (!sf.error.empty())
         off.push_back(name_of(sf) + " can not be read: " + sf.error);
      else if (sf.vpmu_enable.empty())
         off.push_back(name_of(sf) + " does not turn VPMU on");
      else if (sf.vpmu_enable != "1" && !iequals(sf.vpmu_enable, "true"))
         off.push_back(name_of(sf) + " has [Plugin.VPMU] Enable = " + sf.vpmu_enable);
   }
   if (off.empty())
      add(out, "enable", Level::Ok, "VPMU turned on", "[Plugin.VPMU] Enable = " + x.vpmu_enable + (several ? " in each settings file" : ""));
   else
      add(out, "enable", Level::Problem, "VPMU turned on", join(off, "; "), "enable", "Turn VPMU on");

   // the PinMAME folder
   if (x.pinmame.vpm.empty())
   {
      if (!x.vpx_pinmame.empty())
         add(out, "pinmame", Level::Problem, "PinMAME folder", "VPMU has none: VPX's PinMAME plugin uses " + x.vpx_pinmame, "pinmame", "Use it for VPMU too");
      else
         add(out, "pinmame", Level::Problem, "PinMAME folder", "VPMU has none: choose your roms folder, or install Visual PinMAME", "choose-roms", "Choose roms folder...");
   }
   else if (!x.vpx_pinmame.empty() && !same_path(path_u8(x.vpx_pinmame), x.pinmame.vpm))
   {
      add(out, "pinmame", Level::Warn, "PinMAME folder",
         "VPMU uses " + P(x.pinmame.vpm) + " (" + x.pinmame.from + "), VPX's PinMAME plugin " + x.vpx_pinmame, "pinmame", "Use PinMAME's for VPMU too");
      out.back().other_fix = "choose-roms";
      out.back().other_label = "Choose...";
   }
   else if (const fs::path near = x.vpmu_pinmame.empty() ? pinmame_in(x.app) : fs::path(); !near.empty() && !same_path(near, x.pinmame.vpm))
   {
      // two Visual Pinball X on this computer, each with its PinMAME: Windows knows one of them
      add(out, "pinmame", Level::Info, "PinMAME folder",
         P(x.pinmame.vpm) + " (" + x.pinmame.from + "). This Visual Pinball X has one of its own, which VPMU can use: " + P(near), "pinmame-near", "Use that one");
      out.back().other_fix = "choose-roms";
      out.back().other_label = "Choose...";
   }
   else
      add(out, "pinmame", Level::Ok, "PinMAME folder", P(x.pinmame.vpm) + " (" + x.pinmame.from + ")", "choose-roms", "Change...");
   // settings files that give VPMU different PinMAME folders: the games VPMU finds depend on how VPX is started
   std::vector<std::string> folders;
   bool differ = false;
   for (const SettingsFile& sf : x.settings)
      if (sf.exists && !sf.vpmu_pinmame.empty())
      {
         differ = differ || !same_path(path_u8(sf.vpmu_pinmame), x.pinmame.vpm);
         folders.push_back(P(sf.file) + ": " + sf.vpmu_pinmame);
      }
   if (differ)
      add(out, "pinmame-differ", Level::Warn, "PinMAME folders",
         "the settings files give VPMU different PinMAME folders (" + join(folders, "; ") + "): the games and sets VPMU finds depend on how Visual Pinball X is started. This page goes by the first one");

   // the roms folders: the tables' own (VPX 10.9's layout), and the shared one
   const fs::path roms = x.pinmame.first_roms();
   const int own = x.tables_with_roms();
   if (own > 0)
      add(out, "table-roms", Level::Ok, "Tables' own roms folders",
         std::to_string(own) + " of " + std::to_string(x.tables.size()) + " tables found have one (<table>/pinmame/roms): VPMU loads "
            + (own == 1 ? "that table's" : "those tables'") + " sets from there only"
            + (x.sets_with_tables() ? "; Add a game puts a set with its table" : ""));
   if (!x.tables_not_looked.empty())
      add(out, "tables", Level::Info, "Tables' folders",
         "not looked in: " + join(x.tables_not_looked, "; ") + ". VPX's settings name " + (x.tables_not_looked.size() > 1 ? "them" : "it")
            + " (its recent tables and table folders): the tables there, and sets they keep with them, are not listed");
   if (!roms.empty())
   {
      const std::string from = " (from " + (x.pinmame.roms.empty() ? x.pinmame.from : std::string("Visual PinMAME's rompath setting")) + ")";
      if (is_dir(roms))
         add(out, "roms", Level::Ok, own > 0 ? "Shared roms folder" : "roms folder", P(roms), "choose-roms", "Change...");
      else
      {
         if (x.sets_with_tables())
            add(out, "roms", Level::Info, "Shared roms folder", P(roms) + " is not there" + from + ": the tables without a roms folder of their own have no sets", "roms", "Make it");
         else
            add(out, "roms", Level::Problem, "roms folder", P(roms) + " is not there" + from + ": choose the folder your sets are in, or make this one", "roms", "Make it");
         out.back().other_fix = "choose-roms";
         out.back().other_label = "Choose...";
      }
   }
   if (!x.sets.dir.empty())
      add(out, "sets", x.sets.loads.empty() ? Level::Info : Level::Ok, "Folder for new sets", "Add a game puts them in " + P(x.sets.dir) + " (you chose it). "
         + (x.sets.loads.empty() ? "VPMU loads no sets from there: move a set to a roms folder above to play it" : x.sets.loads));

   // the scripts VPX finds first: VPMU's stubs, which have the plugin run its own copy for a table that loads the file itself
   for (const Script& sc : x.scripts)
   {
      const std::string want_hash = x.setup.hashes.empty() ? std::string() : expected_hash(x, "scripts/" + sc.name);
      if (sc.found.empty())
         add_repair(out, x, "scripts", Level::Problem, sc.name.c_str(), "VPX does not find " + sc.name + ": a table that loads it itself does not start");
      else if (!want_hash.empty() && sha256_file(sc.found) != want_hash)
         add_repair(out, x, "scripts", Level::Problem, sc.name.c_str(),
            "VPX finds " + P(sc.found) + " first: it is not the one VPMU " + x.setup.get("version") + " installed"
               + (sc.installed.empty() || same_path(sc.installed, sc.found) ? std::string() : " (in " + P(sc.installed) + ")"));
      else
         add(out, "scripts", Level::Ok, sc.name.c_str(), "VPX finds " + P(sc.found));
   }

   // what the system needs
   if (!x.plugins.empty() && plat::os != plat::Os::Linux)
   {
      const char* const names[2] = { plat::os == plat::Os::Windows ? "libEGL.dll" : "libEGL.dylib", plat::os == plat::Os::Windows ? "libGLESv2.dll" : "libGLESv2.dylib" };
      std::vector<std::string> missing;
      for (const char* n : names)
         if (!is_file(x.plugin() / n))
            missing.push_back(n);
      if (missing.empty())
         add(out, "angle", Level::Ok, "ANGLE (the games' displays)", std::string(names[0]) + " and " + names[1] + " beside the library");
      else
         add_repair(out, x, "angle", Level::Problem, "ANGLE (the games' displays)", join(missing, " and ") + " missing in " + P(x.plugin()));
   }
   if constexpr (plat::os == plat::Os::Linux)
   {
      std::vector<std::string> missing;
      for (const char* so : { "libEGL.so.1", "libGLESv2.so.2" })
      {
         std::string err;
         if (!plat::so_loads(so, err))
            missing.push_back(so);
      }
      if (missing.empty())
         add(out, "gl", Level::Ok, "OpenGL ES (the games' displays)", "libEGL.so.1 and libGLESv2.so.2 load");
      else
         add(out, "gl", Level::Problem, "OpenGL ES (the games' displays)",
            join(missing, " and ") + " not found: install them (Ubuntu, Debian: sudo apt install libegl1 libgles2)");
   }
   if constexpr (plat::os != plat::Os::MacOS)
   {
      std::string what;
      if (plat::h264_decoder(what))
         add(out, "h264", Level::Ok, "H.264 decoder (the games' video clips)", what);
      else if constexpr (plat::os == plat::Os::Windows)
         add(out, "h264", Level::Warn, "H.264 decoder (the games' video clips)",
            what + ". Windows \"N\" editions need the Media Feature Pack (Settings, Apps, Optional features)");
      else
         add(out, "h264", Level::Warn, "H.264 decoder (the games' video clips)",
            what + ": install FFmpeg's libavcodec (Ubuntu, Debian: sudo apt install ffmpeg)");
   }
   if constexpr (plat::os == plat::Os::MacOS)
   {
      std::vector<std::string> marked;
      if (!x.plugins.empty())
         for (const fs::path& f : list_dir(x.plugin(), false))
            if (plat::quarantined(f))
               marked.push_back(u8(f.filename()));
      if (marked.empty())
         add(out, "quarantine", Level::Ok, "Download mark", "none on VPMU's files");
      else
         add(out, "quarantine", Level::Problem, "Download mark",
            join(marked, ", ") + " carry macOS's download mark: macOS refuses to load them", "unquarantine", "Remove the mark");
   }

   // the library itself
   if (lib.tried && !lib.loaded)
      add_repair(out, x, "library", Level::Problem, "VPMU's library", P(lib.file) + " does not load: " + lib.error);
   else if (lib.loaded)
      add(out, "library", Level::Ok, "VPMU's library", P(lib.file) + " loads");
   return out;
}

int problems(const std::vector<Check>& checks)
{
   return static_cast<int>(std::count_if(checks.begin(), checks.end(), [](const Check& c) { return c.level == Level::Warn || c.level == Level::Problem; }));
}

fs::path repair_log()
{
   return plat::temp_dir() / "vpmu-repair.log";
}

bool can_move_plugin(const Vpx& x)
{
   if (plat::os != plat::Os::Windows || !has_kept_copy(x) || x.app.empty() || !x.app_problem.empty() || x.user.empty() || x.plugins.empty())
      return false;
   // the one VPX loads, which the setup installed, for this VPX
   const std::string setup_vpx = x.setup.get("vpx"), setup_plugin = x.setup.get("plugin");
   return same_path(x.plugin().parent_path(), x.user / "plugins") && !same_path(x.app_plugins, x.user / "plugins")
      && !setup_plugin.empty() && same_path(path_u8(setup_plugin), x.plugin()) && (setup_vpx.empty() || same_path(path_u8(setup_vpx), x.app));
}

std::string move_problem(const Vpx& x)
{
   if (!can_move_plugin(x))
      return "VPMU's setup has nothing to move for this Visual Pinball X";
   std::string running;
   if (vpx_running(running))
      return "close Visual Pinball X first: " + running;
   std::error_code ec;
   const fs::path dir = is_dir(x.app_plugins) ? x.app_plugins : x.app;
   const fs::path probe = dir / "vpmu-write-check.tmp";
   const bool ok = write_file(probe, "x");
   fs::remove(probe, ec);
   if (!ok)
      return "VPMU cannot write in " + u8(dir) + ": Windows lets only an administrator change that folder. VPMU can stay where it is";
   return {};
}

std::vector<std::string> move_command(const Vpx& x)
{
   std::vector<std::string> cmd = repair_command(x, false);
   if (!cmd.empty())
      cmd.push_back("/VPMUIN=vpx");
   return cmd;
}

std::vector<std::string> repair_command(const Vpx& x, bool from_window)
{
   std::vector<std::string> cmd;
   if (!has_kept_copy(x))
      return cmd;
   if constexpr (plat::os == plat::Os::Windows)
   {
      cmd = { u8(x.setup.kept), "/NORESTART", "/LOG=" + u8(repair_log()) };
      if (from_window)
      {
         cmd.push_back("/SILENT");
         cmd.push_back("/REOPEN=1");
      }
      else
      {
         cmd.push_back("/VERYSILENT");
         cmd.push_back("/SUPPRESSMSGBOXES");
      }
   }
   else
      cmd = { "/bin/sh", u8(x.setup.kept / "install.sh"), "--yes" };
   add_installer_folders(cmd, x);
   return cmd;
}

void add_installer_folders(std::vector<std::string>& cmd, const Vpx& x)
{
   // the settings files, when they are not VPX's own alone (the installers turn VPMU on in VPX's own by themselves)
   const std::vector<fs::path> inis = x.ini_from == IniFrom::Vpx ? std::vector<fs::path>() : x.setting_files();
   if constexpr (plat::os == plat::Os::Windows)
   {
      if (!x.user.empty())
         cmd.push_back("/VPXUSER=" + u8(x.user));
      if (!x.app.empty())
         cmd.push_back("/VPXAPP=" + u8(x.app));
      if (!inis.empty())
      {
         std::string s;
         for (const fs::path& f : inis)
            s += (s.empty() ? "" : "|") + u8(f);   // '|' is in no Windows path
         cmd.push_back("/VPXINI=" + s);
         cmd.push_back("/INIFROMAPP=1");   // the app's own: the setup does not make them its choice
      }
   }
   else
   {
      if (!x.user.empty())
      {
         cmd.push_back("--vpx-user");
         cmd.push_back(u8(x.user));
      }
      if (!x.app.empty())
      {
         cmd.push_back("--vpx-app");
         cmd.push_back(u8(x.app));
      }
      for (const fs::path& f : inis)
      {
         cmd.push_back("--vpx-ini");
         cmd.push_back(u8(f));
      }
      if (!inis.empty())
         cmd.push_back("--ini-from-app");   // the app's own: install.sh does not make them its choice
   }
}

namespace
{

// A change in each settings file VPX starts with; not while VPX runs
bool change_vpx_settings(const Vpx& x, const std::function<bool(const fs::path& file, bool& changed, std::string& why)>& change, std::string& message)
{
   std::string running;
   if (vpx_running(running))
   {
      message = "Visual Pinball X is running (" + running + "): close it first, it writes its settings when it quits";
      return false;
   }
   const std::vector<fs::path> files = x.setting_files();
   if (files.empty())
   {
      message = "Visual Pinball X has no settings file to change";
      return false;
   }
   auto name = [&files](const fs::path& f) { return files.size() > 1 ? P(f) : u8(f.filename()); };
   std::vector<std::string> changed_files, failed;
   for (const fs::path& f : files)
   {
      bool changed = false;
      std::string why;
      if (!change(f, changed, why))
         failed.push_back(name(f) + " could not be changed: " + why);
      else if (changed)
         changed_files.push_back(name(f));
   }
   const std::string copies = changed_files.size() > 1 ? "a copy of each as it was is beside it" : "its copy as it was is beside it";
   const std::string done = changed_files.empty() ? std::string() : join(changed_files, ", ") + " changed (" + copies + ", .before-vpmu-<date>)";
   if (!failed.empty())
   {
      message = join(failed, "; ") + (done.empty() ? "" : "; " + done);
      return false;
   }
   message = !done.empty() ? done : files.size() > 1 ? "the settings files needed no change" : name(files[0]) + " needed no change";
   return true;
}

} // namespace

std::string pinmame_change_text(const fs::path& pinmame, const Vpx& x)
{
   std::string t = "VPMU will load its sets from " + u8(pinmame / "roms") + ".";
   if (const fs::path now = x.pinmame.first_roms(); !now.empty())
      t += " Now it is " + u8(now) + "; nothing in it is moved.";
   const fs::path nvram = x.pinmame.nvram_folder();
   if (is_dir(nvram) && !same_path(nvram, pinmame / "nvram"))
      t += "\n\nSaved scores and game settings are kept beside it, in " + u8(pinmame / "nvram") + ", from then on. The ones you have stay in " + u8(nvram)
         + ": copy them over to keep them.";
   if (x.tables_with_roms() > 0)
      t += "\n\nThe tables with a roms folder of their own go on loading from it.";
   std::vector<std::string> files;
   for (const fs::path& f : x.setting_files())
      files.push_back(u8(f));
   t += "\n\nThis sets [Plugin.VPMU] PinMAMEPath in " + (files.empty() ? std::string("Visual Pinball X's settings") : join(files, ", ")) + " (a copy is kept first).";
   return t;
}

bool use_pinmame_folder(const fs::path& pinmame, const Vpx& x, std::string& message)
{
   if (!change_vpx_settings(x, [&pinmame](const fs::path& f, bool& changed, std::string& why) { return set_pinmame_path(f, u8(pinmame), changed, why); }, message))
      return false;
   message = "VPMU loads its sets from " + u8(pinmame / "roms") + " now: " + message;
   return true;
}

bool apply_fix(const std::string& fix, const Vpx& x, std::string& message)
{
   if (fix == "enable" || fix == "pinmame")
      return change_vpx_settings(x, fix == "enable" ? turn_on_vpmu : copy_pinmame_path, message);
   if (fix == "pinmame-near")
   {
      const fs::path near = pinmame_in(x.app);
      if (!near.empty())
         return use_pinmame_folder(near, x, message);
      message = "this Visual Pinball X has no PinMAME folder of its own";
      return false;
   }
   if (fix == "roms")
   {
      std::error_code ec;
      const fs::path roms = x.pinmame.first_roms();
      if (roms.empty() || (!fs::create_directories(roms, ec) && ec))
      {
         message = "the roms folder could not be made: " + (ec ? ec.message() : std::string("none is set"));
         return false;
      }
      message = "made " + u8(roms);
      return true;
   }
   if (fix == "unquarantine")
   {
      std::string err;
      bool ok = plat::unquarantine(x.plugin(), err);
      for (const fs::path& f : list_dir(x.plugin(), false))
         ok = plat::unquarantine(f, err) && ok;
      message = ok ? "the download mark is off VPMU's files" : "the mark could not be removed: " + err;
      return ok;
   }
   message = "no such fix: " + fix;
   return false;
}

std::string anonymize(std::string text)
{
   std::vector<std::pair<std::string, std::string>> subs;
   if constexpr (plat::os == plat::Os::Windows)
   {
      subs.push_back({ u8(plat::local_appdata()), "%LOCALAPPDATA%" });
      subs.push_back({ u8(plat::roaming()), "%APPDATA%" });
      subs.push_back({ u8(plat::home()), "%USERPROFILE%" });
   }
   else
      subs.push_back({ u8(plat::home()), "~" });
   for (const auto& [from0, to] : subs)
   {
      if (from0.size() < 3)
         continue;
      for (int slash = 0; slash < 2; slash++)
      {
         std::string from = from0;
         if (slash)
            std::replace(from.begin(), from.end(), '\\', '/');
         const std::string lf = lower(from);
         for (size_t p = 0; (p = (plat::os == plat::Os::Linux ? text.find(from, p) : lower(text).find(lf, p))) != std::string::npos;)
         {
            text.replace(p, from.size(), to);
            p += to.size();
         }
      }
   }
   const std::string user = plat::user_name();
   if (user.size() >= 2)
   {
      const std::string lu = lower(user);
      for (size_t p = 0; (p = lower(text).find(lu, p)) != std::string::npos;)
      {
         text.replace(p, user.size(), "<user>");
         p += 6;
      }
   }
   return text;
}

std::string make_report(const Vpx& x, const std::vector<Check>& checks, const std::vector<GameRow>* games)
{
   std::string r = "VPMU " + std::string(VPMU_VERSION) + " on " + plat::os_description() + "\n";
   r += "App: " + P(plat::exe_path()) + "\n";
   r += "Visual Pinball X: " + (x.app.empty() ? std::string("(program folder not found)") : P(x.app));
   if (x.version_known())
      r += " (" + x.version_text() + ")";
   if (const std::string from = vpx_from_text(x); !from.empty())
      r += "; " + from;
   for (const VpxInstall& in : x.installs)
      if (!same_path(in.dir, x.app))
         r += "\nAlso found: " + P(in.dir) + (in.version_text().empty() ? std::string() : " (" + in.version_text() + ")") + "; " + in.found_by
            + (in.problem.empty() ? std::string() : "; " + in.problem);
   if (!x.not_looked.empty())
      r += "\nNot looked in for Visual Pinball X: " + join(x.not_looked, "; ");
   r += "\nSettings: " + (x.settings.empty() ? std::string("(none)") : std::string());
   for (size_t i = 0; i < x.settings.size(); i++)
      r += (i ? "; " : "") + P(x.settings[i].file) + " (" + x.settings[i].from + (x.settings[i].exists ? "" : "; not there") + ")";
   r += "\n";
   r += "VPMU plugin: " + (x.plugins.empty() ? std::string("(none)") : P(x.plugin()) + " (" + plugin_version(x.plugin()) + ")"
      + (same_path(x.plugin(), x.plugin_entry()) ? std::string() : "; VPX finds it by " + P(x.plugin_entry() / "plugin.cfg"))) + "\n";
   r += "Installed by: " + (x.setup.file.empty() ? std::string("(not by its setup)") : P(x.setup.file) + " (VPMU " + x.setup.get("version") + ")") + "\n";
   r += "PinMAME folder: " + (x.pinmame.vpm.empty() ? std::string("(none)") : P(x.pinmame.vpm) + " (" + x.pinmame.from + ")") + "\n";
   if (!x.pinmame.roms.empty())
      r += "Visual PinMAME's rompath: " + x.pinmame.roms + "\n";
   r += "\nChecks:\n";
   for (const Check& c : checks)
      r += std::string("[") + level_tag(c.level) + "] " + c.id + ": " + c.title + ": " + c.text + "\n";
   if (games)
   {
      int ready = 0, wrong = 0, missing = 0;
      for (const GameRow& g : *games)
         (g.status == SetStatus::Ready ? ready : g.status == SetStatus::Wrong ? wrong : missing)++;
      r += "\nGames: " + std::to_string(games->size()) + " in the library, " + std::to_string(ready) + " ready, " + std::to_string(wrong)
         + " with ROMs wrong, " + std::to_string(missing) + " missing\n";
      for (const GameRow& g : *games)
         if (g.status == SetStatus::Ready)
            r += "  " + g.name + ": ready (" + g.where() + ")" + (g.is_custom() ? ", " + g.custom_text() : std::string()) + "\n";
      for (const GameRow& g : *games)
         if (g.status == SetStatus::Wrong)
            r += "  " + g.name + ": " + join(g.wrong, "; ") + " (" + g.where() + ")" + (g.is_custom() ? ", " + g.custom_text() : std::string()) + "\n";
   }
   return anonymize(r);
}
