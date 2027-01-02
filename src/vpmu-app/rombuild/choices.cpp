// license:BSD-3-Clause

// Add a game's page and its file dialog, from the builder's tables (choices.h)

#include "choices.h"

#include "sets.h"

#include <algorithm>
#include <cstring>

namespace rombuild
{

namespace
{

// Where a game's set can be made and played: on every system VPMU runs on; on a PC (x64) with Windows or Linux, which run
// Spooky Pinball's, the P-ROC and Barrels of Fun's games (VPMU_SPOOKY_PROC, sets.h: not an ARM64 board or a Mac); on Windows
enum class On { every_system, pc, windows, experimental_mac_tank };

struct Game
{
   std::string maker, name;
   std::string extension;   // its software's, "" for one the file dialog has anyway
   On on;
};

std::string extension_of(const std::string& name)
{
   const size_t dot = name.rfind('.');
   return dot == std::string::npos ? std::string() : name.substr(dot);
}

std::vector<Game> all_games()
{
   std::vector<Game> games;
   auto chicago = [&games](const CgcGame& g) { games.push_back({ "Chicago Gaming", g.name, "", On::every_system }); };
   chicago(*pulp_fiction_codes[0]);   // a game's codes have one name
   chicago(cactus_canyon_117);
   for (const CgcGame* g : wpc_remakes)
      chicago(*g);
   for (const PedrettiKit* g : pedretti_kits)
      games.push_back({ "Pedretti Gaming", g->name, ".code", On::every_system });
   games.push_back({ "Pedretti Gaming", totan::name, "", On::every_system });
   for (size_t i = 0; i < spooky_game_count; i++)
      games.push_back({ "Spooky Pinball", spooky_games[i].name, spooky_games[i].extension, On::pc });
   for (const FastGame& g : spooky_godot_games)
   {
      const bool linux_too = std::any_of(godot_engines, godot_engines + godot_engine_count,
         [&g](const GodotEngine& e) { return e.on_linux && std::strcmp(e.version, g.godot) == 0; });
      // one entry a game: its versions share its name
      const bool listed = std::any_of(games.begin(), games.end(), [&g](const Game& x) { return x.maker == "Spooky Pinball" && x.name == g.name; });
      if (!listed)
         games.push_back({ "Spooky Pinball", g.name, ".looney", linux_too ? On::pc : On::windows });
   }
   for (size_t i = 0; i < proc_game_count; i++)
   {
      // Windows only: a game that is a Linux program of the maker's (Builder::build_proc)
      const ProcGame& g = proc_games[i];
      On on = g.image ? On::windows : On::pc;
#if defined(__APPLE__) && VPMU_MACOS_TANK_BUILD
      if (std::strcmp(g.set, "tank_260727b") == 0)
         on = On::experimental_mac_tank;
#endif
      games.push_back({ g.maker, g.name, extension_of(g.package), on });
   }
   for (size_t i = 0; i < pb_game_count; i++)
      if (!pb_games[i].over)   // a newer version, of the same name
         games.push_back({ pb_games[i].maker, pb_games[i].name, extension_of(pb_games[i].image), On::pc });
#if VPMU_FAST
   for (size_t i = 0; i < fast_game_count; i++)
   {
      const bool linux_too = std::any_of(godot_engines, godot_engines + godot_engine_count,
         [i](const GodotEngine& e) { return e.on_linux && std::strcmp(e.version, fast_games[i].godot) == 0; });
      games.push_back({ "Barrels of Fun", fast_games[i].name, ".fun", linux_too ? On::pc : On::windows });
   }
   for (size_t i = 0; i < mpf_game_count; i++)
      games.push_back({ mpf_games[i].maker, mpf_games[i].name, mpf_games[i].script ? ".zip" : ".iso", On::windows });
#endif
   return games;
}

bool here(On on)
{
#ifdef _WIN32
   (void)on;
   return true;
#else
   return on == On::every_system || (on == On::pc && VPMU_SPOOKY_PROC)
      || (on == On::experimental_mac_tank && VPMU_MACOS_TANK_BUILD);
#endif
}

} // namespace

std::vector<Choice> add_game_choices()
{
   std::vector<Choice> rows {
      { "Stern SPIKE 1", "the SD-card image (.iso.zip, .iso), a card dump (.bin, .img, .raw, .7z) or an update package (.spk)", "", "" },
      { "Stern SPIKE 2", "the SD-card image (.sdcard.raw.zip) or a card dump (.bin, .img, .raw, .7z)", "", "" },
   };
   // what to choose here, and what the games VPMU does not play here are made of where it does
   struct Maker
   {
      const char* name;
      std::string choose, elsewhere;
      bool extensions = false;   // its games' extensions after `choose`
   };
   std::vector<Maker> makers {
      { "Chicago Gaming", "the game's software, the card image in it, or a dump of the machine's eMMC", "" },
      { "Pedretti Gaming", std::string("any one of the game's files: the others are found beside it (") + totan::name + ": its SD-card image)", "" },
      { "Spooky Pinball", "the game's update package", "the game's update package", true },
      { "American Pinball", "the game's update package", "the game's update package", true },
#ifdef _WIN32
      { "Dutch Pinball", "the game's set (tbl_115.zip, bop2_121.zip) if you have it; else the newest update (.zip) and a zip of the machine's "
        "game folder (Bride of Pinbot 2.0: or the full version 1.16's update)", "" },
#else
      // a set made on Windows holds no Python for this system
      { "Dutch Pinball", "the newest update (.zip) and a zip of the machine's game folder (Bride of Pinbot 2.0: or the full version 1.16's "
        "update); or the game's set (tbl_115.zip, bop2_121.zip) if you have made it on this system",
        "the newest update and a zip of the machine's game folder" },
#endif
      { "Pinball Brothers", "the game's set (alien_40.zip) if you have it; else the maker's restore image (clonezilla-live-alien40.iso). For a newer "
        "version, the maker's updates with either of them: Alien 4.14 takes two (pbap411.upd, pbap414.upd), and so does Queen 2.10 (pbq0204A.upd, pbq0210G.upd). Predator: its whole update (pbpp_predator_game_1_0.upd) and the newest "
        "(pbpp_predator_game_1_0_2.upd) together", "the game's set, or the maker's restore image; and its updates" },
      { "Heighway Pinball", "the game's set (alienh_14.zip) if you have it; else the image of the machine's disk (hpa14.img.gz). For a newer "
        "version, its update (hpa18.upd) with either of them", "the game's set, or the image of the machine's disk; and its update" },
      { "Barrels of Fun", "the game's update", "the game's update", true },
      { "Haggis Pinball", "the game's update for the machine", "the game's update", true },
      { "HEXA Pinball", "the game's update for the machine", "the game's update", true },
   };
   const char* const only_windows = "Windows only, for now";
   const std::vector<Game> games = all_games();
   for (const Maker& maker : makers)
   {
      std::string made, on_pc, on_windows, extensions;
      bool windows_only = true, experimental = false;
      for (const Game& g : games)
      {
         if (g.maker != maker.name)
            continue;
         std::string& list = here(g.on) ? made : g.on == On::pc ? on_pc : on_windows;
         list += (list.empty() ? "" : ", ") + g.name;
         windows_only = windows_only && g.on == On::windows;
         experimental = experimental || g.on == On::experimental_mac_tank;
         if (here(g.on) && !g.extension.empty() && (extensions + ",").find(g.extension + ",") == std::string::npos)
            extensions += (extensions.empty() ? "" : ", ") + g.extension;
      }
      if (!made.empty())
      {
         std::string choose = maker.extensions ? maker.choose + " (" + extensions + ")" : maker.choose;
         if (experimental)
            choose += " — experimental macOS Galactic Tank Force set creation";
         rows.push_back({ maker.name, choose, made, windows_only ? only_windows : "" });
      }
      if (!on_pc.empty())
         rows.push_back({ maker.name, maker.elsewhere + ", in VPMU on a Windows or Linux PC", on_pc, "Windows and Linux PCs only" });
      if (!on_windows.empty())
         rows.push_back({ maker.name, maker.elsewhere + ", in VPMU for Windows", on_windows, only_windows });
   }
   return rows;
}

std::string software_extensions()
{
   std::string list = "zip;7z;iso;spk;bin;img;raw";
   for (size_t i = 0; i < pb_game_count; i++)
      if (pb_games[i].update && (";" + list + ";").find(";" + extension_of(pb_games[i].update).substr(1) + ";") == std::string::npos)
         list += ";" + extension_of(pb_games[i].update).substr(1);
   for (const Game& g : all_games())
      if (g.extension.size() > 1 && (";" + list + ";").find(";" + g.extension.substr(1) + ";") == std::string::npos)
         list += ";" + g.extension.substr(1);
   return list;
}

} // namespace rombuild
