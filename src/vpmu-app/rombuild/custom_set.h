// license:BSD-3-Clause

// Custom sets: a game VPMU runs, changed by someone else (other videos, sounds, pictures or rules on the same machine).
// Its set says what it is in a small text file, and the library runs it on the machine of the set named there
// (src/libpinmame/customs.h: the file, and the names). The builder writes that file
#pragma once

#include "../common.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace rombuild
{

struct CustomSet
{
   struct Rom
   {
      int64_t size = 0;
      uint32_t crc = 0;
      std::string path;   // in the zip
   };
   std::string base;      // VPMU's set whose machine it runs on
   std::string title, version, date;   // the custom's version as its maker names it; the day its files are from ("2026-12-30")
   std::vector<Rom> roms;
   std::vector<std::pair<int, std::string>> coils;   // the manual's numbers by name, the base's: for a program that has none
};

inline constexpr const char* custom_set_file = "vpmu/custom.txt";
std::string custom_set_text(const CustomSet& c);
// A zip's, empty base: it is no custom's (or can not be read). Only the zip's directory and that file are read
CustomSet read_custom_set(const fs::path& zip);

// The set's name out of what the user typed, for a game whose sets start with `game` ("jpark"): "Dino", "jpark_dino" and
// "dino" are all jpark_dino, a space is a '_'. `wrong`: why it can not be one
std::string custom_set_name(const std::string& game, const std::string& typed, std::string& wrong);

} // namespace rombuild
