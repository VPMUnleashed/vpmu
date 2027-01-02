// license:BSD-3-Clause

// VPMU app: what a player opens. Games (which ones VPMU runs, which ones they have, add one, watch one), Check (is
// everything right, and its fixes) and About (version, licences, Check for updates).
//
//    VPMU [--vpx-user <folder>] [--vpx-app <folder>] [--vpx-ini <file>...]   the window
//    VPMU <file|folder>...                                   the window, Add a game with them (dropped on the program)
//    VPMU --report [--out <file>] [...]                      the Check page's report, with the games' sets
//    VPMU --games [...]                                      the games and their sets' status, one a line
//    VPMU --fix <enable|pinmame|roms|unquarantine|repair> [...]
//    VPMU --build <file|folder> [--build <file>...] [--out <folder>] [--python <folder>] [--unity <folder>]
//         [--continue] [--download] [--key-file <file|->] [--install-only]
//         [--custom <name> [--custom-title <title>] [--custom-version <version>] [--older]] [...]
//    VPMU --use-vpx <folder|auto>                            the Visual Pinball X VPMU uses from now on (auto: the one found)
//    VPMU --use-ini <file|auto> [--use-ini <file>...]        the settings files VPX starts with, from now on (auto: VPMU finds them)
//    VPMU --find-vpx [--state <file>] [--out <file>]         the Visual Pinball X VPMU's setup offers, and how it was found
//    VPMU --check-update                                     asks GitHub for VPMU's latest release
//    VPMU --update [...]                                     downloads it, checks it, and installs it for this VPX
//    VPMU --version
//
// --vpx-user names VPX's user folder (the one holding VPinballX.ini) and --vpx-app its program folder, as the
// installers take them; else the VPX chosen with --use-vpx (or in the window) is used, else the one VPMU's setup
// installed for, else the best one found on this computer. --vpx-ini names a settings file VPX starts with (its -ini
// option's file; one --vpx-ini each); else the ones chosen with --use-ini (or in the window) are used, else VPX's own
// VPinballX.ini and the files its shortcuts and a running VPX name with -ini.
//
// --find-vpx is the setup's search (installer/windows/VPMU.iss runs it, with its state file): lines "<how it was found>",
// a line "install=<folder>|<version>|<how>|<why VPMU does not run in it>" for each VPX found when it had to look, a line
// "ini=<file>" for each settings file VPX starts with that is there, then the last one, "vpx=<folder>", with no folder
// when there is none.
//
// --build makes a game's set from the game's software (Add a game, without the window): one file, a Pedretti
// kit's files (a --build each), or a folder of them. The sets go in the --out folder, else as the user's setup has them:
// each with its table when most tables keep their own ROMs (VPX 10.9's <table>/pinmame/roms), else the shared roms
// folder; --continue goes on with a folder's build that did not finish; --download agrees to fetch a part of a set that
// VPMU does not ship from its maker's server (Unity's player, for a Spooky Pinball game; a P-ROC game's Python 2.7 and
// its packages), else the build says what it would fetch and stops; --key-file gives the key of an encrypted update (a
// P-ROC game's .pkg, Spooky's or American Pinball's; the build uses it and keeps it nowhere) or of a Spike 1 game's LCD
// videos (WWE WrestleMania LE's; it goes in <set>.txt beside the set, where PinMAME reads it): a line of the user's file,
// or of standard input for "-". Several keys, a line each: the build takes the first that fits; Dune's and Winchester
// Mystery House's updates take two, the update's passphrase and the game's key.
// What a game runs on besides its set - Python 2.7 (a P-ROC game's), Unity's
// player (Evil Dead, Alice Cooper's display), Godot's release build (Barrels of Fun's games, with VPMU_FAST), MPF with
// its Python (Haggis Pinball's game, with VPMU_FAST) - the build installs once beside VPMU, in the python, unity, godot
// and mpf folders of VPX's VPMU, and puts in no set; --python, --unity, --godot and --mpf name other folders for them,
// and with --out and none of them the build installs none. --install-only, given a game's set made already (one moved
// from another computer, without what its game runs on): only those are installed, the set is left where it is (the
// Games page's Install). --custom makes the software a custom set, a changed version of a Stern Spike 2 game VPMU has:
// <game>_<name>, with its own settings and scores, on the machine of that game's set; given a name that is there, an
// update of it (one from an older day only with --older). Without --custom, software of no set of VPMU's is not built.
// A game VPMU does not run on this system yet is refused by
// name (Builder::not_on_this_system). The log on stdout; exit 0, 1 (a set not built), 2 (usage). Ctrl+C stops it.

#include "app.h"

#include "platform.h"
#include "rombuild/builder.h"
#include "rombuild/choices.h"

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <csignal>
#include <cstdio>
#include <cstring>
#include <fstream>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace
{

struct Options
{
   Overrides where;
   bool report = false, games = false, version = false, help = false, go_on = false, check_update = false, update = false, find_vpx = false;
   bool download = false, install_only = false, older = false;
   std::string fix, out, bad, use_vpx, state, key_file, python, unity, godot, mpf, custom, custom_title, custom_version;
   std::vector<std::string> build, software, use_ini;
};

const char* const usage_text =
   "usage: VPMU [<where>] [<file|folder>...]\n"
   "       VPMU --report [--out <file>] [<where>]\n"
   "       VPMU --games [<where>]\n"
   "       VPMU --fix <enable|pinmame|roms|unquarantine|repair|move> [<where>]\n"
   "       VPMU --build <file|folder> [--build <file>...] [--out <folder>] [--continue] [--download] [--key-file <file|->]\n"
   "                    [--install-only] [--custom <name> [--custom-title <title>] [--custom-version <version>] [--older]]\n"
#if VPMU_FAST
   "                    [--python <folder>] [--unity <folder>] [--godot <folder>] [--mpf <folder>] [<where>]\n"
#else
   "                    [--python <folder>] [--unity <folder>] [<where>]\n"
#endif
   "       VPMU --use-vpx <folder|auto>\n"
   "       VPMU --use-ini <file|auto> [--use-ini <file>...]\n"
   "       VPMU --find-vpx [--state <file>] [--out <file>]\n"
   "       VPMU --check-update\n"
   "       VPMU --update [<where>]\n"
   "       VPMU --version\n"
   "<where>: [--vpx-user <folder>] [--vpx-app <folder>] [--vpx-ini <file>...] (VPX's user folder, program folder,\n"
   "         and each settings file it starts with: the file its -ini option names)\n";

// Where a folder's build keeps its record while it runs (rombuild::Builder::records_dir)
fs::path build_records()
{
   if constexpr (plat::os == plat::Os::Windows)
   {
      const fs::path local = plat::local_appdata();
      return local.empty() ? fs::path() : local / "VPMU" / "runs";
   }
   else if constexpr (plat::os == plat::Os::MacOS)
      return plat::home() / "Library" / "Application Support" / "VPMU" / "runs";
   else
   {
      const std::string xdg = plat::env("XDG_DATA_HOME");
      return (xdg.empty() ? plat::home() / ".local" / "share" : path_u8(xdg)) / "VPMU" / "runs";
   }
}

Options parse(int argc, char** argv)
{
   Options o;
   for (int i = 1; i < argc; i++)
   {
      const std::string a = argv[i];
      const bool has_value = i + 1 < argc;
      if (a == "--vpx-user" && has_value)
         o.where.user = path_u8(argv[++i]);
      else if (a == "--vpx-app" && has_value)
         o.where.app = path_u8(argv[++i]);
      else if (a == "--vpx-ini" && has_value)
         o.where.inis.push_back(path_u8(argv[++i]));
      else if (a == "--use-ini" && has_value)
         o.use_ini.push_back(argv[++i]);
      else if (a == "--out" && has_value)
         o.out = argv[++i];
      else if (a == "--fix" && has_value)
         o.fix = argv[++i];
      else if (a == "--build" && has_value)
         o.build.push_back(argv[++i]);
      else if (a == "--use-vpx" && has_value)
         o.use_vpx = argv[++i];
      else if (a == "--find-vpx")
         o.find_vpx = true;
      else if (a == "--state" && has_value)
         o.state = argv[++i];
      else if (a == "--check-update")
         o.check_update = true;
      else if (a == "--update")
         o.update = true;
      else if (a == "--continue")
         o.go_on = true;
      else if (a == "--download")
         o.download = true;
      else if (a == "--install-only")
         o.install_only = true;
      else if (a == "--key-file" && has_value)
         o.key_file = argv[++i];
      else if (a == "--custom" && has_value)
         o.custom = argv[++i];
      else if (a == "--custom-title" && has_value)
         o.custom_title = argv[++i];
      else if (a == "--custom-version" && has_value)
         o.custom_version = argv[++i];
      else if (a == "--older")
         o.older = true;
      else if (a == "--python" && has_value)
         o.python = argv[++i];
      else if (a == "--unity" && has_value)
         o.unity = argv[++i];
#if VPMU_FAST
      else if (a == "--godot" && has_value)
         o.godot = argv[++i];
      else if (a == "--mpf" && has_value)
         o.mpf = argv[++i];
#endif
      else if (a == "--report")
         o.report = true;
      else if (a == "--games")
         o.games = true;
      else if (a == "--version")
         o.version = true;
      else if (a == "--help" || a == "-h" || a == "/?")
         o.help = true;
      else if (a.rfind("-psn_", 0) == 0) // macOS hands an app started from the Finder its process serial number
         continue;
      else if (!a.empty() && a[0] != '-')  // software dropped on the program: the window, with Add a game open
         o.software.push_back(a);
      else
         o.bad = a;
   }
   return o;
}

void print(const std::string& s)
{
   std::fwrite(s.data(), 1, s.size(), stdout);
   std::fflush(stdout);
}

LibraryState load(Library& lib, const Vpx& x)
{
   LibraryState s;
   if (x.plugins.empty())
      return s;
   s.tried = true;
   s.file = x.plugin() / library_file();
   s.loaded = lib.open(s.file, s.error);
   return s;
}

// --build: Ctrl+C stops the build where it next looks
std::atomic<rombuild::Builder*> g_building { nullptr };

extern "C" void stop_build(int)
{
   if (rombuild::Builder* b = g_building.load())
      b->cancel();
}

bool stderr_is_console()
{
#ifdef _WIN32
   return _isatty(_fileno(stderr)) != 0;
#else
   return isatty(fileno(stderr)) != 0;
#endif
}

int build_command(const Options& o)
{
   // where the sets go: --out, else the folder chosen in Add a game, else as the user's setup has it: each with its table
   // when most tables keep their own ROMs, else the shared roms folder
   fs::path out = path_u8(o.out);
   Vpx x;
   std::vector<GameRow> games;
   bool by_game = false;
   if (o.out.empty())
   {
      x = locate_vpx(o.where);
      out = x.sets.dir.empty() ? x.pinmame.first_roms() : x.sets.dir;
      if (!x.sets.dir.empty())
         print("The sets go in " + u8(out) + ", the folder chosen in Add a game. "
            + (x.sets.loads.empty() ? "VPMU loads no sets from there: move a set to a roms folder of VPMU's to play it." : x.sets.loads) + "\n");
      else if (x.sets_with_tables())
      {
         by_game = true;
         Library lib;
         std::string error;
         if (load(lib, x).loaded)
            lib.games(x.pinmame, games, error);
         if (out.empty())
            out = x.tables.front().dir.parent_path();
      }
      if (out.empty())
      {
         std::fputs("VPMU: no roms folder for new sets (is Visual Pinball X set up for VPMU? see VPMU --report): name one with --out <folder>\n", stderr);
         return 2;
      }
   }
   std::vector<fs::path> inputs;
   for (const std::string& b : o.build)
      inputs.push_back(path_u8(b));
   rombuild::Builder builder;
   builder.continue_run = o.go_on;
   builder.players_only = o.install_only;
   // VPMU's Python, Unity's player, Godot's release build and MPF: --python, --unity, --godot and --mpf, else beside VPX's
   // VPMU when the sets go as the setup has them
   if (!o.python.empty())
      builder.python_dir = path_u8(o.python);
   else if (o.out.empty() && !x.plugin().empty())
      builder.python_dir = x.plugin() / "python";
   if (!o.unity.empty())
      builder.unity_dir = path_u8(o.unity);
   else if (o.out.empty() && !x.plugin().empty())
      builder.unity_dir = x.plugin() / "unity";
   // a maker's PinMAME (Bride of Pinbot 2.0's): beside VPX's VPMU as Unity's player is, or in --python's VPMU folder
   if (o.out.empty() && !x.plugin().empty())
      builder.pinmame_dir = x.plugin() / "pinmame";
   else if (!o.python.empty())
      builder.pinmame_dir = path_u8(o.python).parent_path() / "pinmame";
   if (!o.godot.empty())
      builder.godot_dir = path_u8(o.godot);
   else if (o.out.empty() && !x.plugin().empty())
      builder.godot_dir = x.plugin() / "godot";
   if (!o.mpf.empty())
      builder.mpf_dir = path_u8(o.mpf);
   else if (o.out.empty() && !x.plugin().empty())
      builder.mpf_dir = x.plugin() / "mpf";
   builder.user_agent = std::string("VPMU/") + VPMU_VERSION;
   builder.may_download = [&o](const std::string& question) {
      print(question + (o.download ? " Yes (--download).\n" : " No: run the build again with --download to agree.\n"));
      return o.download;
   };
   // A key (an encrypted update's, a Spike 1 game's videos'): the lines of the user's file or of standard input, each read
   // when the ones before it did not fit
   std::vector<std::string> keys;
   std::ifstream key_lines;
   bool key_lines_open = false;
   size_t next_key = 0;
   builder.ask_key = [&](const rombuild::KeyRequest& ask) {
      const bool first = ask.wrong.empty();
      const std::string what = ask.field == "Key" ? "key" : "passphrase";
      if (o.key_file.empty())
      {
         if (!ask.optional)
            print(ask.question + " " + ask.format + (ask.more ? " Give both with --key-file <file> (a text file with the passphrase and the key, a line each), or "
                                                                "--key-file - to read them from standard input.\n"
                                                              : " No " + what + ": give it with --key-file <file> (a text file with the " + what + " on a line), or "
                                                                "--key-file - to read it from standard input.\n"));
         return std::string();
      }
      if (first)
         next_key = 0;
      if (o.key_file != "-" && !key_lines_open)
      {
         key_lines.open(path_u8(o.key_file), std::ios::binary);
         if (!key_lines)
            throw rombuild::BuildError("The key file " + o.key_file + " can not be read.");
         key_lines_open = true;
      }
      while (next_key >= keys.size())
      {
         std::string line;
         bool more = true;
         if (o.key_file == "-")
         {
            int c;
            while ((c = std::fgetc(stdin)) != EOF && c != '\n')
               line += static_cast<char>(c);
            more = c != EOF;
         }
         else
            more = static_cast<bool>(std::getline(key_lines, line));
         if (line.find_first_not_of(" \t\r") != std::string::npos)
            keys.push_back(line);
         else if (!more)
         {
            if (first)
               print(ask.question + " " + ask.format + " There is no " + what + " in what --key-file names.\n");
            return std::string();
         }
      }
      if (first)
         print(ask.question + " " + ask.format + " A " + what + " was given (--key-file).\n");
      return keys[next_key++];
   };
   // a custom: its name is --custom's
   std::string custom_base;
   builder.as_custom = !o.custom.empty();
   builder.ask_custom = [&o, &custom_base](const rombuild::CustomRequest& ask) {
      rombuild::CustomAnswer answer;
      custom_base = ask.base;
      std::string differ;
      for (const std::string& f : ask.differ)
         differ += (differ.empty() ? "" : ", ") + f;
      if (ask.wrong.empty())
         print("A custom version of " + ask.title + (ask.date.empty() ? "" : ", from " + ask.date) + "."
            + (differ.empty() ? "" : " Not as Stern made them: " + differ + ". If the file is from Stern itself, it is damaged.") + "\n");
      if (o.custom.empty())
         print("Give it a name with --custom <name>: its set is then " + ask.game + "_<name>.\n");
      else if (!ask.wrong.empty())
         print(ask.wrong + (ask.older ? " --older puts it in its place all the same.\n" : "\n"));
      else
      {
         answer.name = o.custom;
         answer.title = o.custom_title;
         answer.version = o.custom_version;
         answer.older_too = o.older;
      }
      return answer;
   };
   if (by_game)
      builder.place = [&x, &games, &custom_base](const std::string& set) {
         std::string why;
         fs::path p = place_set(x, games, set, why, custom_base);
         if (p.empty())
            throw rombuild::BuildError(set + ": " + why);
         print(set + ".zip goes in " + why + ": " + u8(p) + "\n");
         return p;
      };
   // the stage and its progress on one line of the console, wiped before a line of the log
   const bool console = stderr_is_console();
   std::string shown, last;
   auto wipe = [&shown] {
      if (!shown.empty())
         std::fprintf(stderr, "\r%s\r", std::string(shown.size(), ' ').c_str());
      shown.clear();
   };
   builder.log = [&wipe](const std::string& line) {
      wipe();
      print(line + "\n");
   };
   builder.progress = [&](const std::string& stage, double f) {
      if (!console)
         return;
      std::string text = stage + (f >= 0 && f < 1 ? " (" + std::to_string(static_cast<int>(f * 100)) + "%)" : "");
      if (text.size() > 78)
         text = text.substr(0, 78);
      if (text == last)
         return;
      last = text;
      wipe();
      std::fputs(text.c_str(), stderr);
      std::fflush(stderr);
      shown = text;
   };
   g_building = &builder;
   std::signal(SIGINT, stop_build);
   int code = 0;
   try
   {
      builder.build(inputs, out);
      if (builder.failed > 0)
         code = 1;   // a folder's build: a file gave no set
      if (!builder.summary.empty())
      {
         wipe();
         print(builder.summary + "\n");
      }
   }
   catch (const rombuild::Cancelled&)
   {
      wipe();
      print((builder.summary.empty() ? std::string("Stopped.") : builder.summary) + "\n");
      code = 1;
   }
   catch (const std::exception& e)
   {
      wipe();
      std::fprintf(stderr, "Not built: %s\n", e.what());
      code = 1;
   }
   wipe();
   std::signal(SIGINT, SIG_DFL);
   g_building = nullptr;
   return code;
}

// --use-vpx: the VPX VPMU uses from now on (the window's "Change..."), or auto: the one found
int use_vpx_command(const Options& o)
{
   std::string error;
   if (o.use_vpx == "auto")
   {
      if (!choose_vpx({}, error))
      {
         std::fprintf(stderr, "VPMU: %s\n", error.c_str());
         return 1;
      }
      const Vpx x = locate_vpx({});
      print("VPMU finds Visual Pinball X itself: " + (x.app.empty() ? std::string("none found") : u8(x.app) + " (" + vpx_from_text(x) + ")") + "\n");
      return 0;
   }
   VpxInstall in;
   if (!vpx_in_folder(path_u8(o.use_vpx), in, error))
   {
      std::fprintf(stderr, "VPMU: not used: %s\n", error.c_str());
      return 1;
   }
   if (!choose_vpx(in.dir, error))
   {
      std::fprintf(stderr, "VPMU: %s\n", error.c_str());
      return 1;
   }
   print("VPMU uses the Visual Pinball X in " + u8(in.dir) + (in.version_text().empty() ? std::string() : " (" + in.version_text() + ")") + "\n");
   return 0;
}

// --use-ini: the settings files VPX starts with, from now on (the window's "Change..." for them), or auto: VPMU finds
// them (VPX's own, and the files its shortcuts and a running VPX name with -ini)
int use_ini_command(const Options& o)
{
   std::string error;
   std::vector<fs::path> files;
   if (!(o.use_ini.size() == 1 && o.use_ini[0] == "auto"))
      for (const std::string& f : o.use_ini)
      {
         fs::path p = path_u8(f);
         std::error_code ec;
         if (p.is_relative())
            p = fs::absolute(p, ec);
         if (!settings_file_ok(p, error))
         {
            std::fprintf(stderr, "VPMU: not used: %s\n", error.c_str());
            return 1;
         }
         files.push_back(p.lexically_normal());
      }
   if (!choose_inis(files, error))
   {
      std::fprintf(stderr, "VPMU: %s\n", error.c_str());
      return 1;
   }
   const Vpx x = locate_vpx({});
   std::string text = files.empty() ? "VPMU finds Visual Pinball X's settings itself:" : "VPMU goes by these settings files:";
   for (const SettingsFile& s : x.settings)
      text += "\n  " + u8(s.file) + " (" + s.from + (s.exists ? "" : "; not there") + ")";
   print(text + (x.settings.empty() ? " none found\n" : "\n"));
   return 0;
}

// --find-vpx: what VPMU's setup offers as the Visual Pinball X to install for, and the settings files it turns VPMU
// on in. The setup waits for the last line
int find_vpx_command(const Options& o)
{
   std::vector<std::string> log;
   std::vector<VpxInstall> installs;
   const fs::path dir = vpx_for_setup(path_u8(o.state), log, &installs);
   std::string text;
   for (const std::string& l : log)
      text += l + "\n";
   for (const VpxInstall& in : installs)   // '|' is in no Windows path
      text += "install=" + u8(in.dir) + "|" + in.version_text() + "|" + (in.recency < 0 ? std::string("it is running") : in.found_by) + "|" + in.problem + "\n";
   if (!dir.empty())
      for (const fs::path& f : settings_for_setup(dir))
         text += "ini=" + u8(f) + "\n";
   text += "vpx=" + u8(dir) + "\n";
   if (o.out.empty())
      print(text);
   else if (!write_file(path_u8(o.out), text))
   {
      std::fprintf(stderr, "VPMU: %s could not be written\n", o.out.c_str());
      return 1;
   }
   return 0;
}

// --check-update, --update: the window's "Check for updates" and "Download and install", without the window
int update_command_line(const Options& o)
{
   const UpdateResult u = check_for_update();
   if (!u.ok)
   {
      std::fprintf(stderr, "VPMU: the check did not work: %s\n", u.error.c_str());
      return 1;
   }
   if (!u.newer)
   {
      print("This is the newest VPMU (" + u.latest + ").\n");
      return 0;
   }
   print("VPMU " + u.latest + " is out: " + u.url + "\n");
   if (o.check_update)
      return 0;
   if (u.asset.empty())
   {
      std::fprintf(stderr, "VPMU: its release has no VPMU for this system, or no SHA256SUMS.txt\n");
      return 1;
   }
   std::string running;
   if (vpx_running(running))
   {
      std::fprintf(stderr, "VPMU: Visual Pinball X is running (%s): close it first, its files are in use\n", running.c_str());
      return 1;
   }
   const Vpx x = locate_vpx(o.where);
   plat::Transfer t;
   fs::path file;
   std::string error;
   print("Downloading " + u.asset + "...\n");
   if (!download_update(u, t, file, error))
   {
      std::fprintf(stderr, "VPMU: not installed: %s\n", error.c_str());
      return 1;
   }
   print(u.asset + " downloaded; its SHA-256 is the one its release lists\n");
   const std::vector<std::string> cmd = update_command(x, file, false, error);
   if (cmd.empty())
   {
      std::fprintf(stderr, "VPMU: not installed: %s\n", error.c_str());
      return 1;
   }
   int code = 0;
   std::error_code ec;
   fs::remove(update_log(), ec);
   // Windows: the setup replaces this program, so it is started and this one ends (its log says when it is done)
   if (!plat::spawn(cmd, plat::os != plat::Os::Windows, &code, error, plat::os == plat::Os::Windows ? fs::path() : update_log()))
   {
      std::fprintf(stderr, "VPMU: the installer did not start: %s\n", error.c_str());
      return 1;
   }
   if constexpr (plat::os == plat::Os::Windows)
   {
      print("VPMU's setup is installing VPMU " + u.latest + " (its log: " + u8(update_log()) + ")\n");
      return 0;
   }
   std::string log;
   read_file(update_log(), log);
   print(log);
   print(code == 0 ? "VPMU " + u.latest + " is installed\n" : "the installer failed (its log: " + u8(update_log()) + ")\n");
   return code == 0 ? 0 : 1;
}

int command_line(const Options& o)
{
   const std::string bad = !o.bad.empty() ? o.bad : o.software.empty() ? std::string() : o.software.front();
   if (!bad.empty() || o.help)
   {
      if (!bad.empty())
         std::fprintf(stderr, "VPMU: what is %s?%s\n", bad.c_str(), o.software.empty() || !o.bad.empty() ? "" : " (--build <file> builds one)");
      std::fputs(usage_text, o.help ? stdout : stderr);
      return o.help ? 0 : 2;
   }
   if (o.version)
   {
#ifdef VPMU_UPDATE_TEST
      print(std::string("VPMU ") + VPMU_VERSION + " (a test build: VPMU_UPDATE_FROM stands in for GitHub)\n");
#else
      print(std::string("VPMU ") + VPMU_VERSION + "\n");
#endif
      return 0;
   }
   if (!o.build.empty())
      return build_command(o);
   if (!o.use_vpx.empty())
      return use_vpx_command(o);
   if (!o.use_ini.empty())
      return use_ini_command(o);
   if (o.find_vpx)
      return find_vpx_command(o);
   if (o.check_update || o.update)
      return update_command_line(o);
   if (o.older || !o.custom.empty() || !o.custom_title.empty() || !o.custom_version.empty())
   {
      std::fputs("VPMU: --custom, --custom-title, --custom-version and --older go with --build\n", stderr);
      std::fputs(usage_text, stderr);
      return 2;
   }
   if (o.go_on || o.download || o.install_only || !o.key_file.empty() || !o.python.empty() || !o.unity.empty() || !o.godot.empty() || !o.mpf.empty())
   {
      std::fputs(o.go_on ? "VPMU: --continue goes with --build\n" : o.download ? "VPMU: --download goes with --build\n"
         : o.install_only ? "VPMU: --install-only goes with --build\n"
         : !o.key_file.empty() ? "VPMU: --key-file goes with --build\n"
         : !o.python.empty() ? "VPMU: --python goes with --build\n" : !o.unity.empty() ? "VPMU: --unity goes with --build\n"
         : !o.godot.empty() ? "VPMU: --godot goes with --build\n" : "VPMU: --mpf goes with --build\n", stderr);
      std::fputs(usage_text, stderr);
      return 2;
   }
   const Vpx x = locate_vpx(o.where, o.report);   // the report lists every VPX there is
   if (!o.fix.empty())
   {
      std::string text;
      const bool move = o.fix == "move";   // VPMU's plugin to VPX's program folder: its setup does it, as a repair
      if (move)
         if (const std::string why = move_problem(x); !why.empty())
         {
            std::fprintf(stderr, "VPMU: not moved: %s\n", why.c_str());
            return 1;
         }
      if (o.fix == "repair" || move)
      {
         const std::vector<std::string> cmd = move ? move_command(x) : repair_command(x, false);
         if (cmd.empty())
         {
            std::fprintf(stderr, "VPMU: the installer's copy is gone: download VPMU again (%s)\n", releases_url);
            return 1;
         }
         // Windows: the setup replaces this program, so it is started and this one ends (its log says when it is done)
         int code = 0;
         std::error_code ec;
         fs::remove(repair_log(), ec);
         if (!plat::spawn(cmd, plat::os != plat::Os::Windows, &code, text))
         {
            std::fprintf(stderr, "VPMU: the repair did not start: %s\n", text.c_str());
            return 1;
         }
         if constexpr (plat::os == plat::Os::Windows)
            print((move ? "VPMU's setup is moving VPMU to " + u8(x.app_plugins / "vpmu") : std::string("VPMU's setup is repairing VPMU"))
               + " (its log: " + u8(repair_log()) + ")\n");
         else
            print(code == 0 ? "VPMU is repaired\n" : "the repair failed\n");
         return code == 0 ? 0 : 1;
      }
      const bool ok = apply_fix(o.fix, x, text);
      print(text + "\n");
      return ok ? 0 : 1;
   }
   Library lib;
   const LibraryState ls = load(lib, x);
   std::vector<GameRow> rows;
   std::string error;
   const bool scanned = ls.loaded && lib.scan(x.pinmame, x.tables, rows, error);
   if (o.games)
   {
      if (!ls.loaded)
      {
         std::fprintf(stderr, "VPMU: the library is not loaded: %s\n", ls.tried ? ls.error.c_str() : "VPMU is not installed for this VPX");
         return 1;
      }
      // what a ready set's game runs on beside VPMU that is not there (the Games page's Install puts it there)
      rombuild::Builder need_check;
      if (!x.plugin().empty())
      {
         need_check.python_dir = x.plugin() / "python";
         need_check.unity_dir = x.plugin() / "unity";
         need_check.pinmame_dir = x.plugin() / "pinmame";
         need_check.godot_dir = x.plugin() / "godot";
         need_check.mpf_dir = x.plugin() / "mpf";
      }
      std::string s;
      for (const GameRow& g : rows)
      {
         s += g.name + "\t" + (g.status == SetStatus::Wrong ? std::to_string(g.wrong.size()) + " ROMs wrong" : status_text(g)) + "\t" + g.title
            + (g.places.empty() ? std::string() : "\t" + g.where()) + (g.is_custom() ? "\t" + g.custom_text() : std::string()) + "\n";
         for (const std::string& w : g.wrong)
            s += "\t" + w + "\n";
         const SetPlace* p = g.status == SetStatus::Ready && !x.plugin().empty() ? g.ready_place() : nullptr;
         const fs::path zip = p ? p->roms / path_u8(g.name + ".zip") : fs::path();
         for (const rombuild::Builder::Need& n : p ? need_check.needs(g.name, zip) : std::vector<rombuild::Builder::Need>())
            s += "\t" + (n.cannot.empty() ? "needs " + n.what + (n.from == "its set" ? " (out of the set)" : " (from " + n.from + ", about "
               + std::to_string((n.bytes + 524288) / 1048576) + " MB)") + ": VPMU --build \"" + u8(zip) + "\" --install-only" : n.cannot) + "\n";
      }
      print(s);
      return scanned ? 0 : 1;
   }
   const std::string r = make_report(x, run_checks(x, ls), scanned ? &rows : nullptr);
   if (!o.out.empty())
   {
      if (!write_file(path_u8(o.out), r))
      {
         std::fprintf(stderr, "VPMU: %s could not be written\n", o.out.c_str());
         return 1;
      }
      return 0;
   }
   print(r);
   return 0;
}

void setup_style(float scale)
{
   ImGuiStyle& style = ImGui::GetStyle();
   style = ImGuiStyle();
   ImGui::StyleColorsDark(&style);
   style.FontSizeBase = 16.0f;
   style.WindowPadding = ImVec2(12, 10);
   style.FramePadding = ImVec2(8, 4);
   style.ItemSpacing = ImVec2(8, 6);
   style.FrameRounding = 4.0f;
   style.GrabRounding = 4.0f;
   style.TabRounding = 4.0f;
   style.WindowBorderSize = 0.0f;
   style.ScaleAllSizes(scale);
   style.FontScaleDpi = scale;
}

int window(const Options& o)
{
   SDL_SetAppMetadata("VPMU", VPMU_VERSION, "io.github.vpmunleashed.vpmu");
   if (!SDL_Init(SDL_INIT_VIDEO))
   {
      std::fprintf(stderr, "VPMU: no window: %s\n", SDL_GetError());
      return 1;
   }
   float scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
   if (scale <= 0.0f)
      scale = 1.0f;
   SDL_Window* win = SDL_CreateWindow("VPMU", static_cast<int>(1040 * scale), static_cast<int>(700 * scale),
      SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN | SDL_WINDOW_HIGH_PIXEL_DENSITY);
   SDL_Renderer* renderer = win ? SDL_CreateRenderer(win, nullptr) : nullptr;
   if (!renderer)
   {
      SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "VPMU", (std::string("VPMU could not open its window: ") + SDL_GetError()).c_str(), nullptr);
      SDL_Quit();
      return 1;
   }
   SDL_SetRenderVSync(renderer, 1);
   SDL_SetWindowMinimumSize(win, static_cast<int>(640 * scale), static_cast<int>(420 * scale));
   SDL_SetWindowPosition(win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
   SDL_ShowWindow(win);

   IMGUI_CHECKVERSION();
   ImGui::CreateContext();
   ImGuiIO& io = ImGui::GetIO();
   io.IniFilename = nullptr;   // no window layout is kept: VPMU's settings, the VPX and its settings files chosen, are in settings_file()
   io.LogFilename = nullptr;
   io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
   setup_style(scale);
   ImFontConfig font;
   font.FontDataOwnedByAtlas = false;
   io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(font_noto_sans), static_cast<int>(font_noto_sans_size), 0.0f, &font);
   ImGui_ImplSDL3_InitForSDLRenderer(win, renderer);
   ImGui_ImplSDLRenderer3_Init(renderer);

   int code = 0;
   {
      App app(o.where);
      app.set_open_url([](const std::string& url) { SDL_OpenURL(url.c_str()); });
      // the system's dialogs (Add a game's Files... and Folder..., VPX's folder, its settings files), which answer on a
      // thread of their own
      app.set_picker([win](App::Pick what, std::function<void(std::vector<std::string>)> done) {
         using Done = std::function<void(std::vector<std::string>)>;
         auto* answer = new Done(std::move(done));
         const SDL_DialogFileCallback picked = [](void* userdata, const char* const* list, int) {
            Done* f = static_cast<Done*>(userdata);
            std::vector<std::string> paths;
            for (; list && *list; list++)
               paths.emplace_back(*list);
            (*f)(std::move(paths));
            delete f;
         };
         if (what == App::Pick::Folder)
            SDL_ShowOpenFolderDialog(picked, answer, win, nullptr, false);
         else if (what == App::Pick::Settings)
         {
            static const SDL_DialogFileFilter filters[] = { { "Settings files", "ini" }, { "All files", "*" } };
            SDL_ShowOpenFileDialog(picked, answer, win, filters, 2, nullptr, true);
         }
         else
         {
            static const std::string software = rombuild::software_extensions();
            static const SDL_DialogFileFilter filters[] = { { "The game's software", software.c_str() }, { "All files", "*" } };
            SDL_ShowOpenFileDialog(picked, answer, win, filters, 2, nullptr, true);
         }
      });
      if (!o.software.empty())   // dropped on the program, as on the window
      {
         app.drop_begin();
         for (const std::string& s : o.software)
            app.dropped(s);
      }
      bool done = false;
      while (!done && !app.wants_quit())
      {
         // a frame when something happens, and a few a second for the work beside the window
         SDL_WaitEventTimeout(nullptr, 100);
         SDL_Event e;
         while (SDL_PollEvent(&e))
         {
            ImGui_ImplSDL3_ProcessEvent(&e);
            if (e.type == SDL_EVENT_QUIT || (e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && e.window.windowID == SDL_GetWindowID(win)))
               done = app.close_requested();   // a set being built: asks first
            if (e.type == SDL_EVENT_DROP_BEGIN)
               app.drop_begin();
            if (e.type == SDL_EVENT_DROP_FILE && e.drop.data)
               app.dropped(e.drop.data);
            if (e.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED)
            {
               const float s = SDL_GetWindowDisplayScale(win);
               if (s > 0.0f && s != scale)
               {
                  scale = s;
                  setup_style(scale);
               }
            }
         }
         if (SDL_GetWindowFlags(win) & SDL_WINDOW_MINIMIZED)
            continue;
         ImGui_ImplSDLRenderer3_NewFrame();
         ImGui_ImplSDL3_NewFrame();
         ImGui::NewFrame();
         app.draw(io.DisplaySize.x, io.DisplaySize.y);
         ImGui::Render();
         SDL_SetRenderScale(renderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
         SDL_SetRenderDrawColorFloat(renderer, 0.06f, 0.06f, 0.07f, 1.0f);
         SDL_RenderClear(renderer);
         ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
         SDL_RenderPresent(renderer);
      }
   }
   ImGui_ImplSDLRenderer3_Shutdown();
   ImGui_ImplSDL3_Shutdown();
   ImGui::DestroyContext();
   SDL_DestroyRenderer(renderer);
   SDL_DestroyWindow(win);
   SDL_Quit();
   return code;
}

} // namespace

int main(int argc, char** argv)
{
   const Options o = parse(argc, argv);
   rombuild::Builder::records_dir = build_records();
   if (o.report || o.games || o.version || o.help || !o.fix.empty() || !o.bad.empty() || !o.build.empty() || o.go_on || o.download || o.install_only
      || !o.use_vpx.empty()
      || !o.use_ini.empty() || o.check_update || o.update || o.find_vpx || !o.key_file.empty() || !o.python.empty() || !o.unity.empty() || !o.godot.empty()
      || !o.mpf.empty())
   {
      plat::attach_console();
      return command_line(o);
   }
   plat::hold_app_mutex();
   const int code = window(o);
   plat::release_app_mutex();
   return code;
}
