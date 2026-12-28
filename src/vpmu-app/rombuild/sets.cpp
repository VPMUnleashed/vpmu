// license:BSD-3-Clause

// The ROM builder's recipes: where each machine keeps what its set is made of, and how its software is known

#include "sets.h"

#include <algorithm>
#include <cstring>

namespace rombuild
{

bool ends_with_i(const std::string& s, const std::string& end)
{
   if (end.size() > s.size())
      return false;
   return std::equal(end.begin(), end.end(), s.end() - static_cast<std::ptrdiff_t>(end.size()), [](char a, char b) {
      return (a >= 'A' && a <= 'Z' ? a + 32 : a) == (b >= 'A' && b <= 'Z' ? b + 32 : b);
   });
}

bool begins_with_i(const std::string& s, const std::string& start)
{
   if (start.size() > s.size())
      return false;
   return std::equal(start.begin(), start.end(), s.begin(), [](char a, char b) {
      return (a >= 'A' && a <= 'Z' ? a + 32 : a) == (b >= 'A' && b <= 'Z' ? b + 32 : b);
   });
}

std::string file_name_of(const std::string& path)
{
   const size_t at = path.find_last_of("/\\");
   return at == std::string::npos ? path : path.substr(at + 1);
}

// ---------- Stern Spike 2

std::vector<KnownFile> spike2_roms(const Spike2Set& s, std::span<const KnownFile> root)
{
   std::vector<KnownFile> all(s.own.begin(), s.own.end());
   all.insert(all.end(), root.begin(), root.end());
   return all;
}

std::vector<std::string> spike2_all_root_files(std::span<const Spike2Set> sets, std::span<const KnownFile> root)
{
   std::vector<std::string> names;
   for (const Spike2Set& s : sets)
      for (const KnownFile& f : spike2_roms(s, root))
         if (std::string(f.name).rfind("root/", 0) == 0 && std::find(names.begin(), names.end(), f.name) == names.end())
            names.push_back(f.name);
   return names;
}

bool spike2_is_download(const std::string& path)
{
   return ends_with_i(path, ".sdcard.raw.zip") || ends_with_i(path, ".sdcard.raw");
}

// ---------- Chicago Gaming

// Pulp Fiction (Chicago Gaming, 2020): the machine's files, each under root/ at its path on the BeagleBone, out of
// the eMMC image the game's card writes to it. The program, whose file system is the machine's, and the folder of the
// sound banks: every .bnk there is in the set (the speech bank in use follows a setting), mapped, not a ROM. Codes
// 1.02 and 1.04 (2026, Scorbit) come on the same kind of card: the set is the code whose ROMs the card holds
const CgcGame pulp_fiction = { "Pulp Fiction", "pulpf_102", "Pulp Fiction 1.02", "code 1.02", "emmc.img",
   "/home/ubuntu/pin/pin", "/home/ubuntu/pin/data", ".bnk", "sound banks", false, {}, {}, {}, cgc_roms_pf };
const CgcGame pulp_fiction_104 = { "Pulp Fiction", "pulpf_104", "Pulp Fiction 1.04", "code 1.04", "emmc.img",
   "/home/ubuntu/pin/pin", "/home/ubuntu/pin/data", ".bnk", "sound banks", false, {}, {}, {}, cgc_roms_pf104 };
const CgcGame* const pulp_fiction_codes[2] = { &pulp_fiction, &pulp_fiction_104 };

// Cactus Canyon (Chicago Gaming's remake, 2021; CGC's own engine, Z5), code 1.15: the program and its data folder,
// every file in it and below it in the set (the big ones mapped, not ROMs), but Windows' desktop.ini
const CgcGame cactus_canyon_115 = { "Cactus Canyon", "ccr_115", "Cactus Canyon 1.15 (Saloon)", "code 1.15", "emmc.img",
   "/home/debian/pin/pin", "/home/debian/pin/ccdata", "", "data files", true, { "desktop.ini" }, {}, {}, cgc_roms_cc115 };

// Cactus Canyon 1.1.7 ("1.1.7 SALOON", Lyman Sheats' Complete Upgrade; the same engine on Chicago Gaming's newer
// Linux): the card keeps the eMMC image in its own root file system, not in a partition's root
const CgcGame cactus_canyon_117 = { "Cactus Canyon", "ccr_117", "Cactus Canyon 1.1.7 (Saloon)", "code 1.1.7",
   "/opt/pinstall/emmc.img", "/opt/pin/pin", "/opt/pin/ccdata", "", "data files", true, { "desktop.ini" }, {}, {},
   cgc_roms_cc117 };

// Chicago Gaming's remakes of Williams WPC-95 games run emumm, a WPC-95 emulator in which a 6809 runs the stock
// Williams ROM. The game folder and /home/data (the operator's logo): every file, but the start-up scripts, the notes
// the image was made with, MB's unused copies of the Monster Bash 1.0 ROM and a stray FRAM dump in MM's folder (the
// machine keeps its FRAM on the cape)
#define VPMU_WPC_REMAKE "emmc.img", "/home/debian/emumm/emumm", "/home/debian/emumm", "", "game files", true, \
   { "desktop.ini", "xMB_G11.rom", "xxMB_G11.rom", "sam_fram.bin" }, { ".sh", ".txt", ".rom~" }, { "/home/data" }
const CgcGame medieval_madness = { "Medieval Madness", "mmr_300", "Medieval Madness 3.0.0 (Chicago Gaming remake)", "code 3.0.0",
   VPMU_WPC_REMAKE, cgc_roms_mm };
const CgcGame attack_from_mars = { "Attack From Mars", "afmr_100", "Attack From Mars 1.0 (Chicago Gaming remake)", "code 1.0",
   VPMU_WPC_REMAKE, cgc_roms_afm };
const CgcGame monster_bash = { "Monster Bash", "mbr_103", "Monster Bash 1.0.3 B6 (Chicago Gaming remake)", "code 1.0.3 B6",
   VPMU_WPC_REMAKE, cgc_roms_mb };
#undef VPMU_WPC_REMAKE
const CgcGame* const wpc_remakes[3] = { &medieval_madness, &attack_from_mars, &monster_bash };

bool pulp_fiction_is_download(const std::string& name)
{
   const std::string n = file_name_of(name);
   return begins_with_i(n, "PulpFiction") || begins_with_i(n, "Pulp Fiction");
}

// code 1.15's, and code 1.01's, which has no set
bool cactus_canyon_is_download(const std::string& name)
{
   const std::string n = file_name_of(name);
   return begins_with_i(n, "cactus_canyon") || begins_with_i(n, "CactusCanyon");
}

const CgcGame* wpc_remake_for_download(const std::string& name)
{
   const std::string n = file_name_of(name);
   if (begins_with_i(n, "MedievalMadness"))
      return &medieval_madness;
   if (begins_with_i(n, "AttackFromMars"))
      return &attack_from_mars;
   if (begins_with_i(n, "MonsterBash"))
      return &monster_bash;
   return nullptr;
}

// ---------- Pedretti's 2.0 kits

// The 1990 game's ROM is PinMAME's funh_l9.rom
const PedrettiKit fun_house = { "FunHouse 2.0", "fh2_11", "FunHouse 2.0: Rudy's Nightmare 1.1",
   "code 1.1: pinball-fh2-10.code with pinball-fh2-1010_1.code over it", "sdcard10.zip",
   { "pinball-fh2-10.code", "pinball-fh2-1010_1.code" }, "", { "update/Funhouse_20.pspack", "update/Funhouse_Original.pspack" },
   "update/fast/fh_e112_f201.hex", 0x2f2c8, 0x40000, 0xc8f90ff8,
   "The 1990 game's ROM (FunHouse L-9) is in the WPC emulation board's firmware: both games will play.",
   "The packages hold no WPC emulation board firmware with the 1990 game's ROM in it: the set will play Rudy's Nightmare only.", fh2_roms };

// Its sounds are a folder of WAV files. The 1990 game's ROMs are PinMAME's whir_u26.l3 (twice: its socket takes 32 KB)
// and whir_u27.l3, one after the other
const PedrettiKit whirlwind = { "Whirlwind: Total Chaos", "whirltc_070", "Whirlwind: Total Chaos 0.70",
   "code 0.70: pinball-ww-070.code", "sdcard11.zip", { "pinball-ww-070.code" }, "pinball-ww",
   { "update/audio/Whirlwind_20/", "update/Whirlwind_Original.pspack" }, "update/_fast/ww_e125_f215_test.hex", 0x5910c, 0x10000, 0xbbda0865,
   "The 1990 game's ROMs (Whirlwind L-3) are in the System 11B emulation board's firmware: both games will play.",
   "The package holds no System 11B emulation board firmware with the 1990 game's ROMs in it: the set will play Total Chaos only.", ww_roms };

const PedrettiKit* const pedretti_kits[2] = { &whirlwind, &fun_house };

// The root file system's files the games read, by their own trace: boot, attract and a game
const std::vector<std::string> pedretti_root_files = {
   "/lib/ld-linux-armhf.so.3",
   "/lib/libatomic.so.1", "/lib/libc.so.6", "/lib/libgcc_s.so.1", "/lib/libm.so.6",
   "/usr/lib/libSDL2-2.0.so.0", "/usr/lib/libSDL2_gfx-1.0.so.0", "/usr/lib/libSDL2_image-2.0.so.0",
   "/usr/lib/libSDL2_mixer-2.0.so.0", "/usr/lib/libSDL2_ttf-2.0.so.0",
   "/usr/lib/libavcodec.so.58", "/usr/lib/libavformat.so.58", "/usr/lib/libavutil.so.56",
   "/usr/lib/libswresample.so.3", "/usr/lib/libswscale.so.5",
   "/usr/lib/libboost_atomic.so.1.79.0", "/usr/lib/libboost_chrono.so.1.79.0", "/usr/lib/libboost_filesystem.so.1.79.0",
   "/usr/lib/libboost_system.so.1.79.0", "/usr/lib/libboost_thread.so.1.79.0",
   "/usr/lib/libbcm_host.so", "/usr/lib/libmmal_core.so", "/usr/lib/libmmal_util.so", "/usr/lib/libmmal_vc_client.so",
   "/usr/lib/libvchiq_arm.so", "/usr/lib/libvchostif.so", "/usr/lib/libvcos.so", "/usr/lib/libvcsm.so",
   "/usr/lib/libbz2.so.1.0", "/usr/lib/libcrypto.so.1.1", "/usr/lib/libssl.so.1.1", "/usr/lib/libdrm.so.2",
   "/usr/lib/libfreetype.so.6", "/usr/lib/libftdi1.so.2", "/usr/lib/libusb-1.0.so.0", "/usr/lib/libogg.so.0",
   "/usr/lib/libpng16.so.16", "/usr/lib/libstdc++.so.6", "/usr/lib/libtheoradec.so.1", "/usr/lib/libtheoraenc.so.1",
   "/usr/lib/libvorbis.so.0", "/usr/lib/libvorbisenc.so.2", "/usr/lib/libz.so.1",
   "/opt/os.txt",
};

bool pedretti_sound_in(const std::string& sound, const std::string& member)
{
   return sound.back() == '/' ? member.rfind(sound, 0) == 0 : member == sound;
}

// The program and its assets at /opt as the machine's run.sh installs them, the sounds at /mnt, where the machine
// keeps them (its USB stick), and the firmware at its package path
std::string PedrettiKit::guest_of(const std::string& member) const
{
   if (member.rfind("update/pinball/", 0) == 0)
      return "/opt/" + member.substr(15);
   for (const std::string& sound : sounds)
      if (pedretti_sound_in(sound, member))
         return "/mnt/" + member.substr(7);
   return member == firmware ? "/" + member : "";
}

bool spooky_is_package(const std::string& name)
{
   for (size_t i = 0; i < spooky_game_count; i++)
      if (ends_with_i(name, spooky_games[i].extension) && name.size() > std::strlen(spooky_games[i].extension) && std::strcmp(spooky_games[i].extension, ".pkg") != 0)
         return true;
   return false;
}

bool spooky_is_pkg(const std::string& name)
{
   return ends_with_i(name, ".pkg") && name.size() > 4;
}

bool godot_is_templates(const std::string& name)
{
   return begins_with_i(name, "Godot_v") && ends_with_i(name, "_export_templates.tpz");
}

bool spooky_is_godot_update(const std::string& name)
{
   return ends_with_i(name, ".looney") && name.size() > 7;
}

bool fast_is_update(const std::string& name)
{
   return ends_with_i(name, ".fun") && name.size() > 4;
}

bool pedretti_is_package(const std::string& name)
{
   return ends_with_i(name, ".code");
}

const PedrettiKit* pedretti_kit_of_package(const std::string& name)
{
   for (const PedrettiKit* kit : pedretti_kits)
      if (begins_with_i(name, kit->package_start))
         return kit;
   return nullptr;
}

const PedrettiKit* pedretti_kit_with(const std::string& name)
{
   auto is = [&name](const std::string& published) { return name.size() == published.size() && begins_with_i(name, published); };
   for (const PedrettiKit* kit : pedretti_kits)
      if (is(kit->card) || std::any_of(kit->packages.begin(), kit->packages.end(), is))
         return kit;
   return nullptr;
}

// ---------- Tales of the Arabian Nights (Pedretti's remake)

namespace totan
{
const char* const name = "Tales of the Arabian Nights";
const char* const set = "totanr_0992";
const char* const title = "Tales of the Arabian Nights (Pedretti remake, 0.9.92)";
const char* const version = "0.9.92";
} // namespace totan

} // namespace rombuild
