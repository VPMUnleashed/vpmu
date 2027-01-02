// license:BSD-3-Clause

// VPMU app: tests of finding Visual Pinball X, choosing it, its tables, where Add a game puts a set, custom sets (which version a
// table plays, where one goes, removing one), VPMU's roms folder, the viewer
// Watch starts, and the update's download and checks, on scratch folders.
// Built with -DVPMU_APP_TESTS=ON (a test build: it reads a release from a folder). It changes nothing outside
// VPMU_TEST_DIR, which it needs:
//    VPMU_TEST_DIR       an empty scratch folder
//    VPMU_TEST_VPX_NEW   Windows: a 64-bit VPinballX*64.exe, 10.9 or newer
//    VPMU_TEST_VPX_OLD   Windows: one older than VPMU_TEST_VPX_NEW (its version, or its revision), 10.9 or newer
//    VPMU_TEST_NOT_VPX   Windows: any 64-bit program older than 10.9 by its version (a VPX 10.8.1, or one standing in for it)
//    VPMU_TEST_NETWORK   1: also asks GitHub for the latest release and downloads its file for this system (nothing
//                        is installed)
#include "checks.h"
#include "common.h"
#include "customs.h"
#include "library.h"
#include "looks.h"
#include "platform.h"
#include "sha256.h"
#include "update.h"
#include "vpx.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <tuple>

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#endif

namespace
{

int failures = 0, passes = 0;

void check(bool ok, const std::string& what)
{
   std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
   (ok ? passes : failures)++;
}

void set_env(const char* name, const std::string& value)
{
#ifdef _WIN32
   _putenv_s(name, value.c_str());
#else
   if (value.empty())
      unsetenv(name);
   else
      setenv(name, value.c_str(), 1);
#endif
}

// the condition first, then its text (which may show what the condition's call returned)
#define CHECK(cond, text) do { const bool ok_ = (cond); check(ok_, text); } while (0)

bool contains(const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; }

std::string order(const std::vector<VpxInstall>& list)
{
   std::string s;
   for (const VpxInstall& in : list)
      s += (s.empty() ? "" : " ") + u8(in.dir.filename());
   return s;
}

void copy_to(const fs::path& from, const fs::path& to)
{
   std::error_code ec;
   fs::create_directories(to.parent_path(), ec);
   fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
   if (ec)
   {
      std::printf("FAIL could not copy %s: %s\n", u8(from).c_str(), ec.message().c_str());
      std::exit(2);
   }
}

void mkdir(const fs::path& p)
{
   std::error_code ec;
   fs::create_directories(p, ec);
}

// Only a Windows program's header, for a machine (0x14c x86, 0x8664 x64, 0xaa64 ARM64): no version in it
std::string pe_header(unsigned machine)
{
   std::string h(0x46, '\0');
   h[0] = 'M';
   h[1] = 'Z';
   h[0x3c] = 0x40;
   h.replace(0x40, 4, std::string("PE\0\0", 4));
   h[0x44] = static_cast<char>(machine & 0xff);
   h[0x45] = static_cast<char>(machine >> 8);
   return h;
}

// A VPX of each kind in root: new1, new2 (the newest version), old (an older one), x32 (32-bit only), tooold (older
// than 10.9), empty (none); Windows also: renamed (a 64-bit one named VPinballX.exe), arm64, standalone (VPX's
// standalone player: a 64-bit program without a version, and its docs\Changelog.txt), noversion (the same without the
// Changelog); settings (VPX's settings folder: a VPinballX.ini, no program)
void make_vpx_folders(const fs::path& root)
{
   mkdir(root / "settings");
   write_file(root / "settings" / "VPinballX.ini", "[Standalone]\r\n");
#ifdef _WIN32
   const fs::path fresh = path_u8(plat::env("VPMU_TEST_VPX_NEW")), old = path_u8(plat::env("VPMU_TEST_VPX_OLD")),
      not_vpx = path_u8(plat::env("VPMU_TEST_NOT_VPX"));
   if (!is_file(fresh) || !is_file(old) || !is_file(not_vpx))
   {
      std::printf("FAIL VPMU_TEST_VPX_NEW, VPMU_TEST_VPX_OLD and VPMU_TEST_NOT_VPX must name programs\n");
      std::exit(2);
   }
   copy_to(fresh, root / "new1" / "VPinballX_BGFX64.exe");
   copy_to(fresh, root / "new2" / "VPinballX_BGFX64.exe");
   copy_to(old, root / "old" / "VPinballX64.exe");
   copy_to(not_vpx, root / "tooold" / "VPinballX64.exe");
   copy_to(fresh, root / "renamed" / "VPinballX.exe");
   for (const auto& [dir, name, machine] : { std::tuple { "x32", "VPinballX_GL.exe", 0x14cu }, std::tuple { "arm64", "VPinballX_BGFX.exe", 0xaa64u },
           std::tuple { "standalone", "VPinballX_BGFX64.exe", 0x8664u }, std::tuple { "noversion", "VPinballX_BGFX64.exe", 0x8664u } })
   {
      mkdir(root / dir);
      write_file(root / dir / name, pe_header(machine));
   }
   mkdir(root / "standalone" / "docs");
   write_file(root / "standalone" / "docs" / "Changelog.txt", "VP 10.9.0 Changelog\r\n------------------------\r\n");
#else
   // Linux: the ELF class says 64- or 32-bit; there is no version to read
   const std::string elf64("\x7f" "ELF\x02\x01\x01", 7), elf32("\x7f" "ELF\x01\x01\x01", 7);
   for (const char* d : { "new1", "new2", "old" })
   {
      mkdir(root / d);
      write_file(root / d / "VPinballX_BGFX", elf64);
   }
   mkdir(root / "x32");
   write_file(root / "x32" / "VPinballX_BGFX", elf32);
#endif
   mkdir(root / "empty");
   mkdir(root / "new2" / "Tables" / "Williams");
   write_file(root / "new2" / "Tables" / "Williams" / "a table.vpx", "x");
}

void test_finding(const fs::path& root)
{
   const fs::path vpx = root / "vpx";
   make_vpx_folders(vpx);
   VpxClues c;
   for (const char* d : { "empty", "x32", "tooold", "old", "new1", "new2" })
      c.places.push_back({ vpx / d, "a usual folder for it" });

   std::vector<VpxInstall> l = find_vpx_installs(c).found;
#ifdef _WIN32
   CHECK(order(l) == "new1 new2 old tooold x32", "the newest first, then in the order found; too old and 32-bit last: " + order(l));
   CHECK(l.size() == 5 && contains(l[3].problem, "10.9 or newer") && contains(l[4].problem, "32-bit"), "32-bit and too old say why");
   CHECK(l.size() == 5 && std::equal(l[0].version, l[0].version + 4, l[1].version) && !std::equal(l[0].version, l[0].version + 4, l[2].version),
      "versions read: " + (l.empty() ? std::string() : l[0].version_text()));
#else
   CHECK(order(l) == "old new1 new2 x32", "usable ones in the order found, 32-bit last: " + order(l));
#endif

   // the one used last wins a tie of versions: VPX's last table is in new2 (two folders down)
   c.recent = { vpx / "new2" / "Tables" / "Williams" / "a table.vpx" };
   l = find_vpx_installs(c).found;
#ifdef _WIN32
   CHECK(order(l) == "new2 new1 old tooold x32", "the one VPX's recent tables are in first, of the newest: " + order(l));
#else
   CHECK(order(l) == "new2 old new1 x32", "the one VPX's recent tables are in first: " + order(l));
#endif
   CHECK(!l.empty() && l[0].recency == 0, "its recency is the last table's");

   // a running VPX wins over the recent tables
   c.running = { vpx / "new1" / "VPinballX_BGFX64.exe" };
#ifndef _WIN32
   c.running = { vpx / "new1" / "VPinballX_BGFX" };
#endif
   l = find_vpx_installs(c).found;
   CHECK(!l.empty() && u8(l[0].dir.filename()) == "new1" && l[0].recency < 0, "a running VPX first: " + order(l));

#ifdef _WIN32
   // an older version is not picked for being used last; of one version (an older revision), the one used last is
   c.running.clear();
   c.recent = { vpx / "old" / "x.vpx" };
   l = find_vpx_installs(c).found;
   if (l.size() == 5 && l[2].version_text() == l[0].version_text())
      CHECK(order(l) == "old new1 new2 tooold x32", "of one version, the one used last first, an older revision too: " + order(l));
   else
      CHECK(order(l) == "new1 new2 old tooold x32", "the newest is first even when an older one was used last: " + order(l));
#endif

   // a folder they are all in (a drive's root): each of them is found
   c = {};
   c.places = { { vpx, "a usual folder for it" } };
   l = find_vpx_installs(c).found;
   CHECK(contains(order(l), "new1") && contains(order(l), "new2") && contains(order(l), "old"), "the ones in a folder: " + order(l));

   // a folder found twice is listed once
   c = {};
   c.places = { { vpx / "new1", "a" }, { vpx / "NEW1", "b" }, { vpx / "new1" / ".", "c" } };
   l = find_vpx_installs(c).found;
#ifdef _WIN32
   CHECK(l.size() == 1, "one folder written three ways is one: " + order(l));
#else
   CHECK(l.size() == 1 || l.size() == 2, "one folder written two ways is one: " + order(l));
#endif

   // choosing a folder: the folder, a folder in it or one it is in
   VpxInstall in;
   std::string why;
   CHECK(vpx_in_folder(vpx / "new2", in, why) && in.dir == (vpx / "new2").lexically_normal(), "a VPX folder is taken");
   CHECK(vpx_in_folder(vpx / "new2" / "Tables" / "Williams", in, why) && u8(in.dir.filename()) == "new2", "a folder in it (its tables) gives the VPX it is in");
   CHECK(!vpx_in_folder(vpx / "empty", in, why) && contains(why, "no Visual Pinball X"), "a folder with none is refused: " + why);
   CHECK(!vpx_in_folder(vpx / "x32", in, why) && contains(why, "32-bit"), "a 32-bit VPX is refused: " + why);
   CHECK(!vpx_in_folder(vpx / "missing", in, why) && contains(why, "not a folder"), "a missing folder is refused");
#ifdef _WIN32
   CHECK(!vpx_in_folder(vpx / "tooold", in, why) && contains(why, "10.9 or newer"), "a VPX older than 10.9 is refused: " + why);
   // the program's own header says 64- or 32-bit, not its name
   CHECK(vpx_in_folder(vpx / "renamed", in, why) && u8(in.exe.filename()) == "VPinballX.exe" && in.problem.empty(),
      "a 64-bit VPX renamed VPinballX.exe is taken: " + u8(in.exe.filename()) + " " + in.version_text() + why);
   CHECK(!vpx_in_folder(vpx / "x32", in, why) && contains(why, "VPinballX_GL.exe is the 32-bit"), "the 32-bit program is named: " + why);
   CHECK(!vpx_in_folder(vpx / "arm64", in, why) && contains(why, "VPinballX_BGFX.exe is Visual Pinball X for ARM64"), "an ARM64 VPX is refused: " + why);
   // VPX's standalone player has no version in the program: the Changelog beside it has it, else it is not known
   CHECK(vpx_in_folder(vpx / "standalone", in, why) && in.problem.empty() && in.version_text() == "10.9.0",
      "VPX's standalone player is taken, its version from docs\\Changelog.txt: " + in.version_text() + why);
   CHECK(vpx_in_folder(vpx / "noversion", in, why) && in.problem.empty() && in.version_text().empty(),
      "a 64-bit VPX without a version (a standalone player without its Changelog) is taken: " + in.version_text() + why);
#endif
   CHECK(!vpx_in_folder(vpx / "settings", in, why) && contains(why, "settings folder"), "VPX's settings folder is refused, saying so: " + why);
}

double seconds_since(std::chrono::steady_clock::time_point t)
{
   return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
}

std::string secs(double s)
{
   char b[32];
   std::snprintf(b, sizeof(b), "%.1f s", s);
   return b;
}

// Places that do not answer: each is looked at by itself, so they hold up neither the others nor the search
void test_no_answer(const fs::path& root)
{
   using namespace std::chrono_literals;
   const fs::path vpx = root / "vpx";   // test_finding's

   // one that never answers, one that fails, one that answers and is slow, one that answers too late to be read through
   auto t = std::chrono::steady_clock::now();
   const std::vector<std::optional<int>> r = look_at_all<int>({
      [](const auto&) { return 1; },
      [](const auto&) { std::this_thread::sleep_for(20s); return 2; },
      [](const auto&) -> int { throw std::runtime_error("x"); },
      [](const auto& answered) { answered(); std::this_thread::sleep_for(900ms); return 4; },
      [](const auto& answered) { answered(); std::this_thread::sleep_for(20s); return 5; },
   }, 300ms, 1500ms);
   double took = seconds_since(t);
   CHECK(r.size() == 5 && r[0] == 1 && !r[1] && !r[2] && r[3] == 4 && !r[4], "each look's own answer, none for the ones without");
   CHECK(took >= 1.4 && took < 5, "a place that has answered may take longer, up to the limit: " + secs(took));
   t = std::chrono::steady_clock::now();
   const std::vector<std::optional<int>> none = look_at_all<int>({ [](const auto&) { std::this_thread::sleep_for(20s); return 1; },
      [](const auto&) { return 2; } }, 300ms, 10s);
   took = seconds_since(t);
   CHECK(!none[0] && none[1] == 2 && took < 5, "nothing is waited for once only the silent ones are left: " + secs(took));
   CHECK(look_at_all<int>({}, 1s, 1s).empty(), "nothing to look at");

#ifdef _WIN32
   // 192.0.2.10: an address kept for documentation, which no computer has (RFC 5737)
   for (const char* p : { "\\\\192.0.2.10\\Tables\\a.vpx", "//192.0.2.10/Tables", "\\\\?\\UNC\\192.0.2.10\\Tables" })
      CHECK(plat::on_network(path_u8(p)), std::string("on the network: ") + p);
   for (const fs::path& p : { vpx, path_u8("\\\\?\\" + u8(vpx)), fs::path("Tables"), fs::path() })
      CHECK(!plat::on_network(p), "not on the network: " + u8(p));

   // the search leaves another computer's folders alone, whatever they are for, and finds the rest
   VpxClues c;
   c.recent = { path_u8("\\\\192.0.2.10\\Tables\\a.vpx"), path_u8("\\\\192.0.2.10\\Tables\\b.vpx"), vpx / "new2" / "Tables" / "Williams" / "a table.vpx" };
   c.places = { { path_u8("\\\\192.0.2.10\\Visual Pinball"), "a shortcut starts it" }, { vpx / "new1", "a usual folder for it" } };
   t = std::chrono::steady_clock::now();
   const VpxSearch s = find_vpx_installs(c);
   took = seconds_since(t);
   CHECK(order(s.found) == "new2 new1", "a server that is gone: the others are found: " + order(s.found));
   CHECK(took < 5, "and it is not waited for: " + secs(took));
   std::string left;
   for (const std::string& n : s.not_looked)
      left += (left.empty() ? "" : "; ") + n;
   CHECK(left == "\\\\192.0.2.10\\Tables (on the network); \\\\192.0.2.10\\Visual Pinball (on the network)", "what was left out is said, once: " + left);

   // VPX's settings name tables on a server that is gone: the other tables are found, within the time a place has
   const fs::path gone = root / "gone";
   mkdir(gone);
   write_file(gone / "VPinballX.ini", "[Frontend]\r\nLastTable = \\\\192.0.2.10\\Tables\\a.vpx\r\nTableFolders = \\\\192.0.2.11\\More\r\n[RecentDir]\r\n"
      "TableFileName0 = \\\\192.0.2.10\\Tables\\a.vpx\r\nLoadDir = \\\\192.0.2.12\\Tables\r\n");
   std::vector<std::string> silent;
   t = std::chrono::steady_clock::now();
   const std::vector<TableFolder> tables = find_tables(vpx / "new2", {}, { gone / "VPinballX.ini" }, &silent);
   took = seconds_since(t);
   CHECK(tables.size() == 1 && tables[0].name() == "Williams", "tables on a server that is gone: the others are found");
   // (Windows may know at once that a server is gone: then it answers, with no tables)
   CHECK(took < 13 && silent.size() <= 3, "within a place's time, not one after the other: " + secs(took) + ", " + std::to_string(silent.size()) + " without an answer");
   Vpx x;
   x.ini = gone / "VPinballX.ini";
   x.settings = { SettingsFile { x.ini, "Visual Pinball X's own", true } };
   x.not_looked = s.not_looked;
   x.tables_not_looked = { "\\\\192.0.2.10\\Tables (no answer)" };
   const std::string report = make_report(x, run_checks(x, {}), nullptr);
   CHECK(contains(report, "Not looked in for Visual Pinball X: \\\\192.0.2.10\\Tables (on the network)"), "the report names the places not looked in");
   CHECK(contains(report, "[info] tables: Tables' folders: not looked in: \\\\192.0.2.10\\Tables (no answer)"), "and the tables' folders that did not answer");
#endif
}

// What VPMU's setup asks (--find-vpx): the VPX chosen in the app, else the one it installed for before, else the best
void test_for_setup(const fs::path& root)
{
   const fs::path vpx = root / "vpx", state = root / "setup state" / "vpmu-setup.ini";
   auto log_of = [](const std::vector<std::string>& log) {
      std::string s;
      for (const std::string& l : log)
         s += (s.empty() ? "" : " | ") + l;
      return s;
   };
   mkdir(state.parent_path());
   write_file(state, "version=1.2.3\r\nvpx=" + u8(vpx / "new1") + "\r\n");
   std::string error;
   std::vector<std::string> log;
   CHECK(choose_vpx(vpx / "new2", error) && vpx_for_setup(state, log) == vpx / "new2" && log.size() == 1, "the one chosen in the app: " + log_of(log));
   CHECK(choose_vpx(vpx / "empty", error), "a folder chosen that has no VPX now");
   log.clear();
   CHECK(vpx_for_setup(state, log) == vpx / "new1" && log.size() == 2 && contains(log[0], "has no Visual Pinball X now"), "then the setup's: " + log_of(log));
   CHECK(choose_vpx({}, error), "nothing chosen");
   log.clear();
   CHECK(vpx_for_setup(state, log) == vpx / "new1" && log.size() == 1, "the one the setup installed for before: " + log_of(log));
#ifdef _WIN32
   // one VPMU does not run in, chosen or installed for: the setup looks for another
   CHECK(choose_vpx(vpx / "tooold", error), "a VPX older than 10.9 chosen");
   log.clear();
   CHECK(vpx_for_setup(state, log) == vpx / "new1" && log.size() == 2 && contains(log[0], "is not one VPMU runs in"), "one VPMU does not run in is not offered: " + log_of(log));
   write_file(root / "setup state" / "old.ini", "vpx=" + u8(vpx / "tooold") + "\r\n");
   log.clear();
   std::vector<VpxInstall> all;
   const fs::path other = vpx_for_setup(root / "setup state" / "old.ini", log, &all);
   CHECK(contains(log[0], "is not one VPMU runs in"), "nor the setup's: " + log_of(log));
   CHECK(all.empty() || !all[0].problem.empty() ? other == vpx / "tooold" : other == all[0].dir, "the best one of this computer then, else that one: " + u8(other));
   CHECK(choose_vpx({}, error), "nothing chosen again");
#endif
   // neither: this computer's best one, the same as the app finds (its log says what it found, or not)
   log.clear();
   const fs::path found = vpx_for_setup(root / "no such state", log);
   const Vpx x = locate_vpx({});
   CHECK(found == x.app || !x.app_problem.empty(), "else the one the app finds: " + u8(found));
}

void test_choice(const fs::path& root)
{
   const fs::path vpx = root / "vpx";
   set_env("VPMU_SETTINGS", u8(root / "settings" / "settings.ini"));
   CHECK(settings_file() == root / "settings" / "settings.ini", "VPMU_SETTINGS names the settings file");
   CHECK(chosen_vpx().empty(), "nothing is chosen at first");
   std::string error;
   CHECK(choose_vpx(vpx / "new2", error) && chosen_vpx() == vpx / "new2", "a choice is kept");
   std::string text;
   read_file(settings_file(), text);
   CHECK(contains(text, "vpx-app="), "in the settings file: " + text);

   // it is the one used, and says so
   Vpx x = locate_vpx({});
   CHECK(x.app == vpx / "new2" && x.app_from == VpxFrom::Chosen, "the chosen VPX is used: " + u8(x.app));
   CHECK(vpx_from_text(x) == "you chose it", "and why: " + vpx_from_text(x));
   CHECK(!x.searched && x.installs.empty(), "the computer is not searched when VPX's folder is known");
   x = locate_vpx({}, true);
   CHECK(x.app == vpx / "new2" && x.searched, "but for the report, which lists the others");

   // one named on the command line comes first, and the computer is not searched
   Overrides o;
   o.app = vpx / "new1";
   x = locate_vpx(o);
   CHECK(x.app == vpx / "new1" && x.app_from == VpxFrom::CommandLine && x.installs.empty(), "--vpx-app comes first");

   // a chosen folder that is gone: another is found, and that is said
   CHECK(choose_vpx(vpx / "gone", error), "a folder can be chosen and then go");
   x = locate_vpx({});
   CHECK(x.app != vpx / "gone" && contains(x.app_why, "not there now"), "a chosen folder that is gone is said: " + x.app_why);
   CHECK(x.searched, "and the computer is searched");

   CHECK(choose_vpx({}, error) && chosen_vpx().empty(), "the choice is forgotten");
}

// A shortcut file in the scratch folder, as the desktop's and the Start menu's are (Windows: a .lnk made by the shell's
// own shortcut object; Linux: a .desktop entry)
bool make_shortcut(const fs::path& file, const fs::path& target, const std::string& args, const fs::path& dir)
{
#ifdef _WIN32
   bool ok = false;
   std::thread([&] {
      const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
      IShellLinkW* link = nullptr;
      if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void**>(&link))) && link)
      {
         const fs::path a = path_u8(args);
         link->SetPath(target.c_str());
         link->SetArguments(a.c_str());
         link->SetWorkingDirectory(dir.c_str());
         IPersistFile* f = nullptr;
         if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&f))) && f)
         {
            ok = SUCCEEDED(f->Save(file.c_str(), TRUE));
            f->Release();
         }
         link->Release();
      }
      if (SUCCEEDED(init))
         CoUninitialize();
   }).join();
   return ok;
#else
   return write_file(file, "[Desktop Entry]\nType=Application\nName=VPX cabinet\nExec=\"" + u8(target) + "\" " + args + " %f\nPath=" + u8(dir) + "\n"
      "[Desktop Action editor]\nExec=" + u8(target) + " -ini /elsewhere.ini\n");
#endif
}

const Check* find_check(const std::vector<Check>& checks, const std::string& id)
{
   for (const Check& c : checks)
      if (c.id == id)
         return &c;
   return nullptr;
}

// VPX's settings files: VPX's own VPinballX.ini, or the files its -ini option names (vpmu issue 9): named on the
// command line, chosen in the app, or found in VPX's shortcuts; the checks and fixes go to each
void test_settings(const fs::path& root)
{
   // a command line split as VPX gets it, and its -ini option
   std::vector<std::string> a = split_command_line(" -ini \"My Pinball/cab.ini\"  -play \"a b.vpx\" x \"\" y");
   CHECK(a.size() == 7 && a[1] == "My Pinball/cab.ini" && a[3] == "a b.vpx" && a[5].empty() && a[6] == "y", "a command line's arguments, quotes dropped");
#ifdef _WIN32
   a = split_command_line("-ini \"Pin \\\"Ball\\\"\\\\\" \\\\server\\x");
   CHECK(a.size() == 3 && a[1] == "Pin \"Ball\"\\" && a[2] == "\\\\server\\x", "backslashes before a quote, as Windows splits them: " + (a.size() > 1 ? a[1] : ""));
#endif
   const fs::path start = root / "start";
   CHECK(ini_option({ "-Play", "t.vpx", "-INI", "cab.ini" }, start) == start / "cab.ini", "-ini in any letter case, relative to the folder VPX starts in");
   CHECK(ini_option({ "/ini", u8(root / "a.ini"), "-ini", u8(root / "b.ini") }, {}) == root / "b.ini", "/ini too, and the last one counts");
   CHECK(ini_option({ "-ini", "cab.ini" }, {}).empty(), "a relative one with no folder to start in: none");
   CHECK(ini_option({ "-play", "t.vpx", "-ini" }, start).empty() && ini_option({}, start).empty(), "no -ini, or no file after it: none");
   CHECK(started_with_ini({}).empty(), "no VPX folder: no shortcut can start it");

   // the files to choose
   const fs::path s = root / "ini";
   mkdir(s / "folder.ini");
   write_file(s / "cab.ini", "\xEF\xBB\xBF[Plugin.VPMU]\r\nEnable = 1\r\nPinMAMEPath = " + u8(s / "vpm") + "\r\n[Frontend]\r\nTableFolders = " + u8(s / "tables-a") + "\r\n");
   write_file(s / "desk.ini", "[Plugin.PinMAME]\nPinMAMEPath = " + u8(s / "vpm2") + "\n[Frontend]\nTableFolders = " + u8(s / "tables-b") + "\n");
   write_file(s / "latin1.ini", "[Standalone]\r\nName = M\xFCller\r\n");
   for (const char* t : { "tables-a", "tables-b" })
   {
      mkdir(s / t / "Table");
      write_file(s / t / "Table" / (std::string(t) + ".vpx"), "x");
   }
   std::string why;
   CHECK(settings_file_ok(s / "cab.ini", why), "a settings file");
   CHECK(!settings_file_ok(s / "folder.ini", why) && contains(why, "is a folder"), "a folder is not one: " + why);
   CHECK(!settings_file_ok(s / "none.ini", why) && contains(why, "is not there"), "nor a file that is not there: " + why);
   CHECK(!settings_file_ok(s / "latin1.ini", why) && contains(why, "UTF-8"), "nor one that is not UTF-8 text: " + why);

   // named on the command line: those, and no others
   const fs::path vpx = root / "vpx", user = root / "ini-user";
   mkdir(user);
   write_file(user / "VPinballX.ini", "[Plugin.VPMU]\r\nEnable = 1\r\n");
   Overrides o;
   o.app = vpx / "new2";
   o.user = user;
   o.inis = { s / "cab.ini", s / "desk.ini" };
   Vpx x = locate_vpx(o);
   CHECK(x.ini_from == IniFrom::CommandLine && x.settings.size() == 2 && x.ini == s / "cab.ini" && x.vpx_ini == user / "VPinballX.ini",
      "--vpx-ini: the files named, the first one gone by: " + u8(x.ini));
   CHECK(x.pinmame.vpm == s / "vpm" && contains(x.pinmame.from, "cab.ini"), "the PinMAME folder is the first file's: " + x.pinmame.from);
   std::string names;
   for (const TableFolder& t : x.tables)
      names += (names.empty() ? "" : ", ") + u8(t.dir.parent_path().filename());
   CHECK(contains(names, "tables-a") && contains(names, "tables-b"), "the tables both files name: " + names);
   std::vector<Check> checks = run_checks(x, {});
   const Check* c = find_check(checks, "settings");
   CHECK(c && c->level == Level::Ok && c->fix.empty() && contains(c->text, "desk.ini (named on the command line)"), "the settings row lists them: " + (c ? c->text : ""));
   c = find_check(checks, "enable");
   CHECK(c && c->level == Level::Problem && c->fix == "enable" && contains(c->text, u8(s / "desk.ini") + " does not turn VPMU on") && !contains(c->text, "cab.ini"),
      "the file that does not turn VPMU on is named: " + (c ? c->text : ""));
   c = find_check(checks, "pinmame-differ");
   CHECK(!c, "one file names a PinMAME folder for VPMU: nothing differs");
   std::string text;
   CHECK(apply_fix("enable", x, text) && contains(text, "desk.ini changed") && !contains(text, "cab.ini"), "Turn VPMU on changes the file that needs it: " + text);
   x = locate_vpx(o);
   checks = run_checks(x, {});
   c = find_check(checks, "enable");
   CHECK(c && c->level == Level::Ok && contains(c->text, "in each settings file"), "then VPMU is on in each: " + (c ? c->text : ""));
   read_file(s / "desk.ini", text);
   CHECK(contains(text, "[Plugin.VPMU]\nEnable = 1\nPinMAMEPath = " + u8(s / "vpm2")), "desk.ini got Enable and its PinMAME folder, in its own line ends: " + text);
   bool copy = false;
   for (const fs::path& f : list_dir(s, false))
      copy = copy || u8(f.filename()).rfind("desk.ini.before-vpmu-", 0) == 0;
   CHECK(copy, "and its copy as it was is beside it");
   checks = run_checks(x, {});
   c = find_check(checks, "pinmame-differ");
   CHECK(c && c->level == Level::Warn && contains(c->text, "vpm2"), "now the two give VPMU different PinMAME folders, and that is said: " + (c ? c->text : ""));
   std::vector<std::string> cmd;
   add_installer_folders(cmd, x);
   std::string all;
   for (const std::string& part : cmd)
      all += part + " ";
#ifdef _WIN32
   CHECK(contains(all, "/VPXINI=" + u8(s / "cab.ini") + "|" + u8(s / "desk.ini") + " /INIFROMAPP=1"), "a repair or an update gives the setup the files, as the app's: " + all);
#else
   CHECK(contains(all, "--vpx-ini " + u8(s / "cab.ini") + " --vpx-ini " + u8(s / "desk.ini") + " --ini-from-app"), "a repair or an update gives install.sh the files, as the app's: " + all);
#endif
   const std::string report = make_report(x, run_checks(x, {}), nullptr);
   CHECK(contains(report, "cab.ini (named on the command line); ") && contains(report, "desk.ini (named on the command line)"), "the report lists them");

   // chosen in the app: remembered, and used while nothing is named on the command line
   CHECK(chosen_inis().empty(), "no settings file chosen at first");
   CHECK(choose_inis({ s / "desk.ini", s / "none.ini" }, why), "settings files chosen");
   CHECK(chosen_inis() == std::vector<fs::path>({ s / "desk.ini", s / "none.ini" }), "they are kept, in their order");
   read_file(settings_file(), text);
   CHECK(contains(text, "vpx-ini-1=") && contains(text, "vpx-ini-2="), "in VPMU's settings file: " + text);
   o.inis.clear();
   x = locate_vpx(o);
   CHECK(x.ini_from == IniFrom::Chosen && x.settings.size() == 2 && x.ini == s / "desk.ini" && x.settings[1].from == "you chose it" && !x.settings[1].exists,
      "the files chosen are the ones used: " + u8(x.ini));
   checks = run_checks(x, {});
   c = find_check(checks, "settings");
   CHECK(c && c->level == Level::Warn && c->fix == "choose-ini" && contains(c->text, "Not there: " + u8(s / "none.ini")), "a chosen file that is not there is said: " + (c ? c->text : ""));
   CHECK(choose_inis({ s / "none.ini" }, why), "only a file that is not there chosen");
   x = locate_vpx(o);
   checks = run_checks(x, {});
   c = find_check(checks, "settings");
   CHECK(x.ini.empty() && c && c->level == Level::Problem && c->fix == "choose-ini" && c->fix_label == "Choose..." && contains(c->text, "-ini <file>"),
      "no file there: a problem, and its fix is to choose one: " + (c ? c->text : ""));
   CHECK(!find_check(checks, "enable"), "and nothing more is checked");
   CHECK(!apply_fix("enable", x, text) && contains(text, "no settings file"), "Turn VPMU on has no file to change: " + text);
   // with VPX's own file only, the installers find it themselves: no file is given to them
   CHECK(choose_inis({}, why) && chosen_inis().empty(), "the choice is forgotten");
   read_file(settings_file(), text);
   CHECK(!contains(text, "vpx-ini-"), "and gone from VPMU's settings file: " + text);
   x = locate_vpx(o);
   CHECK(x.ini_from == IniFrom::Vpx && x.settings.size() == 1 && x.ini == user / "VPinballX.ini" && x.settings[0].from == "Visual Pinball X's own",
      "then VPX's own (no shortcut starts this VPX with -ini): " + (x.settings.empty() ? std::string() : x.settings[0].from));
   cmd.clear();
   add_installer_folders(cmd, x);
   all.clear();
   for (const std::string& part : cmd)
      all += part + " ";
   CHECK(!contains(all, "INI") && !contains(all, "--vpx-ini"), "VPX's own file alone: the installers are given none: " + all);
   checks = run_checks(x, {});
   c = find_check(checks, "settings");
   CHECK(c && c->level == Level::Ok && c->fix == "choose-ini" && c->fix_label == "Change...", "the settings row can change them: " + (c ? c->text : ""));

   // a shortcut that starts VPX with -ini: its target, its arguments and its folder, read as the shell has them
   const fs::path fake = root / "fake vpx", lnk = root / "links" / (plat::os == plat::Os::Windows ? "VPX cabinet.lnk" : "vpx-cabinet.desktop");
   mkdir(fake);
   mkdir(lnk.parent_path());
   copy_to(plat::exe_path(), fake / (plat::os == plat::Os::Windows ? "VPinballX_BGFX64.exe" : "VPinballX_BGFX"));
   const fs::path target = fake / (plat::os == plat::Os::Windows ? "VPinballX_BGFX64.exe" : "VPinballX_BGFX");
   CHECK(make_shortcut(lnk, target, "-play \"" + u8(s / "tables-a" / "Table" / "tables-a.vpx") + "\" -Ini \"../ini/cab.ini\"", root / "start"),
      "a shortcut made in the scratch folder");
   const std::vector<plat::Shortcut> links = plat::shortcuts_in({ lnk });
   CHECK(links.size() == 1 && links[0].target == target && links[0].dir == root / "start" && links[0].args.size() == 4, "the shortcut read: its target, folder and arguments");
   if (!links.empty())
   {
      const fs::path f = ini_option(links[0].args, links[0].dir);
      CHECK(f == (root / "ini" / "cab.ini").lexically_normal(), "its -ini file, from the folder it starts in: " + u8(f));
   }

   // a running VPX started with -ini (a copy of this test, which waits, in a VPX folder of its own): its file is found
   // for that VPX, and for no other
   std::string error;
   const bool started = plat::spawn({ u8(target), "--pretend-vpx", "6", "-ini", u8(s / "cab.ini") }, false, nullptr, error, {}, true);
   CHECK(started, "a stand-in VPX started: " + error);
   std::vector<std::pair<fs::path, std::string>> found;
   for (int i = 0; started && i < 40 && found.empty(); i++)
   {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      found = started_with_ini(fake);
   }
   CHECK(found.size() == 1 && found[0].first == s / "cab.ini" && contains(found[0].second, "running"), "a running VPX's -ini file: "
      + (found.empty() ? std::string("none") : u8(found[0].first) + " (" + found[0].second + ")"));
   CHECK(started_with_ini(vpx / "new2").empty(), "not for another VPX");
   if (started)
   {
      Overrides f;
      f.app = fake;
      f.user = root / "no such user";
      x = locate_vpx(f);
      CHECK(x.ini_from == IniFrom::Found && x.ini == s / "cab.ini" && !x.settings.empty() && contains(x.settings[0].from, "running"),
         "VPMU goes by the file the running VPX was started with: " + u8(x.ini));
      std::string which;
      for (int i = 0; i < 150 && vpx_running(which); i++)   // it ends by itself
         std::this_thread::sleep_for(std::chrono::milliseconds(100));
      CHECK(!vpx_running(which), "the stand-in VPX has ended");
   }
}

std::string json_asset(const std::string& tag, const std::string& name, uint64_t size, const std::string& digest, const std::string& url)
{
   return "{\"url\":\"https://api.github.com/x\",\"name\":\"" + name + "\",\"label\":null,\"size\":" + std::to_string(size)
      + (digest.empty() ? std::string() : ",\"digest\":\"sha256:" + digest + "\"") + ",\"browser_download_url\":\""
      + (url.empty() ? "https://github.com/VPMUnleashed/vpmu/releases/download/" + tag + "/" + name : url) + "\"}";
}

// A release in a folder, as GitHub's API answers and serves it: release.json, its file for this system and
// SHA256SUMS.txt
struct FakeRelease
{
   fs::path dir;
   std::string tag = "v9.9.9", body = "the package", sums_hash, digest, url, sums_name;
   bool with_sums = true;

   void write() const
   {
      std::error_code ec;
      fs::remove_all(dir, ec);
      mkdir(dir);
      const std::string name = update_asset_name(tag);
      const std::string hash = sha256_of(body);
      write_file(dir / name, body);
      write_file(dir / "SHA256SUMS.txt", std::string(64, '0') + "  other.zip\r\n"
         + (sums_hash.empty() ? hash : sums_hash) + "  " + (sums_name.empty() ? name : sums_name) + "\r\n");
      std::string assets = json_asset(tag, name, body.size(), digest == "-" ? std::string() : digest.empty() ? hash : digest, url);
      if (with_sums)
         assets += "," + json_asset(tag, "SHA256SUMS.txt", 100, {}, {});
      write_file(dir / "release.json", "{\"url\":\"x\",\"html_url\":\"https://github.com/VPMUnleashed/vpmu/releases/tag/" + tag
         + "\",\"tag_name\":\"" + tag + "\",\"name\":\"VPMU " + tag + "\",\"assets\":[" + assets + "]}");
   }
   static std::string sha256_of(const std::string& s) { return sha256_hex(s); }
};

void test_update_text()
{
   CHECK(json_string("{\"tag_name\": \"v1.2.3\"}", "tag_name") == "v1.2.3", "json_string reads a value");
   CHECK(json_string("{\"a\":\"x\\\"y\\u0041\"}", "a") == "x\"yA", "json_string undoes escapes");
   CHECK(json_string("{\"a\":1}", "a").empty(), "json_string: not a string");
   const std::string h(64, 'a');
   CHECK(listed_hash(h + "  VPMU-v1.zip\n", "VPMU-v1.zip") == h, "listed_hash: two spaces");
   CHECK(listed_hash(h + " *VPMU-v1.zip\r\n", "VPMU-v1.zip") == h, "listed_hash: binary mark and CRLF");
   CHECK(listed_hash(h + "  VPMU-v1.zip.sig\n", "VPMU-v1.zip").empty(), "listed_hash: only the whole name");
   CHECK(listed_hash(std::string(63, 'a') + "  x\n", "x").empty(), "listed_hash: a short hash is not one");
   const std::string a = update_asset_name("v1.2.3");
   if constexpr (plat::os == plat::Os::Windows)
      CHECK(a == "VPMU-v1.2.3-windows-x64-setup.exe", "the file for this system: " + a);
   else if constexpr (plat::os == plat::Os::Linux)
      CHECK(a == "VPMU-v1.2.3-linux-x64.tar.gz" || a == "VPMU-v1.2.3-linux-aarch64.tar.gz", "the file for this system: " + a);
}

void test_update(const fs::path& root)
{
   set_env("VPMU_UPDATE_VERSION", "");
   FakeRelease r;
   r.dir = root / "release";
   r.write();
   set_env("VPMU_UPDATE_FROM", u8(r.dir));

   UpdateResult u = check_for_update();
   CHECK(u.ok && u.newer && u.latest == "9.9.9" && u.tag == "v9.9.9", "a newer release is seen: " + u.latest + " " + u.error);
   CHECK(u.asset == update_asset_name("v9.9.9") && u.asset_size == r.body.size(), "its file for this system: " + u.asset);
   CHECK(u.asset_digest == FakeRelease::sha256_of(r.body), "GitHub's SHA-256 of it is read");
   CHECK(u.url == "https://github.com/VPMUnleashed/vpmu/releases/tag/v9.9.9", "its page: " + u.url);

   plat::Transfer t;
   fs::path file;
   std::string error;
   CHECK(download_update(u, t, file, error), "it downloads and its SHA-256 is the listed one: " + error);
   std::string got;
   CHECK(read_file(file, got) && got == r.body && file.parent_path() == update_dir(), "the file is in the update folder");

   // the same version: no update
   set_env("VPMU_UPDATE_VERSION", "9.9.9");
   u = check_for_update();
   CHECK(u.ok && !u.newer, "the same version is not newer");
   set_env("VPMU_UPDATE_VERSION", "");

   // a file that is not the one the release lists: removed, and nothing is run
   r.sums_hash = std::string(64, 'b');
   r.digest = "-";
   r.write();
   u = check_for_update();
   CHECK(!download_update(u, t, file, error) && contains(error, "is not the file its release lists") && !is_file(file), "a wrong SHA-256 is refused and the file removed: " + error);

   // GitHub's record and the list disagree
   r.sums_hash.clear();
   r.digest = std::string(64, 'c');
   r.write();
   u = check_for_update();
   CHECK(!download_update(u, t, file, error) && contains(error, "do not agree"), "GitHub's SHA-256 and the list must agree: " + error);

   // the list does not name it
   r.digest.clear();
   r.sums_name = "something-else.zip";
   r.write();
   u = check_for_update();
   CHECK(!download_update(u, t, file, error) && contains(error, "does not list"), "a file the list does not name is refused: " + error);
   r.sums_name.clear();

   // a file served from anywhere but the release's own address is not offered
   r.url = "https://example.com/" + update_asset_name(r.tag);
   r.write();
   u = check_for_update();
   CHECK(u.ok && u.newer && u.asset.empty(), "a file from another address is not offered");
   CHECK(!download_update(u, t, file, error), "and can not be downloaded");
   r.url.clear();

   // no SHA256SUMS.txt in the release: not offered
   r.with_sums = false;
   r.write();
   u = check_for_update();
   CHECK(u.ok && u.asset.empty(), "a release without SHA256SUMS.txt is not offered");
   r.with_sums = true;

   // a tag that is not a plain name
   r.tag = "../../x";
   r.write();
   u = check_for_update();
   CHECK(!u.ok, "a tag that is not a plain name is refused: " + u.error);
   r.tag = "v9.9.9";

   // how it is installed, for the VPX in use
   r.write();
   u = check_for_update();
   CHECK(download_update(u, t, file, error), "downloads again");
   Vpx x;
   x.app = root / "vpx" / "new2";
   x.user = root / "user";
   if constexpr (plat::os == plat::Os::Windows)
   {
      std::vector<std::string> cmd = update_command(x, file, true, error);
      const std::string all = cmd.empty() ? std::string() : [&] { std::string s; for (auto& a : cmd) s += a + " "; return s; }();
      CHECK(!cmd.empty() && cmd[0] == u8(file), "the setup runs: " + all);
      CHECK(contains(all, "/VPXAPP=" + u8(x.app)) && contains(all, "/VPXUSER=" + u8(x.user)), "for the same VPX");
      CHECK(contains(all, "/SILENT") && contains(all, "/REOPEN=1") && !contains(all, "/VERYSILENT"), "from the window: its progress shows, VPMU opens again");
      CHECK(!contains(all, "/DIR="), "no /DIR when VPMU is not where its setup put it");
      cmd = update_command(x, file, false, error);
      std::string all2;
      for (auto& a : cmd)
         all2 += a + " ";
      CHECK(contains(all2, "/VERYSILENT") && contains(all2, "/SUPPRESSMSGBOXES") && !contains(all2, "/REOPEN"), "from the command line: nothing shows");
   }
   else
   {
      // a package as the release has it: one folder with install.sh
      const fs::path pkg = root / "pkg";
      const std::string top = "VPMU-v9.9.9-test";
      mkdir(pkg / top);
      write_file(pkg / top / "install.sh", "#!/bin/sh\nexit 0\n");
      int code = 0;
      std::string why;
      const fs::path tgz = r.dir / update_asset_name(r.tag);
      plat::spawn({ "tar", "-czf", u8(tgz), "-C", u8(pkg), top }, true, &code, why);
      std::string data;
      read_file(tgz, data);
      r.body = data;
      r.write();
      write_file(tgz, data);
      u = check_for_update();
      error.clear();
      CHECK(download_update(u, t, file, error), "a package downloads: " + error);
      const std::vector<std::string> cmd = update_command(x, file, true, error);
      std::string all;
      for (auto& a : cmd)
         all += a + " ";
      CHECK(cmd.size() >= 3 && cmd[0] == "/bin/sh" && contains(cmd[1], top + "/install.sh") && cmd[2] == "--yes", "install.sh from the unpacked package runs: " + all + error);
      CHECK(contains(all, "--vpx-app " + u8(x.app)) && contains(all, "--vpx-user " + u8(x.user)), "for the same VPX");
   }
   set_env("VPMU_UPDATE_FROM", "");
}

void test_network()
{
   UpdateResult u = check_for_update();
   CHECK(u.ok && !u.latest.empty(), "GitHub answers: VPMU " + u.latest + " " + u.error);
   CHECK(!u.asset.empty(), "its release has a file for this system: " + u.asset);
   plat::Transfer t;
   fs::path file;
   std::string error;
   const bool ok = download_update(u, t, file, error);
   CHECK(ok && t.got == u.asset_size, "it downloads from GitHub and its SHA-256 is the listed one (" + std::to_string(t.got >> 20) + " MB) " + error);
   std::error_code ec;
   fs::remove_all(update_dir(), ec);
}

} // namespace

// VPX 10.9's layout, a folder per table with its own pinmame/roms: the tables found, and where Add a game puts a set
void test_tables(const fs::path& root)
{
   const fs::path app = root / "tables-vpx", t = app / "Tables";
   auto table = [&](const fs::path& dir, std::vector<std::string> sets, bool vpx = true) {
      mkdir(dir);
      if (vpx)
         write_file(dir / (u8(dir.filename()) + ".vpx"), "table");
      for (const std::string& s : sets)
      {
         mkdir(dir / "PinMAME" / "Roms");   // VPX and the plugin look for pinmame/roms with any letter case
         write_file(dir / "PinMAME" / "Roms" / (s + ".zip"), "set");
      }
   };
   table(t / "Iron Maiden (Stern)", { "iron_118h" });
   table(t / "Black Knight LE", { "bksor_119h" });
   table(t / "Black Knight Pro", { "bksor_119" });
   table(t / "Stern" / "Ghostbusters", { "gbust_117h" });   // a folder down, and a set the library does not list
   table(t / "Venom", {});                                   // no roms folder of its own
   table(t / "not a table", { "x_100" }, false);              // no .vpx: not a table
   write_file(t / "Iron Maiden (Stern)" / "PinMAME" / "Roms" / "readme.txt", "not a set");

   const std::vector<TableFolder> found = find_tables(app, {}, {});
   std::string names;
   for (const TableFolder& f : found)
      names += (names.empty() ? "" : ", ") + f.name() + (f.roms.empty() ? "" : " (" + std::to_string(f.sets.size()) + ")");
   CHECK(names == "Black Knight LE (1), Black Knight Pro (1), Ghostbusters (1), Iron Maiden (Stern) (1), Venom", "the tables found: " + names);
   CHECK(!found.empty() && found[3].has("IRON_118H"), "a table's sets, letter case ignored");

   Vpx x;
   x.tables = found;
   CHECK(x.tables_with_roms() == 4 && x.sets_with_tables(), "4 of 5 tables keep their sets with them: they go with the tables");
   auto row = [](const char* name, const char* parent, const char* title) {
      GameRow g;
      g.name = name;
      g.clone_of = parent;
      g.title = title;
      return g;
   };
   const std::vector<GameRow> games = {
      row("iron_118h", "", "Iron Maiden (Limited Edition 1.18.0)"), row("iron_117h", "iron_118h", "Iron Maiden (Limited Edition 1.17.0)"),
      row("iron_118", "iron_118h", "Iron Maiden (Pro 1.18.0)"), row("bksor_119h", "", "Black Knight (Limited Edition 1.19.0)"),
      row("bksor_120h", "bksor_119h", "Black Knight (Limited Edition 1.20.0)"), row("bksor_120", "bksor_119h", "Black Knight (Pro 1.20.0)"),
      row("bksor_119", "bksor_119h", "Black Knight (Pro 1.19.0)"), row("venom_100h", "", "Venom (Limited Edition 1.00.0)"),
   };
   std::string why;
   fs::path p = place_set(x, games, "iron_117h", why);
   CHECK(p == found[3].roms, "iron_117h goes with the Iron Maiden table: " + why);
   p = place_set(x, games, "iron_118", why);
   CHECK(p == found[3].roms, "a Pro set with the game's only table (an LE's): " + why);
   p = place_set(x, games, "bksor_120", why);
   CHECK(p == found[1].roms, "a Pro set with the Pro table: " + why);
   p = place_set(x, games, "bksor_120h", why);
   CHECK(p == found[0].roms, "an LE set with the LE table: " + why);
   p = place_set(x, games, "gbust_118h", why);
   CHECK(p == found[2].roms, "a set the library does not list, by its name: " + why);
   p = place_set(x, games, "venom_100h", why);
   CHECK(p.empty() && contains(why, "no table of yours has Venom (Limited Edition) yet"), "no table has the game, and no shared folder: " + why);
   x.pinmame.vpm = root / "tables-vpm";
   p = place_set(x, games, "venom_100h", why);
   CHECK(p == root / "tables-vpm" / "roms", "no table has the game: the shared roms folder: " + why);
   x.tables.resize(1);   // the tables with their own: 1 of 2
   x.tables.push_back(found[4]);
   x.tables.push_back(found[4]);
   CHECK(!x.sets_with_tables(), "1 of 3 tables keeps its sets with it: the shared folder is the setup");
   p = place_set(x, games, "bksor_120h", why);
   CHECK(p == root / "tables-vpm" / "roms", "then every set goes in the shared roms folder: " + why);
   CHECK(machine_title("Cactus Canyon (Chicago Gaming remake, 1.15 Saloon)") == "Cactus Canyon (Chicago Gaming remake)", "a title without its version");
}

// Custom sets: alias.txt, which has a table play one (the user's own lines in it stay), where a custom goes, its removal
void test_customs(const fs::path& root)
{
   const fs::path dir = root / "customs", shared = dir / "vpm", table = dir / "Tables" / "Jurassic Park" / "pinmame", other = dir / "Tables" / "Jurassic Park 2" / "pinmame";
   for (const fs::path& p : { shared, table, other })
      mkdir(p / "roms");
   const std::vector<std::string> machine = sets_of_machine("jpark_116h");
   CHECK(std::find(machine.begin(), machine.end(), "jpark_115hc") != machine.end() && std::find(machine.begin(), machine.end(), "jpark_116") == machine.end(),
      "the sets a table for that machine may ask for: the LE's, not the Pro's");
   std::string error, text;
   CHECK(version_played(table, "jpark_116h").empty() && play_version(table, "jpark_116h", "", error) && list_dir(table, false).empty(), "no alias.txt: the table's own, and none is made");
   // the user's own file: a comment, another machine's line, and one for this machine; one line's end is Linux's, the last has none
   const std::string mine = "# mine\r\nafm_113,afm_113b\nJPARK_116H, jpark_115h ; note\r\njpark_115hc,jpark_116h";
   write_file(table / "alias.txt", mine);
   CHECK(read_aliases(table)["jpark_116h"] == "jpark_115h" && version_played(table, "jpark_116h").empty(), "a line the user wrote is no custom");
   CHECK(play_version(table, "jpark_116h", "", error) && read_file(table / "alias.txt", text) && text == mine, "no custom to take out: the file stays as it is");
   CHECK(play_version(table, "jpark_116h", "jpark_dino", error), "a custom chosen: " + error);
   auto aliases = read_aliases(table);
   CHECK(version_played(table, "jpark_116h") == "jpark_dino" && aliases["jpark_115hc"] == "jpark_dino" && !aliases.count("jpark_116") && aliases["afm_113"] == "afm_113b",
      "every version of the machine plays it, before the user's own lines, and nothing else does");
   CHECK(read_file(table / "alias.txt", text) && text.size() > mine.size() && text.compare(text.size() - mine.size(), mine.size(), mine) == 0
         && text.compare(0, 6, "jpark_") == 0,
      "the custom's lines are the first, the user's all follow as they were");
   CHECK(play_version(table, "jpark_116h", "jpark_night", error) && version_played(table, "jpark_116h") == "jpark_night" && read_file(table / "alias.txt", text)
         && !contains(text, "jpark_dino") && contains(text, mine),
      "another custom takes its place");
   CHECK(play_version(table, "jpark_116h", "", error) && read_file(table / "alias.txt", text) && text == mine && read_aliases(table)["jpark_116h"] == "jpark_115h",
      "back to the table's own: the user's file as it was, and their line counts again");
   // one that is there and can not be read (here: a folder of that name) is not taken for an empty one
   mkdir(other / "alias.txt" / "kept");
   error.clear();
   CHECK(!play_version(other, "jpark_116h", "jpark_dino", error) && contains(error, "can not be read") && is_dir(other / "alias.txt" / "kept"),
      "an alias.txt that can not be read stays: " + error);
   GameRow unread;
   unread.name = "jpark_dino";
   unread.custom.base = "jpark_116h";
   SetPlace there;
   there.pinmame = other;
   there.roms = other / "roms";
   unread.places = { there };
   write_file(other / "roms" / "jpark_dino.zip", "set");
   error.clear();
   CHECK(!remove_custom(unread, error) && contains(error, "can not be read") && is_file(other / "roms" / "jpark_dino.zip"), "nor is its custom removed: " + error);
   std::error_code gone;
   fs::remove_all(other / "alias.txt", gone);
   fs::remove(other / "roms" / "jpark_dino.zip", gone);
#ifdef _WIN32
   // and one another program holds
   write_file(other / "alias.txt", mine);
   {
      const HANDLE held = CreateFileW((other / "alias.txt").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
      error.clear();
      CHECK(held != INVALID_HANDLE_VALUE && !play_version(other, "jpark_116h", "jpark_dino", error) && contains(error, "can not be read"), "one that is held: " + error);
      CloseHandle(held);
   }
   CHECK(read_file(other / "alias.txt", text) && text == mine, "it is as it was");
   fs::remove(other / "alias.txt", gone);
#endif
   CHECK(play_version(shared, "jpark_116h", "jpark_dino", error) && play_version(shared, "jpark_116h", "", error) && list_dir(shared, false).empty(),
      "a file with nothing left in it goes");

   // where a custom goes: with its base's table, else where it is now
   auto found = [&](const fs::path& pinmame, std::vector<std::string> sets) {
      TableFolder t;
      t.dir = pinmame.parent_path();
      t.roms = pinmame / "roms";
      t.sets = std::move(sets);
      return t;
   };
   Vpx x;
   x.pinmame.vpm = shared;
   x.tables = { found(other, { "jpark_116" }), found(table, { "jpark_116h" }) };
   GameRow le, pro;
   le.name = "jpark_116h";
   le.title = "Jurassic Park (Limited Edition 1.16.0)";
   pro.name = "jpark_116";
   pro.clone_of = "jpark_116h";
   pro.title = "Jurassic Park (Pro 1.16.0)";
   std::string why;
   fs::path p = place_set(x, { le, pro }, "jpark_dino", why, "jpark_116h");
   CHECK(p == table / "roms", "a new custom goes with its base's table: " + why);
   x.tables[0].sets.push_back("jpark_dino");
   p = place_set(x, { le, pro }, "jpark_dino", why, "jpark_116h");
   CHECK(p == other / "roms" && contains(why, "where it is now"), "an update goes where the custom is: " + why);
   x.tables[0].sets.pop_back();
   write_file(shared / "roms" / "jpark_dino.zip", "set");
   p = place_set(x, { le, pro }, "jpark_dino", why, "jpark_116h");
   CHECK(p == shared / "roms" && contains(why, "where it is now"), "also in the shared roms folder: " + why);

   // removed: its zip and its aliases
   GameRow g;
   g.name = "jpark_dino";
   g.custom.base = "jpark_116h";
   SetPlace at;
   at.pinmame = shared;
   at.roms = shared / "roms";
   g.places = { at };
   CHECK(play_version(shared, "jpark_116h", "jpark_dino", error) && remove_custom(g, error) && list_dir(shared / "roms", false).empty()
         && version_played(shared, "jpark_116h").empty(),
      "a custom removed: " + error);
}

// The tables of a collection VPX has not opened (copied from another computer): a .vpx lying in the Tables folder itself
// does not hide the table folders beside it, and the tables beside a recent table's folder are found, a level down
void test_tables_not_opened(const fs::path& root)
{
   const fs::path app = root / "unopened-vpx", t = app / "Tables", other = root / "Collection";
   auto table = [](const fs::path& dir, const std::string& set) {
      mkdir(dir / "pinmame" / "roms");
      write_file(dir / (u8(dir.filename()) + ".vpx"), "table");
      write_file(dir / "pinmame" / "roms" / (set + ".zip"), "set");
   };
   mkdir(t);
   write_file(t / "An old table of its own.vpx", "table");   // the Tables folder holds a table itself
   table(t / "Evil Dead", "evildead_261030");
   table(t / "Makers" / "Houdini", "houdini_211025");
   table(other / "Opened lately", "labyrinth_260130");
   table(other / "Never opened", "fathomr_240529");
   table(other / "Never opened" / "music" / "not a table", "x_100");   // inside a table's folder: not looked into
   write_file(root / "unopened.ini", "[RecentDir]\r\nTableFileName0 = " + u8(other / "Opened lately" / "Opened lately.vpx") + "\r\n");
   const std::vector<TableFolder> found = find_tables(app, {}, { root / "unopened.ini" });
   std::string names;
   for (const TableFolder& f : found)
      names += (names.empty() ? "" : ", ") + f.name() + (f.roms.empty() ? "" : " (" + std::to_string(f.sets.size()) + ")");
   CHECK(names == "Evil Dead (1), Houdini (1), Never opened (1), Opened lately (1), Tables", "a .vpx in Tables, and the tables beside a recent one: " + names);
   Vpx x;
   x.tables = found;
   CHECK(x.tables_with_roms() == 4 && x.sets_with_tables(), "4 of 5 keep their sets with them: Add a game puts a set with its table");
}

// A folder the user chooses for Add a game's sets (remembered; whether VPMU loads from it is said), and one they choose
// as VPMU's roms folder ([Plugin.VPMU] PinMAMEPath)
void test_folders(const fs::path& root)
{
   const fs::path r = root / "folders", vpm = r / "PinMAME", table = r / "Tables" / "Venom", other = r / "Elsewhere" / "Kong";
   for (const fs::path& d : { vpm / "roms", vpm / "nvram", table / "pinmame" / "roms", other / "pinmame" / "roms", r / "My sets", r / "New" / "roms", r / "New" / "nvram" })
      mkdir(d);
   write_file(table / "Venom.vpx", "table");
   write_file(other / "Kong.vpx", "table");
   set_env("VPMU_SETTINGS", u8(r / "settings.ini"));
   std::string error;

   // for new sets
   CHECK(chosen_sets().empty(), "no folder for new sets is chosen at first");
   CHECK(choose_vpx(r / "vpx", error) && choose_sets(r / "My sets", error) && chosen_sets() == r / "My sets", "one chosen is kept: " + u8(chosen_sets()));
   CHECK(chosen_vpx() == r / "vpx", "beside the VPX chosen");
   Vpx x;
   x.pinmame.vpm = vpm;
   x.pinmame.from = "a test";
   CHECK(sets_folder(x, {}).dir.empty(), "none chosen: none");
   SetsFolder s = sets_folder(x, r / "My sets");
   CHECK(s.there && s.loads.empty(), "VPMU does not load from a folder of the user's own");
   CHECK(!sets_folder(x, r / "gone").there, "one that is gone is said");
   s = sets_folder(x, vpm / "roms");
   CHECK(s.loads == "VPMU loads its sets from there.", "the roms folder: " + s.loads);
   s = sets_folder(x, path_u8(u8(vpm / "roms") + "/"));
   CHECK(!s.loads.empty(), "the same, written with a slash at its end: " + s.loads);
   x.tables = find_tables(r, {}, {});
   s = sets_folder(x, vpm / "roms");
   CHECK(contains(s.loads, "The tables without a roms folder of their own"), "the shared one, when a table has its own: " + s.loads);
   s = sets_folder(x, table / "pinmame" / "roms");
   CHECK(contains(s.loads, "The table Venom loads"), "a table's own: " + s.loads);
   s = sets_folder(x, other / "pinmame" / "roms");
   CHECK(contains(s.loads, "Kong loads its sets"), "that of a table the search did not find: " + s.loads);
   s = sets_folder(x, vpm);
   CHECK(s.loads.empty(), "the PinMAME folder itself is not its roms folder");

   // the Check page says it (once there is a settings file: without one it checks no further)
   write_file(r / "VPinballX.ini", "[Player]\n");
   x.app = r;
   x.ini = r / "VPinballX.ini";
   auto line = [&x](const std::string& id) {
      for (const Check& c : run_checks(x, {}))
         if (c.id == id)
            return c;
      return Check();
   };
   CHECK(!line("roms").id.empty() && line("sets").id.empty(), "no line for new sets while none is chosen");
   x.sets = sets_folder(x, r / "My sets");
   CHECK(line("sets").level == Level::Info && contains(line("sets").text, "VPMU loads no sets from there"), "VPMU does not load from the one chosen: " + line("sets").text);
   x.sets = sets_folder(x, vpm / "roms");
   CHECK(line("sets").level == Level::Ok, "it does: " + line("sets").text);
   CHECK(line("roms").level == Level::Ok && line("roms").fix == "choose-roms", "the roms folder can be changed: " + line("roms").text);
   x.pinmame.vpm = vpm / "nvram";   // vpmu issue 28
   CHECK(line("roms").fix == "roms" && line("roms").other_fix == "choose-roms", "one that is not there: made, or another chosen: " + line("roms").text);
   CHECK(contains(line("roms").text, "(from a test)"), "and where VPMU has it from");
   Vpx none;
   none.app = r;
   none.ini = x.ini;
   bool offered = false;
   for (const Check& c : run_checks(none, {}))
      offered = offered || (c.id == "pinmame" && c.fix == "choose-roms");
   CHECK(offered, "no PinMAME folder at all: a roms folder can be chosen");

   CHECK(choose_sets({}, error) && chosen_sets().empty() && chosen_vpx() == r / "vpx", "the folder for new sets is forgotten, the VPX is not");

   // VPMU's roms folder
   fs::path pm;
   std::string why;
   CHECK(pinmame_for_roms(r / "New" / "roms", pm, why) && pm == r / "New", "a folder called roms: the one that holds it: " + u8(pm));
   CHECK(pinmame_for_roms(path_u8(u8(r / "New" / "roms") + "/"), pm, why) && pm == r / "New", "with a slash at its end: " + u8(pm));
   CHECK(pinmame_for_roms(r / "New", pm, why) && pm == r / "New", "the folder that holds it: " + u8(pm));
   CHECK(!pinmame_for_roms(r / "My sets", pm, why) && contains(why, "called roms"), "neither: " + why);
   CHECK(!pinmame_for_roms(r / "gone" / "roms", pm, why) && contains(why, "not there"), "one that is gone: " + why);

   x.pinmame.vpm = vpm;
   const std::string before = "[Plugin.VPMU]\r\nEnable = 1\r\nPinMAMEPath = " + u8(vpm / "nvram") + "\r\n\r\n[Player]\r\nBGSet = 1\r\n";
   write_file(r / "VPinballX.ini", before);
   write_file(r / "front-end.ini", "[Player]\nBGSet = 0\n");
   for (const char* f : { "VPinballX.ini", "front-end.ini" })
   {
      SettingsFile sf;
      sf.file = r / f;
      sf.exists = true;
      x.settings.push_back(sf);
   }
   const std::string text = pinmame_change_text(r / "New", x);
   CHECK(contains(text, u8(r / "New" / "roms")) && contains(text, "stay in " + u8(vpm / "nvram")) && contains(text, "front-end.ini"), "what it changes is said: " + text);
   CHECK(!contains(pinmame_change_text(vpm, x), "stay in"), "the same nvram folder: nothing on saved scores");
   std::string running;
   if (vpx_running(running))
   {
      CHECK(!use_pinmame_folder(r / "New", x, why) && contains(why, "is running"), "not while VPX runs: " + why);
      std::string same;
      read_file(r / "VPinballX.ini", same);
      CHECK(same == before, "and its settings are as they were");
      std::printf("NOTE: VPX is running: the settings' change itself was not tested\n");
      return;
   }
   CHECK(use_pinmame_folder(r / "New", x, why), "VPMU's roms folder is changed: " + why);
   std::string after;
   read_file(r / "VPinballX.ini", after);
   CHECK(after == "[Plugin.VPMU]\r\nEnable = 1\r\nPinMAMEPath = " + u8(r / "New") + "\r\n\r\n[Player]\r\nBGSet = 1\r\n", "one line of the settings, the rest as it was");
   read_file(r / "front-end.ini", after);
   CHECK(contains(after, "[Plugin.VPMU]\nPinMAMEPath = " + u8(r / "New")), "in each settings file: " + after);
   int copies = 0;
   for (const fs::path& f : list_dir(r, false))
      if (contains(u8(f.filename()), ".before-vpmu-"))
         copies++;
   CHECK(copies == 2, "a copy of each is kept: " + std::to_string(copies));
}

// A VPX that goes by the VPinballX.ini beside its program (Windows), and the folders a settings file names relative to it
void test_portable(const fs::path& root)
{
   const fs::path p = root / "portable", app = p / "vpx", user = p / "user" / "10.9";
   set_env("VPMU_SETTINGS", u8(p / "settings.ini"));
   mkdir(app);
   const int older[4] = { 10, 9, 0, 7546 }, newer[4] = { 10, 9, 0, 7564 }, later[4] = { 10, 10, 0, 100 }, unknown[4] = { 0, 0, 0, 0 };
   CHECK(own_ini(app, user, newer).empty(), "no VPinballX.ini anywhere: VPX was never started");
   write_file(app / "VPinballX.ini", "");
#ifdef _WIN32
   // VPX's first start: an empty file beside the program says it keeps its settings there, to a VPX that knows that
   CHECK(own_ini(app, user, newer) == app / "VPinballX.ini" && own_ini(app, user, later) == app / "VPinballX.ini" && own_ini(app, user, unknown) == app / "VPinballX.ini",
      "an ini beside the program without a version, before the first start: a portable VPX");
   CHECK(own_ini(app, user, older).empty(), "not for a VPX older than that: it copies the file into its user folder");
   write_file(app / "VPinballX.ini", "[Version]\r\nVPinball = 10907564\r\n");
   CHECK(own_ini(app, user, newer).empty(), "nor with a version in it: VPX brings its settings into its user folder");
   mkdir(user);
   CHECK(own_ini(app, user, older) == app / "VPinballX.ini" && own_ini(app, user, newer) == app / "VPinballX.ini", "VPX has its user folder, with no ini in it: the one beside the program");
   write_file(user / "VPinballX.ini", "[Player]\r\n");
   CHECK(own_ini(app, user, newer) == user / "VPinballX.ini", "the user folder's first, when there is one");
   std::error_code ec;
   fs::remove(user / "VPinballX.ini", ec);

   copy_to(root / "vpx" / "new1" / "VPinballX_BGFX64.exe", app / "VPinballX_BGFX64.exe");
   for (const fs::path& d : { app / "My PinMAME" / "roms", app / "VPinMAME" / "roms", app / "My tables" / "Venom" })
      mkdir(d);
   write_file(app / "My tables" / "Venom" / "Venom.vpx", "table");
   write_file(app / "VPinballX.ini", "[Plugin.VPMU]\r\nEnable = 1\r\nPinMAMEPath = My PinMAME\r\n[Frontend]\r\nTableFolders = My tables\r\n");
   Overrides o;
   o.app = app;
   o.user = user;
   Vpx x = locate_vpx(o);
   CHECK(x.portable() && x.ini == app / "VPinballX.ini" && contains(x.settings[0].from, "beside its program"), "a portable VPX: " + u8(x.ini));
   CHECK(x.pinmame.vpm == app / "My PinMAME", "its PinMAME folder is relative to the program's: " + u8(x.pinmame.vpm));
   CHECK(x.tables.size() == 1 && x.tables[0].dir == app / "My tables" / "Venom", "and its tables' too");
   write_file(user / "VPinballX.ini", "[Player]\r\n");
   CHECK(!locate_vpx(o).portable(), "not once its user folder has settings");

   // VPMU uses another PinMAME than the one this VPX has: it is offered, not changed by itself
   write_file(user / "VPinballX.ini", "[Plugin.VPMU]\r\nEnable = 1\r\n");
   x = locate_vpx(o);
   x.pinmame = {};
   x.pinmame.vpm = p / "another PinMAME";
   x.pinmame.from = "a test";
   mkdir(x.pinmame.vpm / "roms");
   std::vector<Check> checks = run_checks(x, {});
   const Check* c = find_check(checks, "pinmame");
   CHECK(c && c->level == Level::Info && c->fix == "pinmame-near" && c->other_fix == "choose-roms" && contains(c->text, u8(app / "VPinMAME")),
      "this VPX's own PinMAME folder is offered: " + (c ? c->text : ""));
   std::string text, running;
   if (!vpx_running(running))
   {
      CHECK(apply_fix("pinmame-near", x, text), "and can be taken: " + text);
      x = locate_vpx(o);
      CHECK(x.pinmame.vpm == app / "VPinMAME", "VPMU loads from it then: " + u8(x.pinmame.vpm));
      checks = run_checks(x, {});
      c = find_check(checks, "pinmame");
      CHECK(c && c->level == Level::Ok && c->fix == "choose-roms" && c->fix_label == "Change...", "the PinMAME folder can be changed: " + (c ? c->text : ""));
   }
#else
   CHECK(own_ini(app, user, newer).empty(), "Linux, macOS: the user folder's only");
#endif
   // PinMAME's own folder, before its first set
   fs::path pm;
   std::string why;
   mkdir(p / "new PinMAME");
   CHECK(!pinmame_for_roms(p / "new PinMAME", pm, why), "an empty folder is no PinMAME folder: " + why);
   write_file(p / "new PinMAME" / "VPinMAME64.dll", "x");
   CHECK(pinmame_for_roms(p / "new PinMAME", pm, why) && pm == p / "new PinMAME", "PinMAME's folder without a roms folder yet is one: " + why);
}

// VPMU in a folder of the user's own: VPX finds it by a plugin.cfg in its plugins folder that names the library in full
void test_own_folder(const fs::path& root)
{
   const fs::path p = root / "own folder", own = p / path_u8("My VPMU \xC3\xBC"), user = p / "user", entry = user / "plugins" / "vpmu";
   mkdir(own);
   mkdir(entry);
   const std::string cfg = std::string("[configuration]\nid = \"VPMU\"\nversion = \"9.9.9\"\n[libraries]\n") + library_key() + " = \"";
   write_file(own / "plugin.cfg", cfg + "plugin-x\"\n");
   write_file(own / "plugin-x", "x");
   write_file(entry / "plugin.cfg", cfg + u8(own / "plugin-x") + "\"\n");
   write_file(user / "VPinballX.ini", "[Plugin.VPMU]\nEnable = 1\n");
   CHECK(is_vpmu_plugin(entry) && vpmu_folder(entry) == own && vpmu_folder(own) == own, "a plugin.cfg that names VPMU in another folder: " + u8(vpmu_folder(entry)));
   Overrides o;
   o.app = root / "vpx" / "new1";
   o.user = user;
   Vpx x = locate_vpx(o);
   CHECK(x.plugin() == own && x.plugin_entry() == entry && plugin_version(x.plugin()) == "9.9.9", "VPMU's folder is that one: " + u8(x.plugin()));
   std::vector<Check> checks = run_checks(x, {});
   const Check* c = find_check(checks, "plugin");
   CHECK(c && contains(c->text, u8(own)) && contains(c->text, "finds it by " + u8(entry / "plugin.cfg")), "the plugin row says both: " + (c ? c->text : ""));
   CHECK(contains(make_report(x, checks, nullptr), "; VPX finds it by "), "and the report");
   std::error_code ec;
   fs::remove(own / "plugin-x", ec);
   x = locate_vpx(o);
   checks = run_checks(x, {});
   c = find_check(checks, "plugin");
   CHECK(x.plugins.empty() && c && c->level == Level::Problem && contains(c->text, "says VPMU is in " + u8(own)) && contains(c->text, "is its drive connected"),
      "the folder is not there: said, with where it was: " + (c ? c->text : ""));
}

// The viewer Watch starts: the one beside the app (the setup's and the package's place), else the plugin folder's
// (VPMU 1.2.6 and older)
void test_viewer(const fs::path& root)
{
   const fs::path app = root / "viewer" / "VPMU", plugin = root / "viewer" / "plugins" / "vpmu";
   mkdir(app);
   mkdir(plugin);
   Vpx x;
   x.plugins = { plugin };
   CHECK(viewer_path(x, app).empty(), "no viewer: none found");
   write_file(plugin / "vpmu_view.exe", "x");
   CHECK(viewer_path(x, app) == plugin / "vpmu_view.exe", "an older VPMU's, in the plugin folder");
   write_file(app / "vpmu_view.exe", "x");
   CHECK(viewer_path(x, app) == app / "vpmu_view.exe", "the one beside the app first");
   x.plugins.clear();
   CHECK(viewer_path(x, app) == app / "vpmu_view.exe", "beside the app, with no plugin folder found");
}

// VPMU in VPX's settings folder is as it should be: the Check page has no word on it. --fix move (Windows): when VPMU's
// setup can move it to VPX's own folder, and that setup's command
void test_move(const fs::path& root)
{
   const fs::path m = root / "move", state = m / "VPMU" / "vpmu-setup.ini", user = m / "user" / "10.9", plugin = user / "plugins" / "vpmu";
   mkdir(m / "VPMU" / "setup");
   mkdir(plugin);
   mkdir(m / "vpx" / "plugins");
   Vpx x;
   x.app = m / "vpx";
   x.app_plugins = x.app / "plugins";
   x.user = user;
   x.ini = user / "VPinballX.ini";
   x.plugins = { plugin };
   x.setup.file = state;
   x.setup.kept = m / "VPMU" / "setup" / "VPMU-setup.exe";
   x.setup.keys = { { "plugin", u8(plugin) }, { "vpx", u8(x.app) } };
   CHECK(!can_move_plugin(x), "no kept setup: nothing can move it");
   write_file(x.setup.kept, "x");
   std::string rows;
   for (const Check& c : run_checks(x, {}))
      if (c.id == "place" || c.fix == "move" || contains(c.text, "settings folder"))
         rows += c.id + ": " + c.text + "; ";
   CHECK(rows.empty(), "VPMU in the settings folder: no hint to move it: " + rows);
#ifdef _WIN32
   CHECK(can_move_plugin(x), "its setup can move it");
   std::string all;
   for (const std::string& part : move_command(x))
      all += part + " ";
   CHECK(contains(all, "/VPMUIN=vpx") && contains(all, "/VPXAPP=" + u8(x.app)) && contains(all, "/VERYSILENT"), "the setup's command for it: " + all);
   all.clear();
   for (const std::string& part : repair_command(x, true))
      all += part + " ";
   CHECK(!contains(all, "/VPMUIN"), "a repair leaves it where it is: " + all);
   CHECK(move_problem(x).empty() || contains(move_problem(x), "close Visual Pinball X"), "nothing in its way: " + move_problem(x));
   CHECK(list_dir(x.app_plugins, false).empty() && list_dir(x.app, false).empty(), "the look whether it can be written leaves nothing there");
   x.setup.keys["vpx"] = u8(m / "another");
   CHECK(!can_move_plugin(x), "not for a VPX the setup did not install for");
   x.setup.keys["vpx"] = u8(x.app);
   x.plugins = { x.app_plugins / "vpmu", plugin };
   CHECK(!can_move_plugin(x) && !move_problem(x).empty(), "nor when VPX loads the one in its own folder");
#else
   CHECK(!can_move_plugin(x), "Linux, macOS: nothing moves it");
#endif
}

int main(int argc, char** argv)
{
   // test_settings's stand-in for a running VPX: it waits, then ends
   if (argc >= 3 && std::string(argv[1]) == "--pretend-vpx")
   {
      std::this_thread::sleep_for(std::chrono::seconds(std::atoi(argv[2])));
      return 0;
   }
   const std::string dir = plat::env("VPMU_TEST_DIR");
   if (dir.empty())
   {
      std::printf("VPMU_TEST_DIR must name an empty scratch folder\n");
      return 2;
   }
   const fs::path root = path_u8(dir);
   std::error_code ec;
   fs::create_directories(root, ec);
   // the update's downloads go to the scratch folder too
   set_env("TMP", u8(root / "tmp"));
   set_env("TEMP", u8(root / "tmp"));
   set_env("TMPDIR", u8(root / "tmp"));
   mkdir(root / "tmp");
   test_finding(root);
   test_no_answer(root);
   test_choice(root);
   test_settings(root);
   test_for_setup(root);
   test_tables(root);
   test_customs(root);
   test_tables_not_opened(root);
   test_folders(root);
   test_portable(root);
   test_own_folder(root);
   test_viewer(root);
   test_move(root);
   test_update_text();
   test_update(root);
   if (plat::env("VPMU_TEST_NETWORK") == "1")
      test_network();
   std::printf("%d passed, %d failed\n", passes, failures);
   return failures == 0 ? 0 : 1;
}
