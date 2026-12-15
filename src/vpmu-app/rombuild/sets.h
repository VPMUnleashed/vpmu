// license:BSD-3-Clause

// The ROM builder's sets: what each machine's set is made of, and how a game's software is told apart. The tables
// (sets_data.cpp) list each set's files or ROMs by name, size and CRC-32; the recipes (sets.cpp) say where on the
// machine they are.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace rombuild
{

struct KnownFile
{
   const char* name;
   int64_t size;
   uint32_t crc;
};

// Stern Spike 1: the sets PinMAME knows, the game folder each comes from, and its files
struct KnownSet
{
   const char* set;
   const char* folder;
   const char* title;
   bool video_key;      // the set's LCD clips are encrypted and the key is not in the set: the user adds <set>.txt
   std::span<const KnownFile> files;
};
extern const KnownSet spike1_sets[];
extern const size_t spike1_set_count;

// Stern Spike 2: a set is the card's game folder with its subfolders, the root partition's files the program loads
// (under root/) and the kernel (boot/zImage). Its ROMs (the ROM block in src/wpc/spike2.c) are the folder's
// top-level files but its images (`own`), and the root partition's (spike2_root); the kernel the set was made
// with is no ROM
struct Spike2Set
{
   const char* set;
   const char* folder;
   const char* title;
   KnownFile kernel;
   std::span<const KnownFile> own;
};
extern const std::span<const KnownFile> spike2_root;
extern const Spike2Set spike2_sets[];
extern const size_t spike2_set_count;
std::vector<KnownFile> spike2_roms(const Spike2Set& s);   // own, then the root partition's
std::vector<std::string> spike2_all_root_files();          // every set's root/ ROMs, in the order they first appear
// Stern's download, <title>-<version>.Release.<n>G.sdcard.raw.zip, or the card image inside it
bool spike2_is_download(const std::string& path);

// A Chicago Gaming machine's set: the files of the machine's root file system, each under root/ at its path there,
// out of the eMMC image the game's card writes to the BeagleBone (Pulp Fiction, Cactus Canyon, the WPC remakes).
// Beside the ROMs, the data the subsystem maps from the set: the regular files in data_dir and the more_data
// folders - and below them, when recursive - whose names end in data_suffix (any name when it is empty), but those
// named in skip or ending in one of skip_suffix
struct CgcGame
{
   const char* name;
   const char* set;
   const char* title;
   const char* code;
   const char* emmc;          // a file in a partition's root, or a path in the card's root file system
   const char* program;
   const char* data_dir;
   const char* data_suffix;   // "" for any
   const char* data_what;
   bool recursive;
   std::vector<std::string> skip, skip_suffix, more_data;
   std::span<const KnownFile> roms;
};
extern const CgcGame pulp_fiction, cactus_canyon_115, cactus_canyon_117, medieval_madness, attack_from_mars, monster_bash;
extern const CgcGame* const wpc_remakes[3];
// The game's software for the machine, by the game's name: the file's, or the card image's inside a .7z
bool pulp_fiction_is_download(const std::string& name);
bool cactus_canyon_is_download(const std::string& name);
const CgcGame* wpc_remake_for_download(const std::string& name);   // nullptr for any other
extern const std::span<const KnownFile> cgc_roms_pf, cgc_roms_cc115, cgc_roms_cc117, cgc_roms_mm, cgc_roms_afm, cgc_roms_mb;

// Pedretti's 2.0 kits for two 1990 machines, FunHouse 2.0 (Rudy's Nightmare) and Whirlwind: Total Chaos: one program
// on the same Raspberry Pi 4, so their sets are put together alike, from the kit's factory SD card image and the
// game's packages (.code)
struct PedrettiKit
{
   const char* name;
   const char* set;
   const char* title;
   const char* code;                    // the code version the set is, and its packages
   const char* card;                    // the kit's files, by their names: the card image,
   std::vector<std::string> packages;   // and the packages, the full one first
   const char* package_start;           // how a package of this game starts; "" for any other
   // In the full package: the sounds, each a pack or a folder ('/' at its end), the kit's own first, and the
   // emulation board's firmware, an Intel HEX text that holds the 1990 game's ROMs
   std::vector<std::string> sounds;
   const char* firmware;
   // That game's ROM, where the set plays it: where it is in the image the firmware loads, its size and its CRC
   int classic_at, classic_size;
   uint32_t classic_crc;
   const char* classic;                 // what the end says of the 1990 game: the set plays it,
   const char* no_classic;              // and it does not
   std::span<const KnownFile> roms;     // the driver's ROMs: the program, the dynamic linker

   // Where a package's file is on the machine, "" when the set has no use for it
   std::string guest_of(const std::string& member) const;
};
extern const PedrettiKit fun_house, whirlwind;
extern const PedrettiKit* const pedretti_kits[2];
extern const std::vector<std::string> pedretti_root_files;   // the root file system's files the games read
bool pedretti_sound_in(const std::string& sound, const std::string& member);   // the pack itself, or in the folder
bool pedretti_is_package(const std::string& name);
const PedrettiKit* pedretti_kit_of_package(const std::string& name);   // by its name: any .code is a kit's
const PedrettiKit* pedretti_kit_with(const std::string& name);         // a file of exactly this name; nullptr for none
extern const std::span<const KnownFile> fh2_roms, ww_roms;   // src/wpc/cgcfh2.c's and cgcww.c's ROMs

// Tales of the Arabian Nights, Pedretti's remake of the 1996 game (a Raspberry Pi in the machine): its set is the
// files the game loads, out of the root file system of the machine's SD card image
namespace totan
{
extern const char* const set;
extern const char* const title;
extern const char* const version;   // the game's version the set plays
} // namespace totan
// The set's files by their paths on the machine, as the game's version has them: src/wpc/cgctotan.c's ROMs (the
// program, its data, the dynamic linker and the libraries) and the two sound data files the driver maps from the set
extern const std::span<const KnownFile> totan_files;

// What a name ends with / starts with, ASCII letter case ignored
bool ends_with_i(const std::string& s, const std::string& end);
bool begins_with_i(const std::string& s, const std::string& start);
// The last part of a path, '/' or '\' separated (an archive's entry name)
std::string file_name_of(const std::string& path);

} // namespace rombuild
