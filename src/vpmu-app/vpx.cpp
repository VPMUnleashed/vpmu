// license:BSD-3-Clause

#include "vpx.h"

#include "ini.h"
#include "platform.h"

#include <cstdlib>

namespace
{

const char* const script_names[] = { "spike2.vbs", "cgc.vbs" };

#ifdef _WIN32
constexpr const char* state_file_name = "vpmu-setup.ini";
#else
constexpr const char* state_file_name = "installed.txt";
#endif

// "10.8" -> 10, 8; false if the name is not <number>.<number>
bool folder_version(const std::string& name, int& major, int& minor)
{
   const size_t dot = name.find('.');
   if (dot == std::string::npos || dot == 0 || dot + 1 >= name.size())
      return false;
   for (size_t i = 0; i < name.size(); i++)
      if (i != dot && (name[i] < '0' || name[i] > '9'))
         return false;
   major = std::atoi(name.substr(0, dot).c_str());
   minor = std::atoi(name.substr(dot + 1).c_str());
   return true;
}

// The newest <base>/<10.x> (10.8 and up: the versions with plugins), one with a VPinballX.ini first
fs::path newest_user_dir()
{
   fs::path best;
   int bh = -1, bma = 0, bmi = 0;
   for (const fs::path& d : list_dir(vpx_user_base(), true))
   {
      int ma = 0, mi = 0;
      if (!folder_version(u8(d.filename()), ma, mi) || !(ma > 10 || (ma == 10 && mi >= 8)))
         continue;
      const int has = is_file(d / "VPinballX.ini") ? 1 : 0;
      if (has > bh || (has == bh && (ma > bma || (ma == bma && mi > bmi))))
      {
         best = d;
         bh = has;
         bma = ma;
         bmi = mi;
      }
   }
   return best;
}

#ifdef _WIN32
// The newest 64-bit VPinballX*.exe in a folder (VPMU is 64-bit only), as the setup picks it
bool find_vpx_exe(const fs::path& dir, fs::path& exe, int v[3])
{
   bool found = false;
   for (const fs::path& f : list_dir(dir, false))
   {
      const std::string name = u8(f.filename());
      if (!starts_with_i(name, "VPinballX") || lower(name).size() < 4 || lower(name).substr(name.size() - 4) != ".exe"
         || name.find("64") == std::string::npos)
         continue;
      int fv[4];
      if (!plat::file_version(f, fv))
         continue;
      if (!found || fv[0] > v[0] || (fv[0] == v[0] && fv[1] > v[1]) || (fv[0] == v[0] && fv[1] == v[1] && fv[2] > v[2]))
      {
         exe = f;
         v[0] = fv[0];
         v[1] = fv[1];
         v[2] = fv[2];
         found = true;
      }
   }
   return found;
}

bool has_any_vpx_exe(const fs::path& dir)
{
   for (const fs::path& f : list_dir(dir, false))
   {
      const std::string name = lower(u8(f.filename()));
      if (name.rfind("vpinballx", 0) == 0 && name.size() > 4 && name.substr(name.size() - 4) == ".exe")
         return true;
   }
   return false;
}

void add_candidate(std::vector<fs::path>& c, const fs::path& dir)
{
   if (!is_dir(dir))
      return;
   c.push_back(dir);
   for (const fs::path& d : list_dir(dir, true))
      c.push_back(d);
}

// '"<VPX folder>\VPinballX.exe" -play "%1"' -> <VPX folder>\VPinballX.exe
std::string exe_from_command(std::string cmd)
{
   cmd = trim(cmd);
   if (!cmd.empty() && cmd[0] == '"')
      cmd.erase(0, 1);
   const size_t p = lower(cmd).find(".exe");
   return p == std::string::npos ? std::string() : cmd.substr(0, p + 4);
}

// The setup's DetectVpx without its state file: the .vpx file association, Visual PinMAME's folders and the usual
// places; the folder with the newest 64-bit VPX
fs::path detect_vpx_app()
{
   std::vector<fs::path> c;
   std::string prog = plat::reg_string('U', "Software\\Classes\\.vpx", "");
   if (prog.empty())
      prog = plat::reg_string('M', "Software\\Classes\\.vpx", "");
   if (!prog.empty())
   {
      const std::string exe = exe_from_command(plat::reg_string('C', prog + "\\shell\\open\\command", ""));
      if (!exe.empty())
         add_candidate(c, path_u8(exe).parent_path());
   }
   std::string rp = plat::reg_string('U', "Software\\Freeware\\Visual PinMame\\globals", "rompath");
   if (!rp.empty())
   {
      rp = rp.substr(0, rp.find(';'));
      fs::path r = path_u8(rp);
      if (!r.has_filename())
         r = r.parent_path();
      add_candidate(c, r.parent_path().parent_path());
   }
   const std::string dll = plat::reg_string('C', "CLSID\\{F389C8B7-144F-4C63-A2E3-246D168F9D39}\\InprocServer32", "");
   if (!dll.empty())
      add_candidate(c, path_u8(dll).parent_path().parent_path());
   for (const char* root : { "C:\\", "D:\\", "E:\\" })
      for (const char* sub : { "Visual Pinball", "VisualPinball", "VPinball", "vPinball\\VisualPinball", "vPinball\\Visual Pinball",
              "Games\\Visual Pinball", "Games\\VPinball" })
         add_candidate(c, path_u8(std::string(root) + sub));
   for (const char* pf : { "ProgramW6432", "ProgramFiles(x86)" })
      if (const std::string p = plat::env(pf); !p.empty())
         add_candidate(c, path_u8(p) / "Visual Pinball");
   fs::path best;
   int bv[3] {};
   for (const fs::path& d : c)
   {
      fs::path exe;
      int v[3] {};
      if (find_vpx_exe(d, exe, v) && (best.empty() || v[0] > bv[0] || (v[0] == bv[0] && v[1] > bv[1]) || (v[0] == bv[0] && v[1] == bv[1] && v[2] > bv[2])))
      {
         best = d;
         bv[0] = v[0];
         bv[1] = v[1];
         bv[2] = v[2];
      }
   }
   return best;
}
#else
void set_app(Vpx& x, const fs::path& dir)
{
   x.app = dir;
   if (lower(u8(dir.extension())) == ".app")
   {
      x.app_root = dir / "Contents" / "Resources";
      x.app_plugins = dir / "Contents" / "PlugIns";
   }
   else
   {
      x.app_root = dir;
      x.app_plugins = dir / "plugins";
   }
}

// install.sh's search: VPinballX*.app on macOS; on Linux the VPX on the PATH, else the usual folders
fs::path detect_vpx_app()
{
   if constexpr (plat::os == plat::Os::MacOS)
   {
      for (const fs::path& base : { fs::path("/Applications"), plat::home() / "Applications" })
         for (const fs::path& d : list_dir(base, true))
            if (starts_with_i(u8(d.filename()), "VPinballX") && lower(u8(d.extension())) == ".app")
               return d;
      return {};
   }
   const std::string path = plat::env("PATH");
   for (const char* exe : { "VPinballX_BGFX", "VPinballX_GL", "VPinballX" })
      for (const std::string& dir : split(path, ':'))
         if (!dir.empty() && is_file(path_u8(dir) / exe))
            return path_u8(dir);
   std::vector<fs::path> c;
   for (const fs::path& base : { plat::home(), fs::path("/opt") })
      for (const fs::path& d : list_dir(base, true))
      {
         const std::string n = u8(d.filename());
         if (n.rfind("VPinballX", 0) == 0 || n.rfind("vpinball", 0) == 0)
            c.push_back(d);
      }
   for (const fs::path& d : c)
      if (is_file(d / "VPinballX_BGFX") || is_file(d / "VPinballX_GL"))
         return d;
   return {};
}

// macOS: the version in VPinballX.app's Info.plist
void app_version(Vpx& x)
{
   std::string plist;
   if (!read_file(x.app / "Contents" / "Info.plist", plist))
      return;
   const size_t k = plist.find("<key>CFBundleShortVersionString</key>");
   const size_t s = k == std::string::npos ? k : plist.find("<string>", k);
   const size_t e = s == std::string::npos ? s : plist.find("</string>", s);
   if (e == std::string::npos)
      return;
   const std::vector<std::string> parts = split(plist.substr(s + 8, e - s - 8), '.');
   for (size_t i = 0; i < 3 && i < parts.size(); i++)
      x.version[i] = std::atoi(parts[i].c_str());
}
#endif

// The VPMU plugin folders in a plugins folder, in the order VPX meets them
void find_vpmu_plugins(const fs::path& base, std::vector<fs::path>& found, std::vector<fs::path>& other)
{
   for (const fs::path& d : list_dir(base, true))
   {
      if (is_vpmu_plugin(d))
         found.push_back(d);
      else if (iequals(cfg_value(d / "plugin.cfg", "configuration", "id"), "VPMU"))
         other.push_back(d);
   }
}

// Where VPX finds a system script with no table: its program folder (root, user, scripts, tables), then the user
// folder (root, user, scripts)
fs::path script_found(const Vpx& x, const std::string& name)
{
   std::vector<fs::path> places;
   if (!x.app_root.empty())
      for (const char* sub : { "", "user", "scripts", "tables" })
         places.push_back(*sub ? x.app_root / sub : x.app_root);
   if (!x.user.empty())
      for (const char* sub : { "", "user", "scripts" })
         places.push_back(*sub ? x.user / sub : x.user);
   for (const fs::path& p : places)
      if (const fs::path f = find_ci(p, name); !f.empty())
         return f;
   return {};
}

void find_pinmame(Vpx& x)
{
   PinmameFolders& p = x.pinmame;
   if (!x.vpmu_pinmame.empty())
   {
      p.vpm = path_u8(x.vpmu_pinmame);
      p.from = "[Plugin.VPMU] PinMAMEPath in VPinballX.ini";
      return;
   }
#ifdef _WIN32
   p.roms = plat::reg_string('U', "Software\\Freeware\\Visual PinMame\\globals", "rompath");
   p.nvram = plat::reg_string('U', "Software\\Freeware\\Visual PinMame\\globals", "nvram_directory");
   for (const int view : { 0, 64, 32 })
   {
      const std::string dll = plat::reg_string('C', "CLSID\\{F389C8B7-144F-4C63-A2E3-246D168F9D39}\\InprocServer32", "", view);
      if (!dll.empty() && is_file(path_u8(dll)))
      {
         p.vpm = path_u8(dll).parent_path();
         p.from = "Visual PinMAME's folder";
         return;
      }
   }
   if (!p.roms.empty())
   {
      fs::path r = path_u8(p.roms.substr(0, p.roms.find(';'))).lexically_normal();
      p.vpm = (r.has_filename() ? r : r.parent_path()).parent_path();
      p.from = "Visual PinMAME's rompath setting";
   }
#else
   if (const fs::path h = plat::home(); !h.empty())
   {
      p.vpm = h / ".pinmame";
      p.from = "~/.pinmame";
   }
#endif
}

} // namespace

std::string SetupState::get(const std::string& key) const
{
   const auto it = keys.find(key);
   return it == keys.end() ? std::string() : it->second;
}

fs::path SetupState::script(const std::string& name) const
{
   const std::string s = get(name);
   if (s.empty())
      return {};
   const fs::path p = path_u8(s);
   return iequals(u8(p.filename()), name) ? p : p / path_u8(name);
}

fs::path PinmameFolders::first_roms() const
{
   const std::vector<fs::path> r = rom_folders();
   return r.empty() ? fs::path() : r.front();
}

std::vector<fs::path> PinmameFolders::rom_folders() const
{
   std::vector<fs::path> out;
   if (!roms.empty())
   {
      for (const std::string& r : split(roms, ';'))
         if (!trim(r).empty())
            out.push_back(path_u8(trim(r)));
   }
   else if (!vpm.empty())
      out.push_back(vpm / "roms");
   return out;
}

fs::path PinmameFolders::nvram_folder() const
{
   if (!nvram.empty())
      return path_u8(trim(nvram.substr(0, nvram.find(';'))));
   return vpm.empty() ? fs::path() : vpm / "nvram";
}

std::string Vpx::version_text() const
{
   return std::to_string(version[0]) + "." + std::to_string(version[1]) + "." + std::to_string(version[2]);
}

const char* library_key()
{
   if constexpr (plat::os == plat::Os::Windows)
      return "windows.x64";
   else if constexpr (plat::os == plat::Os::MacOS)
      return plat::cpu() == "x64" ? "macos.x64" : "macos.arm64";
   else
      return plat::cpu() == "aarch64" ? "linux.aarch64" : "linux.x64";
}

const char* library_file()
{
   if constexpr (plat::os == plat::Os::Windows)
      return "vpmu64.dll";
   else if constexpr (plat::os == plat::Os::MacOS)
      return "libvpmu.dylib";
   else
      return "libvpmu.so";
}

fs::path vpx_user_base()
{
   if constexpr (plat::os == plat::Os::Windows)
      return plat::roaming().empty() ? fs::path() : plat::roaming() / "VPinballX";
   else if constexpr (plat::os == plat::Os::MacOS)
      return plat::home() / "Library" / "Application Support" / "VPinballX";
   else
   {
      const std::string xdg = plat::env("XDG_DATA_HOME");
      return (xdg.empty() ? plat::home() / ".local" / "share" : path_u8(xdg)) / "VPinballX";
   }
}

bool is_vpmu_plugin(const fs::path& dir)
{
   const fs::path cfg = dir / "plugin.cfg";
   if (!is_file(cfg) || !iequals(cfg_value(cfg, "configuration", "id"), "VPMU"))
      return false;
   const std::string lib = cfg_value(cfg, "libraries", library_key());
   return !lib.empty() && is_file(dir / path_u8(lib));
}

std::string plugin_version(const fs::path& dir)
{
   return cfg_value(dir / "plugin.cfg", "configuration", "version");
}

std::map<std::string, std::string> read_keys(const fs::path& file)
{
   std::map<std::string, std::string> out;
   std::string text;
   if (!read_file(file, text))
      return out;
   if (text.rfind("\xEF\xBB\xBF", 0) == 0)
      text.erase(0, 3);
   for (std::string line : split(text, '\n'))
   {
      if (!line.empty() && line.back() == '\r')
         line.pop_back();
      const size_t eq = line.find('=');
      if (eq != std::string::npos && eq > 0 && !out.count(lower(line.substr(0, eq))))
         out[lower(line.substr(0, eq))] = line.substr(eq + 1);
   }
   return out;
}

Vpx locate_vpx(const Overrides& o)
{
   Vpx x;
   const fs::path here = plat::exe_path().parent_path();

   // the setup's state: Windows: beside the app ({app}); install.sh's: in the user folder given, else beside the app
   // (<user>/vpmu-setup), else in the newest user folder that has one
   fs::path state;
   if (plat::os == plat::Os::Windows)
      state = here / state_file_name;
   else if (!o.user.empty())
      state = o.user / "vpmu-setup" / state_file_name;
   else if (is_file(here / state_file_name))
      state = here / state_file_name;
   else
   {
      int bma = -1, bmi = -1;
      for (const fs::path& d : list_dir(vpx_user_base(), true))
      {
         int ma = 0, mi = 0;
         if (folder_version(u8(d.filename()), ma, mi) && is_file(d / "vpmu-setup" / "installed.txt")
            && (ma > bma || (ma == bma && mi > bmi)))
         {
            state = d / "vpmu-setup" / "installed.txt";
            bma = ma;
            bmi = mi;
         }
      }
   }
   if (is_file(state))
   {
      x.setup.file = state;
      x.setup.keys = read_keys(state);
      if constexpr (plat::os == plat::Os::Windows)
      {
         x.setup.hashes = state.parent_path() / "vpmu-files.sha256";
         x.setup.kept = state.parent_path() / "setup" / "VPMU-setup.exe";
      }
      else
      {
         x.setup.hashes = state.parent_path() / "files.sha256";
         x.setup.kept = state.parent_path() / "package";
      }
   }

   // VPX's program folder
   x.app_given = !o.app.empty();
   fs::path app = o.app;
   if (app.empty())
   {
      const std::string s = x.setup.get("vpx");
      if (!s.empty() && is_dir(path_u8(s)))
         app = path_u8(s);
   }
   if (app.empty() && o.user.empty())
      app = detect_vpx_app();
#ifdef _WIN32
   if (!app.empty())
   {
      x.app = app;
      x.app_root = app;
      x.app_plugins = app / "plugins";
      if (!find_vpx_exe(app, x.exe, x.version))
         x.app_problem = has_any_vpx_exe(app) ? "it is the 32-bit Visual Pinball X: VPMU needs the 64-bit one (VPinballX_BGFX64.exe or VPinballX_GL64.exe)"
                                              : "there is no Visual Pinball X in it";
      else if (x.version[0] < 10 || (x.version[0] == 10 && (x.version[1] < 8 || (x.version[1] == 8 && x.version[2] < 1))))
         x.app_problem = "it is Visual Pinball X " + x.version_text() + ": VPMU needs 10.8.1 or newer (older versions have no plugins)";
   }
#else
   if (!app.empty())
   {
      set_app(x, app);
      if constexpr (plat::os == plat::Os::MacOS)
         app_version(x);
   }
#endif

   // its user folder: the command line's, the one the setup used (while VPX is that version), else VPX's version's
   x.user_given = !o.user.empty();
   x.user = o.user;
   if (x.user.empty() && !x.setup.file.empty())
   {
      fs::path s;
      if constexpr (plat::os == plat::Os::Windows)
         s = path_u8(x.setup.get("user"));
      else
         s = x.setup.file.parent_path().parent_path();
      int ma = 0, mi = 0;
      const bool versioned = folder_version(u8(s.filename()), ma, mi);
      if (is_dir(s) && (!x.version_known() || !versioned || s.parent_path() != vpx_user_base() || (ma == x.version[0] && mi == x.version[1])))
         x.user = s;
   }
   if (x.user.empty() && x.version_known() && plat::os == plat::Os::Windows)
      x.user = vpx_user_base() / (std::to_string(x.version[0]) + "." + std::to_string(x.version[1]));
   if (x.user.empty())
      x.user = newest_user_dir();
   if (!x.user.empty() && is_file(x.user / "VPinballX.ini"))
      x.ini = x.user / "VPinballX.ini";
   else if (plat::os == plat::Os::Windows && !x.app.empty() && is_file(x.app / "VPinballX.ini"))
      x.ini = x.app / "VPinballX.ini";
   if (plat::os != plat::Os::Windows && !x.version_known() && !x.user.empty())
   {
      int ma = 0, mi = 0;
      if (folder_version(u8(x.user.filename()), ma, mi))
      {
         x.version[0] = ma;
         x.version[1] = mi;
      }
   }

   // its settings
   if (!x.ini.empty())
   {
      IniFile ini;
      std::string why;
      if (read_ini(x.ini, ini, why))
      {
         x.vpmu_enable = ini.get("Plugin.VPMU", "Enable");
         x.vpmu_pinmame = ini.get("Plugin.VPMU", "PinMAMEPath");
         x.vpx_pinmame = ini.get("Plugin.PinMAME", "PinMAMEPath");
      }
   }
   find_pinmame(x);

   // the VPMU copies, in VPX's order: its program folder's plugins, then the user folder's
   if (!x.app_plugins.empty())
      find_vpmu_plugins(x.app_plugins, x.plugins, x.other_ids);
   if (!x.user.empty())
      find_vpmu_plugins(x.user / "plugins", x.plugins, x.other_ids);

   for (const char* name : script_names)
   {
      Script s;
      s.name = name;
      s.found = script_found(x, name);
      s.installed = x.setup.script(name);
      x.scripts.push_back(s);
   }
   return x;
}
