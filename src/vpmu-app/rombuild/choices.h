// license:BSD-3-Clause

// What Add a game's page says to choose for each maker's games, and the files its Files... button shows. Both are made
// from the builder's own tables (sets.h): a game with a row there is on the page and its software in the dialog

#pragma once

#include <string>
#include <vector>

namespace rombuild
{

struct Choice
{
   std::string maker;    // "Spooky Pinball"
   std::string choose;   // the software to choose
   std::string games;    // "Evil Dead, Scooby-Doo"; "": every game of the system
   std::string only;     // the systems their sets are made and played on, where that is not all: "Windows only, for now"
};

// The page's rows. A maker some of whose games this system can not make sets for has further rows, of those: what runs on
// a Linux PC too, and what runs on Windows only
std::vector<Choice> add_game_choices();

// The extensions of the software the builder reads, as a file dialog takes them: "zip;7z;iso"
std::string software_extensions();

} // namespace rombuild
