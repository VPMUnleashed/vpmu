// license:BSD-3-Clause

#include "vpx.h"

#include "ini.h"
#include "looks.h"
#include "platform.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <set>

namespace
{

const char* const script_names[] = { "spike2.vbs", "cgc.vbs" };

// How long a place may take to answer (a drive that was asleep needs a few seconds), and to be read through: where VPX
// may be, a folder and its subfolders; VPX's tables, up to some thousand folders, maybe on a slow server
constexpr std::chrono::seconds answer_time { 10 }, clue_time { 5 }, vpx_time { 15 }, tables_time { 60 };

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

// The newest <base>/<10.x> (10.9 and up: VPMU needs 10.9 or newer), one with a VPinballX.ini first
fs::path newest_user_dir()
{
   fs::path best;
   int bh = -1, bma = 0, bmi = 0;
   for (const fs::path& d : list_dir(vpx_user_base(), true))
   {
      int ma = 0, mi = 0;
      if (!folder_version(u8(d.filename()), ma, mi) || !(ma > 10 || (ma == 10 && mi >= 9)))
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

bool too_old(const int v[])
{
   return v[0] < 10 || (v[0] == 10 && v[1] < 9);
}

// A folder as a key: the same folder written differently is one (letter case ignored where the system ignores it)
std::string path_key(const fs::path& p)
{
   std::string s = u8(p.lexically_normal());
   while (s.size() > 1 && (s.back() == '/' || s.back() == '\\'))
      s.pop_back();
   return plat::os == plat::Os::Linux ? s : lower(s);
}

#ifdef _WIN32
// VPX's usual folders, looked for on every fixed drive (with their subfolders)
const char* const usual_folders[] = { "Visual Pinball", "VisualPinball", "Virtual Pinball", "VirtualPinball", "VPinball", "VPinballX",
   "vPinball\\VisualPinball", "vPinball\\Visual Pinball", "Games\\Visual Pinball", "Games\\VPinball", "Games\\Virtual Pinball",
   "Pinball\\Visual Pinball", "Pinball\\VPinball" };

constexpr unsigned pe_x86 = 0x014c, pe_x64 = 0x8664, pe_arm64 = 0xaa64;

// The machine a Windows program is built for, from its PE header (pe_x86, pe_x64, pe_arm64, ...); 0 if the file is
// not a Windows program
unsigned pe_machine(const fs::path& file)
{
   std::ifstream f(file, std::ios::binary);
   unsigned char h[64];
   if (!f.read(reinterpret_cast<char*>(h), sizeof(h)) || h[0] != 'M' || h[1] != 'Z')
      return 0;
   const unsigned long pe = h[0x3c] | (h[0x3d] << 8) | (h[0x3e] << 16) | (static_cast<unsigned long>(h[0x3f]) << 24);
   unsigned char p[6];
   if (pe < sizeof(h) || pe > (1ul << 20) || !f.seekg(static_cast<std::streamoff>(pe)) || !f.read(reinterpret_cast<char*>(p), sizeof(p))
      || std::memcmp(p, "PE\0\0", 4) != 0)
      return 0;
   return p[4] | (p[5] << 8);
}

// VPX's standalone player (VPX's windows-standalone download, 10.9 on) has no version in the program: its version is
// the first line of the docs\Changelog.txt it comes with ("VP 10.9.0 Changelog")
bool changelog_version(const fs::path& dir, int v[4])
{
   std::string text;
   if (!read_file(dir / "docs" / "Changelog.txt", text))
      return false;
   const std::string line = trim(text.substr(0, text.find('\n')));
   if (line.rfind("VP ", 0) != 0)
      return false;
   const std::vector<std::string> parts = split(line.substr(3, line.find(' ', 3) - 3), '.');
   if (parts.size() < 3)
      return false;
   for (int i = 0; i < 3; i++)
   {
      if (parts[i].empty() || parts[i].find_first_not_of("0123456789") != std::string::npos)
         return false;
      v[i] = std::atoi(parts[i].c_str());
   }
   v[3] = 0;
   return v[0] > 0;
}

// The VPinballX*.exe programs in a folder. VPMU runs in a 64-bit (x64) one, whatever its name (a front-end may start
// a renamed VPinballX.exe); the newest of those, and the others by kind, for a refusal that says what is there. Its
// version is the program's; VPX's standalone player has none: then the Changelog's, else 0 (not known)
struct VpxExes
{
   fs::path exe;
   int version[4] {};
   std::vector<std::string> x86, arm64, other;
};

bool is_vpx_exe_name(const std::string& name)
{
   const std::string n = lower(name);
   return n.rfind("vpinballx", 0) == 0 && n.size() > 4 && n.substr(n.size() - 4) == ".exe";
}

VpxExes vpx_exes(const fs::path& dir)
{
   VpxExes r;
   for (const fs::path& f : list_dir(dir, false))
   {
      const std::string name = u8(f.filename());
      if (!is_vpx_exe_name(name))
         continue;
      const unsigned machine = pe_machine(f);
      if (machine != pe_x64)
      {
         (machine == pe_x86 ? r.x86 : machine == pe_arm64 ? r.arm64 : r.other).push_back(name);
         continue;
      }
      int fv[4] {};
      if (!plat::file_version(f, fv) && !changelog_version(dir, fv))
         for (int& n : fv)
            n = 0;
      bool newer = r.exe.empty();
      for (int i = 0; i < 4 && !newer; i++)
      {
         if (fv[i] != r.version[i])
         {
            newer = fv[i] > r.version[i];
            break;
         }
      }
      if (newer)
      {
         r.exe = f;
         for (int i = 0; i < 4; i++)
            r.version[i] = fv[i];
      }
   }
   return r;
}

std::string names(const std::vector<std::string>& l)
{
   std::string s;
   for (size_t i = 0; i < l.size(); i++)
      s += (i == 0 ? "" : i + 1 == l.size() ? " and " : ", ") + l[i];
   return s;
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

// macOS: the version in a VPinballX.app's Info.plist
bool plist_version(const fs::path& app, int v[4])
{
   std::string plist;
   if (!read_file(app / "Contents" / "Info.plist", plist))
      return false;
   const size_t k = plist.find("<key>CFBundleShortVersionString</key>");
   const size_t s = k == std::string::npos ? k : plist.find("<string>", k);
   const size_t e = s == std::string::npos ? s : plist.find("</string>", s);
   if (e == std::string::npos)
      return false;
   const std::vector<std::string> parts = split(plist.substr(s + 8, e - s - 8), '.');
   for (size_t i = 0; i < 3 && i < parts.size(); i++)
      v[i] = std::atoi(parts[i].c_str());
   return v[0] > 0;
}
#endif

// The VPX in a folder (macOS: the folder is a VPinballX*.app); false if there is none. One VPMU can not run in
// (32-bit, too old) is one too: its problem says why
bool vpx_at(const fs::path& dir, VpxInstall& in)
{
   in = {};
   in.dir = dir;
#ifdef _WIN32
   const VpxExes e = vpx_exes(dir);
   if (!e.exe.empty())
   {
      in.exe = e.exe;
      for (int i = 0; i < 4; i++)
         in.version[i] = e.version[i];
      if (in.version[0] > 0 && too_old(in.version))
         in.problem = "it is Visual Pinball X " + in.version_text() + ": VPMU needs 10.9 or newer";
      return true;
   }
   if (!e.x86.empty())
      in.problem = names(e.x86) + (e.x86.size() > 1 ? " are" : " is") + " the 32-bit Visual Pinball X: VPMU needs the 64-bit one "
         "(VPX's windows-x64 download: VPinballX_BGFX64.exe or VPinballX_GL64.exe)";
   else if (!e.arm64.empty())
      in.problem = names(e.arm64) + (e.arm64.size() > 1 ? " are" : " is") + " Visual Pinball X for ARM64: VPMU has only a 64-bit "
         "x64 build (VPX's windows-x64 download runs on ARM64 Windows too)";
   else if (!e.other.empty())
      in.problem = names(e.other) + (e.other.size() > 1 ? " are not Windows programs" : " is not a Windows program") + " VPMU can run in";
   else
      return false;
   return true;
#else
   if constexpr (plat::os == plat::Os::MacOS)
   {
      if (lower(u8(dir.extension())) != ".app" || !starts_with_i(u8(dir.filename()), "VPinballX") || !is_dir(dir))
         return false;
      if (plist_version(dir, in.version) && too_old(in.version))
         in.problem = "it is Visual Pinball X " + in.version_text() + ": VPMU needs 10.9 or newer";
      return true;
   }
   for (const char* name : { "VPinballX_BGFX", "VPinballX_GL", "VPinballX" })
   {
      if (!is_file(dir / name))
         continue;
      in.exe = dir / name;
      // an ELF program's class: 2 for 64-bit
      char head[5] {};
      std::ifstream f(in.exe, std::ios::binary);
      f.read(head, 5);
      if (f.gcount() == 5 && std::memcmp(head, "\x7f" "ELF", 4) == 0 && head[4] != 2)
         in.problem = "it is a 32-bit Visual Pinball X: VPMU needs the 64-bit one";
      return true;
   }
   return false;
#endif
}

// A folder that is there, and answers in time
bool dir_answers(const fs::path& dir)
{
   if (dir.empty())
      return false;
   const auto there = look_at_all<bool>({ [dir](const auto&) { return is_dir(dir); } }, answer_time, answer_time);
   return there[0].value_or(false);
}

// Why an install is first, in words
std::string recency_text(int recency)
{
   if (recency < 0)
      return "it is running";
   if (recency == 0)
      return "VPX's last table is in it";
   if (recency < (1 << 30))
      return "VPX's recent tables are in it";
   return {};
}

} // namespace

std::string VpxInstall::version_text() const
{
   if (version[0] == 0)
      return {};
   return std::to_string(version[0]) + "." + std::to_string(version[1]) + "." + std::to_string(version[2]);
}

VpxClues vpx_clues()
{
   VpxClues c;
   auto place = [&c](const fs::path& p, const char* why) {
      if (!p.empty())
         c.places.push_back({ p, why });
   };
   // places read from folders, which may not answer
   using Places = std::vector<std::pair<fs::path, std::string>>;
   auto gather = [&c](const std::vector<std::pair<std::string, Look<Places>>>& from) {
      std::vector<Look<Places>> looks;
      for (const auto& [name, look] : from)
         looks.push_back(look);
      const std::vector<std::optional<Places>> found = look_at_all<Places>(looks, clue_time, clue_time);
      for (size_t i = 0; i < found.size(); i++)
         if (found[i])
            c.places.insert(c.places.end(), found[i]->begin(), found[i]->end());
         else
            c.not_looked.push_back(from[i].first + " (no answer)");
   };
#ifdef _WIN32
   std::string prog = plat::reg_string('U', "Software\\Classes\\.vpx", "");
   if (prog.empty())
      prog = plat::reg_string('M', "Software\\Classes\\.vpx", "");
   if (!prog.empty())
   {
      const std::string exe = exe_from_command(plat::reg_string('C', prog + "\\shell\\open\\command", ""));
      if (!exe.empty())
         place(path_u8(exe).parent_path(), ".vpx files open with it");
   }
   if (std::string rp = plat::reg_string('U', "Software\\Freeware\\Visual PinMame\\globals", "rompath"); !rp.empty())
   {
      rp = rp.substr(0, rp.find(';'));
      fs::path r = path_u8(rp);
      if (!r.has_filename())
         r = r.parent_path();
      place(r.parent_path().parent_path(), "Visual PinMAME's roms folder is in it");
   }
   if (const std::string dll = plat::reg_string('C', "CLSID\\{F389C8B7-144F-4C63-A2E3-246D168F9D39}\\InprocServer32", ""); !dll.empty())
      place(path_u8(dll).parent_path().parent_path(), "Visual PinMAME is in it");
   gather({ { "the desktop's and the Start menu's shortcuts", [](const auto&) {
      Places p;
      for (const fs::path& t : plat::shortcut_targets())
         if (starts_with_i(u8(t.filename()), "VPinballX"))
            p.push_back({ t.parent_path(), "a shortcut starts it" });
      return p;
   } } });
   const std::vector<fs::path> drives = plat::fixed_drives();
   for (const fs::path& drive : drives)
      for (const char* sub : usual_folders)
         place(drive / path_u8(sub), "a usual folder for it");
   // a folder of any name: the ones at each drive's root, and those in the ones named after pinball (a folder of its own for each version)
   for (const fs::path& drive : drives)
      place(drive, "a usual folder for it");
   std::vector<std::pair<std::string, Look<Places>>> named;
   for (const fs::path& drive : drives)
      named.push_back({ u8(drive), [drive](const auto&) {
         Places p;
         for (const fs::path& d : list_dir(drive, true))
            if (const std::string n = lower(u8(d.filename())); n.find("pin") != std::string::npos || n.find("vp") != std::string::npos)
               p.push_back({ d, "a usual folder for it" });
         return p;
      } });
   gather(named);
   for (const char* pf : { "ProgramW6432", "ProgramFiles(x86)" })
      if (const std::string p = plat::env(pf); !p.empty())
         place(path_u8(p) / "Visual Pinball", "a usual folder for it");
#else
   if constexpr (plat::os == plat::Os::MacOS)
   {
      place("/Applications", "the Applications folder");
      place(plat::home() / "Applications", "the Applications folder");
      (void)gather;
   }
   else
   {
      const auto usual_in = [](const fs::path& base) -> Look<Places> {
         return [base](const auto&) {
            Places p;
            for (const fs::path& d : list_dir(base, true))
            {
               const std::string n = u8(d.filename());
               if (starts_with_i(n, "VPinballX") || starts_with_i(n, "vpinball"))
                  p.push_back({ d, "a usual folder for it" });
            }
            return p;
         };
      };
      std::vector<std::pair<std::string, Look<Places>>> from;
      for (const std::string& dir : split(plat::env("PATH"), ':'))
         if (!dir.empty())
            from.push_back({ dir, [dir = path_u8(dir)](const auto&) {
               Places p;
               if (is_file(dir / "VPinballX_BGFX") || is_file(dir / "VPinballX_GL"))
                  p.push_back({ dir, "it is on the PATH" });
               return p;
            } });
      from.push_back({ "the applications menu", [](const auto&) {
         Places p;
         for (const fs::path& t : plat::shortcut_targets())
            if (starts_with_i(u8(t.filename()), "VPinballX"))
               p.push_back({ t.parent_path(), "an entry of the applications menu starts it" });
         return p;
      } });
      from.push_back({ u8(plat::home()), usual_in(plat::home()) });
      from.push_back({ "/opt", usual_in("/opt") });
      gather(from);
   }
#endif
   for (const std::string& r : plat::running_vpx())
      if (const fs::path p = path_u8(r); p.is_absolute())
         c.running.push_back(p);
   // VPX's recent tables and folders, from its settings: the ones chosen in the app first (VPX's -ini files), then the
   // newest version's, the last table first
   std::vector<std::pair<int, fs::path>> inis;
   for (const fs::path& f : chosen_inis())
      inis.push_back({ 1 << 30, f });
   for (const fs::path& d : list_dir(vpx_user_base(), true))
   {
      int ma = 0, mi = 0;
      if (folder_version(u8(d.filename()), ma, mi) && is_file(d / "VPinballX.ini"))
         inis.push_back({ ma * 1000 + mi, d / "VPinballX.ini" });
   }
   std::stable_sort(inis.begin(), inis.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
   for (const auto& [v, file] : inis)
   {
      IniFile ini;
      std::string why;
      if (!read_ini(file, ini, why))
         continue;
      auto add = [&c](const std::string& s) {
         if (const fs::path p = path_u8(trim(s)); p.has_root_path())   // one relative to VPX's folder does not say where that is
            c.recent.push_back(p);
      };
      add(ini.get("Frontend", "LastTable"));
      for (int i = 0; i < 10; i++)
         add(ini.get("RecentDir", "TableFileName" + std::to_string(i)));
      add(ini.get("RecentDir", "LoadDir"));
      for (const std::string& s : split(ini.get("Frontend", "TableFolders"), ';'))
         add(s);
   }
   return c;
}

VpxSearch find_vpx_installs(const VpxClues& clues)
{
   // The places, in the order they count: a running VPX, the folders that hold VPX's recent tables, the others. Each is
   // looked at by itself, all at once, and what they hold is put together after
   enum class Kind { Running, Recent, Other };
   struct Place
   {
      Kind kind;
      fs::path dir;
      int rank;   // Recent: 0 for the last one
   };
   using Found = std::vector<VpxInstall>;
   VpxSearch search;
   search.not_looked = clues.not_looked;
   std::vector<Place> places;
   std::vector<Look<Found>> looks;
   std::set<std::string> taken;
   auto take = [&](Kind kind, const fs::path& dir, int rank, Look<Found> look) {
      if (dir.empty() || !taken.insert(std::to_string(static_cast<int>(kind)) + path_key(dir)).second)
         return;
      if (kind != Kind::Running && plat::on_network(dir))   // another computer may be off, or gone; one VPX runs from is there
      {
         if (const std::string n = u8(dir) + " (on the network)"; std::find(search.not_looked.begin(), search.not_looked.end(), n) == search.not_looked.end())
            search.not_looked.push_back(n);
         return;
      }
      places.push_back({ kind, dir, rank });
      looks.push_back(std::move(look));
   };
   for (const fs::path& exe : clues.running)
   {
      fs::path dir = exe.parent_path();
      if constexpr (plat::os == plat::Os::MacOS)
         for (fs::path p = dir; !p.empty() && p != p.parent_path(); p = p.parent_path())
            if (lower(u8(p.extension())) == ".app")
            {
               dir = p;
               break;
            }
      take(Kind::Running, dir, 0, [dir](const auto&) {
         VpxInstall in;
         if (!is_dir(dir) || !vpx_at(dir, in))
            return Found {};
         in.found_by = "it is running";
         return Found { in };
      });
   }
   for (size_t i = 0; i < clues.recent.size(); i++)
   {
      // a table's folder, or a folder: the VPX first met going up from it
      const fs::path& r = clues.recent[i];
      const fs::path from = iequals(u8(r.extension()), ".vpx") ? r.parent_path() : r;
      take(Kind::Recent, from, static_cast<int>(i), [from](const auto& answered) {
         fs::path p = is_dir(from) ? from : from.parent_path();
         answered();
         for (int depth = 0; depth < 8 && !p.empty(); depth++, p = p.parent_path())
         {
            VpxInstall in;
            if (is_dir(p) && vpx_at(p, in))
            {
               in.found_by = "VPX's recent tables are in it";
               return Found { in };
            }
            if (p == p.parent_path())
               break;
         }
         return Found {};
      });
   }
   for (const auto& [dir, why] : clues.places)
      take(Kind::Other, dir, 0, [dir = dir, why = why](const auto& answered) {
         Found found;
         if (!is_dir(dir))
            return found;
         answered();
         VpxInstall in;
         if (vpx_at(dir, in))
         {
            in.found_by = why;
            found.push_back(in);
         }
         for (const fs::path& d : list_dir(dir, true))
            if (vpx_at(d, in))
            {
               in.found_by = "in a folder VPMU looks in";
               found.push_back(in);
            }
         return found;
      });

   const std::vector<std::optional<Found>> all = look_at_all<Found>(looks, answer_time, vpx_time);
   std::vector<VpxInstall>& out = search.found;
   std::map<std::string, size_t> seen;   // path_key -> index in out: a folder found twice is one, as found first
   for (size_t i = 0; i < places.size(); i++)
   {
      const Place& place = places[i];
      if (!all[i])
      {
         search.not_looked.push_back(u8(place.dir) + " (no answer)");
         continue;
      }
      for (const VpxInstall& in : *all[i])
      {
         const auto [it, fresh] = seen.insert({ path_key(in.dir), out.size() });
         if (fresh)
            out.push_back(in);
         VpxInstall& one = out[it->second];
         if (place.kind != Kind::Other)
            one.recency = std::min(one.recency, place.kind == Kind::Running ? -1 : place.rank);
      }
   }
   // one VPMU runs in first, the newest, the one used last, then as found
   std::stable_sort(out.begin(), out.end(), [](const VpxInstall& a, const VpxInstall& b) {
      if (a.problem.empty() != b.problem.empty())
         return a.problem.empty();
      for (int i = 0; i < 3; i++)
         if (a.version[i] != b.version[i])
            return a.version[i] > b.version[i];
      if (a.recency != b.recency)
         return a.recency < b.recency;
      return a.version[3] > b.version[3];
   });
   return search;
}

VpxSearch find_vpx_installs()
{
   return find_vpx_installs(vpx_clues());
}

fs::path vpx_for_setup(const fs::path& state, std::vector<std::string>& log, std::vector<VpxInstall>* installs)
{
   // a folder known already counts while a VPX is in it. One VPMU does not run in (an older one): only when this computer
   // has no other, and then the setup says why
   enum : int { None, NotForVpmu, Good };
   fs::path not_for_vpmu;
   const std::pair<fs::path, const char*> known[] = {
      { chosen_vpx(), "the one chosen in the VPMU app" },
      { state.empty() ? fs::path() : path_u8(read_keys(state)["vpx"]), "the one VPMU's setup installed for before" },
   };
   for (const auto& [dir, how] : known)
   {
      if (dir.empty())
         continue;
      const auto there = look_at_all<int>({ [dir = dir](const auto&) -> int {
         VpxInstall in;
         if (!is_dir(dir) || !vpx_at(dir, in) || in.exe.empty())
            return None;
         return in.problem.empty() ? Good : NotForVpmu;
      } }, clue_time, clue_time);
      if (there[0].value_or(None) == Good)
      {
         log.push_back(std::string(how) + ": " + u8(dir));
         return dir;
      }
      if (there[0].value_or(None) == NotForVpmu && not_for_vpmu.empty())
         not_for_vpmu = dir;
      log.push_back(std::string(how) + (!there[0] ? " does not answer: " : *there[0] == None ? " has no Visual Pinball X now: " : " is not one VPMU runs in: ") + u8(dir));
   }
   const VpxSearch search = find_vpx_installs();
   for (const VpxInstall& in : search.found)
      log.push_back("found: " + u8(in.dir) + (in.version_text().empty() ? std::string() : " (" + in.version_text() + ")") + "; " + in.found_by
         + (in.recency == 0 ? " (the last one)" : "") + (in.problem.empty() ? std::string() : "; " + in.problem));
   for (const std::string& n : search.not_looked)
      log.push_back("not looked in: " + n);
   if (installs)
      *installs = search.found;
   for (const VpxInstall& in : search.found)
      if (in.problem.empty())
         return in.dir;
   if (!not_for_vpmu.empty())
      return not_for_vpmu;
   // one VPMU could run in, were it newer (the setup's page says why not), not a 32-bit one
   for (const VpxInstall& in : search.found)
      if (!in.exe.empty())
         return in.dir;
   return {};
}

bool vpx_in_folder(const fs::path& dir0, VpxInstall& found, std::string& why)
{
   const fs::path dir = dir0.lexically_normal();
   if (dir.empty() || !is_dir(dir))
   {
      why = u8(dir0) + " is not a folder";
      return false;
   }
   // the folder itself, a folder in it (macOS: the VPinballX*.app in it), or a folder it is in (its Tables folder)
   std::vector<fs::path> tries { dir };
   for (const fs::path& d : list_dir(dir, true))
      tries.push_back(d);
   fs::path up = dir.parent_path();
   for (int i = 0; i < 3 && !up.empty() && up != up.parent_path(); i++, up = up.parent_path())
      tries.push_back(up);
   VpxInstall bad;
   for (const fs::path& t : tries)
   {
      VpxInstall in;
      if (!vpx_at(t, in))
         continue;
      if (in.problem.empty())
      {
         in.found_by = "you chose it";
         found = in;
         return true;
      }
      if (bad.dir.empty())
         bad = in;
   }
   if (!bad.dir.empty())
      why = u8(bad.dir) + ": " + bad.problem;
   else if (is_file(dir / "VPinballX.ini"))
      why = u8(dir) + " is Visual Pinball X's settings folder (it holds VPinballX.ini): choose the folder its program is in"
#ifdef _WIN32
         " (the one with VPinballX_BGFX64.exe)"
#endif
         ;
   else
      why = "there is no Visual Pinball X in " + u8(dir);
   return false;
}

std::string vpx_from_text(const Vpx& x)
{
   switch (x.app_from)
   {
   case VpxFrom::CommandLine: return "named on the command line";
   case VpxFrom::Chosen: return "you chose it";
   case VpxFrom::Setup: return "VPMU's setup installed VPMU for it" + (x.app_why.empty() ? std::string() : "; " + x.app_why);
   case VpxFrom::Found: return "found: " + x.app_why;
   default: return x.app_why;
   }
}

fs::path settings_file()
{
   if (const std::string s = plat::env("VPMU_SETTINGS"); !s.empty())
      return path_u8(s);
   if constexpr (plat::os == plat::Os::Windows)
      return plat::local_appdata().empty() ? fs::path() : plat::local_appdata() / "VPMU" / "settings.ini";
   else if constexpr (plat::os == plat::Os::MacOS)
      return plat::home() / "Library" / "Application Support" / "VPMU" / "settings.ini";
   else
   {
      const std::string xdg = plat::env("XDG_CONFIG_HOME");
      return (xdg.empty() ? plat::home() / ".config" : path_u8(xdg)) / "VPMU" / "settings.ini";
   }
}

fs::path chosen_vpx()
{
   const fs::path f = settings_file();
   if (f.empty())
      return {};
   const std::string s = read_keys(f)["vpx-app"];
   return s.empty() ? fs::path() : path_u8(s);
}

namespace
{

// VPMU's own settings, changed: change() gets them as they are, and they are written back
bool change_settings(const std::function<void(std::map<std::string, std::string>&)>& change, std::string& error)
{
   const fs::path f = settings_file();
   if (f.empty())
   {
      error = "there is no folder for VPMU's settings";
      return false;
   }
   std::map<std::string, std::string> keys = read_keys(f);
   change(keys);
   std::string text;
   for (const auto& [k, v] : keys)
      text += k + "=" + v + "\n";
   std::error_code ec;
   fs::create_directories(f.parent_path(), ec);
   if (!write_file(f, text))
   {
      error = u8(f) + " could not be written";
      return false;
   }
   return true;
}

// The key of the n-th settings file chosen (1, 2, ...)
std::string ini_key(size_t n)
{
   return "vpx-ini-" + std::to_string(n);
}

} // namespace

bool choose_vpx(const fs::path& dir, std::string& error)
{
   return change_settings([&dir](std::map<std::string, std::string>& keys) {
      if (dir.empty())
         keys.erase("vpx-app");
      else
         keys["vpx-app"] = u8(dir);
   }, error);
}

std::vector<fs::path> chosen_inis()
{
   std::vector<fs::path> out;
   const fs::path f = settings_file();
   if (f.empty())
      return out;
   const std::map<std::string, std::string> keys = read_keys(f);
   for (size_t n = 1;; n++)
   {
      const auto it = keys.find(ini_key(n));
      if (it == keys.end())
         break;
      if (!trim(it->second).empty())
         out.push_back(path_u8(trim(it->second)));
   }
   return out;
}

bool choose_inis(const std::vector<fs::path>& files, std::string& error)
{
   return change_settings([&files](std::map<std::string, std::string>& keys) {
      for (auto it = keys.begin(); it != keys.end();)
         it = it->first.rfind("vpx-ini-", 0) == 0 ? keys.erase(it) : std::next(it);
      for (size_t i = 0; i < files.size(); i++)
         keys[ini_key(i + 1)] = u8(files[i]);
   }, error);
}

fs::path chosen_sets()
{
   const fs::path f = settings_file();
   if (f.empty())
      return {};
   const std::string s = read_keys(f)["sets-folder"];
   return s.empty() ? fs::path() : path_u8(s);
}

bool choose_sets(const fs::path& dir, std::string& error)
{
   return change_settings([&dir](std::map<std::string, std::string>& keys) {
      if (dir.empty())
         keys.erase("sets-folder");
      else
         keys["sets-folder"] = u8(dir);
   }, error);
}

SetsFolder sets_folder(const Vpx& x, const fs::path& dir)
{
   SetsFolder s;
   if (dir.empty())
      return s;
   s.dir = dir;
   s.there = is_dir(dir);
   const std::string key = path_key(dir);
   for (const TableFolder& t : x.tables)
      if (!t.roms.empty() && path_key(t.roms) == key)
      {
         s.loads = "The table " + t.name() + " loads its sets from there only.";
         return s;
      }
   for (const fs::path& r : x.pinmame.rom_folders())
      if (path_key(r) == key)
      {
         s.loads = x.tables_with_roms() > 0 ? "The tables without a roms folder of their own load their sets from there." : "VPMU loads its sets from there.";
         return s;
      }
   // a table's that the search for tables did not find
   fs::path roms = dir.lexically_normal();
   if (!roms.has_filename())
      roms = roms.parent_path();
   const fs::path pinmame = roms.parent_path(), table = pinmame.parent_path();
   if (iequals(u8(roms.filename()), "roms") && iequals(u8(pinmame.filename()), "pinmame"))
   {
      const std::vector<fs::path> files = list_dir(table, false);
      if (std::any_of(files.begin(), files.end(), [](const fs::path& f) { return iequals(u8(f.extension()), ".vpx"); }))
         s.loads = "The table in " + u8(table) + " loads its sets from there only.";
   }
   return s;
}

bool pinmame_for_roms(const fs::path& dir, fs::path& pinmame, std::string& why)
{
   fs::path d = dir.lexically_normal();
   if (!d.has_filename())   // written with a slash at its end
      d = d.parent_path();
   if (!is_dir(d))
   {
      why = u8(dir) + " is not there";
      return false;
   }
   // the name as the library asks for it: on Linux a folder called Roms is another one
   if (iequals(u8(d.filename()), "roms") && d.has_parent_path() && is_dir(d.parent_path() / "roms"))
      pinmame = d.parent_path();
   else if (is_dir(d / "roms"))
      pinmame = d;
   else if (const std::vector<fs::path> files = list_dir(d, false); std::any_of(files.begin(), files.end(), [](const fs::path& f) {
               const std::string n = lower(u8(f.filename()));
               return n.size() > 4 && n.find("pinmame") != std::string::npos && n.compare(n.size() - 4, 4, ".dll") == 0;
            }))
      pinmame = d;   // PinMAME's own folder, before its first set
   else
   {
      why = "VPMU loads its sets from a folder called roms: choose that folder, or the one that holds it. " + u8(d) + " is neither";
      return false;
   }
   return true;
}

bool settings_file_ok(const fs::path& file, std::string& why)
{
   if (file.empty())
   {
      why = "no file named";
      return false;
   }
   if (is_dir(file))
   {
      why = u8(file) + " is a folder: choose the settings file in it (VPinballX.ini, or the file VPX is started with -ini)";
      return false;
   }
   if (!is_file(file))
   {
      why = u8(file) + " is not there";
      return false;
   }
   IniFile ini;
   if (!read_ini(file, ini, why))
   {
      why = u8(file) + ": " + why;
      return false;
   }
   return true;
}

fs::path ini_option(const std::vector<std::string>& args, const fs::path& start_dir)
{
   // the last -ini counts, as VPX takes them in turn; its value is a path as VPX reads one (spaces and quotes trimmed)
   fs::path found;
   for (size_t i = 0; i + 1 < args.size(); i++)
      if (iequals(args[i], "-ini") || iequals(args[i], "/ini"))
      {
         std::string v = trim(args[++i]);
         if (v.size() >= 2 && v.front() == '"' && v.back() == '"')
            v = v.substr(1, v.size() - 2);
         if (!v.empty())
            found = path_u8(v);
      }
   if (found.empty())
      return {};
   if (found.is_relative())
   {
      if (start_dir.empty())
         return {};
      found = start_dir / found;
   }
   return found.lexically_normal();
}

std::vector<std::pair<fs::path, std::string>> started_with_ini(const fs::path& app)
{
   std::vector<std::pair<fs::path, std::string>> out;
   if (app.empty())
      return out;
   // a program of that VPX: in its folder (macOS: in its VPinballX.app)
   const std::string app_key = path_key(app);
   auto in_app = [&app_key](const fs::path& exe) {
      if constexpr (plat::os == plat::Os::MacOS)
      {
         const std::string k = path_key(exe);
         return k.size() > app_key.size() && k.compare(0, app_key.size(), app_key) == 0 && k[app_key.size()] == '/';
      }
      else
         return !exe.empty() && path_key(exe.parent_path()) == app_key;
   };
   auto add = [&out](const fs::path& f, const std::string& how) {
      if (f.empty())
         return;
      for (const auto& [g, h] : out)
         if (path_key(g) == path_key(f))
            return;
      out.push_back({ f, how });
   };
   for (const plat::Started& s : plat::running_vpx_commands())
      if (!s.args.empty() && in_app(path_u8(s.args[0])))
         add(ini_option(std::vector<std::string>(s.args.begin() + 1, s.args.end()), s.dir), "the running Visual Pinball X was started with it");
   for (const plat::Shortcut& s : plat::shortcuts())
      if (in_app(s.target))
         add(ini_option(s.args, s.dir.empty() ? s.target.parent_path() : s.dir),
            "a shortcut starts Visual Pinball X with it: " + u8(s.link.stem()));
   return out;
}

fs::path own_ini(const fs::path& app, const fs::path& user, const int version[4])
{
   if (!user.empty() && is_file(user / "VPinballX.ini"))
      return user / "VPinballX.ini";
   if (plat::os != plat::Os::Windows || app.empty() || !is_file(app / "VPinballX.ini"))
      return {};
   const fs::path beside = app / "VPinballX.ini";
   if (user.empty() || is_dir(user))
      return beside;
   // VPX makes its user folder at its first start, and brings an older version's settings into it, or this file; but a
   // file without a version is the user's own, and VPX goes by it where it is (from build 7564 of 10.9 on)
   const bool keeps = version[0] == 0 || version[0] > 10 || version[1] > 9 || version[2] > 0 || version[3] == 0 || version[3] >= 7564;
   IniFile ini;
   std::string why;
   return keeps && read_ini(beside, ini, why) && ini.get("Version", "VPinball").empty() ? beside : fs::path();
}

namespace
{

// A folder a settings file names: relative to VPX's program folder, as VPX takes it, unless it is a full path
std::string setting_folder(const std::string& s, const fs::path& app)
{
   if (s.empty() || app.empty())
      return s;
   const fs::path p = path_u8(s);
   return p.is_absolute() || p.has_root_path() ? s : u8((app / p).lexically_normal());
}

// The settings files VPX starts with (Vpx::settings), and where they come from: given (the command line's), else
// chosen in the app, else the ones VPX's shortcuts and a running VPX name, then VPX's own
std::vector<SettingsFile> settings_files(const fs::path& app, const fs::path& vpx_ini, const std::vector<fs::path>& given, IniFrom& from)
{
   std::vector<SettingsFile> out;
   auto add = [&out, &app](const fs::path& f, const std::string& how) {
      for (const SettingsFile& s : out)
         if (path_key(s.file) == path_key(f))
            return;
      SettingsFile s;
      s.file = f;
      s.from = how;
      s.exists = is_file(f);
      IniFile ini;
      if (s.exists && read_ini(f, ini, s.error))
      {
         s.vpmu_enable = ini.get("Plugin.VPMU", "Enable");
         s.vpmu_pinmame = setting_folder(ini.get("Plugin.VPMU", "PinMAMEPath"), app);
         s.vpx_pinmame = setting_folder(ini.get("Plugin.PinMAME", "PinMAMEPath"), app);
      }
      out.push_back(s);
   };
   from = IniFrom::Vpx;
   const std::vector<fs::path> chosen = given.empty() ? chosen_inis() : std::vector<fs::path>();
   if (!given.empty() || !chosen.empty())
   {
      from = given.empty() ? IniFrom::Chosen : IniFrom::CommandLine;
      for (const fs::path& f : given.empty() ? chosen : given)
         add(f, given.empty() ? "you chose it" : "named on the command line");
      return out;
   }
   // found: looked at by itself, as the shortcuts may be on a drive or a server that does not answer
   const auto found = look_at_all<std::vector<std::pair<fs::path, std::string>>>({ [app](const auto&) { return started_with_ini(app); } }, clue_time, clue_time);
   if (found[0])
      for (const auto& [f, how] : *found[0])
      {
         from = IniFrom::Found;
         add(f, how);
      }
   if (!vpx_ini.empty())
      add(vpx_ini, std::string("Visual Pinball X's own") + (path_key(vpx_ini.parent_path()) == path_key(app) ? ", beside its program" : "")
         + (from == IniFrom::Found ? ", when it starts without -ini" : ""));
   return out;
}

} // namespace

std::vector<fs::path> Vpx::setting_files() const
{
   std::vector<fs::path> out;
   for (const SettingsFile& s : settings)
      if (s.exists)
         out.push_back(s.file);
   return out;
}

std::vector<fs::path> settings_for_setup(const fs::path& app)
{
   // VPX's user folder as the setup takes it: by VPX's version, else (VPX's standalone player without a version) the
   // newest 10.9 or later that has a VPinballX.ini
   fs::path user;
   VpxInstall in;
   if (!app.empty() && vpx_at(app, in) && in.version[0] > 0)
      user = vpx_user_base() / (std::to_string(in.version[0]) + "." + std::to_string(in.version[1]));
   else if (!app.empty())
      user = newest_user_dir();
   IniFrom from;
   std::vector<fs::path> out;
   for (const SettingsFile& s : settings_files(app, own_ini(app, user, in.version), {}, from))
      if (s.exists)
         out.push_back(s.file);
   return out;
}

namespace
{

// The VPMU plugin folders in a plugins folder, in the order VPX meets them
void find_vpmu_plugins(const fs::path& base, std::vector<fs::path>& found, std::vector<fs::path>& entries, std::vector<fs::path>& other)
{
   for (const fs::path& d : list_dir(base, true))
   {
      if (is_vpmu_plugin(d))
      {
         found.push_back(vpmu_folder(d));
         entries.push_back(d);
      }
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
      p.from = "[Plugin.VPMU] PinMAMEPath in " + (x.ini.empty() ? std::string("VPinballX.ini") : u8(x.ini.filename()));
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

bool TableFolder::has(const std::string& set) const
{
   return std::find(sets.begin(), sets.end(), lower(set)) != sets.end();
}

bool Vpx::portable() const
{
   return !vpx_ini.empty() && !app.empty() && path_key(vpx_ini.parent_path()) == path_key(app);
}

int Vpx::tables_with_roms() const
{
   return static_cast<int>(std::count_if(tables.begin(), tables.end(), [](const TableFolder& t) { return !t.roms.empty(); }));
}

bool Vpx::sets_with_tables() const
{
   const int with = tables_with_roms();
   return with > 0 && with * 2 >= static_cast<int>(tables.size());
}

namespace
{

// A table's folder: its own roms folder and the sets in it
TableFolder table_at(const fs::path& dir)
{
   TableFolder t;
   t.dir = dir;
   if (const fs::path pm = find_ci_dir(dir, "pinmame"); !pm.empty())
      if (const fs::path r = find_ci_dir(pm, "roms"); !r.empty())
      {
         t.roms = r;
         for (const fs::path& e : list_dir(r, false))
         {
            const std::string ext = lower(u8(e.extension()));
            if (ext == ".zip" || ext == ".7z")
               t.sets.push_back(lower(u8(e.stem())));
         }
         for (const fs::path& e : list_dir(r, true))
            t.sets.push_back(lower(u8(e.filename())));
      }
   return t;
}

// The tables in a folder and, depth levels down, in its subfolders; a folder holding a .vpx is a table's and is not
// looked into further, but for the folder looked in itself (`top`): a Tables folder may hold a table or two of its
// own beside the folders of the others. budget: folders looked at (a settings folder that is a drive's root is not
// walked through). Only folders are listed: no .vpx and no set is read
void tables_in(const fs::path& dir, int depth, int& budget, std::vector<TableFolder>& out, bool top = true)
{
   if (budget <= 0)
      return;
   budget--;
   const std::vector<fs::path> files = list_dir(dir, false);
   if (std::any_of(files.begin(), files.end(), [](const fs::path& f) { return iequals(u8(f.extension()), ".vpx"); }))
   {
      out.push_back(table_at(dir));
      if (!top)
         return;
   }
   if (depth > 0)
      for (const fs::path& d : list_dir(dir, true))
         if (const std::string n = u8(d.filename()); !n.empty() && n[0] != '.' && !iequals(n, "pinmame"))
            tables_in(d, depth - 1, budget, out, false);
}

} // namespace

std::vector<TableFolder> find_tables(const fs::path& app, const fs::path& user, const std::vector<fs::path>& inis, std::vector<std::string>* not_looked)
{
   // where they are, each folder once, as deep as the deepest of its mentions
   std::vector<std::pair<fs::path, int>> from;
   std::vector<fs::path> recent;   // the folders of VPX's recent tables
   auto add = [&from](const fs::path& dir, int depth) {
      if (dir.empty())
         return;
      for (auto& [d, deep] : from)
         if (path_key(d) == path_key(dir))
         {
            deep = std::max(deep, depth);
            return;
         }
      from.push_back({ dir, depth });
   };
   for (const fs::path& base : { app, user })
      if (!base.empty())
         add(find_ci_dir(base, "Tables"), 3);
   for (const fs::path& ini_file : inis)
   {
      IniFile ini;
      std::string why;
      if (ini_file.empty() || !read_ini(ini_file, ini, why))
         continue;
      auto table_file = [&](const std::string& s) {
         if (const fs::path p = path_u8(trim(s)); !trim(s).empty() && p.has_parent_path())
         {
            add(p.parent_path(), 0);
            recent.push_back(p.parent_path());
         }
      };
      table_file(ini.get("Frontend", "LastTable"));
      for (int i = 0; i < 10; i++)
         table_file(ini.get("RecentDir", "TableFileName" + std::to_string(i)));
      for (const std::string& s : split(ini.get("Frontend", "TableFolders"), ';'))
         if (!trim(s).empty())
            add(path_u8(setting_folder(trim(s), app)), 3);
      if (const std::string s = trim(ini.get("RecentDir", "LoadDir")); !s.empty())
         add(path_u8(s), 1);
   }
   // the folder a recent table's folder is in, one level down: the tables beside it, which VPX has not opened lately (a
   // collection copied from another computer). Not for a table that lies in a folder looked through already
   for (const fs::path& t : recent)
      if (std::none_of(from.begin(), from.end(), [&t](const auto& f) { return f.second > 0 && path_key(f.first) == path_key(t); })
         && !t.parent_path().relative_path().empty())   // not a drive's root
         add(t.parent_path(), 1);
   // each looked at by itself: one on a server that is gone leaves the others' tables
   using Tables = std::vector<TableFolder>;
   std::vector<Look<Tables>> looks;
   for (const auto& [dir, depth] : from)
      looks.push_back([dir = dir, depth = depth](const auto& answered) {
         Tables found;
         if (!is_dir(dir))
            return found;
         answered();
         int budget = 4000;
         tables_in(dir, depth, budget, found);
         return found;
      });
   const std::vector<std::optional<Tables>> all = look_at_all<Tables>(looks, answer_time, tables_time);
   std::vector<TableFolder> out;
   std::set<std::string> seen;
   for (size_t i = 0; i < all.size(); i++)
   {
      if (!all[i])
      {
         if (not_looked)
            not_looked->push_back(u8(from[i].first) + " (no answer)");
         continue;
      }
      for (const TableFolder& t : *all[i])
         if (seen.insert(path_key(t.dir)).second)
            out.push_back(t);
   }
   std::sort(out.begin(), out.end(), [](const TableFolder& a, const TableFolder& b) { return lower(a.name()) < lower(b.name()); });
   return out;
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

fs::path vpmu_folder(const fs::path& dir)
{
   const fs::path lib = path_u8(cfg_value(dir / "plugin.cfg", "libraries", library_key()));
   return lib.is_absolute() && is_file(lib) ? lib.parent_path() : dir;
}

fs::path pinmame_in(const fs::path& app)
{
   if (!app.empty())
      for (const fs::path& d : list_dir(app, true))
         if (const std::string n = lower(u8(d.filename())); (n == "vpinmame" || n == "pinmame" || n == "visual pinmame") && is_dir(d / "roms"))
            return d;
   return {};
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

Vpx locate_vpx(const Overrides& o, bool others)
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

   // VPX's program folder: the command line's; else the one the user chose in the app; else the one VPMU's setup
   // installed for; else the best one found on this computer, which is searched only then (others: anyway). With a
   // folder given on the command line (the installers' tests), the computer's own VPX is not looked for
   x.app_given = !o.app.empty();
   fs::path app = o.app;
   if (!app.empty())
      x.app_from = VpxFrom::CommandLine;
   const bool search = o.app.empty() && o.user.empty();
   if (app.empty() && search)
   {
      if (const fs::path c = chosen_vpx(); !c.empty())
      {
         if (dir_answers(c))
         {
            app = c;
            x.app_from = VpxFrom::Chosen;
         }
         else
            x.app_why = "the folder you chose is not there now: " + u8(c);
      }
   }
   if (app.empty())
   {
      const std::string s = x.setup.get("vpx");
      if (!s.empty() && dir_answers(path_u8(s)))
      {
         app = path_u8(s);
         x.app_from = VpxFrom::Setup;
      }
   }
   if (search && (app.empty() || others))
   {
      VpxSearch s = find_vpx_installs();
      x.installs = std::move(s.found);
      x.not_looked = std::move(s.not_looked);
      x.searched = true;
   }
   if (app.empty() && !x.installs.empty())
   {
      const VpxInstall& best = x.installs.front();
      app = best.dir;
      x.app_from = VpxFrom::Found;
      std::string why = best.recency < (1 << 30) ? recency_text(best.recency) : best.found_by;
      int usable = 0;
      const VpxInstall* next = nullptr;
      for (const VpxInstall& in : x.installs)
         if (in.problem.empty() && usable++ == 1)
            next = &in;
      if (next)
      {
         bool newer = false;
         for (int i = 0; i < 3 && !newer; i++)
            if (best.version[i] != next->version[i])
               newer = best.version[i] > next->version[i];
         why += " (" + std::to_string(usable) + " found: this is the "
            + (newer ? "newest" : best.recency < next->recency ? (best.recency < 0 ? "one running" : "one used last") : "first found") + ")";
      }
      x.app_why = (x.app_why.empty() ? std::string() : x.app_why + "; ") + why;
   }
   int found_version[4] {};   // with its build, which x.version does not have
#ifdef _WIN32
   if (!app.empty())
   {
      x.app = app;
      x.app_root = app;
      x.app_plugins = app / "plugins";
      VpxInstall in;
      if (!vpx_at(app, in))
         x.app_problem = is_file(app / "VPinballX.ini")
            ? "it is Visual Pinball X's settings folder (it holds VPinballX.ini), not the folder its program is in (the one with VPinballX_BGFX64.exe)"
            : "there is no Visual Pinball X in it";
      else
      {
         x.exe = in.exe;
         for (int i = 0; i < 3; i++)
            x.version[i] = in.version[i];
         std::copy(in.version, in.version + 4, found_version);
         x.app_problem = in.problem;
      }
   }
#else
   if (!app.empty())
   {
      set_app(x, app);
      VpxInstall in;
      if (vpx_at(app, in))
      {
         for (int i = 0; i < 3; i++)
            x.version[i] = in.version[i];
         if constexpr (plat::os == plat::Os::Linux)
            x.app_problem = in.problem;
      }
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
   // Windows: a VPX without a version is VPX's standalone player without its Changelog, 10.9 or newer
   const bool standalone = plat::os == plat::Os::Windows && !x.exe.empty() && !x.version_known();
   if (x.user.empty())
      x.user = newest_user_dir();
   x.vpx_ini = own_ini(x.app, x.user, found_version);
   if ((plat::os != plat::Os::Windows || standalone) && !x.version_known() && !x.user.empty())
   {
      int ma = 0, mi = 0;
      if (folder_version(u8(x.user.filename()), ma, mi))
      {
         x.version[0] = ma;
         x.version[1] = mi;
      }
   }

   // its settings: the files VPX starts with (its own, or those -ini names); VPMU goes by the first one that is there
   x.settings = settings_files(x.app, x.vpx_ini, o.inis, x.ini_from);
   for (const SettingsFile& s : x.settings)
      if (s.exists)
      {
         x.ini = s.file;
         x.vpmu_enable = s.vpmu_enable;
         x.vpmu_pinmame = s.vpmu_pinmame;
         x.vpx_pinmame = s.vpx_pinmame;
         break;
      }
   find_pinmame(x);
   x.tables = find_tables(x.app, x.user, x.setting_files(), &x.tables_not_looked);
   x.sets = sets_folder(x, chosen_sets());

   // the VPMU copies, in VPX's order: its program folder's plugins, then the user folder's
   if (!x.app_plugins.empty())
      find_vpmu_plugins(x.app_plugins, x.plugins, x.plugin_entries, x.other_ids);
   if (!x.user.empty())
      find_vpmu_plugins(x.user / "plugins", x.plugins, x.plugin_entries, x.other_ids);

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
