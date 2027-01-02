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
   const char* also = nullptr;   // another set the same card plays (these ROMs, another model): "set (title)"
};
extern const std::span<const KnownFile> spike2_root;
extern const Spike2Set spike2_sets[];
extern const size_t spike2_set_count;
// own, then the root partition's (`root`: PinMAME's unless a test gives its own)
std::vector<KnownFile> spike2_roms(const Spike2Set& s, std::span<const KnownFile> root = spike2_root);
// every set's root/ ROMs, in the order they first appear (the sets and root files: PinMAME's unless a test gives its own)
std::vector<std::string> spike2_all_root_files(std::span<const Spike2Set> sets = { spike2_sets, spike2_set_count },
                                               std::span<const KnownFile> root = spike2_root);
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
extern const CgcGame pulp_fiction, pulp_fiction_104, cactus_canyon_115, cactus_canyon_117, medieval_madness, attack_from_mars,
   monster_bash;
extern const CgcGame* const pulp_fiction_codes[2];   // the codes PinMAME has a set for, looked for in one build
extern const CgcGame* const wpc_remakes[3];
// The game's software for the machine, by the game's name: the file's, or the card image's inside a .7z or a .zip
bool pulp_fiction_is_download(const std::string& name);
bool cactus_canyon_is_download(const std::string& name);
const CgcGame* wpc_remake_for_download(const std::string& name);   // nullptr for any other
extern const std::span<const KnownFile> cgc_roms_pf, cgc_roms_pf104, cgc_roms_cc115, cgc_roms_cc117, cgc_roms_mm, cgc_roms_afm,
   cgc_roms_mb;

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
extern const char* const name;
extern const char* const set;
extern const char* const title;
extern const char* const version;   // the game's version the set plays
} // namespace totan
// The set's files by their paths on the machine, as the game's version has them: src/wpc/cgctotan.c's ROMs (the
// program, its data, the dynamic linker and the libraries) and the two sound data files the driver maps from the set
extern const std::span<const KnownFile> totan_files;

// Spooky Pinball's (Unity's and P-ROC's), American Pinball's and Pinball Brothers' games: made where VPMU's library runs them, which is
// a PC (x64) with Windows or Linux for now. Elsewhere (an ARM64 board, a Mac) the builder refuses their software in one
// line, before it reads, asks for or fetches anything (Builder::not_on_this_system), and Add a game says so. The one
// switch off Windows: CMake's VPMU_APP_SPOOKY_PROC, which the Linux x64 build turns on
#ifndef VPMU_SPOOKY_PROC
#ifdef _WIN32
#define VPMU_SPOOKY_PROC 1
#else
#define VPMU_SPOOKY_PROC 0
#endif
#endif

// Test-only macOS Galactic Tank Force set construction. Its game launcher is
// not available on macOS yet; this must remain off in ordinary builds.
#ifndef VPMU_MACOS_TANK_BUILD
#define VPMU_MACOS_TANK_BUILD 0
#endif

// Barrels of Fun's games (FAST boards, on Godot): off until the builder reads their updates and VPMU's library runs
// them (Windows first). CMake's VPMU_APP_FAST turns them on, for a test build
#ifndef VPMU_FAST
#define VPMU_FAST 0
#endif

// The official Godot that runs a game made with Godot: Godot's release build of the game's version for this system
// (Windows or Linux), out of Godot's export templates of that version (a zip of every platform's builds, over 1 GB,
// which Godot publishes on GitHub): only its local header and data are read, where its directory says (package.h). The
// builder installs it once in VPMU's folder (godot/<version>/, Builder::godot_dir), for every game of that version, in
// no set; VPMU ships no part of Godot. A game runs on the systems its version has a row for
struct GodotEngine
{
   const char* version;        // "4.4.1"
   const char* templates;      // the export templates' file: its name, where Godot publishes it, its size
   const char* url;
   int64_t templates_size;
   const char* member;         // the release build in it: its path,
   int64_t header_at, packed;  // where its local header is, and its data's size there,
   uint16_t method;            // packed so (0 stored, 8 Deflate),
   int64_t size;               // its size, CRC-32 and SHA-256
   uint32_t crc;
   const char* sha256;
   bool on_linux = false;      // it is the one for Linux, not Windows
   bool here() const;          // it is this system's (none is a Mac's, or an ARM64 board's)
};
extern const GodotEngine godot_engines[];
extern const size_t godot_engine_count;
bool godot_is_templates(const std::string& name);   // Godot's export templates (.tpz), by its name

// Barrels of Fun's games (src/wpc/fast.c): Godot games for Linux on FAST Pinball's boards. The set is made of the game's
// update as its maker ships it - a gzipped tar, encrypted with a passphrase the user types (OpenPGP, package.h): the
// files of it the row names, under their paths in the tar, stored, in a zip whose comment is a pack trailer: the game's
// program ends with its Godot pack, and the trailer says where that pack is in the zip, so that Godot opens the set
// itself as the game's pack. The update's other files are left out: the cabinet's own updater, of no use here. It runs on
// Godot's release build of the game's version (GodotEngine), where that has one (not_on_this_system).
//
// From Dune on the pack opens in its maker's own build of Godot alone, its directory encrypted (GodotUnlocked, package.h):
// the build asks the user for that key too, after the passphrase, and the set holds the pack alone, unlocked - its header
// and directory in plain, every other byte the update's - and nothing of the maker's build of Godot before it
struct GodotLock
{
   int64_t pack_at = -1;   // where the pack starts in the program, to its last 12 bytes; -1: it is not locked
   KnownFile pack = {};    // the set's file: the pack unlocked (the program's own CRC is then not looked at)
};
struct FastGame
{
   const char* name;        // "Labyrinth"
   const char* set;
   const char* title;
   const char* code;        // the update's version (its program's date)
   const char* godot;       // the Godot version the game was made with: its pack says it
   const char* package;     // the update's name before its extension: a folder's build skips a set that is there before
                            // the passphrase is asked for
   KnownFile program;       // the game's program in the update, by its path there: its pack is at its end
   std::span<const KnownFile> roms;   // the update's other files the set takes, by their paths: the driver's ROMs (none:
                                      // the program alone)
   GodotLock lock = {};
};
extern const FastGame fast_games[];
extern const size_t fast_game_count;
bool fast_is_update(const std::string& name);   // a Barrels of Fun game's update (.fun), by its name

// MPF's games (src/wpc/fast.c's MPF rows): Haggis Pinball's Fathom Revisited, on FAST Pinball's boards, and HEXA
// Pinball's, on a LISY board (MpfGame::script, below, says how their set is made). Fathom's set is the
// game's folder on the machine's disk as the maker's update has it - a Clonezilla Live ISO image that writes the whole
// disk: the folder on the disk's game partition (ext4, saved by partclone), read where it lies in the ISO image - as
// <set>.zip, stored, an entry for each of its folders as well as its files: VPMU runs the game from the zip, nothing
// unpacked (src/fast/mpf). The folder's logs/ (MPF's log folder, the cabinet's logs) goes in empty; a folder whose name
// Windows does not take, which holds no files, is left out. What runs it (Python, MPF and MPF-MC) is in no set: it is
// kept once beside VPMU (MpfKit). Which set: the one whose ROMs the folder holds at their sizes; the
// whole set is checked by its listing: a line for each folder in it ("<path>/") and each file ("<path> <size> <CRC-32,
// 8 lowercase hex digits>"), each ending in "\n", the lines in byte order, the paths from the set's folder, '/'
// separated. Windows only for now (not_on_this_system)
struct MpfGame
{
   const char* name;        // "Fathom Revisited"
   const char* maker;       // "Haggis Pinball"
   const char* set;
   const char* title;
   const char* code;        // the game's code version
   const char* mpf;         // the MPF version it runs on
   const char* partition;   // the disk's partition the game is on, as Clonezilla names it ("sda3")
   const char* folder;      // the game's folder in that partition's root ("code")
   int files;               // the set: its files, their total size, the SHA-256 of its listing (above)
   int64_t bytes;
   const char* listing;
   std::span<const KnownFile> roms;   // the driver's ROMs, by their paths in the set
   // A game whose update is a zip of its folder, no disk's image (HEXA Pinball's): the script in it that puts it on the
   // machine ("update.sh"; partition and folder are ""). The set is the zip's files where that script has them, stored,
   // an entry for each folder: a module of the game's that is there as Python's cache of it alone
   // (code/__pycache__/t3m.cpython-38.pyc) goes beside that folder (code/t3m.pyc), as the script copies it; the maker's
   // changes to MPF stay at their path (usr/local/lib/python3.8/dist-packages/...), where VPMU's launcher finds them; the
   // script and its tools/ are left out
   const char* script = nullptr;
   // and a file only this game's updates have, whatever their version, by its path in the zip: an update the build has no
   // set for is refused by its game's name and the version there is one for
   const char* own_file = nullptr;
};
extern const MpfGame mpf_games[];
extern const size_t mpf_game_count;

// What runs an MPF game (MpfGame::mpf), once in VPMU's folder (mpf/<version>/, Builder::mpf_dir) for every game of that
// MPF, in no set: Python, MPF, MPF-MC and what they import, put together out of their makers' own files (KitPart,
// below) as pip would put them. No part of it comes with VPMU: the builder fetches each file whole from python.org or
// PyPI when the user agrees, or takes a copy the user has, only at its SHA-256. Its licences are in it, each part's own,
// and VPMU's list of them (licences.txt) says which parts are under the GNU GPL
struct KitPart;
struct MpfKit
{
   const char* version;   // MPF's ("0.57.1"): the folder's name
   const char* made_of;   // what it is, for the question: "Python 3.10.11, MPF 0.57.1, MPF-MC 0.57.0..."
   int64_t bytes;         // what it takes on the disk, about
   const KitPart* parts;
   size_t part_count;
};
extern const MpfKit mpf_kits[];
extern const size_t mpf_kit_count;

// Spooky Pinball's Unity games (src/wpc/spooky.c). The set is the game's package - Spooky's update, a gzipped tar
// of the cabinet's /game/code (Evil Dead's) or of the player's folder in it (Scooby-Doo's) - under game/code/, on every
// system. On Linux the game's own Linux player runs it; on
// Windows Unity's player for Windows, of the Unity version the game was made with, which the builder installs once in
// VPMU's folder (unity/<version>/, Builder::unity_dir) for every such game, in no set: UnityPlayer.dll,
// MonoBleedingEdge/, and in Managed/ the Windows base class library's files of the names the game's own
// main_Data/Managed has (Spooky ships Linux's). (A set that holds the player under player/windows/, an earlier
// builder's: the library puts it there itself.) No part of Unity comes with VPMU: the builder fetches the player out of Unity's
// own installer when the user agrees, or reads a copy of that installer the user has (unity.h)
struct SpookyGame
{
   const char* name;        // "Evil Dead"
   const char* set;
   const char* title;
   const char* code;        // the package's version
   const char* extension;   // the end of the game's packages' names (Spooky's: <version><extension>); ".pkg": an
                            // encrypted package (code_H78.pkg) or a plain one (tcm-1_21.pkg), told from a P-ROC game's
                            // by what it holds (package.h)
   const char* player;      // the game's own player folder below /game/code
   const char* unity;       // the Unity version the game was made with,
   const char* changeset;   // and Unity's changeset for it
   std::span<const KnownFile> roms;   // the driver's ROMs, by their paths in the set
   const char* folder = "";           // the folder below /game/code the package is of ("uptest/"; "": /game/code itself)
   const char* package = nullptr;     // an encrypted package's name up to its version: a folder's build skips a set that is
                                      // there before the passphrase is asked for
};
extern const SpookyGame spooky_games[];
extern const size_t spooky_game_count;
bool spooky_is_package(const std::string& name);   // a Spooky game's package, by its name (a .pkg: by what it holds)

// Spooky Pinball's games on Godot (Looney Tunes; src/wpc/spooky.c): a Godot program for Linux, its pack at its end, on
// the Warden. The update (<version>.looney) is a plain tar of the program, version.txt and the speaker kit's firmware.
// The set: the program and the files the row names, under game/ at their paths in the update, stored, as Spooky ships
// them; then vpmu/pack-directory, a copy of the program's pack directory whose files' base counts from the zip's start
// (Godot 4.1 counts a pack's files from the start of the file that holds it); the zip's comment a pack trailer
// pointing at that copy, so that Godot opens the set itself as the game's pack. It runs on Godot's release build for
// Windows of the game's version, beside VPMU, as Barrels of Fun's games do (godot_engines). The row: as FastGame's,
// `package` the update's name up to its extension
extern const std::span<const FastGame> spooky_godot_games;
bool spooky_is_godot_update(const std::string& name);   // a Spooky game on Godot's update (.looney), by its name

// P-ROC games (src/wpc/proc.c), Spooky Pinball's and American Pinball's: the game is Python 2.7 on procgame (or 3.14:
// Galactic Tank Force); Alice Cooper's display is a Unity app, the others draw their own. The set is the game's update
// - the maker's .pkg, a zip the cabinet's update program decrypts with a key VPMU does not have: the user types it
// (package.h); or that zip already decrypted - under game/<folder>/, each file as the cabinet holds it in
// /game/<folder> (Alice Cooper's code, the others' the game's own: houdini), or under game/ when the update is the
// cabinet's /game itself (Oktoberfest's, Galactic Tank Force's). A Unity display runs on Windows on Unity's player for
// Windows, once beside VPMU, as for spooky_games; on Linux on the display's own Linux player, in the update.
// The game runs on Python 2.7 with the packages it imports, made of their makers' own files (KitPart). On Windows that
// is VPMU's own, installed once in VPMU's folder (python/, Builder::python_dir) for every such game, in no set; a game
// made for Python 3.14 (ProcGame::python) has VPMU's Python 3.14 the same way, in python3.14/ beside it. On Linux the
// game's Python, of either version, is in its set, under player/linux/python/, and a Mac makes none yet
//
// A file VPMU's Python is made of, as its maker publishes it: given beside the update or fetched from its maker,
// and taken only when its SHA-256 is this one. What VPMU's Python takes from it, by kind (Linux's site-packages are
// in lib/python2.7/ or lib/python3.14/):
//  - python_msi: Python's Windows installer: python.exe, pythonw.exe, python27.dll, the C runtime Python's
//    installer puts beside them (msvcr90.dll and its manifest), LICENSE.txt, DLLs/ and Lib/ but its tests and IDLE
//  - wheel: every file but its .data folder, into Lib/site-packages
//  - sdist: `take` (a folder or a file below the package's top folder), into Lib/site-packages, but tests; and
//    `licence`, into Lib/site-packages/licences
//  - sdl: the DLLs at the zip's top, into sdl2/, its text files into sdl2/licences
//  - python_embed: python.org's embeddable Python for Windows (Python 3): every file, as the zip holds it
// and VPMU's MPF (MpfKit, above):
//  - python3_msi: one of the packages Python 3's Windows installer is made of (core.msi, exe.msi, lib.msi): every file,
//    where a per-user install puts it
//  - wheel_data: a wheel as pip puts it in: its files into Lib/site-packages, those of its .data folder where they
//    belong (data/ into the Python's folder: share/gstreamer/...), but its command line scripts
//  - wheel_modules: its compiled modules (.pyd) alone, into Lib/site-packages
//  - sdist_folders: the folders `take` names (a space between them), all their files, into Lib/site-packages; and
//    `licence`, into Lib/site-packages/licences
//  - sdist_package: a source package whose top folder is itself the package `take` ("ruamel/yaml"): the Python files
//    there but setup.py into that folder of Lib/site-packages, its .egg-info beside it, and `licence` as above
// and a Pinball Brothers game's libraries (PbGame::packages, below):
//  - deb: a Debian package: the files `take` names (a space between them), each by its path below the set's library
//    folder, with "=" and the file's own name in the package where the programs open it by a link's
struct KitPart
{
   // python_msi: python.org's installer (Windows); python_embed: python.org's embeddable zip (Windows, Python 3);
   // python_zip: VPMU's own build of Python, its folder (Linux);
   // wheel; sdist: a source package's folder `take`; sdl: libsdl-org's zip of DLLs (Windows); sdl_wheel: pysdl2-dll's
   // wheel of SDL2's libraries (Linux), each under the name PySDL2 or the other libraries load it by
   enum Kind { python_msi, wheel, sdist, sdl, python_zip, sdl_wheel, python_embed, python3_msi, wheel_data, wheel_modules, sdist_folders, sdist_package, deb };
   const char* file;
   const char* maker;   // who publishes it, for the question
   const char* url;
   int64_t size;
   const char* sha256;
   Kind kind;
   const char* take = nullptr;
   const char* licence = nullptr;
   // for a kit whose licences VPMU lists beside it (MpfKit): its licence, as its maker states it ("MIT"); what of it is
   // under the GNU GPL, for the question before the download and the list; and where its licence is to be read, for one
   // that holds no licence text
   const char* terms = nullptr;
   const char* gpl = nullptr;
   const char* licence_url = nullptr;
};

// A P-ROC game whose cabinet runs a Linux program of its own (under VPMU's ELF
// host): the set holds the machine's root file system as the maker's installer image puts it on the
// machine, the update over it. The image (a USB stick's, a file or the largest file of a zip or .7z) holds the root
// file system as a partition backup (partclone's, packed with Zstandard: partclone.h), which the build reads where
// it lies. The set takes folders whole and files under the names the game opens them by, their links followed, each
// under game/<folder> at its path on the machine
struct ProcImage
{
   const char* version;   // the game's version the image installs ("1.00")
   const char* backup;    // the root file system's backup, its path on the image's Linux partition
   std::span<const char* const> trees;   // folders the set takes, all their files ("/opt")
   std::span<const char* const> files;   // files the set takes: the program's libraries, by the names it opens
   const char* update_to;                // the folder the update's files go in ("/opt")
};

struct ProcGame
{
   const char* name;        // "Alice Cooper's Nightmare Castle"
   const char* set;
   const char* title;
   const char* code;        // the update's version
   const char* package;     // the maker's name for the update
   const char* player;      // the game's own player folder below /game/<folder>; nullptr: none
   const char* unity;       // the Unity version the display was made with (nullptr: the game draws itself),
   const char* changeset;   // and Unity's changeset for it
   std::span<const KnownFile> roms;   // the driver's ROMs, by their paths in the set
   std::span<const KitPart> kit;      // what its Python is made of
   const char* folder = "code";               // the cabinet's folder below /game the update goes in; "": /game itself
   const char* maker = "Spooky Pinball";
   std::span<const KitPart> more_kit = {};    // what its Python takes besides kit (Houdini's on Windows: SDL2_mixer, for its sound)
   // Dutch Pinball's: the update's files are in a folder of its zip, its version ("1.15"); its program is a PyInstaller
   // one, whose Python the set holds as files (`program`, `modules`: their top-level names); and an update holds only
   // what changed, so the set takes the rest of the game's assets from a copy of a cabinet's /game (cabinet_assets)
   const char* update_folder = nullptr;
   const char* program = nullptr;
   std::span<const char* const> modules = {};
   bool cabinet_assets = false;
   // the cabinet's /game holds shared assets besides the version folder's (/game/assets, which the game reads as
   // ../assets: Lebowski's); false: the version folder has them all (Bride of Pinbot 2.0's)
   bool shared_assets = true;
   // a full version (its update, which holds every asset in its version folder) serves as the cabinet's /game:
   // its version ("1.16"); nullptr: none
   const char* full_version = nullptr;
   // the maker's own PinMAME, which the game's menu runs for the original game (Bride of Pinbot 2.0's 1991 one): its
   // path in the version folder, one of `roms` ("pinmame/pinmamep.exe"). Installed beside VPMU (Builder::pinmame_dir)
   // on Windows; elsewhere the host's own PinMAME plays that game (src/proc/proc_original.h)
   const char* maker_pinmame = nullptr;
   // the Python the game is made for, VPMU's own in python<version>/ beside VPMU, or in the set on Linux ("3.14":
   // Galactic Tank Force's .pyc are 3.14's), as the game's entry in src/wpc/proc.c says; nullptr: Python 2.7, in python/
   const char* python = nullptr;
   // a game whose set is the root file system of the maker's installer image with the update over it (ProcImage),
   // which runs under VPMU's ELF host and needs neither Python nor Unity: its image; nullptr: none
   const ProcImage* image = nullptr;
};
extern const ProcGame proc_games[];
extern const size_t proc_game_count;

// Pinball Brothers' games (src/wpc/pb.c): a PC in the backbox runs two Linux programs, pinprog (the game, its sound)
// and vidprog (both screens), which VPMU runs under its ELF host on Windows and natively on Linux (VPMU_SPOOKY_PROC). The set is
// what they read, out of the machine's root file system on the maker's restore image, a Clonezilla Live .iso: its
// root partition's backup is a raw image packed with gzip (Clonezilla's dd mode), in one piece or, past Clonezilla's
// size limit, in several (Queen's .aa, .ab, .ac), one gzip stream across them. Heighway Pinball's Alien, the same
// game's first maker's, comes as the image of its whole disk, packed with gzip (`disk`: its MBR's signature, by which
// it is told; its root is the partition `root`, counted from 1). The folders and the files the game
// says (`trees`, `files`: the libraries by the names the programs open, their links followed), each under game/root/
// at its path on the machine. Not /etc: it holds the machine's password hashes, and neither program reads it.
// A newer version is the maker's update (.upd, a gzipped tar the machine unpacks over its root from a USB stick) over
// the version its row says (`over`): the set is that version's files, from its set or the restore image, with the
// update's over them; its trees, files and image are that row's. That version may be an update's itself (Queen 2.10 goes
// over 2.04, which goes over 2.0; Alien 4.14 over 4.11, which goes over 4.0): then its update is needed too, when its set
// is not there
struct PbGame
{
   const char* name;     // "Alien"
   const char* set;
   const char* title;
   const char* version;  // the game's, as the image installs it ("4.0")
   const char* image;    // the maker's name for its restore image
   const char* backup;   // the root partition's backup on it (its first piece); nullptr: the image is the whole disk's
   std::span<const char* const> trees;
   std::span<const char* const> files;
   std::span<const KnownFile> roms;   // the driver's ROMs and the files that tell the version, by their paths in the set
   const char* update = nullptr;      // the maker's name for the update that makes this version; nullptr: the image has it
   const char* over = nullptr;        // the set the update goes over
   const char* maker = "Pinball Brothers";
   uint32_t disk = 0;
   int root = 0;
   // a game whose maker gives out no image, but updates of which one holds the whole game: `image` is that one, `whole`
   // the size of the game's program in it (its first file, by which it is told), and the set that one's files with
   // `update`'s over them. The machine's system comes in neither: the libraries the programs open are Debian's, out
   // of these packages (KitPart::deb), which the builder fetches from Debian when the user agrees
   int64_t whole = 0;
   std::span<const KitPart> packages = {};
   // files the machine has twice, under names that differ only in their letters' case, by the name the game opens: a set
   // holds one of such twins, and this is its name
   std::span<const char* const> spelled = {};
   // a file of the version an update goes over, as that version's own update brings it: a set without it was made before
   // the builder knew that this update needs the other one first, and holds older files. An empty name: no such sets
   KnownFile between = {};
};
extern const PbGame pb_games[];
extern const size_t pb_game_count;
bool spooky_is_pkg(const std::string& name);   // a P-ROC game's encrypted update (.pkg: Spooky's, American Pinball's), by its name

// What a name ends with / starts with, ASCII letter case ignored
bool ends_with_i(const std::string& s, const std::string& end);
bool begins_with_i(const std::string& s, const std::string& start);
// The last part of a path, '/' or '\' separated (an archive's entry name)
std::string file_name_of(const std::string& path);

} // namespace rombuild
