// license:BSD-3-Clause

// Add a game's page and its file dialog, from the builder's tables (choices.h)

#include "choices.h"

#include "sets.h"

#include <algorithm>

namespace rombuild
{

namespace
{

// Where a game's set can be made and played: on every system VPMU runs on; on those that run Spooky Pinball's and the
// P-ROC games (VPMU_SPOOKY_PROC, sets.h); on Windows
enum class On { every_system, spooky_proc, windows };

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
      games.push_back({ "Spooky Pinball", spooky_games[i].name, spooky_games[i].extension, On::spooky_proc });
   for (const FastGame& g : spooky_godot_games)
      games.push_back({ "Spooky Pinball", g.name, ".looney", On::windows });
   for (size_t i = 0; i < proc_game_count; i++)
   {
      // Windows only: a game whose menu runs the maker's own PinMAME, one made for a Python VPMU has for Windows, one
      // that is a Linux program of the maker's (Builder::build_proc)
      const ProcGame& g = proc_games[i];
      games.push_back({ g.maker, g.name, extension_of(g.package), g.maker_pinmame || g.python || g.image ? On::windows : On::spooky_proc });
   }
   for (size_t i = 0; i < pb_game_count; i++)
      games.push_back({ "Pinball Brothers", pb_games[i].name, extension_of(pb_games[i].image), On::windows });
#if VPMU_FAST
   for (size_t i = 0; i < fast_game_count; i++)
      games.push_back({ "Barrels of Fun", fast_games[i].name, ".fun", On::windows });
   for (size_t i = 0; i < mpf_game_count; i++)
      games.push_back({ mpf_games[i].maker, mpf_games[i].name, ".iso", On::windows });
#endif
   return games;
}

bool here(On on)
{
#ifdef _WIN32
   (void)on;
   return true;
#else
   return on == On::every_system || (on == On::spooky_proc && VPMU_SPOOKY_PROC);
#endif
}

} // namespace

std::vector<Choice> add_game_choices()
{
   std::vector<Choice> rows {
      { "Stern SPIKE 1", "the SD-card image (.iso.zip, .iso), a card dump (.bin, .img, .raw, .7z) or an update package (.spk)", "", false },
      { "Stern SPIKE 2", "the SD-card image (.sdcard.raw.zip) or a card dump (.bin, .img, .raw, .7z)", "", false },
   };
   // what to choose here, and what the games VPMU plays on Windows only are made of there
   struct Maker
   {
      const char* name;
      std::string choose, on_windows;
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
      { "Dutch Pinball", "the game's set (tbl_115.zip) if you have it; else the newest update (.zip) and a zip of the machine's game folder",
        "the game's set, or the newest update and a zip of the machine's game folder" },
#endif
      { "Pinball Brothers", "the game's set (alien_40.zip) if you have it; else the maker's restore image (clonezilla-live-alien40.iso)",
        "the game's set, or the maker's restore image" },
      { "Barrels of Fun", "the game's update", "the game's update", true },
      { "Haggis Pinball", "the game's update for the machine", "the game's update", true },
   };
   const std::vector<Game> games = all_games();
   for (const Maker& maker : makers)
   {
      std::string made, not_made, extensions;
      bool windows_only = true;
      for (const Game& g : games)
      {
         if (g.maker != maker.name)
            continue;
         std::string& list = here(g.on) ? made : not_made;
         list += (list.empty() ? "" : ", ") + g.name;
         windows_only = windows_only && g.on == On::windows;
         if (here(g.on) && !g.extension.empty() && (extensions + ",").find(g.extension + ",") == std::string::npos)
            extensions += (extensions.empty() ? "" : ", ") + g.extension;
      }
      if (!made.empty())
         rows.push_back({ maker.name, maker.extensions ? maker.choose + " (" + extensions + ")" : maker.choose, made, windows_only });
      if (!not_made.empty())
         rows.push_back({ maker.name, maker.on_windows + ", in VPMU for Windows", not_made, true });
   }
   return rows;
}

std::string software_extensions()
{
   std::string list = "zip;7z;iso;spk;bin;img;raw";
   for (const Game& g : all_games())
      if (g.extension.size() > 1 && (";" + list + ";").find(";" + g.extension.substr(1) + ";") == std::string::npos)
         list += ";" + g.extension.substr(1);
   return list;
}

} // namespace rombuild
