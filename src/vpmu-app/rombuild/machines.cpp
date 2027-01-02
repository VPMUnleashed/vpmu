// license:BSD-3-Clause

// The ROM builder's machines: what each one's set is made of, read off its software (Stern Spike 1 and Spike 2,
// Chicago Gaming's Pulp Fiction, Cactus Canyon and WPC remakes, FunHouse 2.0, Tales of the Arabian Nights' remake,
// Spooky Pinball's and American Pinball's games, Barrels of Fun's, Pinball Brothers' Alien)

#include "internal.h"
#include "msi.h"
#include "package.h"
#include "partclone.h"
#include "pyinstaller.h"
#include "unity.h"
#include "../platform.h"
#include "../sha256.h"

#include <zlib.h>

#include <algorithm>
#include <cstring>
#include <ctime>
#include <fstream>
#include <set>
#include <sstream>
#if defined(__APPLE__) && VPMU_MACOS_TANK_BUILD
#include <unistd.h>
#endif

namespace rombuild
{

namespace
{

std::string mb(int64_t bytes) { return std::to_string(bytes / 1048576); }

std::string mb_of(const std::string& file)
{
   std::error_code ec;
   const auto n = fs::file_size(path_u8(file), ec);
   return ec ? "?" : mb(static_cast<int64_t>(n));
}

bool ends_with(const std::string& s, const std::string& end)
{
   return s.size() >= end.size() && s.compare(s.size() - end.size(), end.size(), end) == 0;
}

std::string image_line(const char* what, const fs::path& path, const ImageSource& image)
{
   const std::string name = name_of(path);
   return std::string(what) + name + (image.entry_name != name ? " (" + image.entry_name + ", " : " (") + mb(image.length) + " MB)";
}

std::shared_ptr<FoundFile> find_named(const std::vector<std::shared_ptr<FoundFile>>& files, const char* name)
{
   for (const auto& f : files)
      if (f->name == name)
         return f;
   return nullptr;
}

// A set PinMAME has from a Stern card's game folder, and the files it is known by
struct SetOfFolder
{
   const char* set;
   const char* title;
   std::vector<KnownFile> files;
};

// Why a Stern card's game folder gives no set (Spike 1, Spike 2): its version is none of PinMAME's. The folder, its
// version when the card says it (`version`, else empty), the sets PinMAME has from that folder, and how this one
// differs from the nearest of them (the fewest files that do not match). The build writes nothing for it: a zip of no
// set of PinMAME's loads in no driver
std::string no_set_for(const std::string& folder, const std::string& version, const std::vector<SetOfFolder>& sets,
                       const std::function<std::shared_ptr<FoundFile>(const KnownFile&)>& here)
{
   std::string why = "VPMU has no set yet for the game in /" + folder
      + (version.empty() ? " at this version." : ", version " + version + " (the card's install index).");
   if (sets.empty())
      why += " No set of VPMU's comes from that folder.";
   else
   {
      std::string names, nearest;
      size_t fewest = 0;
      for (const SetOfFolder& s : sets)
      {
         names += std::string(names.empty() ? "" : ", ") + s.set + " (" + s.title + ")";
         size_t off = 0;
         std::string first;
         for (const KnownFile& kf : s.files)
         {
            const auto f = here(kf);
            if (f && f->size == kf.size)
               continue;
            if (off++ == 0)
               first = std::string(s.set) + "'s " + kf.name
                  + (f ? " is " + std::to_string(kf.size) + " bytes, " + std::to_string(f->size) + " here" : std::string(" is not here"));
         }
         if (nearest.empty() || off < fewest)
         {
            fewest = off;
            nearest = first;
            if (off > 1)
               nearest += ", and " + std::to_string(off - 1) + (off > 2 ? " other files differ" : " other file differs");
         }
      }
      why += " Its sets from that folder: " + names + "; " + nearest + ".";
   }
   return why + " Nothing was written.";
}

} // namespace

// ---------- Stern Spike 1

// The key of a game's LCD videos, which PinMAME reads from <set>.txt beside the set (spike1_read_video_key,
// src/wpc/spike1.c) and the set does not hold: asked for once the set is made, and written there. A key that is there
// stays. Not asked in a folder's build, which would wait for the answer with the files after this one still to do
void Builder::video_key_file(const std::string& set, const fs::path& folder)
{
   const std::string name = set + ".txt";
   const fs::path file = folder / path_u8(name);
   std::error_code ec;
   const bool there = fs::exists(file, ec);
   if (there)
   {
      std::ifstream f(file, std::ios::binary);
      std::string text(512, '\0');
      f.read(text.data(), static_cast<std::streamsize>(text.size()));
      text.resize(static_cast<size_t>(f.gcount()));
      std::replace_if(text.begin(), text.end(), [](char c) { return c == '\r' || c == '\n'; }, ' ');
      if (!video_key_digits(text).empty())
      {
         say("The LCD videos' key is in " + name + " beside the zip already.");
         return;
      }
   }
   const std::string by_hand = "The LCD videos also need their key, which is not in the set: put it (32 hex digits) in a text file named " + name
      + " beside the zip, in " + u8(folder) + (there ? ". The " + name + " there holds no key." : ".");
   if (!ask_key || m_parent)
   {
      say(by_hand);
      return;
   }
   KeyRequest ask;
   ask.optional = true;
   ask.title = "The videos' key";
   ask.question = "The set is made. The game's LCD videos also need their key, which is not in the set and which VPMU does not have: you obtain it "
      "yourself. VPMU puts it in " + name + " beside the set, where PinMAME reads it" + (there ? " (the " + name + " there holds no key: it is replaced)" : "")
      + ". Without it the game runs, but shows no videos.";
   ask.format = video_key_format;
   for (;;)
   {
      const std::string typed = ask_key(ask);
      if (typed.empty())
      {
         say(by_hand);
         return;
      }
      const std::string digits = video_key_digits(typed);
      if (digits.empty())
      {
         ask.wrong = std::string("That is not such a key. ") + video_key_format;
         say(ask.wrong);
         continue;
      }
      std::ofstream f(file, std::ios::binary | std::ios::trunc);
      f << digits << "\n";
      f.close();
      say(f ? "The LCD videos' key is in " + name + " beside the zip. VPMU can not tell whether it is the right one: the game's videos show it."
            : name + " could not be written. " + by_hand);
      return;
   }
}

std::string Builder::build_spike1(const fs::path& path, const fs::path& out_dir)
{
   m_image = image_of(path);
   m_inputs.push_back([this] { return m_image->open(); });
   say(image_line("Image: ", path, *m_image));
   const bool package = ends_with_i(name_of(path), ".spk");
   if (package)
      read_spk(path);
   else
   {
      want(0, 512, [this](Bytes& mbr) { read_mbr(mbr, nullptr); });
      run_metadata_passes();
   }
   if (!m_has_folder && !package)
   {
      // No Spike 1 game: perhaps Pulp Fiction's, Cactus Canyon's or a WPC remake's files (a dump of its eMMC, or its
      // software under another name)
      say("No Stern Spike 1 game folder: looking for Pulp Fiction's files.");
      m_partitions.clear();
      m_inputs.clear();
      try
      {
         return build_cgc(pulp_fiction_codes, path, out_dir, true);
      }
      catch (const NoGame&)
      {
      }
      say("No Pulp Fiction: looking for Cactus Canyon's files.");
      m_partitions.clear();
      m_inputs.clear();
      try
      {
         return build_cactus_canyon(path, out_dir, true);
      }
      catch (const NoGame&)
      {
      }
      // the WPC remakes share their program's path: the first whose ROMs match is the one (a size that does not
      // match is another machine's program, not this game's)
      for (const CgcGame* remake : wpc_remakes)
      {
         say(std::string("Looking for ") + remake->name + "'s files.");
         m_partitions.clear();
         m_inputs.clear();
         try
         {
            return build_cgc(*remake, path, out_dir, true);
         }
         catch (const NoGame&)
         {
            break;
         }
         catch (const std::exception& x)
         {
            if (!std::strstr(x.what(), " in the set. "))
               throw;
         }
      }
      say("Looking for Tales of the Arabian Nights' files.");
      m_partitions.clear();
      m_inputs.clear();
      try
      {
         return build_totan(path, out_dir);
      }
      catch (const NoGame&)
      {
      }
      throw BuildError("No game found in the image. Is this a Stern Spike 1 SD-card image, the software of a Chicago Gaming machine, or the SD card "
                       "image of Pedretti's Tales of the Arabian Nights?");
   }
   if (!m_has_folder)
      throw BuildError("No game in the package. Is this a Stern Spike 1 .spk?");
   for (const auto& f : m_files)
      if (!f->mapped && f->source < 0)
         throw BuildError("Could not map " + f->name);
   // A Spike 2 card under a name that does not say so: its game folder holds conagent, which no Spike 1 folder does
   if (!package && find_named(m_files, "conagent"))
   {
      say("A Stern Spike 2 card: read again as one.");
      m_files.clear();
      m_partitions.clear();
      m_inputs.clear();
      m_folder.clear();
      m_has_folder = false;
      m_game_part.reset();
      return build_spike2(path, out_dir);
   }
   // A Spike 2 game's update package (.spk, Stern's game code page, for a USB stick): its game folder holds conagent
   // too, but the package has none of the root partition's files and the kernel a Spike 2 set takes; the game's SD card
   // image has them
   if (package && find_named(m_files, "conagent"))
      throw SetSkipped("This is the update package of a Stern Spike 2 game (game folder " + m_folder + "): it holds the game, "
                       "not the machine's own files its set takes. Choose the game's SD card image instead (a .sdcard.raw.zip, from "
                       "Stern's SD card images page).");

   // Which set: the known set from this folder whose file sizes match; none, and the build stops here, nothing written.
   // The folder's files by name (the first of a name, as find_named): a set may have tens of thousands
   std::unordered_map<std::string, std::shared_ptr<FoundFile>> by_name;
   for (const auto& f : m_files)
      by_name.emplace(f->name, f);
   auto file_named = [&by_name](const KnownFile& kf) -> std::shared_ptr<FoundFile> {
      const auto it = by_name.find(kf.name);
      return it == by_name.end() ? nullptr : it->second;
   };
   const KnownSet* set = nullptr;
   std::vector<SetOfFolder> of_folder;
   for (const KnownSet& k : spike1_rows)
   {
      if (m_folder != k.folder)
         continue;
      of_folder.push_back({ k.set, k.title, { k.files.begin(), k.files.end() } });
      if (set)
         continue;
      bool all = true;
      for (const KnownFile& kf : k.files)
      {
         const auto f = file_named(kf);
         if (!f || f->size != kf.size)
         {
            all = false;
            break;
         }
      }
      if (all)
         set = &k;
   }
   if (!set)
   {
      const std::string why = no_set_for(m_folder, "", of_folder, file_named);
      if (known_sets_only)
         throw SetSkipped(why);
      throw BuildError(why);
   }
   const std::string set_name = set->set;
   std::vector<std::shared_ptr<FoundFile>> files;   // in the set's order: files[i] is set->files[i]
   for (const KnownFile& kf : set->files)
      files.push_back(file_named(kf));
   say(std::string("Set: ") + set->set + " - " + set->title);

   // The CRCs of what landed, checked against the set
   const std::string target = write_zip(out_dir, set_name, files, [this, set, &files](OutFile&) -> std::string {
      bool ok = true;
      for (size_t i = 0; i < files.size(); i++)
      {
         const KnownFile& known = set->files[i];
         const auto& landed = files[i];
         if (known.crc != landed->crc)
         {
            ok = false;
            say("CRC MISMATCH: " + landed->name + " is " + hex8(landed->crc) + ", the set needs " + hex8(known.crc));
         }
      }
      return ok ? "" : "The files do not match the set. Is the file complete?";
   });
   say("Done: " + target + " (" + mb_of(target) + " MB, " + std::to_string(files.size()) + " files, all CRCs match)");
   if (set->video_key)
      video_key_file(set->set, path_u8(target).parent_path());
   say("A Stern Spike 1 set: PinMAME plays it (Visual PinMAME, or VPX's PinMAME plugin), not VPMU.");
   stage("Done", 1);
   return target;
}

// ---------- Stern Spike 2

// A set of VPMU's that is a custom itself, by its title: no custom's base
static bool is_mod(const Spike2Set& s) { return std::strstr(s.title, " MOD") != nullptr; }

// The ROMs of a Spike 2 set, whose CRCs the library checks: the game folder's own files but the pictures and sounds
// (image*.bin), and the root partition's but what the program that chooses the code brings
static bool is_spike2_rom(const std::string& name)
{
   if (name.compare(0, 5, "root/") == 0)
      return name.compare(0, 26, "root/usr/local/codeselect/") != 0 && name.find("ld-linux") == std::string::npos;
   return name.find('/') == std::string::npos && !(name.compare(0, 5, "image") == 0 && ends_with(name, ".bin"));
}

// "2026-12-30", of seconds since 1970; empty: no time anyone made such a game at
static std::string day_of(int64_t seconds)
{
   if (seconds < 1262304000 || seconds > static_cast<int64_t>(std::time(nullptr)) + 2 * 86400)   // 2010; a clock ahead
      return {};
   int64_t z = seconds / 86400 + 719468;
   const int64_t era = z / 146097, doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
   const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153, month = mp < 10 ? mp + 3 : mp - 9;
   char t[40];
   std::snprintf(t, sizeof(t), "%04d-%02d-%02d", static_cast<int>(yoe + era * 400 + (month <= 2)), static_cast<int>(month),
      static_cast<int>(doy - (153 * mp + 2) / 5 + 1));
   return t;
}

// a set's title with another code version: "Game LE 1.18.0" and "1.16.0" give "Game LE 1.16.0"
static std::string with_version(const std::string& title, const std::string& version)
{
   const size_t at = title.rfind(' ');
   if (version.empty() || at == std::string::npos || at + 1 >= title.size() || title[at + 1] < '0' || title[at + 1] > '9')
      return title;
   return title.substr(0, at + 1) + version;
}

Builder::Custom Builder::plan_custom(const std::string& folder, const std::string& version, const std::vector<std::shared_ptr<FoundFile>>& files,
   const std::vector<std::pair<std::string, Bytes>>& programs, std::vector<std::string> differ, const fs::path& out_dir)
{
   // its programs' devices beside each set's from that folder
   const auto known = read_spike2_devices(spike2_devices);
   std::vector<std::vector<Spike2Device>> of_program;
   for (const auto& p : programs)
   {
      of_program.push_back(spike2_devices_of(p.second));
      if (of_program.back().empty())
         throw BuildError("The switches, coils and lamps of " + p.first + " could not be read, so VPMU can not tell which machine it "
            "runs on. Nothing was written.");
   }
   struct Near
   {
      const Spike2Set* set = nullptr;
      std::vector<std::string> differ;
      std::string program;   // whose
      int rank = 0;
   };
   Near best;
   for (const Spike2Set& k : spike2_rows)
   {
      const auto devices = known.find(k.set);
      if (folder != k.folder || is_mod(k) || devices == known.end())
         continue;
      Near n;
      n.set = &k;
      for (size_t i = 0; i < programs.size() && n.differ.empty(); i++)
      {
         n.differ = spike2_devices_differ(devices->second, of_program[i]);
         n.program = programs[i].first;
      }
      if (!version.empty() && ends_with(k.title, " " + version))
         n.rank += 1000;
      for (const KnownFile& kf : spike2_roms(k, spike2_root_rows))
         if (const auto f = find_named(files, kf.name); f && f->size == kf.size)
            n.rank++;
      // the same devices first, then its version, then the most files alike; of two alike the later one
      const auto worse = [](const Near& a, const Near& b) {
         return a.differ.size() != b.differ.size() ? a.differ.size() > b.differ.size() : a.rank <= b.rank;
      };
      if (!best.set || worse(best, n))
         best = n;
   }
   if (!best.set)
      throw BuildError("VPMU has no set of the game in /" + folder + ", so it has no machine to run this version on. Nothing was written.");
   if (!best.differ.empty())
   {
      std::string why = "This version is for another machine than VPMU's " + std::string(best.set->set) + " (" + best.set->title + "), the nearest it has. In "
         + best.program + ": ";
      const size_t shown = std::min<size_t>(best.differ.size(), 6);
      for (size_t i = 0; i < shown; i++)
         why += (i ? "; " : "") + best.differ[i];
      if (best.differ.size() > shown)
         why += "; and " + std::to_string(best.differ.size() - shown) + " more";
      throw BuildError(why + ". A table could not play it. Nothing was written.");
   }

   // a program of an older kind has no numbers for its coils: each gets that of the base's coil at its place, by the
   // name the program has for it
   std::vector<std::pair<int, std::string>> coils;
   for (const std::vector<Spike2Device>& program : of_program)
   {
      if (!coils.empty() || std::any_of(program.begin(), program.end(), [](const Spike2Device& d) { return d.kind == 'c' && d.number > 0; }))
         continue;
      for (const Spike2Device& d : program)
         for (const Spike2Device& b : known.at(best.set->set))
            if (d.kind == 'c' && b.kind == 'c' && b.number > 0 && b.board == d.board && b.position == d.position)
            {
               coils.push_back({ b.number, d.name });
               break;
            }
   }

   int64_t newest = 0;
   for (const auto& f : files)
      newest = std::max(newest, f->changed);
   const std::string base = best.set->set;
   CustomRequest ask;
   ask.game = base.substr(0, base.find('_'));
   ask.base = base;
   ask.base_title = best.set->title;
   ask.title = with_version(ask.base_title, version);
   ask.version = version;
   ask.date = day_of(newest);
   ask.differ = std::move(differ);
   while (true)
   {
      check();
      const CustomAnswer answer = ask_custom ? ask_custom(ask) : CustomAnswer();
      check();
      if (trim(answer.name).empty())
         throw BuildError("This is a custom version of " + ask.title + ", and it was given no name. Nothing was written.");
      ask.older = false;
      Custom c;
      c.base = best.set;
      c.name = custom_set_name(ask.game, answer.name, ask.wrong);
      if (!ask.wrong.empty())
         continue;
      if (std::any_of(spike2_rows.begin(), spike2_rows.end(), [&c](const Spike2Set& k) { return c.name == k.set; }))
      {
         ask.wrong = c.name + " is the name of a set VPMU has.";
         continue;
      }
      c.set.base = base;
      c.set.coils = coils;
      c.set.date = ask.date;
      c.set.title = trim(answer.title);
      c.set.version = trim(answer.version);
      const fs::path there = set_folder(out_dir, c.name) / path_u8(c.name + ".zip");
      std::error_code ec;
      if (fs::exists(there, ec))
      {
         const CustomSet old = read_custom_set(there);
         const auto old_base = std::find_if(spike2_rows.begin(), spike2_rows.end(), [&old](const Spike2Set& k) { return old.base == k.set; });
         if (old.base.empty())
         {
            ask.wrong = "There is a " + c.name + ".zip already, and it is no custom made here. Take another name.";
            continue;
         }
         if (old_base != spike2_rows.end() && folder != old_base->folder)
         {
            ask.wrong = c.name + " is a custom of " + old_base->title + ", another machine than this one's. Take another name.";
            continue;
         }
         if (!old.date.empty() && !c.set.date.empty() && c.set.date < old.date && !answer.older_too)
         {
            ask.older = true;
            ask.wrong = "The " + c.name + " you have is newer: it is from " + old.date + ", this one from " + c.set.date + ".";
            continue;
         }
         if (c.set.title.empty())
            c.set.title = old.title;
         say("It takes the place of the " + c.name + " there" + (old.date.empty() ? "" : ", from " + old.date) + ". Its settings and scores stay.");
      }
      if (c.set.title.empty())
         c.set.title = ask.title + ", " + c.name.substr(ask.game.size() + 1);
      say("Custom set: " + c.name + " - " + c.set.title + (c.set.version.empty() ? "" : ", version " + c.set.version)
         + (c.set.date.empty() ? "" : ", from " + c.set.date) + ". It runs on the machine of " + base + " (" + best.set->title
         + "): its switches, coils and lamps are the same.");
      return c;
   }
}

// The set is the card's game folder - the directory that holds "game" and "image.bin", on the games partition (ext4) -
// with its subfolders; then the root partition's (ext3) files the sets take, under root/ at their paths there, their
// links followed; then the kernel, zImage in the boot partition (FAT), as boot/zImage
std::string Builder::build_spike2(const fs::path& path, const fs::path& out_dir)
{
   m_image = image_of(path);
   m_inputs.push_back([this] { return m_image->open(); });
   say(image_line("Image: ", path, *m_image));
   auto trees = std::make_shared<std::vector<std::shared_ptr<Tree>>>();
   auto root = std::make_shared<std::map<std::string, std::shared_ptr<FoundFile>>>();
   auto root_part = std::make_shared<std::shared_ptr<Partition>>();
   auto kernel = std::make_shared<std::shared_ptr<FoundFile>>();
   auto indexes = std::make_shared<std::vector<std::string>>();   // /spk/index's file names
   // A program that chooses the code (/usr/local/codeselect on the root partition): its files by their path there,
   // its list of codes (images.conf) and the dynamic linker it names (/lib/ld-linux-armhf.so.3, a link on the card)
   auto menu = std::make_shared<Tree>();
   auto menu_conf = std::make_shared<Bytes>();
   auto menu_ld = std::make_shared<std::shared_ptr<FoundFile>>();
   // the card's partitions by their number on the machine (/dev/mmcblk0p<N>: 1 to 4 in the partition table, 5 and up
   // in the extended partition, in its order): where each starts, in sectors
   auto numbered = std::make_shared<std::map<int, int64_t>>();
   const std::vector<std::string> root_files = spike2_all_root_files(spike2_rows, spike2_root_rows);
   m_whole_up_front = true;
   m_set_aside_logical = true;
   m_logical.clear();
   // What the card's extended partition holds while it is set aside: each file system's size and what is in use, from
   // its boot record and superblock (a few sectors, read in the first pass), not its files. Stern's keep the machine's
   // settings, audits and scores there, megabytes; a card that keeps another game's worth there is told which game
   // its set is
   struct ExtendedFs
   {
      int64_t bytes = 0, used = 0;
   };
   auto extended_fs = std::make_shared<std::vector<ExtendedFs>>();
   auto survey = std::make_shared<std::function<void(int64_t, int64_t, int)>>();
   *survey = [this, extended_fs, numbered, self = std::weak_ptr<std::function<void(int64_t, int64_t, int)>>(survey)](int64_t ext_start,
                int64_t ebr, int number) {
      want(ebr * 512, 512, [this, extended_fs, numbered, self, ext_start, ebr, number](Bytes& d) {
         if (d[510] != 0x55 || d[511] != 0xAA)
            return;
         const bool data = d[446 + 4] != 0;
         if (data)
            (*numbered)[number] = ebr + U32(d, 446 + 8);
         if (d[446 + 4] == 0x83)
         {
            const int64_t bytes = static_cast<int64_t>(U32(d, 446 + 12)) * 512;
            want((ebr + U32(d, 446 + 8)) * 512 + 1024, 1024, [extended_fs, bytes](Bytes& sb) {
               if (U16(sb, 56) != 0xEF53 || U32(sb, 24) > 6)
                  return;
               const bool wide = (U32(sb, 96) & 0x80) != 0;   // 64-bit block counts
               const int64_t blocks = U32(sb, 4) | (wide ? static_cast<int64_t>(U32(sb, 0x150)) << 32 : 0);
               const int64_t free = U32(sb, 12) | (wide ? static_cast<int64_t>(U32(sb, 0x158)) << 32 : 0);
               if (blocks >= free)
                  extended_fs->push_back({ bytes, (blocks - free) * (int64_t(1024) << U32(sb, 24)) });
            });
         }
         const uint8_t next = d[462 + 4];
         const int64_t next_ebr = ext_start + U32(d, 462 + 8);
         if ((next == 0x05 || next == 0x0F) && next_ebr > ebr)
            if (const auto again = self.lock())
               (*again)(ext_start, next_ebr, data ? number + 1 : number);
      });
   };
   m_fat_found = [this, kernel](int64_t lba) {
      fat_root_file(lba, "ZIMAGE     ", [kernel](std::shared_ptr<FoundFile> k) {
         if (!*kernel)
         {
            k->name = "boot/zImage";
            *kernel = k;
         }
      });
   };
   m_root_listed = [this, trees, root, root_part, root_files, indexes, menu, menu_conf, menu_ld](const std::shared_ptr<Partition>& p,
                      DirList& list) {
      // the root partition is the first that holds lib, etc and usr
      auto has = [&list](const char* name) {
         for (const auto& e : list.entries)
            if (e.first == name)
               return true;
         return false;
      };
      // the games partition's install index, /spk/index/<game folder>-<version>.sidx: the version a game folder holds,
      // named when PinMAME has no set for it
      if (has("spk"))
         resolve(p, "spk/index", 0, [this, p, indexes](uint32_t dir) {
            read_inode(p, dir, [this, p, indexes](Bytes& ino) {
               if ((U16(ino, 0) & 0xF000) != 0x4000)
                  return;
               read_dir(p, ino, [indexes](DirList& d) {
                  for (const auto& e : d.entries)
                     if (ends_with(e.first, ".sidx"))
                        indexes->push_back(e.first);
               });
            });
         });
      if (!*root_part && has("lib") && has("etc") && has("usr"))
      {
         *root_part = p;
         for (const std::string& rom : root_files)
            resolve(p, rom.substr(4), 0, [this, p, root, rom](uint32_t inode) {
               read_inode(p, inode, [this, p, root, rom](Bytes& fi) {
                  if ((U16(fi, 0) & 0xF000) != 0x8000 || root->count(rom))
                     return;
                  auto found = std::make_shared<FoundFile>();
                  found->name = rom;
                  found->size = size_of(fi);
                  found->part_start = p->start;
                  found->block_size = p->block_size;
                  (*root)[rom] = found;
                  map_blocks(p, fi, [found](std::vector<uint32_t>& blocks) {
                     found->blocks = std::move(blocks);
                     found->mapped = true;
                  });
               });
            });
         resolve(p, "usr/local/codeselect", 0, [this, p, menu](uint32_t dir) {
            menu->part = p;
            add_tree(p, dir, "", menu);
         });
         resolve(p, "usr/local/codeselect/images.conf", 0, [this, p, menu_conf](uint32_t inode) {
            read_inode(p, inode, [this, p, menu_conf](Bytes& fi) {
               read_small(p, fi, [menu_conf](Bytes& text) { *menu_conf = text; });
            });
         });
         resolve(p, "lib/ld-linux-armhf.so.3", 0, [this, p, menu_ld](uint32_t inode) {
            read_inode(p, inode, [this, p, menu_ld](Bytes& fi) {
               if ((U16(fi, 0) & 0xF000) != 0x8000)
                  return;
               auto found = std::make_shared<FoundFile>();
               found->name = "root/lib/ld-linux-armhf.so.3";
               found->size = size_of(fi);
               found->part_start = p->start;
               found->block_size = p->block_size;
               *menu_ld = found;
               map_blocks(p, fi, [found](std::vector<uint32_t>& blocks) {
                  found->blocks = std::move(blocks);
                  found->mapped = true;
               });
            });
         });
      }
      for (size_t i = 0; i < list.entries.size(); i++)
      {
         const std::string name = list.entries[i].first;
         if (name == "." || name == "..")
            continue;
         const uint32_t child = list.entries[i].second;
         const int at = static_cast<int>(i);
         read_inode(p, child, [this, p, trees, name, child, at](Bytes& ino) {
            if ((U16(ino, 0) & 0xF000) != 0x4000)
               return;
            read_dir(p, ino, [this, p, trees, name, child, at](DirList& inside) {
               bool game = false, image = false;
               for (const auto& f : inside.entries)
               {
                  game = game || f.first == "game";
                  image = image || f.first == "image.bin";
               }
               if (!game || !image)
                  return;
               auto tree = std::make_shared<Tree>();
               tree->part = p;
               tree->at = at;
               tree->name = name;
               trees->push_back(tree);
               add_tree(p, child, "", tree);
            });
         });
      }
   };
   want(0, 512, [this, survey, numbered](Bytes& mbr) {
      read_mbr(mbr, nullptr);
      for (int i = 0; i < 4; i++)
         if (mbr[446 + 16 * i + 4] != 0)
            (*numbered)[i + 1] = U32(mbr, 446 + 16 * i + 8);
      for (const int64_t lba : m_logical)
         (*survey)(lba, lba, 5);
   });
   run_metadata_passes();
   const bool from_logical = trees->empty() && !m_logical.empty();
   if (from_logical)
   {
      // the extended partition's file systems, when the primary ones hold no game
      const std::vector<int64_t> logical = std::move(m_logical);
      m_logical.clear();
      m_set_aside_logical = false;
      for (int64_t lba : logical)
         read_ebr(lba, lba, nullptr);
      run_metadata_passes();
   }
   if (trees->empty())
      throw BuildError("No game folder found in the image. Is this a Stern Spike 2 SD-card image?");
   // of several game folders, the first of the first partition
   std::stable_sort(trees->begin(), trees->end(), [](const auto& a, const auto& b) {
      return a->part->start != b->part->start ? a->part->start < b->part->start : a->at < b->at;
   });
   const auto game = (*trees)[0];
   m_folder = game->name;
   m_has_folder = true;
   m_game_part = game->part;
   std::stable_sort(game->files.begin(), game->files.end(), [](const auto& a, const auto& b) { return walk_less(a->name, b->name); });
   std::stable_sort(game->links.begin(), game->links.end(), walk_less);
   say("Game folder: /" + game->name + " (" + std::to_string(game->files.size()) + " files)");
   for (const auto& link : game->links)
      say("Left out the symbolic link " + link);
   for (size_t i = 1; i < trees->size(); i++)
      say("Another game folder, /" + (*trees)[i]->name + ", is left out.");
   for (const auto& f : game->files)
      if (!f->mapped)
         throw BuildError("Could not map " + f->name);
   if (!*root_part)
      throw BuildError("No root partition found in the image.");

   // Which set: the known set from this folder whose ROM sizes match; none, and the build stops here, nothing written
   auto root_file = [&root](const std::string& name) -> std::shared_ptr<FoundFile> {
      const auto it = root->find(name);
      return it == root->end() ? nullptr : it->second;
   };
   const Spike2Set* set = nullptr;
   std::vector<KnownFile> roms;
   std::vector<SetOfFolder> of_folder;
   for (const Spike2Set& k : spike2_rows)
   {
      if (game->name != k.folder)
         continue;
      const std::vector<KnownFile> k_roms = spike2_roms(k, spike2_root_rows);
      of_folder.push_back({ k.set, k.title, k_roms });
      if (set)
         continue;
      bool all = true;
      for (const KnownFile& kf : k_roms)
      {
         const auto f = std::strncmp(kf.name, "root/", 5) == 0 ? root_file(kf.name) : find_named(game->files, kf.name);
         if (!f || f->size != kf.size)
         {
            all = false;
            break;
         }
      }
      if (all)
      {
         set = &k;
         roms = k_roms;
      }
   }
   std::string version;
   {
      const std::string prefix = game->name + "-";
      for (const std::string& n : *indexes)
         if (n.size() > prefix.size() + 5 && n.compare(0, prefix.size(), prefix) == 0)
         {
            std::string v = n.substr(prefix.size(), n.size() - prefix.size() - 5);
            std::replace(v.begin(), v.end(), '_', '.');
            version += (version.empty() ? "" : " or ") + v;
         }
   }
   // none: a custom of one of that folder's games, when the build can ask for its name
   const Spike2Set* base = nullptr;
   for (const Spike2Set& k : spike2_rows)
      if (game->name == k.folder && !is_mod(k))
         base = &k;
   const bool may_be_custom = base && ask_custom && !known_sets_only;
   bool custom = may_be_custom && (as_custom || !set);
   m_may_be_custom = true;
   if (!set && !custom)
   {
      std::string why = no_set_for(game->name, version, of_folder, [&](const KnownFile& kf) {
         return std::strncmp(kf.name, "root/", 5) == 0 ? root_file(kf.name) : find_named(game->files, kf.name);
      });
      if (base)
         why += " If it is a custom (a changed version of the game), VPMU can run it as one of its own: add this file by itself"
                + std::string(ask_custom ? "." : ", with a name for it.");
      if (known_sets_only)
         throw SetSkipped(why);
      throw BuildError(why);
   }
   if (custom)
   {
      say(set ? "To be a custom, though VPMU has a set of its own for it: " + std::string(set->set) + "."
              : std::string("This is no version VPMU has a set for: a custom, or one newer than this VPMU."));
      roms = spike2_roms(*base, spike2_root_rows);   // (the root partition's: every set of a game takes the same)
   }
   else
      say(std::string("Set: ") + set->set + " - " + set->title);
   auto size_text = [](int64_t b) {
      char t[32];
      if (b >= (int64_t(1) << 30))
         std::snprintf(t, sizeof(t), "%.1f GB", static_cast<double>(b) / 1073741824.0);
      else
         std::snprintf(t, sizeof(t), "%lld MB", static_cast<long long>((b + (1 << 20) - 1) >> 20));
      return std::string(t);
   };
   const std::vector<std::shared_ptr<FoundFile>> menu_files = spike2_code_menu(game, menu, *menu_conf, *menu_ld, *numbered);
   if (!from_logical && menu_files.empty())
   {
      // a file system in the extended partition with half as much in use as the game folder holds, or more: room for
      // another game, which the set is not
      int64_t folder = 0;
      for (const auto& f : game->files)
         folder += f->size;
      for (const ExtendedFs& l : *extended_fs)
         if (l.used * 2 >= folder)
            say("The card holds more than this game: " + size_text(l.used) + " in use in another partition (" + size_text(l.bytes)
                + ", in its extended partition), which the build does not read. A game kept there is not built; the set is the "
                  "game in /" + game->name + ", on the games partition.");
   }
   auto known_rom = [&roms](const std::string& name) -> const KnownFile* {
      for (const KnownFile& k : roms)
         if (name == k.name)
            return &k;
      return nullptr;
   };

   // The set: the game folder, the root partition's files, the kernel
   std::vector<std::shared_ptr<FoundFile>> files = game->files;
   if (custom)
      for (const KnownFile& k : roms)
         if (std::strncmp(k.name, "root/", 5) == 0 && !root_file(k.name))
            throw BuildError("The card's root partition has no /" + std::string(k.name + 5) + ", which the game needs. Nothing was written.");
   for (const std::string& name : root_files)
   {
      if (!known_rom(name))
         continue;
      const auto f = root_file(name);
      if (!f)
         throw BuildError("The root partition has no /" + name.substr(5));
      if (!f->mapped)
         throw BuildError("Could not map " + name);
      files.push_back(f);
   }
   const auto zimage = *kernel;
   if (zimage)
      files.push_back(zimage);
   else
      say("The boot partition has no zImage: the game will show \"Game validation error\" after a few idle minutes.");
   for (const auto& f : menu_files)   // (its linker may be a file of the set's already)
      if (std::none_of(files.begin(), files.end(), [&f](const auto& g) { return g->name == f->name; }))
         files.push_back(f);
   {
      std::unordered_set<std::string> names;
      for (const auto& f : files)
         if (!names.insert(lower(f->name)).second)
            throw BuildError("Two files have the same name, " + f->name);   // PinMAME matches names in a zip ignoring case
   }

   // A custom's name, and whose machine it runs on: by the program of each code it holds
   const auto is_program = [](const std::string& name) { return name == "game" || (name.compare(0, 4, "code") == 0 && ends_with(name, "/game")); };
   const auto program_name = [&game](const std::string& name) {
      return name == "game" ? "its program (/" + game->name + "/game)" : "the program of its code " + name.substr(4, name.size() - 9);
   };
   Custom planned;
   if (custom)
   {
      std::vector<std::shared_ptr<FoundFile>> program_files;
      for (const auto& f : files)
         if (is_program(f->name))
         {
            if (f->size > (64 << 20))
               throw BuildError(program_name(f->name) + " is too large for a Spike 2 game's. Nothing was written.");
            program_files.push_back(f);
         }
      const auto data = want_files(program_files);
      run_metadata_passes();
      std::vector<std::pair<std::string, Bytes>> programs;
      for (size_t i = 0; i < program_files.size(); i++)
         programs.push_back({ program_name(program_files[i]->name), std::move(*data[i]) });
      planned = plan_custom(game->name, version, files, programs, {}, out_dir);
   }
   const std::string set_name = custom ? planned.name : set->set;

   // The CRCs of what landed, the ROMs' checked against the set. A zip of this size is not left behind when it is
   // refused or the build is stopped
   std::string target;
   try
   {
      const auto late = [&]() -> LateFiles {
         if (!custom)
            return {};
         for (const auto& f : files)
            if (is_spike2_rom(f->name) && f->size > 0)
               planned.set.roms.push_back({ f->size, f->crc, f->name });
         const std::string text = custom_set_text(planned.set);
         return { planned.name, { { custom_set_file, Bytes(text.begin(), text.end()) } } };
      };
      target = write_zip(out_dir, set_name, files, [&](OutFile& out) -> std::string {
         if (custom)
            return "";
         bool ok = true;
         std::vector<std::string> differ;
         for (const auto& landed : files)
         {
            const KnownFile* known = landed == zimage ? &set->kernel : known_rom(landed->name);
            if (!known || known->crc == landed->crc)
               continue;
            if (landed == zimage)
            {
               say("Note: the kernel (zImage) is " + hex8(landed->crc) + ", not the " + hex8(known->crc) + " the set was made with. The set still runs.");
               continue;
            }
            ok = false;
            differ.push_back(landed->name);
            say("CRC MISMATCH: " + landed->name + " is " + hex8(landed->crc) + ", the set needs " + hex8(known->crc));
         }
         if (!ok && may_be_custom)
         {
            // the sizes of a set's files and other contents: a custom too, or a damaged file. The user says which
            std::vector<std::pair<std::string, Bytes>> programs;
            for (const auto& f : files)
               if (is_program(f->name) && f->size <= (64 << 20))
               {
                  Bytes data(static_cast<size_t>(f->size));
                  for (size_t at = 0; at < data.size();)
                  {
                     const size_t n = out.read_at(f->data_offset + static_cast<int64_t>(at), data.data() + at, data.size() - at);
                     if (n == 0)
                        throw EndOfStream("The zip ends early");
                     at += n;
                  }
                  programs.push_back({ program_name(f->name), std::move(data) });
               }
            planned = plan_custom(game->name, version, files, programs, differ, out_dir);
            custom = ok = true;
         }
         return ok ? "" : "The files do not match the set. Is the file complete?";
      }, {}, late);
   }
   catch (...)
   {
      std::error_code ec;
      if (!m_partial.empty())
         fs::remove(path_u8(m_partial), ec);   // the build's own error is the one to show
      m_partial.clear();
      throw;
   }
   say("Done: " + target + " (" + mb_of(target) + " MB, " + std::to_string(files.size()) + " files"
      + (custom ? ")" : ", all ROM CRCs match)"));
   if (!custom && set->also)
      say(std::string("The same card plays ") + set->also + " too: that set runs from this zip, no second file.");
   stage("Done", 1);
   return target;
}

// A card's program that chooses the code: it runs before the game, which then runs with the code chosen (its list:
// /usr/local/codeselect/images.conf; image=<device>[:<folder>]|<name>|..., the first the games partition's). The set
// takes the program, its list, its fonts, pictures and sounds (nothing else of that folder's), the dynamic linker it
// names, and each code after the first: its game folder's files that are not the first code's, as code<N>/<path in
// the game folder>; a file two codes share and the first does not is kept once, as code<N>,<M>/<path>. VPMU runs the
// program, then the game with the code chosen. None, or one whose list or linker the card does not have: nothing
std::vector<std::shared_ptr<FoundFile>> Builder::spike2_code_menu(const std::shared_ptr<Tree>& game, const std::shared_ptr<Tree>& menu,
   const Bytes& conf, const std::shared_ptr<FoundFile>& ld, const std::map<int, int64_t>& numbered)
{
   auto size_text = [](int64_t b) {
      char t[32];
      if (b >= (int64_t(1) << 30))
         std::snprintf(t, sizeof(t), "%.1f GB", static_cast<double>(b) / 1073741824.0);
      else
         std::snprintf(t, sizeof(t), "%lld MB", static_cast<long long>((b + (1 << 20) - 1) >> 20));
      return std::string(t);
   };
   std::vector<std::shared_ptr<FoundFile>> out;
   const bool program = find_named(menu->files, "codeselect") != nullptr, list = find_named(menu->files, "images.conf") != nullptr;
   if (!program && !list)
      return out;
   if (!program || !list || conf.empty() || !ld)
   {
      say(std::string("The card has a program that chooses the code (/usr/local/codeselect), but not ")
         + (!ld ? "/lib/ld-linux-armhf.so.3, which it needs" : "both it and its list of codes") + ": the set is the first code, as before.");
      return out;
   }
   if (!ld->mapped)
      throw BuildError("Could not map " + ld->name);

   // the codes, in the list's order
   struct Code
   {
      std::string device, folder, name;
      int partition = 0;
      std::shared_ptr<Tree> tree;
   };
   std::vector<Code> codes;
   {
      std::string text(conf.begin(), conf.end());
      std::istringstream lines(text);
      for (std::string line; std::getline(lines, line);)
      {
         while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
            line.pop_back();
         const size_t first = line.find_first_not_of(" \t");
         if (first == std::string::npos || line.compare(first, 6, "image=") != 0)
            continue;
         line = line.substr(first + 6);
         Code c;
         const size_t bar = line.find('|');
         c.device = line.substr(0, bar);
         if (bar != std::string::npos)
            c.name = line.substr(bar + 1, line.find('|', bar + 1) == std::string::npos ? std::string::npos : line.find('|', bar + 1) - bar - 1);
         const size_t colon = c.device.find(':');
         if (colon != std::string::npos)
         {
            c.folder = c.device.substr(colon + 1);
            c.device.resize(colon);
         }
         const std::string prefix = "/dev/mmcblk0p";
         if (c.device.compare(0, prefix.size(), prefix) == 0 && c.device.size() > prefix.size()
            && c.device.find_first_not_of("0123456789", prefix.size()) == std::string::npos)
            c.partition = std::atoi(c.device.c_str() + prefix.size());
         codes.push_back(c);
      }
   }
   if (codes.empty())
   {
      say("The card's list of codes (/usr/local/codeselect/images.conf) names none: the set is the first code, as before.");
      return out;
   }
   std::string names;
   for (size_t i = 0; i < codes.size(); i++)
      names += (i ? i + 1 == codes.size() ? " and " : ", " : "") + std::string("\"") + codes[i].name + "\"";
   say("The card holds " + std::to_string(codes.size()) + (codes.size() == 1 ? " code" : " codes") + " of this game and a program that chooses one: "
      + names + ". The set takes them all: VPMU runs that program first, then the code chosen.");

   // Each code's game folder: <its folder>/<the game's folder> on its partition
   auto where = [&](const Code& c) { return c.device + (c.folder.empty() ? "" : ":" + c.folder); };
   std::map<int64_t, std::vector<size_t>> by_start;   // the codes to read, by where their partition starts (bytes)
   for (size_t n = 1; n < codes.size(); n++)
   {
      Code& c = codes[n];
      const auto at = numbered.find(c.partition);
      const std::string what = "Code " + std::to_string(n) + ", \"" + c.name + "\"";
      if (!c.partition || at == numbered.end())
      {
         say(what + ", is left out: the card has no " + c.device + ".");
         continue;
      }
      if (at->second * 512 == game->part->start && c.folder.empty())
      {
         say(what + ", is the first code's game folder: it has no files of its own.");
         continue;
      }
      c.tree = std::make_shared<Tree>();
      c.tree->name = game->name;
      by_start[at->second * 512].push_back(n);
   }
   if (!by_start.empty())
   {
      m_root_listed = [this, &codes, &by_start](const std::shared_ptr<Partition>& p, DirList&) {
         const auto it = by_start.find(p->start);
         if (it == by_start.end())
            return;
         for (const size_t n : it->second)
         {
            const std::shared_ptr<Tree> tree = codes[n].tree;
            resolve(p, (codes[n].folder.empty() ? "" : codes[n].folder + "/") + tree->name, 0, [this, p, tree](uint32_t dir) {
               tree->part = p;
               add_tree(p, dir, "", tree);
            });
         }
      };
      for (const auto& s : by_start)
         add_linux(s.first / 512, nullptr);
      run_metadata_passes();
      m_root_listed = nullptr;
   }

   // What each code has of its own: a file the first code has the same of is left out; one an earlier code keeps
   // the same of is kept once, for both
   std::map<std::string, std::shared_ptr<FoundFile>> first;
   for (const auto& f : game->files)
      first[f->name] = f;
   std::map<std::string, std::vector<std::shared_ptr<FoundFile>>> others;   // each code's files by name
   for (size_t n = 1; n < codes.size(); n++)
   {
      const auto& tree = codes[n].tree;
      if (!tree)
         continue;
      if (!tree->part)
      {
         say("Code " + std::to_string(n) + ", \"" + codes[n].name + "\", is left out: no /" + game->name + " at " + where(codes[n]) + " on the card.");
         codes[n].tree = nullptr;
         continue;
      }
      std::stable_sort(tree->files.begin(), tree->files.end(), [](const auto& a, const auto& b) { return walk_less(a->name, b->name); });
      for (const auto& f : tree->files)
      {
         if (!f->mapped)
            throw BuildError("Could not map code " + std::to_string(n) + "'s " + f->name);
         others[f->name].push_back(f);
      }
   }
   // the digests: of each file another file of the same name and size may be the same as
   std::vector<std::shared_ptr<FoundFile>> to_digest;
   for (const auto& o : others)
   {
      std::vector<std::shared_ptr<FoundFile>> named = o.second;
      const auto f0 = first.find(o.first);
      if (f0 != first.end())
         named.push_back(f0->second);
      for (const auto& a : named)
         if (std::count_if(named.begin(), named.end(), [&a](const auto& b) { return b->size == a->size; }) > 1)
            to_digest.push_back(a);
   }
   std::map<const FoundFile*, std::string> digest;
   if (!to_digest.empty())
   {
      const std::vector<std::string> d = digest_files(to_digest);
      for (size_t i = 0; i < to_digest.size(); i++)
         digest[to_digest[i].get()] = d[i];
   }
   auto same = [&digest](const std::shared_ptr<FoundFile>& a, const std::shared_ptr<FoundFile>& b) {
      if (a->size != b->size)
         return false;
      const auto da = digest.find(a.get()), db = digest.find(b.get());
      return da != digest.end() && db != digest.end() && !da->second.empty() && da->second == db->second;
   };
   struct Kept
   {
      std::vector<size_t> codes;
      std::shared_ptr<FoundFile> f;
   };
   std::map<std::string, std::vector<Kept>> kept;
   std::vector<std::string> order;   // the names as the codes list them
   for (size_t n = 1; n < codes.size(); n++)
   {
      if (!codes[n].tree)
         continue;
      int own = 0, as_first = 0;
      int64_t own_bytes = 0;
      std::map<size_t, int> with;   // files kept once with an earlier code
      for (const auto& f : codes[n].tree->files)
      {
         const auto f0 = first.find(f->name);
         if (f0 != first.end() && same(f0->second, f))
         {
            as_first++;
            continue;
         }
         auto& here = kept[f->name];
         if (here.empty())
            order.push_back(f->name);
         bool shared = false;
         for (Kept& k : here)
            if (same(k.f, f))
            {
               with[k.codes.front()]++;
               k.codes.push_back(n);
               shared = true;
               break;
            }
         if (!shared)
         {
            here.push_back({ { n }, f });
            own++;
            own_bytes += f->size;
         }
      }
      int gone = 0;
      for (const auto& f : game->files)
         if (!find_named(codes[n].tree->files, f->name.c_str()))
            gone++;
      std::string line = "Code " + std::to_string(n) + ", \"" + codes[n].name + "\" (" + where(codes[n]) + "/" + game->name + ", "
         + std::to_string(codes[n].tree->files.size()) + " files): " + std::to_string(own) + " of its own (" + size_text(own_bytes) + "), "
         + std::to_string(as_first) + " the same as the first code's";
      for (const auto& w : with)
         line += ", " + std::to_string(w.second) + " the same as code " + std::to_string(w.first) + "'s";
      say(line + ".");
      if (gone)
         say("Code " + std::to_string(n) + " has no copy of " + std::to_string(gone) + " of the first code's files: VPMU gives it the first code's.");
   }

   // the set's files: the program's, its linker, then each code's
   for (const auto& f : menu->files)
   {
      const bool top = f->name.find('/') == std::string::npos;
      const bool takes = top ? f->name == "codeselect" || f->name == "images.conf" || ends_with(lower(f->name), ".ttf")
                             : f->name.compare(0, 6, "modes/") != 0;   // a code's own modes: not this program's
      if (!takes)
         continue;
      if (!f->mapped)
         throw BuildError("Could not map /usr/local/codeselect/" + f->name);
      f->name = "root/usr/local/codeselect/" + f->name;
      out.push_back(f);
   }
   out.push_back(ld);
   int64_t menu_bytes = 0;
   for (const auto& f : out)
      menu_bytes += f->size;
   say("The program that chooses the code: " + std::to_string(out.size()) + " files (" + size_text(menu_bytes) + ").");
   for (const std::string& name : order)
      for (Kept& k : kept[name])
      {
         std::string list;
         for (const size_t n : k.codes)
            list += (list.empty() ? "" : ",") + std::to_string(n);
         k.f->name = "code" + list + "/" + name;
         out.push_back(k.f);
      }
   return out;
}

// ---------- Chicago Gaming

struct CgcContext
{
   const CgcGame* game;                                       // the card, the program and the data folder: the first code's
   std::vector<std::string> roms;                             // every code's ROMs, each once
   std::map<std::string, std::shared_ptr<FoundFile>> found;   // by the path on the machine
   std::shared_ptr<Partition> root;
};

// Cactus Canyon: code 1.15's files, else 1.1.7's (its eMMC image lies elsewhere on the card)
std::string Builder::build_cactus_canyon(const fs::path& path, const fs::path& out_dir, bool again)
{
   try
   {
      return build_cgc(cactus_canyon_115, path, out_dir, again);
   }
   catch (const NoGame&)
   {
   }
   say("No Cactus Canyon 1.15: looking for 1.1.7's files.");
   m_partitions.clear();
   m_inputs.clear();
   try
   {
      return build_cgc(cactus_canyon_117, path, out_dir, true);
   }
   catch (const NoGame&)
   {
      throw NoGame("No Cactus Canyon found in the image. Choose Cactus Canyon's software for your machine (code 1.15 or 1.1.7), the card image "
                   "in it, or a dump of the machine's eMMC.");
   }
}

// A regular file of the machine's, under root/ at its path there
void Builder::cgc_take(const std::shared_ptr<CgcContext>& c, const std::shared_ptr<Partition>& p, uint32_t inode, const std::string& guest)
{
   read_inode(p, inode, [this, c, p, guest](Bytes& fi) {
      if ((U16(fi, 0) & 0xF000) != 0x8000 || c->found.count(guest))
         return;
      auto f = std::make_shared<FoundFile>();
      f->name = "root" + guest;
      f->size = size_of(fi);
      f->part_start = p->start;
      f->block_size = p->block_size;
      f->nest = p->nest;
      c->found[guest] = f;
      map_blocks(p, fi, [f](std::vector<uint32_t>& blocks) {
         f->blocks = std::move(blocks);
         f->mapped = true;
      });
   });
}

// The data folder's files, and its subfolders' when the game's are wanted too
void Builder::cgc_data(const std::shared_ptr<CgcContext>& c, const std::shared_ptr<Partition>& p, const std::string& dir, const Bytes& di)
{
   read_dir(p, di, [this, c, p, dir](DirList& listed) {
      const CgcGame& game = *c->game;
      for (const auto& e : listed.entries)
      {
         const std::string& key = e.first;
         if (key == "." || key == "..")
            continue;
         if (std::any_of(game.skip.begin(), game.skip.end(), [&key](const std::string& k) { return iequals(k, key); }))
            continue;
         if (std::any_of(game.skip_suffix.begin(), game.skip_suffix.end(), [&key](const std::string& k) { return ends_with_i(key, k); }))
            continue;
         const std::string guest = dir + "/" + key;
         const std::string suffix = game.data_suffix;
         if (!game.recursive)
         {
            if (!suffix.empty() && !ends_with(key, suffix))
               continue;
            resolve(p, guest, 0, [this, c, p, guest](uint32_t n) { cgc_take(c, p, n, guest); });
            continue;
         }
         resolve(p, guest, 0, [this, c, p, guest, key, suffix](uint32_t n) {
            read_inode(p, n, [this, c, p, guest, key, suffix, n](Bytes& ni) {
               if ((U16(ni, 0) & 0xF000) == 0x4000)
                  cgc_data(c, p, guest, ni);
               else if (suffix.empty() || ends_with(key, suffix))
                  cgc_take(c, p, n, guest);
            });
         });
      }
   });
}

// The set is the machine's files, each under root/ at its path there: the ROMs and the data (Pulp Fiction's sound
// banks, Cactus Canyon's data folder, the WPC remakes' game folder), links followed, from the root file system that
// holds the program. On the game's card that is in the eMMC image, a file of one of the card's partitions, read as a
// disk where it lies; a dump of the eMMC holds it directly
std::string Builder::build_cgc(const CgcGame& game, const fs::path& path, const fs::path& out_dir, bool again)
{
   const CgcGame* const one[1] = { &game };
   return build_cgc(std::span<const CgcGame* const>(one), path, out_dir, again);
}

// One machine's code versions in the same passes (Pulp Fiction's: the card, the program and the data folder are the
// first code's, and the same for all): every code's ROMs are looked for, and the set is the code whose ROMs the image
// holds, size for size
std::string Builder::build_cgc(std::span<const CgcGame* const> codes, const fs::path& path, const fs::path& out_dir, bool again)
{
   const CgcGame& game = *codes[0];
   m_image = image_of(path);
   m_inputs.push_back([this] { return m_image->open(); });
   if (!again)
      say(image_line("Image: ", path, *m_image));
   auto c = std::make_shared<CgcContext>();
   c->game = &game;
   for (const CgcGame* code : codes)
      for (const KnownFile& rom : code->roms)
         if (std::find(c->roms.begin(), c->roms.end(), rom.name) == c->roms.end())
            c->roms.push_back(rom.name);
   m_preload_nested = true;
   m_root_listed = [this, c](const std::shared_ptr<Partition>& p, DirList& entries) {
      const CgcGame& game = *c->game;
      // the machine's root file system: the one with the program
      resolve(p, game.program, 0, [this, c, p](uint32_t) {
         if (c->root)
            return;
         c->root = p;
         for (const std::string& guest : c->roms)
            resolve(p, guest, 0, [this, c, p, guest](uint32_t n) { cgc_take(c, p, n, guest); });
         std::vector<std::string> dirs { c->game->data_dir };
         dirs.insert(dirs.end(), c->game->more_data.begin(), c->game->more_data.end());
         for (const std::string& dir : dirs)
            resolve(p, dir, 0, [this, c, p, dir](uint32_t data_dir) {
               read_inode(p, data_dir, [this, c, p, dir](Bytes& di) {
                  if ((U16(di, 0) & 0xF000) != 0x4000)
                     return;
                  cgc_data(c, p, dir, di);
               });
            });
      });
      // the game's card: the eMMC image, a file in the root of one of its partitions, or at a path in the card's root
      // file system (Cactus Canyon 1.1.7's)
      if (p->nest)
         return;
      auto emmc = [this, c, p](uint32_t inode) {
         read_inode(p, inode, [this, c, p](Bytes& ei) {
            if ((U16(ei, 0) & 0xF000) != 0x8000)
               return;
            const int64_t size = size_of(ei);
            map_blocks(p, ei, [this, c, p, size](std::vector<uint32_t>& blocks) {
               auto nest = Nest::of(blocks, p->start, p->block_size, size);
               say("Card: the machine's eMMC image, " + file_name_of(c->game->emmc) + " (" + mb(size) + " MB, " + std::to_string(nest->runs.size())
                  + " pieces)");
               read(nest, 0, 512, [this, nest](Bytes& mbr) { read_mbr(mbr, nest); });
            });
         });
      };
      if (game.emmc[0] == '/')
      {
         resolve(p, game.emmc, 0, emmc);
         return;
      }
      for (const auto& e : entries.entries)
         if (e.first == game.emmc)
         {
            emmc(e.second);
            break;
         }
   };
   want(0, 512, [this](Bytes& mbr) { read_mbr(mbr, nullptr); });
   run_metadata_passes();
   const std::string name = game.name;
   // the codes, as a message names them: "code 1.02 or 1.04"; and the sets PinMAME has for them
   std::string codes_text = game.code;
   std::string version = std::string("PinMAME's ") + game.set + " is " + name + "'s " + game.code;
   for (size_t i = 1; i < codes.size(); i++)
   {
      const bool last = i == codes.size() - 1;
      const std::string more = codes[i]->code;
      codes_text += (last ? " or " : ", ") + (more.rfind("code ", 0) == 0 ? more.substr(5) : more);
      version += (last ? " and " : ", ") + std::string(codes[i]->set) + " its " + more;
   }
   version += ".";
   if (!c->root)
      throw NoGame("No " + name + " found in the image. Choose " + name + "'s software for your machine (" + codes_text
         + "), the card image in it, or a dump of the machine's eMMC.");

   // The set PinMAME knows: the code whose ROMs are all here at their sizes; when none is, the one whose program is
   // (else the newest) says what differs
   auto has_at_size = [&c](const KnownFile& rom) {
      const auto it = c->found.find(rom.name);
      return it != c->found.end() && it->second->size == rom.size;
   };
   const CgcGame* chosen = nullptr;
   for (const CgcGame* code : codes)
      if (std::all_of(code->roms.begin(), code->roms.end(), has_at_size))
      {
         chosen = code;
         break;
      }
   if (!chosen)
   {
      chosen = codes.back();
      for (const CgcGame* code : codes)
         if (std::any_of(code->roms.begin(), code->roms.end(),
                [code, &has_at_size](const KnownFile& rom) { return std::string(rom.name) == code->program && has_at_size(rom); }))
         {
            chosen = code;
            break;
         }
   }
   const CgcGame& code = *chosen;
   for (const KnownFile& rom : code.roms)
   {
      const auto it = c->found.find(rom.name);
      if (it == c->found.end())
         throw BuildError(std::string("The machine's root file system has no ") + rom.name + ". " + version);
      if (it->second->size != rom.size)
         throw BuildError(std::string(rom.name) + " is " + std::to_string(it->second->size) + " bytes here and " + std::to_string(rom.size) + " in the set. "
            + version);
   }
   std::vector<std::shared_ptr<FoundFile>> files;
   int banks = 0;
   for (const auto& [guest, f] : c->found)   // the paths in ordinal order
   {
      // another code's ROM, not in this code's set (a data file stays)
      const bool in_data = guest.rfind(std::string(game.data_dir) + "/", 0) == 0
         || std::any_of(game.more_data.begin(), game.more_data.end(), [&guest](const std::string& d) { return guest.rfind(d + "/", 0) == 0; });
      if (!in_data && std::find(c->roms.begin(), c->roms.end(), guest) != c->roms.end()
         && std::none_of(code.roms.begin(), code.roms.end(), [&guest](const KnownFile& rom) { return guest == rom.name; }))
         continue;
      if (!f->mapped)
         throw BuildError("Could not map " + guest);
      if (guest.rfind(std::string(game.data_dir) + "/", 0) == 0)
         banks++;
      files.push_back(f);
   }
   say(std::string("Root file system: ") + (c->root->nest ? "the eMMC image's" : "the image's") + "; " + std::to_string(code.roms.size()) + " ROMs and "
      + std::to_string(banks) + " " + game.data_what);
   if (banks == 0)
      say(std::string("No ") + game.data_what + " (" + game.data_dir + "/" + (*game.data_suffix ? std::string("*") + game.data_suffix : "")
         + "): the game will not have them.");
   say(std::string("Set: ") + code.set + " - " + code.title);

   const std::string target = write_zip(out_dir, code.set, files, [this, c, &code, &version](OutFile&) -> std::string {
      bool ok = true;
      for (const KnownFile& rom : code.roms)
      {
         const auto& landed = c->found[rom.name];
         if (landed->crc != rom.crc)
         {
            ok = false;
            say(std::string("CRC MISMATCH: ") + rom.name + " is " + hex8(landed->crc) + ", the set needs " + hex8(rom.crc));
         }
      }
      return ok ? "" : "The files do not match the set. " + version;
   });
   say("Done: " + target + " (" + mb_of(target) + " MB, " + std::to_string(files.size()) + " files, all ROM CRCs match)");
   stage("Done", 1);
   return target;
}

// ---------- a .code package

namespace
{

// A package that is a gzipped tar: as it is, or signed (Beetlejuice's, package.h)
std::unique_ptr<ForwardReader> open_gzip(const fs::path& path)
{
   if (openpgp_is_signed_file(path))
      return std::make_unique<ForwardReader>(open_inflate(open_openpgp_signed(path), true));
   return std::make_unique<ForwardReader>(open_inflate(std::make_unique<File>(path), true));
}

std::string tar_text(const uint8_t* d, size_t n)
{
   const uint8_t* e = static_cast<const uint8_t*>(std::memchr(d, 0, n));
   return std::string(reinterpret_cast<const char*>(d), e ? static_cast<size_t>(e - d) : n);
}

// A header's number: octal digits, or (the top bit of its first byte set) binary
int64_t tar_number(const uint8_t* h, int n)
{
   int64_t v = 0;
   if ((h[0] & 0x80) != 0)
   {
      for (int i = 1; i < n; i++)
         v = v << 8 | h[i];
      return v;
   }
   int at = 0;
   while (at < n && h[at] == ' ')
      at++;
   for (; at < n && h[at] >= '0' && h[at] <= '7'; at++)
      v = v * 8 + (h[at] - '0');
   return v;
}

// A whole number as .NET's TryParse reads one: spaces around it, a sign, digits
bool parse_number(const std::string& s, int64_t& v)
{
   const std::string t = trim(s);
   size_t i = 0;
   bool negative = false;
   if (i < t.size() && (t[i] == '+' || t[i] == '-'))
      negative = t[i++] == '-';
   if (i == t.size())
      return false;
   v = 0;
   for (; i < t.size(); i++)
   {
      if (t[i] < '0' || t[i] > '9' || v > (INT64_MAX - 9) / 10)
         return false;
      v = v * 10 + (t[i] - '0');
   }
   if (negative)
      v = -v;
   return true;
}

int hex_digit(uint8_t c)
{
   return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// The bytes an Intel HEX text loads, from its first data record's address on; none if it is not such a text
Bytes hex_image(const Bytes& text)
{
   Bytes image(1 << 20);
   int64_t length = 0, first = -1, upper = 0;
   uint8_t rec[300];
   for (size_t at = 0; at < text.size();)
   {
      const auto nl = std::find(text.begin() + static_cast<std::ptrdiff_t>(at), text.end(), uint8_t('\n'));
      const size_t end = static_cast<size_t>(nl - text.begin());
      size_t a = at, b = end;
      at = end + 1;
      while (a < b && text[a] <= ' ')
         a++;
      while (b > a && text[b - 1] <= ' ')
         b--;
      if (b - a < 11 || text[a] != ':')
         continue;
      int n = 0;
      for (size_t i = a + 1; i + 1 < b && n < static_cast<int>(sizeof(rec)); i += 2)
      {
         const int hi = hex_digit(text[i]), lo = hex_digit(text[i + 1]);
         if (hi < 0 || lo < 0)
            return {};
         rec[n++] = static_cast<uint8_t>(hi << 4 | lo);
      }
      const int count = rec[0], addr = rec[1] << 8 | rec[2], kind = rec[3];
      if (n < 5 + count)
         return {};
      if (kind == 0)
      {
         const int64_t where = upper + addr;
         if (first < 0)
            first = where;
         if (where < first)
            continue;
         const int64_t need = where - first + count;
         if (need > (64 << 20))
            return {};
         if (need > static_cast<int64_t>(image.size()))
            image.resize(static_cast<size_t>(std::max<int64_t>(need, static_cast<int64_t>(image.size()) * 2)));
         for (int64_t i = length; i < where - first; i++)
            image[static_cast<size_t>(i)] = 0xff;
         std::memcpy(&image[static_cast<size_t>(where - first)], rec + 4, static_cast<size_t>(count));
         if (need > length)
            length = need;
      }
      else if (kind == 4 && count >= 2)
         upper = static_cast<int64_t>(rec[4] << 8 | rec[5]) << 16;
      else if (kind == 2 && count >= 2)
         upper = static_cast<int64_t>(rec[4] << 8 | rec[5]) << 4;
      else if (kind == 1)
         break;
   }
   image.resize(static_cast<size_t>(length));
   return image;
}

} // namespace

// A tar's regular files, read front to back from what `open` gives (a gzipped file, or a tar in memory)
static std::vector<TarEntry> list_tar_of(const std::function<std::unique_ptr<ForwardReader>()>& open, const std::string& file,
   const std::function<void()>& check, const std::function<void(const std::string&)>& stage, const std::string& kind,
   const std::function<void(const TarEntry&, ForwardReader&)>& each = {})   // given each file as it goes by, at its start
{
   std::vector<TarEntry> list;
   stage("Reading " + file);
   try
   {
      auto r = open();
      uint8_t h[512];
      std::string next_name;
      bool has_next_name = false;
      int64_t next_size = -1;
      while (true)
      {
         check();
         try
         {
            r->read_exactly(h, 512);
         }
         catch (const EndOfStream&)
         {
            break;
         }
         if (std::all_of(h, h + 512, [](uint8_t x) { return x == 0; }))
            break;
         std::string name = tar_text(h, 100);
         if (h[257] == 'u' && h[258] == 's' && h[259] == 't' && h[260] == 'a' && h[261] == 'r' && h[262] == 0 && h[345] != 0)
            name = tar_text(h + 345, 155) + "/" + name;
         int64_t size = tar_number(h + 124, 12);
         const char type = static_cast<char>(h[156]);
         if (type == 'L' || type == 'x' || type == 'g')
         {
            // what the next member is called when its header has no room for it: a long name (GNU), or records
            // "length key=value" (pax), of which path and size count
            if (size > (1 << 20) || size < 0)
               throw InvalidData("");
            const Bytes d = r->read_at(r->position, static_cast<size_t>(size));
            r->skip_to((r->position + 511) / 512 * 512);
            if (type == 'L')
            {
               next_name = tar_text(d.data(), d.size());
               has_next_name = true;
            }
            else if (type == 'x')
               for (size_t at = 0; at < d.size();)
               {
                  const auto sp = std::find(d.begin() + static_cast<std::ptrdiff_t>(at), d.end(), uint8_t(' '));
                  if (sp == d.end())
                     break;
                  const size_t space = static_cast<size_t>(sp - d.begin());
                  int64_t length;
                  if (!parse_number(std::string(d.begin() + static_cast<std::ptrdiff_t>(at), sp), length) || length > INT32_MAX
                     || length <= static_cast<int64_t>(space - at + 1) || static_cast<int64_t>(at) + length > static_cast<int64_t>(d.size()))
                     break;
                  const std::string record(d.begin() + static_cast<std::ptrdiff_t>(space + 1), d.begin() + static_cast<std::ptrdiff_t>(at + length - 1));
                  if (record.rfind("path=", 0) == 0)
                  {
                     next_name = record.substr(5);
                     has_next_name = true;
                  }
                  else if (record.rfind("size=", 0) == 0)
                  {
                     int64_t v;
                     next_size = parse_number(record.substr(5), v) ? v : 0;
                  }
                  at += static_cast<size_t>(length);
               }
            continue;
         }
         if (has_next_name)
         {
            name = next_name;
            has_next_name = false;
         }
         if (next_size >= 0)
         {
            size = next_size;
            next_size = -1;
         }
         if (type >= '1' && type <= '6')
            continue;   // links, devices, directories: no data
         if (type == '0' || type == '\0' || type == '7')
            list.push_back({ name, size, r->position });
         const int64_t next = r->position + (size + 511) / 512 * 512;
         if (each && !list.empty() && list.back().at == r->position)
            each(list.back(), *r);
         r->skip_to(next);
      }
   }
   catch (const InvalidData&)
   {
      throw BuildError(file + " is not " + kind + ".");
   }
   catch (const EndOfStream&)
   {
      throw BuildError(file + " ends early. Is the file complete?");
   }
   return list;
}

static std::vector<TarEntry> list_tar(Builder& b, const fs::path& path, const std::function<void()>& check, const std::function<void(const std::string&)>& stage,
   const std::string& kind = "a game package (.code)")
{
   (void)b;
   return list_tar_of([&path] { return open_gzip(path); }, name_of(path), check, stage, kind);
}

// ---------- Pedretti's 2.0 kits

// The set is the machine's files, each under root/ at its path there: from the card's root file system (ext4, the
// image's Linux partition) the dynamic linker, the libraries the game loads and /opt/os.txt, their links followed, so
// that a library is stored under the name the game opens; from the packages, the full one first and an update over
// it, the program and its assets, the sounds and the emulation board's firmware (PedrettiKit::guest_of)
std::string Builder::build_kit(const PedrettiKit& kit, const std::vector<fs::path>& inputs, const fs::path& out_dir)
{
   const std::string name = kit.name;
   const bool one_package = kit.packages.size() == 1;
   std::string their_names;
   for (const std::string& published : kit.packages)
      their_names += (their_names.empty() ? "" : " and ") + published;

   // The card and the packages: those named, and for the rest the published names beside them
   fs::path card;
   std::vector<fs::path> packages;
   for (const auto& given : inputs)
   {
      if (pedretti_is_package(name_of(given)))
         packages.push_back(given);
      else if (card.empty())
         card = given;
      else
         throw BuildError(name + "'s set takes one SD card image and the game's " + (one_package ? "package" : "packages") + " (.code): "
            + name_of(card) + " and " + name_of(given) + " are both images.");
   }
   auto beside = [&inputs](const std::string& published) -> fs::path {
      for (const auto& near : inputs)
      {
         std::error_code ec;
         const fs::path there = find_ci(fs::absolute(near, ec).parent_path(), published);
         if (!there.empty())
            return there;
      }
      return {};
   };
   if (card.empty())
      card = beside(kit.card);
   if (card.empty())
      throw BuildError(name + "'s set also needs the kit's SD card image, " + kit.card + ": choose it too, or put it beside the package.");
   if (packages.size() < kit.packages.size())
      for (const std::string& published : kit.packages)
      {
         if (std::any_of(packages.begin(), packages.end(), [&published](const fs::path& x) { return iequals(name_of(x), published); }))
            continue;
         const fs::path there = beside(published);
         if (!there.empty())
            packages.push_back(there);
      }
   if (packages.empty())
      throw BuildError(name + "'s set also needs the game's "
         + (one_package ? "package, " + their_names + ": choose it too, or put it" : "packages, " + their_names + ": choose them too, or put them")
         + " beside the card image.");

   // The card: the files of its root file system, by their paths on the machine
   auto wanted = std::make_shared<std::map<std::string, std::shared_ptr<FoundFile>>>();
   m_image = std::make_shared<ImageSource>(card);
   m_inputs.push_back([this] { return m_image->open(); });
   say(image_line("Card: ", card, *m_image));
   m_root_listed = [this, wanted](const std::shared_ptr<Partition>& p, DirList& list) {
      if (std::none_of(list.entries.begin(), list.entries.end(), [](const auto& e) { return e.first == "opt"; }))
         return;
      for (const std::string& guest : pedretti_root_files)
         resolve(p, guest, 0, [this, p, wanted, guest](uint32_t inode) {
            read_inode(p, inode, [this, p, wanted, guest](Bytes& fi) {
               if ((U16(fi, 0) & 0xF000) != 0x8000 || wanted->count(guest))
                  return;
               auto found = std::make_shared<FoundFile>();
               found->name = "root" + guest;
               found->size = size_of(fi);
               found->part_start = p->start;
               found->block_size = p->block_size;
               (*wanted)[guest] = found;
               map_blocks(p, fi, [found](std::vector<uint32_t>& blocks) {
                  found->blocks = std::move(blocks);
                  found->mapped = true;
               });
            });
         });
   };
   want(0, 512, [this](Bytes& mbr) { read_mbr(mbr, nullptr); });
   run_metadata_passes();
   for (const std::string& path : pedretti_root_files)
   {
      const auto it = wanted->find(path);
      if (it == wanted->end() || !it->second->mapped)
         throw BuildError("The card image has no " + path + ". Is this the kit's SD card image, " + kit.card + "?");
   }
   say(std::to_string(pedretti_root_files.size()) + " files from the card's root file system");

   // The packages: the full one (it carries the sounds) first, the updates over it
   std::vector<std::pair<fs::path, std::vector<TarEntry>>> listed;
   for (const auto& package : packages)
      listed.emplace_back(package, list_tar(*this, package, [this] { check(); }, [this](const std::string& s) { stage(s, -1); }));
   auto full = [&kit](const std::vector<TarEntry>& v) {
      return std::any_of(v.begin(), v.end(), [&kit](const TarEntry& e) { return pedretti_sound_in(kit.sounds[0], e.name); });
   };
   std::stable_sort(listed.begin(), listed.end(), [&full](const auto& a, const auto& b) {
      const bool fa = full(a.second), fb = full(b.second);
      return fa != fb ? fa : name_of(a.first) < name_of(b.first);
   });
   for (const auto& [package, members] : listed)
   {
      const int input = static_cast<int>(m_inputs.size());
      int taken = 0;
      const fs::path from = package;
      m_inputs.push_back([from] { return open_gzip(from); });
      for (const TarEntry& member : members)
      {
         const std::string guest = kit.guest_of(member.name);
         if (guest.empty())
            continue;
         auto f = std::make_shared<FoundFile>();
         f->name = "root" + guest;
         f->size = member.size;
         f->source = member.at;
         f->input = input;
         (*wanted)[guest] = f;
         taken++;
      }
      say("Package: " + name_of(package) + (taken > 0 ? " (" + std::to_string(taken) + " files)" : " holds nothing of this game: left out"));
   }

   // The set PinMAME knows runs one code version's program with this card's dynamic linker
   const std::string version = std::string("PinMAME's ") + kit.set + " is " + kit.code + ".";
   for (const KnownFile& rom : kit.roms)
   {
      const auto it = wanted->find(rom.name);
      if (it == wanted->end())
         throw BuildError(std::string("The ") + (one_package ? "package holds" : "packages hold") + " no game program (" + rom.name + "). " + version);
      if (it->second->size != rom.size)
         throw BuildError(std::string(rom.name) + " is " + std::to_string(it->second->size) + " bytes here and " + std::to_string(rom.size) + " in the set. "
            + version);
   }
   std::vector<std::shared_ptr<FoundFile>> files;
   for (const auto& entry : *wanted)   // the paths in ordinal order
      files.push_back(entry.second);
   say(std::string("Set: ") + kit.set + " - " + kit.title);

   bool classic = false;
   const std::string target = write_zip(out_dir, kit.set, files, [this, wanted, &kit, &version, &classic](OutFile& output) -> std::string {
      bool ok = true;
      for (const KnownFile& rom : kit.roms)
      {
         const auto& landed = (*wanted)[rom.name];
         if (landed->crc != rom.crc)
         {
            ok = false;
            say(std::string("CRC MISMATCH: ") + rom.name + " is " + hex8(landed->crc) + ", the set needs " + hex8(rom.crc));
         }
      }
      // the 1990 game's ROM, which PinMAME takes out of the emulation board's firmware
      const auto it = wanted->find(std::string("/") + kit.firmware);
      if (kit.classic_size > 0 && it != wanted->end() && it->second->size < (64 << 20))
      {
         Bytes text(static_cast<size_t>(it->second->size));
         for (size_t done = 0; done < text.size();)
         {
            const size_t n = output.read_at(it->second->data_offset + static_cast<int64_t>(done), text.data() + done, text.size() - done);
            if (n == 0)
               throw EndOfStream("The package ends early");
            done += n;
         }
         const Bytes image = hex_image(text);
         classic = static_cast<int64_t>(image.size()) >= kit.classic_at + kit.classic_size
            && crc32_update(0, image.data() + kit.classic_at, kit.classic_size) == kit.classic_crc;
      }
      return ok ? "" : "The files do not match the set. " + version;
   });
   for (const std::string& sound : kit.sounds)
      if (std::none_of(wanted->begin(), wanted->end(), [&sound](const auto& entry) { return pedretti_sound_in("/mnt/" + sound.substr(7), entry.first); }))
         say(std::string("The ") + (one_package ? "package holds" : "packages hold") + " no " + sound + ": that game will have no sound.");
   say(classic ? kit.classic : kit.no_classic);
   say("Done: " + target + " (" + mb_of(target) + " MB, " + std::to_string(files.size()) + " files, the program and the dynamic linker match the set)");
   stage("Done", 1);
   return target;
}

// ---------- Spooky Pinball's Unity games

namespace
{

// A package's path as the set takes it: '/'-separated, no "./" before it, nothing outside the package's folder
std::string package_path(std::string name)
{
   for (char& c : name)
      if (c == '\\')
         c = '/';
   while (name.rfind("./", 0) == 0)
      name.erase(0, 2);
   if (name.empty() || name[0] == '/' || name.find(':') != std::string::npos)
      return {};
   for (size_t at = 0; at <= name.size();)
   {
      size_t end = name.find('/', at);
      if (end == std::string::npos)
         end = name.size();
      const std::string part = name.substr(at, end - at);
      if (part.empty() || part == "." || part == "..")
         return {};
      at = end + 1;
   }
   return name;
}

} // namespace

// The set (SpookyGame, sets.h): the game's package under game/code/, each file as the cabinet holds it in /game/code,
// and nothing else. The package is a gzipped tar (Texas Chainsaw Massacre's under the name .pkg), that tar signed
// (OpenPGP, package.h: Beetlejuice's), or that tar encrypted with a passphrase (OpenPGP: the PinHeck games' .pkg), which
// the user types. What plays it: on Windows Unity's player for Windows, installed once beside VPMU (install_unity),
// in no set; on Linux the game's own Linux player, in its package; a Mac: not yet. Which set: the
// one whose ROMs - the files that tell the game's version - the package holds at their sizes, the package's name
// deciding between sets of the same files; their CRCs are checked in the zip
std::string Builder::build_spooky(const std::vector<fs::path>& inputs, const fs::path& out_dir)
{
   fs::path package, installer;
   for (const auto& given : inputs)
   {
      const std::string n = name_of(given);
      if (spooky_is_package(n) || (spooky_is_pkg(n) && (openpgp_is_passphrase_file(given) || spooky_pkg_is_gzip(given))))
      {
         if (!package.empty())
            throw BuildError("Choose one game's package: " + name_of(package) + " and " + n + " are both packages.");
         package = given;
      }
      else if (unity_is_installer(n))
      {
         if (!installer.empty())
            throw BuildError("Choose one Unity installer: " + name_of(installer) + " and " + n + " are both.");
         installer = given;
      }
      else
         throw BuildError(n + " is not part of a Spooky Pinball game's set: choose the game's package (Spooky's update), and Unity's "
            "installer if you have it.");
   }
   if (package.empty())
      throw BuildError("Choose the game's package too (Spooky's update for the game, such as 2026.10.30.ed or v2026.09.30.14.scooby): the set is made of it.");
   std::error_code ec;
   if (!fs::exists(package, ec))
      throw BuildError(u8(package) + " is not there.");

   // The package: every file, by its path in the package. An encrypted one with the passphrase typed for this build
   const std::string file = name_of(package);
   std::function<std::unique_ptr<ForwardReader>()> open_package = [package] { return open_gzip(package); };
   if (spooky_is_pkg(file) && openpgp_is_passphrase_file(package))
   {
      // the game, by the package's name; a folder's build keeps a set that is there: no passphrase to ask for, when
      // Unity's player is there too
      std::string games;
      for (size_t i = 0; i < spooky_game_count; i++)
      {
         const SpookyGame& g = spooky_games[i];
         if (!g.package || !begins_with_i(file, g.package))
            continue;
         games = std::string(g.name) + "'s";
         const fs::path dir = keep_existing ? set_folder(out_dir, g.set) : fs::path();
#ifdef _WIN32
         const bool player = unity_dir.empty() || Installed(unity_dir / path_u8(g.unity), "vpmu-unity.txt").all_there();
#else
         const bool player = true;   // the set holds it
#endif
         if (keep_existing && fs::exists(dir / path_u8(std::string(g.set) + ".zip"), ec) && player)
            throw SetSkipped(std::string(g.set) + ".zip is in " + (dir == out_dir ? std::string("the output folder") : u8(dir)) + " already.");
      }
      if (games.empty())
         for (size_t i = 0; i < spooky_game_count; i++)
            if (spooky_games[i].package)
               games += std::string(games.empty() ? "" : " or ") + spooky_games[i].name + "'s";
      say("Package: " + file + " (" + mb_of(u8(package)) + " MB, encrypted)");
      open_package = open_with_passphrase(package, games);
   }
   else
      say("Package: " + file + " (" + mb_of(u8(package)) + " MB)");
   const std::vector<TarEntry> members = list_tar_of(open_package, file, [this] { check(); }, [this](const std::string& s) { stage(s, -1); },
      "a Spooky Pinball game's package (a gzipped tar)");
   std::map<std::string, const TarEntry*> code;
   for (const TarEntry& m : members)
   {
      const std::string path = package_path(m.name);
      if (path.empty())
         throw BuildError(file + " holds " + m.name + ", a file outside the package's folder: it is not a game package VPMU takes.");
      code[path] = &m;
   }
   if (code.empty())
      throw BuildError(file + " holds no files.");

   // Which game, which version
   const SpookyGame* game = nullptr;
   std::string known;
   for (size_t i = 0; i < spooky_game_count; i++)
   {
      const SpookyGame& g = spooky_games[i];
      if (!ends_with_i(file, g.extension))
         continue;
      known += std::string(known.empty() ? "" : ", ") + g.set + " (" + g.code + ")";
      const bool all = std::all_of(g.roms.begin(), g.roms.end(), [&code, &g](const KnownFile& rom) {
         const std::string name = std::string(rom.name).substr(std::strlen("game/code/") + std::strlen(g.folder));
         const auto it = code.find(name);
         return it != code.end() && it->second->size == rom.size;
      });
      if (all && (!game || begins_with_i(file, g.code)))
         game = &g;
   }
   if (!game)
   {
      const std::string why = "The package's files are not those of a version PinMAME has a set for (PinMAME's: " + known + ").";
      if (known_sets_only)
         throw SetSkipped(why);
      throw BuildError(why);
   }
   say(std::string(game->name) + " " + game->code + ": " + std::to_string(code.size()) + " files, made with Unity " + game->unity);
   if (*game->folder)   // from here on by its path in /game/code
   {
      std::map<std::string, const TarEntry*> placed;
      for (const auto& [path, member] : code)
         placed[game->folder + path] = member;
      code.swap(placed);
   }

   // The class library files of the game and of a second program of its own (Scooby-Doo's topper): Windows's of the same
   // names go with Unity's player, in its Managed/
   std::vector<std::string> managed;
   for (const auto& entry : code)
   {
      const std::string dir = "_Data/Managed/";
      const size_t at = entry.first.find(dir);
      if (at == std::string::npos || entry.first.find('/', at + dir.size()) != std::string::npos)
         continue;
      const std::string name = entry.first.substr(at + dir.size());
      if (std::find(managed.begin(), managed.end(), name) == managed.end())
         managed.push_back(name);
   }
   if (!code.count(std::string(game->player) + "/main_Data/globalgamemanagers") && !code.count(std::string(game->player) + "/main_Data/data.unity3d"))
      say("(The package has no " + std::string(game->player) + "/main_Data/globalgamemanagers: is it the whole game?)");

   // The player of the system the set is built on
#if defined(_WIN32)
   install_unity(game->name, game->unity, game->changeset, managed, installer, package);
#elif defined(__APPLE__)
   throw BuildError(std::string(game->name) + "'s set can not be made on a Mac yet: Unity's player for the Mac is still to come.");
#else
   if (!code.count(std::string(game->player) + "/main.x86_64"))
      throw BuildError("The package has no Linux player for the game (" + std::string(game->player) + "/main.x86_64): the set for Linux runs the game's own.");
   if (!installer.empty())
      say("(Unity's installer is not needed on Linux: the set runs the game's own Linux player.)");
#endif

   // The set's files: the package's
   std::map<std::string, std::shared_ptr<FoundFile>> files_by_name;
   const int package_input = static_cast<int>(m_inputs.size());
   m_inputs.push_back(open_package);
   for (const auto& [path, member] : code)
   {
      auto f = std::make_shared<FoundFile>();
      f->name = "game/code/" + path;
      f->size = member->size;
      f->source = member->at;
      f->input = package_input;
      files_by_name[f->name] = f;
   }
   std::vector<std::shared_ptr<FoundFile>> files;
   for (const auto& entry : files_by_name)   // the paths in ordinal order
      files.push_back(entry.second);
   say(std::string("Set: ") + game->set + " - " + game->title);

   const std::string target = write_zip(out_dir, game->set, files, [this, game, &files_by_name](OutFile&) -> std::string {
      bool ok = true;
      for (const KnownFile& rom : game->roms)
      {
         const auto& landed = files_by_name[rom.name];
         if (landed->crc != rom.crc)
         {
            ok = false;
            say(std::string("CRC MISMATCH: ") + rom.name + " is " + hex8(landed->crc) + ", the set needs " + hex8(rom.crc));
         }
      }
      return ok ? "" : std::string("The files do not match the set. PinMAME's ") + game->set + " is " + game->code + ".";
   });
   say("Done: " + target + " (" + mb_of(target) + " MB, " + std::to_string(files.size())
      + " files, the game's; the files that tell the version match the set)");
   stage("Done", 1);
   return target;
}

void Builder::EarlyKeys::wipe()
{
   for (std::string& key : typed)
      std::fill(key.begin(), key.end(), '\0');
   typed.clear();
}

// Whether what was typed has the shape of a locked pack's key
static bool is_pack_key(const std::string& typed)
{
   try
   {
      godot_pack_key(typed).fill(0);
      return true;
   }
   catch (const WrongKey&)
   {
      return false;
   }
}

// A gzipped tar encrypted with a passphrase (OpenPGP, package.h: the PinHeck games' .pkg, Barrels of Fun's updates): the
// passphrase asked for, again when it does not open the file, then what reads the tar with it, front to back. It is tried
// as it was typed, then without what a copy brings along around it. The passphrase is kept in what this returns, for the
// build's passes, and nowhere else
std::function<std::unique_ptr<ForwardReader>()> Builder::open_with_passphrase(const fs::path& package, const std::string& whose, EarlyKeys* early)
{
   const std::string file = name_of(package);
   if (const std::string why = openpgp_unreadable(package); !why.empty())
      throw BuildError(why);
   if (!ask_key)
      throw BuildError(file + " is encrypted with a passphrase VPMU does not have: build the set in VPMU's window, which asks for it, or "
         "with VPMU --build, which reads it.");
   KeyRequest ask;
   ask.more = early && early->locked;
   ask.title = ask.more ? "Step 1 of 2: the update's passphrase" : "The update's passphrase";
   ask.field = "Passphrase";
   ask.question = file + " is encrypted. Type or paste its passphrase: the one the cabinet's update program uses"
      + (ask.more ? std::string(". The game's key (64 hex digits) is asked for next. You obtain both yourself; VPMU keeps neither.")
                  : " for " + whose + " update. VPMU does not have it: you obtain it yourself. It is used for this build only and kept nowhere.");
   ask.format = openpgp_passphrase_format;
   std::function<std::unique_ptr<ForwardReader>()> opened;
   while (!opened)
   {
      std::string typed = ask_key(ask);
      check();
      while (!typed.empty() && (typed.back() == '\r' || typed.back() == '\n'))   // a line's end is not part of it
         typed.pop_back();
      if (typed.empty())
         throw BuildError(ask.wrong.empty() ? std::string("No passphrase was given: the set is not built.") : ask.wrong);
      std::string bare = bare_key(typed);
      for (const std::string* const passphrase : { &typed, &bare })
      {
         if (opened || passphrase->empty() || (passphrase == &bare && bare == typed))
            continue;
         try
         {
            open_openpgp(package, *passphrase);   // throws WrongKey when the passphrase does not open it
            opened = [package, passphrase = *passphrase] { return std::make_unique<ForwardReader>(open_inflate(open_openpgp(package, passphrase), true)); };
         }
         catch (const WrongKey& x)
         {
            ask.wrong = x.what();
         }
      }
      if (!opened)
      {
         if (early && is_pack_key(typed))
         {
            early->typed.push_back(typed);
            ask.wrong = early->locked ? "That looks like the game's key: VPMU uses it in the next step. This step needs the update's passphrase."
                                      : "That looks like a game's key. Here the update's passphrase is needed.";
         }
         say(ask.wrong);
      }
      std::fill(typed.begin(), typed.end(), '\0');
      std::fill(bare.begin(), bare.end(), '\0');
   }
   return opened;
}

// The key of a game's locked pack: asked for as the passphrase is, checked against the pack's own directory. One typed
// already, where the passphrase was asked for, is tried first: when it opens the pack, nothing is asked
GodotUnlocked Builder::unlock_pack(const Bytes& header, const Bytes& directory, const std::string& game, const EarlyKeys& early)
{
   KeyRequest ask;
   for (const std::string& typed : early.typed)
   {
      std::array<uint8_t, 32> key = godot_pack_key(typed);
      try
      {
         GodotUnlocked u = godot_unlock(header, directory, key);
         key.fill(0);
         say("The key given before the passphrase opens " + game + ".");
         return u;
      }
      catch (const WrongKey&)
      {
         ask.wrong = "The key given before the passphrase does not open the game. Check it and type it again.";
      }
      key.fill(0);
   }
   if (!ask.wrong.empty())
      say(ask.wrong);
   if (!ask_key)
      throw BuildError(game + " is locked with a key VPMU does not have: build the set in VPMU's window, which asks for it, or with VPMU --build, "
         "which reads it.");
   ask.title = "Step 2 of 2: the game's key";
   ask.question = "The passphrase is right. " + game + " also has a key of its own. Type or paste it: the one the cabinet opens the game with. "
      "You obtain it yourself; VPMU does not keep it.";
   ask.format = godot_pack_key_format;
   while (true)
   {
      std::string typed = ask_key(ask);
      check();
      if (typed.empty())
         throw BuildError(ask.wrong.empty() ? std::string("No key was given: the set is not built.") : ask.wrong);
      std::array<uint8_t, 32> key {};
      try
      {
         key = godot_pack_key(typed);
         std::fill(typed.begin(), typed.end(), '\0');
         GodotUnlocked u = godot_unlock(header, directory, key);
         key.fill(0);
         return u;
      }
      catch (const WrongKey& x)
      {
         ask.wrong = x.what();
         say(ask.wrong);
      }
      std::fill(typed.begin(), typed.end(), '\0');
      key.fill(0);
   }
}

// ---------- Barrels of Fun's games

// The set (FastGame, sets.h): the files the row names of the update - the gzipped tar in it, which the passphrase the
// user types opens - each under its path in the tar, stored, the zip's comment a pack trailer: Godot opens the set itself
// as the game's pack, which is at the end of the game's program. The update's other files are left out (the cabinet's
// updater). What runs it on Windows: Godot's release build of the game's version, installed
// once beside VPMU (install_godot), in no set. Which set: the one whose program the update holds at its size; the
// files' CRCs are checked in the zip, and the pack must be of the game's Godot version and open where it lies. A locked
// pack (GodotLock, sets.h) is the set's file by itself: its header and directory are read as the update is listed, the key
// asked for then, and the pack unlocked in the zip, where its CRC is taken
std::string Builder::build_fast(const std::vector<fs::path>& inputs, const fs::path& out_dir)
{
   fs::path update, templates;
   for (const auto& given : inputs)
   {
      const std::string n = name_of(given);
      if (fast_is_update(n))
      {
         if (!update.empty())
            throw BuildError("Choose one game's update: " + name_of(update) + " and " + n + " are both updates.");
         update = given;
      }
      else if (godot_is_templates(n))
      {
         if (!templates.empty())
            throw BuildError("Choose one of Godot's export templates: " + name_of(templates) + " and " + n + " are both.");
         templates = given;
      }
      else
         throw BuildError(n + " is not part of a Barrels of Fun game's set: choose the game's update, and Godot's export templates if you "
            "have them.");
   }
   if (update.empty())
      throw BuildError("Choose the game's update too: the set is made of it.");
   std::error_code ec;
   if (!fs::exists(update, ec))
      throw BuildError(u8(update) + " is not there.");
   const std::string file = name_of(update);
   if (!openpgp_is_passphrase_file(update))
      throw BuildError(file + " is not a Barrels of Fun game's update VPMU takes: it is not encrypted with a passphrase alone.");

   // the game, by the update's name: a folder's build keeps a set that is there - no passphrase to ask for - when
   // Godot's release build is there too
   std::string games;
   EarlyKeys early;
   for (const FastGame& g : fast_rows)
   {
      if (!begins_with_i(file, g.package))
         continue;
      games = std::string(g.name) + "'s";
      early.locked = g.lock.pack_at >= 0;
      const fs::path dir = keep_existing ? set_folder(out_dir, g.set) : fs::path();
      if (keep_existing && fs::exists(dir / path_u8(std::string(g.set) + ".zip"), ec) && (godot_dir.empty() || has_godot(g)))
         throw SetSkipped(std::string(g.set) + ".zip is in " + (dir == out_dir ? std::string("the output folder") : u8(dir)) + " already.");
   }
   const bool named = !games.empty();
   if (!named)
      for (const FastGame& g : fast_rows)
         games += std::string(games.empty() ? "" : " or ") + g.name + "'s";
   say("Update: " + file + " (" + mb_of(u8(update)) + " MB, encrypted)");
   const auto open_update = open_with_passphrase(update, games, named && !early.locked ? nullptr : &early);
   Bytes pack_header, pack_directory;   // a locked pack's
   const std::vector<TarEntry> members = list_tar_of(open_update, file, [this] { check(); }, [this](const std::string& s) { stage(s, -1); },
      "a Barrels of Fun game's update (a gzipped tar)", [this, &pack_header, &pack_directory](const TarEntry& m, ForwardReader& r) {
         for (const FastGame& g : fast_rows)
         {
            if (g.lock.pack_at < 0 || m.size != g.program.size || package_path(m.name) != g.program.name)
               continue;
            const int64_t pack = r.position + g.lock.pack_at, end = r.position + m.size;
            const auto read = [&r, end](int64_t at, size_t n) {
               if (at < r.position || at + static_cast<int64_t>(n) > end)
                  throw BuildError("The game's pack is damaged: its directory is nowhere in it.");
               return r.read_at(at, n);
            };
            pack_header = read(pack, godot_locked_header);
            pack_directory = read(pack + godot_locked_directory(pack_header), 44);
            const Bytes rest = read(r.position, godot_locked_size(pack_directory) - pack_directory.size());
            pack_directory.insert(pack_directory.end(), rest.begin(), rest.end());
            return;
         }
      });
   std::map<std::string, const TarEntry*> held;
   for (const TarEntry& m : members)
   {
      const std::string path = package_path(m.name);
      if (path.empty())
         throw BuildError(file + " holds " + m.name + ", a file outside the update's folder: it is not an update VPMU takes.");
      held[path] = &m;
   }
   if (held.empty())
      throw BuildError(file + " holds no files.");

   // Which game, which version: the one whose program the update holds at its size
   const FastGame* game = nullptr;
   std::string known;
   for (const FastGame& g : fast_rows)
   {
      known += std::string(known.empty() ? "" : ", ") + g.set + " (" + g.code + ")";
      const auto it = held.find(g.program.name);
      if (it != held.end() && it->second->size == g.program.size)
         game = &g;
   }
   if (!game)
   {
      const std::string why = "The update's files are not those of a version PinMAME has a set for (PinMAME's: " + known + ").";
      if (known_sets_only)
         throw SetSkipped(why);
      throw BuildError(why);
   }
   say(std::string(game->name) + " " + game->code + ": " + std::to_string(held.size()) + " files in the update, made with Godot " + game->godot);
   const bool locked = game->lock.pack_at >= 0;
   GodotUnlocked unlocked;
   if (locked)
      unlocked = unlock_pack(pack_header, pack_directory, game->name, early);
   early.wipe();

   // What it runs on, beside VPMU
   install_godot(*game, templates, update);

   // The set's files: those of the update the row names (a file it names that is not there: the zip's check says so)
   const KnownFile& set_file = locked ? game->lock.pack : game->program;
   std::set<std::string> taken { game->program.name };
   for (const KnownFile& rom : game->roms)
      taken.insert(rom.name);
   std::map<std::string, std::shared_ptr<FoundFile>> files_by_name;
   const int update_input = static_cast<int>(m_inputs.size());
   m_inputs.push_back(open_update);
   for (const auto& [path, member] : held)
   {
      if (!taken.count(path))
         continue;
      auto f = std::make_shared<FoundFile>();
      f->name = path;
      f->size = member->size;
      f->source = member->at;
      f->input = update_input;
      if (locked && path == game->program.name)   // the pack in it, which its last 12 bytes follow
      {
         f->name = set_file.name;
         f->size = set_file.size;
         f->source += game->lock.pack_at;
         if (game->lock.pack_at + set_file.size + 12 != member->size)
            throw BuildError("The game's pack is not where the set has it.");
      }
      files_by_name[f->name] = f;
   }
   std::vector<std::shared_ptr<FoundFile>> files;
   for (const auto& entry : files_by_name)   // the paths in ordinal order
      files.push_back(entry.second);
   const std::shared_ptr<FoundFile> program = files_by_name[set_file.name];
   say(std::string("Set: ") + game->set + " - " + game->title);

   int64_t pack_at = -1;
   const std::string target = write_zip(out_dir, game->set, files, [this, game, locked, &set_file, &unlocked, &files_by_name, &program, &pack_at](OutFile& out) -> std::string {
      const ReadAt read = [&out, &program](int64_t at, size_t n) {
         std::vector<uint8_t> b(n);
         if (out.read_at(program->data_offset + at, b.data(), n) != n)
            throw EndOfStream("The zip ends early");
         return b;
      };
      if (locked)   // unlocked where it lies, its CRC taken anew
      {
         out.write_at(program->data_offset, unlocked.header.data(), unlocked.header.size());
         out.write_at(program->data_offset + unlocked.directory_at, unlocked.directory.data(), unlocked.directory.size());
         program->crc = 0;
         for (int64_t done = 0; done < program->size;)
         {
            check();
            const Bytes part = read(done, static_cast<size_t>(std::min<int64_t>(1 << 20, program->size - done)));
            program->crc = crc32_update(program->crc, part.data(), part.size());
            done += static_cast<int64_t>(part.size());
            stage("Checking the unlocked game", static_cast<double>(done) / static_cast<double>(program->size));
         }
      }
      std::vector<KnownFile> needed(game->roms.begin(), game->roms.end());
      needed.push_back(set_file);
      bool ok = true;
      for (const KnownFile& rom : needed)
      {
         const auto it = files_by_name.find(rom.name);
         if (it == files_by_name.end())
         {
            ok = false;
            say(std::string("MISSING: ") + rom.name + ", which the set needs");
         }
         else if (it->second->crc != rom.crc)
         {
            ok = false;
            say(std::string("CRC MISMATCH: ") + rom.name + " is " + hex8(it->second->crc) + ", the set needs " + hex8(rom.crc));
         }
      }
      if (!ok)
         return std::string("The files do not match the set. PinMAME's ") + game->set + " is " + game->code + ".";
      // the game's pack: at its program's end, or the set's file itself
      const GodotPack pack = locked ? godot_pack_at(read, 0) : godot_pack_at_end(read, program->size);
      if (const std::string why = godot_pack_problem(pack, game->godot); !why.empty())
         return std::string("The update's program is not as the set needs it: ") + why + ".";
      pack_at = program->data_offset + pack.at;
      say("The game's pack: Godot " + pack.version + "'s, " + mb(program->size - pack.at) + " MB" + (locked ? ", unlocked" : " at the end of its program"));
      return "";
   }, [&pack_at](OutFile&, int64_t comment_at) { return godot_pack_trailer(pack_at, comment_at); });
   say("Done: " + target + " (" + mb_of(target) + " MB, " + std::to_string(files.size()) + (files.size() == 1 ? " file" : " files")
      + " of the update's, which match the set; Godot opens it as the game's pack)");
   stage("Done", 1);
   return target;
}

// ---------- MPF's games (Haggis Pinball's, HEXA Pinball's)

namespace
{

const std::string mpf_logs = "logs/";   // MPF's log folder in the game's folder: in the set, empty

// The game's partition in an MPF game's update, for the rows' partitions: in an ISO image, the first of its Clonezilla
// images' partitions of a row's name; else the update is that partition's own file, by its name
struct MpfPart
{
   std::string partition, file;
   int64_t at = 0, size = -1;   // -1: none
   bool split = false;
};

MpfPart mpf_part_of(const fs::path& p, std::span<const MpfGame> rows)
{
   MpfPart part;
   const std::string name = name_of(p);
   if (ends_with_i(name, ".iso"))
   {
      for (const ClonezillaImage& image : clonezilla_images(p))
         for (const ClonezillaPart& cp : image.parts)
            for (const MpfGame& g : rows)
               if (!g.script && iequals(cp.name, g.partition) && !cp.file.empty())
               {
                  part.partition = cp.name;
                  part.file = cp.file;
                  part.at = cp.at;
                  part.size = cp.split ? -1 : cp.size;
                  part.split = cp.split;
                  return part;
               }
      return part;
   }
   for (const MpfGame& g : rows)
      if (!g.script && begins_with_i(name, std::string(g.partition) + ".") && ends_with_i(name, "-ptcl-img.gz.aa"))
      {
         std::error_code ec;
         const auto n = fs::file_size(p, ec);
         if (ec)
            break;
         part.partition = g.partition;
         part.file = name;
         part.size = static_cast<int64_t>(n);
         break;
      }
   return part;
}

// A name Windows takes for a file or folder: none of its reserved names or characters, no dot or space at its end
bool windows_takes(const std::string& part)
{
   if (part.empty() || part.back() == '.' || part.back() == ' ')
      return false;
   for (const char c : part)
      if (static_cast<unsigned char>(c) < 0x20 || std::strchr("<>:\"\\|?*", c) != nullptr)
         return false;
   const std::string base = lower(part.substr(0, part.find('.')));
   static const char* const reserved[] = { "con", "prn", "aux", "nul" };
   for (const char* r : reserved)
      if (base == r)
         return false;
   return !(base.size() == 4 && (base.compare(0, 3, "com") == 0 || base.compare(0, 3, "lpt") == 0) && base[3] >= '1' && base[3] <= '9');
}

// ... for each part of a '/' separated path (a folder's ends in '/')
bool windows_takes_path(const std::string& path)
{
   size_t from = 0;
   while (from < path.size())
   {
      const size_t slash = path.find('/', from);
      const size_t to = slash == std::string::npos ? path.size() : slash;
      if (!windows_takes(path.substr(from, to - from)))
         return false;
      from = to + 1;
   }
   return true;
}

} // namespace

// The update is a zip of a game's folder (MpfGame::script): a row's script and its first ROM are in it, whatever their
// version. The first such row, else nullptr
static const MpfGame* mpf_zip_kind(const std::map<std::string, const ZipMember*>& by_name, std::span<const MpfGame> rows)
{
   for (const MpfGame& g : rows)
      if (g.script && !g.roms.empty() && by_name.count(g.script) && by_name.count(g.roms[0].name))
         return &g;
   return nullptr;
}

// ... and the game it is of, by the file only that game's updates have (MpfGame::own_file); nullptr for one not known
static const MpfGame* mpf_zip_game(const std::map<std::string, const ZipMember*>& by_name, std::span<const MpfGame> rows)
{
   for (const MpfGame& g : rows)
      if (g.script && g.own_file && by_name.count(g.script) && by_name.count(g.own_file))
         return &g;
   return nullptr;
}

static std::map<std::string, const ZipMember*> by_package_path(const std::vector<ZipMember>& members)
{
   std::map<std::string, const ZipMember*> by_name;
   for (const ZipMember& m : members)
      by_name.emplace(package_path(m.name), &m);
   return by_name;
}

bool mpf_is_update(const fs::path& p, std::span<const MpfGame> rows)
{
   try
   {
      if (ends_with_i(name_of(p), ".zip"))
      {
         std::error_code ec;
         const auto length = fs::file_size(p, ec);
         if (ec || length < 22)
            return false;
         std::unique_ptr<Stream> zip = open_file_stream(p);
         const std::vector<ZipMember> members = list_zip(*zip, static_cast<int64_t>(length), name_of(p));
         return mpf_zip_kind(by_package_path(members), rows) != nullptr;
      }
      const MpfPart part = mpf_part_of(p, rows);
      return part.size >= 0 || part.split;
   }
   catch (const std::exception&)
   {
      return false;
   }
}

namespace
{

// An earlier builder's set of an MPF game: a folder of the set's name beside the zip, which VPMU would use in place
// of the zip (a folder of the user's own is). Removed once the zip is made, when it holds the set's files at their
// sizes and nothing else (its log folder aside); else kept, and the log says so
void remove_earlier_folder(const fs::path& folder, const std::vector<std::shared_ptr<FoundFile>>& files,
   const std::function<void(const std::string&)>& say)
{
   std::error_code ec;
   if (!fs::is_directory(folder, ec))
      return;
   std::map<std::string, int64_t> sizes;
   for (const auto& f : files)
      sizes[f->name] = f->size;
   bool ours = true;
   for (fs::recursive_directory_iterator it(folder, ec), end; ours && !ec && it != end; it.increment(ec))
   {
      std::string rel = u8(it->path().lexically_relative(folder));
      std::replace(rel.begin(), rel.end(), '\\', '/');
      if (it->is_directory(ec) || begins_with_i(rel, mpf_logs))
         continue;
      const auto s = sizes.find(rel);
      ours = s != sizes.end() && static_cast<int64_t>(it->file_size(ec)) == s->second;
   }
   if (!ours || ec)
   {
      say("Kept: " + u8(folder) + ", a folder of the set's name with other files in it: VPMU uses it in place of the zip while it is there.");
      return;
   }
   fs::remove_all(folder, ec);
   say(ec ? "The earlier builder's folder " + u8(folder) + " could not be removed (" + ec.message() + "): VPMU uses it in place of the zip while it is there."
          : "Removed: " + u8(folder) + ", the set as an earlier builder made it (a folder); the zip is the set now.");
}

} // namespace

// The set (MpfGame, sets.h): the game's folder on the game partition of the machine's disk, as its update has it - a
// Clonezilla Live ISO image, or the partition's own file of it - read in forward passes through the partition's
// partclone image as Clonezilla packed it (nothing unpacked to disk), and written as <set>.zip, stored: its folders'
// entries, then its files, by name. Which set: the one whose ROMs the folder holds at their sizes; then the whole
// folder must be the set's (its listing)
std::string Builder::build_mpf(const std::vector<fs::path>& inputs, const fs::path& out_dir)
{
   // the update, and files of what runs it (MpfKit) the user has
   fs::path update;
   std::vector<fs::path> given;
   for (const fs::path& in : inputs)
   {
      if (update.empty() && mpf_is_update(in, mpf_rows))
      {
         update = in;
         continue;
      }
      const std::string name = name_of(in);
      if (std::none_of(mpf_kit_rows.begin(), mpf_kit_rows.end(), [&name](const MpfKit& k) {
             return std::any_of(k.parts, k.parts + k.part_count, [&name](const KitPart& p) { return iequals(name, p.file); });
          }))
         throw BuildError(name + " is not part of an MPF game's set: choose its update, and the files of what runs it (Python, MPF and their "
            "packages) if you have them.");
      given.push_back(in);
   }
   const std::string file = name_of(update);
   std::error_code ec;
   if (!fs::exists(update, ec))
      throw BuildError(u8(update) + " is not there.");
   if (ends_with_i(file, ".zip"))
      return build_mpf_zip(update, given, out_dir);
   const MpfPart part = mpf_part_of(update, mpf_rows);
   if (part.split)
      throw BuildError(file + " holds the game's partition (" + part.partition + ") in more pieces than one, which this builder does not read.");
   if (part.size < 0)
      throw BuildError(file + " is not an MPF game's update VPMU takes: it holds no Clonezilla image of a game's disk.");
   std::vector<const MpfGame*> rows;
   for (const MpfGame& g : mpf_rows)
      if (!g.script && iequals(g.partition, part.partition))
         rows.push_back(&g);
   // a folder's build keeps a set that is there, with what runs it, before anything is read
   if (keep_existing && rows.size() == 1 && (mpf_dir.empty() || has_mpf(*rows[0])))
   {
      const fs::path dir = set_folder(out_dir, rows[0]->set);
      if (fs::is_regular_file(dir / path_u8(std::string(rows[0]->set) + ".zip"), ec))
         throw SetSkipped(std::string(rows[0]->set) + ".zip is in " + (dir == out_dir ? std::string("the output folder") : u8(dir)) + " already.");
   }
   auto image = std::make_shared<ImageSource>(update, part.at, part.size, part.partition);
   const PartcloneHead& head = image->partclone;
   if (head.fs != "EXTFS")
      throw BuildError("The game's partition in " + file + " (" + part.partition + ") is not an ext4 file system: partclone saved it as "
         + head.fs + ".");
   say("Update: " + file + " (" + mb_of(u8(update)) + " MB" + (ends_with_i(file, ".iso") ? ", a Clonezilla Live ISO image)" : ")"));
   say("The game's partition: " + part.partition + ", ext4, " + mb(head.used * head.block_size) + " MB of its " + mb(image->length)
      + " MB kept, packed in " + mb(part.size) + " MB");
   m_image = image;
   m_inputs.push_back([image] { return image->open(); });

   // the game's folder in the partition's root, and all under it
   const std::string folder = rows.empty() ? std::string("code") : rows[0]->folder;
   auto tree = std::make_shared<Tree>();
   auto found = std::make_shared<bool>(false);
   m_root_listed = [this, tree, found, folder](const std::shared_ptr<Partition>& p, DirList& list) {
      for (const auto& e : list.entries)
         if (e.first == folder && !*found)
         {
            *found = true;
            tree->part = p;
            add_tree(p, e.second, "", tree);
         }
   };
   add_linux(0, nullptr);
   run_metadata_passes();
   m_root_listed = nullptr;
   if (m_partitions.empty())
      throw BuildError("The game's partition in " + file + " is not an ext4 file system this builder reads.");
   if (!*found)
      throw BuildError("The game's partition in " + file + " holds no " + folder + " folder: it is not an MPF game's disk VPMU takes.");

   // The set: the folder's files but its log folder's; its folders, the log folder empty, but an empty one whose name
   // Windows does not take
   std::vector<std::shared_ptr<FoundFile>> files;
   std::vector<std::string> folders;
   int logs = 0, odd = 0;
   for (const auto& f : tree->files)
   {
      if (begins_with_i(f->name, mpf_logs))
      {
         logs++;
         continue;
      }
      if (!f->mapped)
         throw BuildError("The game's partition is damaged: the blocks of " + folder + "/" + f->name + " can not be read.");
      if (!windows_takes_path(f->name))
         throw BuildError(folder + "/" + f->name + " has a name Windows does not take: the set can not be made of it.");
      files.push_back(f);
   }
   int odd_below = 0;
   for (const std::string& d : tree->folders)
   {
      if (d.size() > mpf_logs.size() && begins_with_i(d, mpf_logs))
         continue;
      if (windows_takes_path(d))
      {
         folders.push_back(d);
         continue;
      }
      // left out with all under it, which may be folders only
      const size_t up = d.rfind('/', d.size() - 2);
      if (up != std::string::npos && !windows_takes_path(d.substr(0, up + 1)))
      {
         odd_below++;
         continue;   // under one left out
      }
      const auto under = std::count_if(tree->files.begin(), tree->files.end(), [&d](const auto& f) { return f->name.compare(0, d.size(), d) == 0; });
      if (under > 0)
         throw BuildError(folder + "/" + d + " has a name Windows does not take, and " + std::to_string(under) + (under == 1 ? " file" : " files")
            + " in it: the set can not be made of it.");
      odd++;
   }
   if (std::find(folders.begin(), folders.end(), mpf_logs) == folders.end())
      folders.push_back(mpf_logs);
   std::sort(folders.begin(), folders.end());
   std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a->name < b->name; });
   if (files.empty())
      throw BuildError("The game's folder in " + file + " holds no files.");

   // Which game, which version: the one whose ROMs the folder holds at their sizes
   std::map<std::string, std::shared_ptr<FoundFile>> by_name;
   int64_t bytes = 0;
   for (const auto& f : files)
   {
      by_name[f->name] = f;
      bytes += f->size;
   }
   const MpfGame* game = nullptr;
   std::string known;
   for (const MpfGame* g : rows)
   {
      known += std::string(known.empty() ? "" : ", ") + g->set + " (" + g->code + ")";
      bool all = !g->roms.empty();
      for (const KnownFile& rom : g->roms)
      {
         const auto it = by_name.find(rom.name);
         all = all && it != by_name.end() && it->second->size == rom.size;
      }
      if (all && !game)
         game = g;
   }
   if (!game)
   {
      const std::string why = "The game's folder is not that of a version PinMAME has a set for (PinMAME's: " + known + ").";
      if (known_sets_only)
         throw SetSkipped(why);
      throw BuildError(why);
   }
   say(std::string(game->name) + " " + game->code + ": " + std::to_string(files.size()) + " files in its folder (" + mb(bytes) + " MB), for MPF "
      + game->mpf + (logs > 0 ? "; its log folder's " + std::to_string(logs) + " files left out" : std::string()));
   if (!tree->links.empty())
      say("Left out: " + std::to_string(tree->links.size()) + (tree->links.size() == 1 ? " symbolic link." : " symbolic links."));
   if (odd > 0)
      say("Left out: " + std::to_string(odd) + (odd == 1 ? " folder whose name" : " folders whose names") + " Windows does not take, which "
         + (odd == 1 ? "holds" : "hold") + " no files" + (odd_below > 0 ? " (" + std::to_string(odd_below) + (odd_below == 1 ? " folder in " : " folders in ") + (odd == 1 ? "it" : "them") + ")" : std::string()) + ".");
   say(std::string("Set: ") + game->set + " - " + game->title);

   // What it runs on, beside VPMU
   install_mpf(*game, given, update);

   return write_mpf(*game, files, folders, out_dir);
}

// The set's zip: an entry for each folder (no bytes) and each file, by name; checked by the driver's ROMs, then whole, by
// its listing (MpfGame)
std::string Builder::write_mpf(const MpfGame& row, std::vector<std::shared_ptr<FoundFile>>& files, std::vector<std::string>& folders,
   const fs::path& out_dir)
{
   const MpfGame* const game = &row;
   std::map<std::string, std::shared_ptr<FoundFile>> by_name;
   int64_t bytes = 0;
   for (const auto& f : files)
   {
      by_name[f->name] = f;
      bytes += f->size;
   }
   std::vector<std::shared_ptr<FoundFile>> entries;
   for (const std::string& d : folders)
   {
      auto e = std::make_shared<FoundFile>();
      e->name = d;
      e->source = 0;
      entries.push_back(e);
   }
   entries.insert(entries.end(), files.begin(), files.end());
   std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a->name < b->name; });
   const std::string target = write_zip(out_dir, game->set, entries, [this, game, &files, &folders, &by_name, bytes](OutFile&) -> std::string {
      bool ok = true;
      for (const KnownFile& rom : game->roms)
      {
         const auto it = by_name.find(rom.name);
         if (it == by_name.end())
         {
            ok = false;
            say(std::string("MISSING: ") + rom.name + ", which the set needs");
         }
         else if (it->second->crc != rom.crc)
         {
            ok = false;
            say(std::string("CRC MISMATCH: ") + rom.name + " is " + hex8(it->second->crc) + ", the set needs " + hex8(rom.crc));
         }
      }
      if (!ok)
         return std::string("The files do not match the set. PinMAME's ") + game->set + " is " + game->code + ".";
      // the whole folder, by its listing
      std::vector<std::string> lines;
      for (const std::string& d : folders)
         lines.push_back(d + "\n");
      for (const auto& f : files)
         lines.push_back(f->name + " " + std::to_string(f->size) + " " + hex8(f->crc) + "\n");
      std::sort(lines.begin(), lines.end());
      std::string listing;
      for (const std::string& l : lines)
         listing += l;
      const std::string sha = sha256_hex(listing);
      if (static_cast<int64_t>(files.size()) != game->files || bytes != game->bytes || sha != game->listing)
      {
         say("The folder: " + std::to_string(files.size()) + " files, " + std::to_string(bytes) + " bytes, its listing's SHA-256 " + sha
            + "; the set's: " + std::to_string(game->files) + " files, " + std::to_string(game->bytes) + " bytes, " + game->listing);
         return std::string("The game's folder is not the set's whole. PinMAME's ") + game->set + " is " + game->code + " as its maker's update has it.";
      }
      return "";
   });
   remove_earlier_folder(fs::path(path_u8(target)).parent_path() / path_u8(game->set), files, [this](const std::string& s) { say(s); });
   say("Done: " + target + " (" + mb(bytes) + " MB, " + std::to_string(files.size()) + " files and " + std::to_string(folders.size())
      + " folders, which match the set; VPMU runs the game from it)");
   stage("Done", 1);
   return target;
}

// Where a file of such a zip goes in the set ("": it is left out): MpfGame::script
static std::string mpf_zip_path(const MpfGame& game, const std::string& path)
{
   if (path == game.script || path.rfind("tools/", 0) == 0)
      return {};
   const std::string cache = "__pycache__/";
   const size_t slash = path.rfind('/');
   const bool cached = slash != std::string::npos && slash + 1 >= cache.size() && path.compare(slash + 1 - cache.size(), cache.size(), cache) == 0;
   if (path.rfind("usr/", 0) == 0)   // the maker's changes to MPF: as they are, Python's caches of them left out
      return cached || path.find("/dist-packages/") == std::string::npos ? std::string() : path;
   if (!cached)
      return path;
   const size_t tag = path.rfind(".cpython-");
   if (tag == std::string::npos || tag < slash || !ends_with_i(path, ".pyc"))
      return {};
   return path.substr(0, slash + 1 - cache.size()) + path.substr(slash + 1, tag - slash - 1) + ".pyc";
}

// The set of an MPF game whose update is a zip of its folder (MpfGame::script): the zip's files, read front to back and
// stored. Which set: the one whose ROMs the zip lists, sizes and CRCs; then the whole must be the set's (its listing)
std::string Builder::build_mpf_zip(const fs::path& update, const std::vector<fs::path>& given, const fs::path& out_dir)
{
   const std::string file = name_of(update);
   std::error_code ec;
   const auto length = static_cast<int64_t>(fs::file_size(update, ec));
   if (ec)
      throw BuildError(u8(update) + " can not be read.");
   say("Update: " + file + " (" + mb_of(u8(update)) + " MB)");
   stage("Reading the update's directory", -1);
   const std::function<std::unique_ptr<Stream>()> open = [update] { return open_file_stream(update); };
   std::vector<ZipMember> members;
   {
      std::unique_ptr<Stream> zip = open();
      members = list_zip(*zip, length, file);
   }
   const MpfGame* game = nullptr;
   const MpfGame* its = nullptr;   // the game of an update of another version
   std::string known;
   {
      const std::map<std::string, const ZipMember*> by_name = by_package_path(members);
      its = mpf_zip_game(by_name, mpf_rows);
      for (const MpfGame& g : mpf_rows)
      {
         if (!g.script)
            continue;
         known += std::string(known.empty() ? "" : ", ") + g.name + " " + g.code;
         if (!game && !g.roms.empty() && by_name.count(g.script) && std::all_of(g.roms.begin(), g.roms.end(), [&by_name](const KnownFile& rom) {
                const auto it = by_name.find(rom.name);
                return it != by_name.end() && it->second->size == rom.size && it->second->crc == rom.crc;
             }))
            game = &g;
      }
   }
   if (!game)
   {
      const std::string why = its ? file + " is not the update of " + its->name + " VPMU takes: VPMU has a set of version " + its->code
            + " only, and this is another version, or a changed one. The set can be made of the maker's own " + its->code + " update."
         : file + " is an update of a game VPMU has no set for. Of this kind it takes " + known + ".";
      if (known_sets_only)
         throw SetSkipped(why);
      throw BuildError(why);
   }
   // a folder's build keeps a set that is there, with what runs it
   if (keep_existing && (mpf_dir.empty() || has_mpf(*game)))
   {
      const fs::path dir = set_folder(out_dir, game->set);
      if (fs::is_regular_file(dir / path_u8(std::string(game->set) + ".zip"), ec))
         throw SetSkipped(std::string(game->set) + ".zip is in " + (dir == out_dir ? std::string("the output folder") : u8(dir)) + " already.");
   }

   // The set's files, read in the zip's order as one input; its folders: every one a file is in
   std::sort(members.begin(), members.end(), [](const ZipMember& a, const ZipMember& b) { return a.header_at < b.header_at; });
   const int input = static_cast<int>(m_inputs.size());
   std::vector<ZipMember> order;
   std::vector<std::shared_ptr<FoundFile>> files;
   std::set<std::string> names, under;   // names in lower case: the set's files are found by name on Windows
   int64_t at = 0;
   for (const ZipMember& m : members)
   {
      const std::string path = package_path(m.name);
      if (path.empty())
         throw BuildError(file + " holds " + m.name + ", a file outside the game's folder: it is not an update VPMU takes.");
      const std::string to = mpf_zip_path(*game, path);
      if (to.empty())
         continue;
      if (!windows_takes_path(to))
         throw BuildError(file + " holds " + path + ", a name Windows does not take: the set can not be made of it.");
      if (!names.insert(lower(to)).second)
         throw BuildError(file + " holds " + to + " twice: the set can not be made of it.");
      for (size_t slash = to.find('/'); slash != std::string::npos; slash = to.find('/', slash + 1))
         under.insert(to.substr(0, slash + 1));
      auto f = std::make_shared<FoundFile>();
      f->name = to;
      f->size = m.size;
      f->source = at;
      f->input = input;
      files.push_back(f);
      at += m.size;
      order.push_back(m);
   }
   m_inputs.push_back([this, open, order, file] {
      return std::make_unique<ForwardReader>(open_zip_members(open, order, file, [this] { check(); }));
   });
   std::vector<std::string> folders(under.begin(), under.end());
   std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a->name < b->name; });
   say(std::string(game->name) + " " + game->code + ": " + std::to_string(files.size()) + " files (" + mb(at) + " MB), for MPF " + game->mpf + "; "
      + std::to_string(members.size() - files.size()) + " of the update's own left out");
   say(std::string("Set: ") + game->set + " - " + game->title);

   // What it runs on, beside VPMU
   install_mpf(*game, given, update);
   return write_mpf(*game, files, folders, out_dir);
}

// ---------- Spooky Pinball's games on Godot

// The set (spooky_godot_games, sets.h): the update's program and the files the row names, under game/ at their paths
// in the update, stored, as Spooky ships them; then vpmu/pack-directory, a copy of the program's pack directory whose
// files' base is moved by where the program lies in the zip (Godot 4.1 counts a pack's files from the start of the file
// that holds it); the zip's comment a pack trailer pointing at that copy, so that Godot opens the set itself as the
// game's pack, each file read where it lies in the program. (A pack that counts from its own start, Godot 4.2's on, is
// pointed at where it lies, as Barrels of Fun's are: no copy.) The update is a plain tar. What runs it on Windows:
// Godot's release build of the game's version, installed once beside VPMU (install_godot). Which set: the one whose
// program the update holds at its size; the files' CRCs are checked in the zip
std::string Builder::build_spooky_godot(const std::vector<fs::path>& inputs, const fs::path& out_dir)
{
   fs::path update, templates;
   for (const auto& given : inputs)
   {
      const std::string n = name_of(given);
      if (spooky_is_godot_update(n))
      {
         if (!update.empty())
            throw BuildError("Choose one game's update: " + name_of(update) + " and " + n + " are both updates.");
         update = given;
      }
      else if (godot_is_templates(n))
      {
         if (!templates.empty())
            throw BuildError("Choose one of Godot's export templates: " + name_of(templates) + " and " + n + " are both.");
         templates = given;
      }
      else
         throw BuildError(n + " is not part of a Spooky Pinball game's set: choose the game's update (such as 2026.10.16.looney), and "
            "Godot's export templates if you have them.");
   }
   if (update.empty())
      throw BuildError("Choose the game's update too: the set is made of it.");
   std::error_code ec;
   if (!fs::exists(update, ec))
      throw BuildError(u8(update) + " is not there.");
   const std::string file = name_of(update);
   if (spooky_godot_rows.empty())
      throw BuildError(file + " is a Spooky Pinball game's update on Godot, for which PinMAME has no set yet.");

   // a folder's build keeps a set that is there, when Godot's release build is there too
   for (const FastGame& g : spooky_godot_rows)
   {
      if (!begins_with_i(file, g.package))
         continue;
      const fs::path dir = keep_existing ? set_folder(out_dir, g.set) : fs::path();
      if (keep_existing && fs::exists(dir / path_u8(std::string(g.set) + ".zip"), ec) && (godot_dir.empty() || has_godot(g)))
         throw SetSkipped(std::string(g.set) + ".zip is in " + (dir == out_dir ? std::string("the output folder") : u8(dir)) + " already.");
   }
   say("Update: " + file + " (" + mb_of(u8(update)) + " MB)");
   const std::function<std::unique_ptr<ForwardReader>()> open_update = [update] { return std::make_unique<ForwardReader>(open_file_stream(update)); };
   const std::vector<TarEntry> members = list_tar_of(open_update, file, [this] { check(); }, [this](const std::string& s) { stage(s, -1); },
      "a Spooky Pinball game's update (a tar)");
   std::map<std::string, const TarEntry*> held;
   for (const TarEntry& m : members)
   {
      const std::string path = package_path(m.name);
      if (path.empty())
         throw BuildError(file + " holds " + m.name + ", a file outside the update's folder: it is not an update VPMU takes.");
      held[path] = &m;
   }
   if (held.empty())
      throw BuildError(file + " holds no files.");

   // Which game, which version: the one whose program the update holds at its size
   const FastGame* game = nullptr;
   std::string known;
   for (const FastGame& g : spooky_godot_rows)
   {
      known += std::string(known.empty() ? "" : ", ") + g.set + " (" + g.code + ")";
      const auto it = held.find(g.program.name);
      if (it != held.end() && it->second->size == g.program.size)
         game = &g;
   }
   if (!game)
   {
      const std::string why = "The update's files are not those of a version PinMAME has a set for (PinMAME's: " + known + ").";
      if (known_sets_only)
         throw SetSkipped(why);
      throw BuildError(why);
   }
   say(std::string(game->name) + " " + game->code + ": " + std::to_string(held.size()) + " files in the update, made with Godot " + game->godot);

   // The program's pack, read where it lies in the update: its directory, copied, is part of the set
   const TarEntry& program_entry = *held[game->program.name];
   const std::unique_ptr<Stream> program_bytes = open_file_stream(update, program_entry.at, program_entry.size);
   const ReadAt read_program = [&program_bytes, &program_entry](int64_t at, size_t n) {
      if (at < 0 || at + static_cast<int64_t>(n) > program_entry.size)
         throw InvalidData("past the program's end");
      std::vector<uint8_t> b(n);
      program_bytes->seek(at);
      for (size_t got = 0; got < n;)
      {
         const size_t k = program_bytes->read(b.data() + got, n - got);
         if (k == 0)
            throw InvalidData("the update ends early");
         got += k;
      }
      return b;
   };
   GodotPack pack;
   std::vector<uint8_t> directory;
   try
   {
      pack = godot_pack_at_end(read_program, program_entry.size);
      if (const std::string why = godot_pack_copy_problem(pack, game->godot); !why.empty())
         throw BuildError("The update's program is not as the set needs it: " + why + ".");
      directory = godot_pack_directory_moved(read_program, pack, program_entry.size, 0);   // moved below, once its place is known
   }
   catch (const InvalidData& e)
   {
      throw BuildError("The update's program is not as the set needs it: its Godot pack's directory is not one VPMU reads (" + std::string(e.what()) + ").");
   }
   const bool copied = !(pack.flags & 2);

   // What it runs on, beside VPMU
   install_godot(*game, templates, update);

   // The set's files: the program and those the row names, under game/; the directory's copy after them
   std::map<std::string, std::shared_ptr<FoundFile>> files_by_name;
   const int update_input = static_cast<int>(m_inputs.size());
   m_inputs.push_back(open_update);
   std::vector<KnownFile> needed(game->roms.begin(), game->roms.end());
   needed.push_back(game->program);
   for (const KnownFile& rom : needed)
   {
      const auto it = held.find(rom.name);
      if (it == held.end())
         continue;   // the zip's check says so
      auto f = std::make_shared<FoundFile>();
      f->name = "game/" + it->first;
      f->size = it->second->size;
      f->source = it->second->at;
      f->input = update_input;
      files_by_name[f->name] = f;
   }
   std::vector<std::shared_ptr<FoundFile>> files;
   for (const auto& entry : files_by_name)   // the paths in ordinal order
      files.push_back(entry.second);
   const std::shared_ptr<FoundFile> program = files_by_name["game/" + std::string(game->program.name)];
   std::shared_ptr<FoundFile> copy;
   if (copied)
   {
      // where the program's data lies in the zip, as write_zip lays the files out: each after the one before, behind
      // its local header (zip_header_size)
      int64_t at = 0, program_at = -1;
      for (const auto& f : files)
      {
         at += zip_header_size(*f);
         if (f == program)
            program_at = at;
         at += f->size;
      }
      uint64_t base = 0;   // the header's files' base: 8 bytes at 24, little-endian
      for (int i = 7; i >= 0; i--)
         base = (base << 8) | directory[24 + static_cast<size_t>(i)];
      base += static_cast<uint64_t>(program_at);
      for (int i = 0; i < 8; i++)
         directory[24 + static_cast<size_t>(i)] = static_cast<uint8_t>(base >> (8 * i));
      auto data = std::make_shared<const Bytes>(std::move(directory));
      copy = std::make_shared<FoundFile>();
      copy->name = "vpmu/pack-directory";
      copy->size = static_cast<int64_t>(data->size());
      copy->source = 0;
      copy->input = static_cast<int>(m_inputs.size());
      m_inputs.push_back([data] { return std::make_unique<ForwardReader>(std::make_unique<MemoryStream>(data)); });
      files.push_back(copy);   // last: "vpmu/" after "game/"
   }
   say(std::string("Set: ") + game->set + " - " + game->title);

   int64_t pack_at = -1;
   const std::string target = write_zip(out_dir, game->set, files, [this, game, &files_by_name, &program, &copy, &pack_at, &pack](OutFile& out) -> std::string {
      std::vector<KnownFile> needed(game->roms.begin(), game->roms.end());
      needed.push_back(game->program);
      bool ok = true;
      for (const KnownFile& rom : needed)
      {
         const auto it = files_by_name.find("game/" + std::string(rom.name));
         if (it == files_by_name.end())
         {
            ok = false;
            say(std::string("MISSING: ") + rom.name + ", which the set needs");
         }
         else if (it->second->crc != rom.crc)
         {
            ok = false;
            say(std::string("CRC MISMATCH: ") + rom.name + " is " + hex8(it->second->crc) + ", the set needs " + hex8(rom.crc));
         }
      }
      if (!ok)
         return std::string("The files do not match the set. PinMAME's ") + game->set + " is " + game->code + ".";
      // the pack as it landed: the program's, and the copy of its directory, which must be the program's own moved
      const ReadAt read_zip = [&out](int64_t at, size_t n) {
         std::vector<uint8_t> b(n);
         if (out.read_at(at, b.data(), n) != n)
            throw EndOfStream("The zip ends early");
         return b;
      };
      const GodotPack landed = godot_pack_at_end([&read_zip, &program](int64_t at, size_t n) { return read_zip(program->data_offset + at, n); },
         program->size);
      if (landed.at != pack.at)
         return "The program's pack is not where it was in the update.";
      if (!copy)
      {
         pack_at = program->data_offset + landed.at;
         say("The game's pack: Godot " + landed.version + "'s, " + mb(program->size - landed.at) + " MB at the end of its program");
         return "";
      }
      const std::vector<uint8_t> own = godot_pack_directory_moved([&read_zip, &program](int64_t at, size_t n) { return read_zip(program->data_offset + at, n); },
         landed, program->size, program->data_offset);
      if (own.size() != static_cast<size_t>(copy->size) || read_zip(copy->data_offset, own.size()) != own)
         return "The copy of the program's pack directory is not the program's own, moved to where the program lies.";
      pack_at = copy->data_offset;
      say("The game's pack: Godot " + landed.version + "'s, " + mb(program->size - landed.at) + " MB at the end of its program; its directory ("
         + std::to_string(own.size() / 1024) + " KB), moved to where the program lies in the zip, after it");
      return "";
   }, [&pack_at](OutFile&, int64_t comment_at) { return godot_pack_trailer(pack_at, comment_at); });
   say("Done: " + target + " (" + mb_of(target) + " MB; Godot opens it as the game's pack)");
   stage("Done", 1);
   return target;
}

// Godot's release build of the game's version is beside VPMU, each file of it as the builder put it there
bool Builder::has_godot(const FastGame& game) const
{
   return !godot_dir.empty() && Installed(godot_dir / path_u8(game.godot), "vpmu-godot.txt").all_there();
}

bool GodotEngine::here() const
{
#if defined(_WIN32)
   return !on_linux;
#elif defined(__linux__) && VPMU_SPOOKY_PROC
   return on_linux;
#else
   return false;   // Godot's builds here are a PC's
#endif
}

#ifndef _WIN32
// The systems a game on this version of Godot runs on, where this is none of them: the end of a sentence
static std::string only_where_godot(const char* version)
{
   const bool linux_too = std::any_of(godot_engines, godot_engines + godot_engine_count,
      [version](const GodotEngine& e) { return e.on_linux && std::strcmp(e.version, version) == 0; });
   return linux_too ? " runs on Windows and Linux PCs only for now." : " runs on Windows only for now.";
}
#endif

// Godot's release build for this system of the game's Godot version, installed once in godot_dir/<version>/ for every
// game made with that version and in no set (the library looks for it there). Its record, vpmu-godot.txt, lists the
// file VPMU put there. Out of Godot's export templates of the version: a copy the user chose with the update or that lies
// beside it, else read from GitHub (Godot's releases) in parts once the user agrees (may_download): only the build's
void Builder::install_godot(const FastGame& game, fs::path templates, const fs::path& update)
{
#ifdef _WIN32
   const std::string system = " for Windows";
#else
   const std::string system = " for Linux";
#endif
   const std::string version = game.godot, what = "Godot " + version + "'s release build";
   if (godot_dir.empty())
   {
      say(std::string(game.name) + " runs on " + what + system + ", which goes beside VPMU: this build installed none (it was given no "
         "VPMU folder), and the game does not start until a build does (Add a game, or VPMU --build with --godot <VPMU's folder>/godot).");
      return;
   }
   const GodotEngine* engine = nullptr;
   for (const GodotEngine& e : godot_rows)
      if (e.here() && version == e.version)
         engine = &e;
   if (!engine)
      throw BuildError(std::string(game.name) + " was made with Godot " + version + ", whose release build VPMU does not know yet.");
   const char* const record_name = "vpmu-godot.txt";
   const Installed had(godot_dir / path_u8(version), record_name);
   if (had.all_there())
   {
      say(std::string(game.name) + " runs on " + what + ", which VPMU has: " + u8(had.dir));
      return;
   }
   if (engine->size <= 0 || !*engine->sha256 || engine->templates_size <= 0)
      throw BuildError(std::string(game.name) + " runs on " + what + system + ", which VPMU can not fetch yet: it does not know where it is "
         "in Godot's export templates.");
   std::error_code ec;
   if (templates.empty())
      templates = find_ci(fs::absolute(update, ec).parent_path(), engine->templates);
   std::unique_ptr<RangeSource> source;
   if (!templates.empty())
   {
      if (!iequals(name_of(templates), engine->templates))
         throw BuildError(name_of(templates) + " are not Godot's export templates of the version " + game.name + " was made with: those are "
            + engine->templates + ".");
      source = open_local_range(templates);
      if (source->length() != engine->templates_size)
         throw BuildError(name_of(templates) + " is not Godot's export templates as Godot published them: it is " + std::to_string(source->length())
            + " bytes, they are " + std::to_string(engine->templates_size) + ".");
      say("Godot's export templates: " + name_of(templates) + " (" + mb_of(u8(templates)) + " MB)");
   }
   else
   {
      const std::string question = std::string(game.name) + " runs on Godot " + version + ", the version the game was made with: the official "
         "engine, Godot's release build" + system + ". VPMU does not ship it: it reads it out of Godot's own export templates, " + engine->templates
         + ", on GitHub (Godot's releases). That file is over 1 GB; VPMU fetches only the part that holds the release build, about "
         + std::to_string((engine->packed + 524288) / 1048576) + " MB, and keeps it once, in its own folder, for every game made with that "
         "version. Fetch it from GitHub now?";
      if (!may_download || !may_download(question))
         throw BuildError(std::string(game.name) + " runs on " + what + system + ", which VPMU does not ship. Agree to fetch it from GitHub when "
            "the builder asks, or download " + engine->templates + " from Godot yourself (" + engine->url + ") and choose it with " + as_chosen("the update")
            + ", or put it beside " + as_chosen("the update") + ".");
      say("Godot's export templates: " + std::string(engine->url) + " (read in part)");
      source = open_https_range(engine->url, user_agent, [this] { check(); }, { "Godot", "export templates", "GitHub", "the game's update" });
   }
   stage("Reading " + what, -1);
   std::vector<PlayerFile> files { { file_name_of(engine->member),
      godot_release_build([&source](int64_t at, size_t n) { return source->read(at, n); }, *engine), true } };
   if (source->fetched() > 0)
      say("Fetched " + std::to_string((source->fetched() + 524288) / 1048576) + " MB from GitHub");
   const std::string record = "# " + what + system + ", out of Godot's own export templates, put here by VPMU's ROM builder for the games "
                              "made with that version. VPMU writes this file.\n"
                              "# file <SHA-256> <size> <path>: a file VPMU put here\n";
   install_files(had, record_name, record, files, what, what + system);
}

// Spooky Pinball's and American Pinball's games where VPMU does not run them (VPMU_SPOOKY_PROC, sets.h), Barrels of
// Fun's where their Godot has no release build (godot_engines), the MPF games off Windows (VPMU_FAST) and Pinball
// Brothers' and Heighway Pinball's as Spooky's: their software is refused by its name (an MPF game's by its ISO
// image's directory, a Pinball Brothers image or set by what it holds), in one line, before anything of it is built,
// asked for or fetched. Empty: none of `inputs` is such a game's
std::string Builder::not_on_this_system(const std::vector<fs::path>& inputs)
{
#if VPMU_FAST && !defined(_WIN32)
   // Barrels of Fun's games
   for (const auto& in : inputs)
   {
      const std::string n = name_of(in);
#ifdef __APPLE__
      if (fast_is_update(n) || godot_is_templates(n))
         return "Barrels of Fun's games do not run on macOS yet.";
#endif
      if (!fast_is_update(n))
         continue;
      for (size_t i = 0; i < fast_game_count; i++)
         if (begins_with_i(n, fast_games[i].package) && std::none_of(godot_engines, godot_engines + godot_engine_count,
                [i](const GodotEngine& e) { return e.here() && std::strcmp(e.version, fast_games[i].godot) == 0; }))
            return fast_games[i].name + only_where_godot(fast_games[i].godot);
   }
   // MPF's games (Haggis Pinball's, HEXA Pinball's): the library runs them on Windows only (a Pinball Brothers game's
   // restore image is a Clonezilla Live ISO image too)
   for (const auto& in : inputs)
   {
      if (pb_game_of_image(in) || !mpf_is_update(in))
         continue;
      if (ends_with_i(name_of(in), ".zip"))
      {
         std::error_code ec;
         const std::vector<ZipMember> members = list_zip(*open_file_stream(in), static_cast<int64_t>(fs::file_size(in, ec)), name_of(in));
         const MpfGame* g = mpf_zip_game(by_package_path(members), { mpf_games, mpf_game_count });
         return std::string(g ? g->name : "This MPF game") + " runs on Windows only for now.";
      }
      const MpfPart part = mpf_part_of(in, { mpf_games, mpf_game_count });
      for (size_t i = 0; i < mpf_game_count; i++)
         if (iequals(mpf_games[i].partition, part.partition))
            return std::string(mpf_games[i].name) + " runs on Windows only for now.";
   }
#endif
#ifndef _WIN32
   // Spooky Pinball's games on Godot: where their Godot has a release build for this system (godot_engines)
   for (const auto& in : inputs)
   {
      const std::string n = name_of(in);
      if (!spooky_is_godot_update(n))
         continue;
#ifdef __APPLE__
      return "Spooky Pinball's games on Godot (Looney Tunes) do not run on macOS yet.";
#elif !VPMU_SPOOKY_PROC
      return "Spooky Pinball's games on Godot (Looney Tunes) run on Windows and Linux PCs only for now.";
#else
      for (const FastGame& g : spooky_godot_games)
         if (begins_with_i(n, g.package) && std::none_of(godot_engines, godot_engines + godot_engine_count,
                [&g](const GodotEngine& e) { return e.here() && std::strcmp(e.version, g.godot) == 0; }))
            return std::string(g.name) + " (" + g.code + ")" + only_where_godot(g.godot);
#endif
   }
#if !VPMU_SPOOKY_PROC || defined(__APPLE__)
   // Pinball Brothers' and Heighway Pinball's: their programs are a PC's (VPMU_SPOOKY_PROC), and not a Mac's. An
   // image, a set made already, an update, or a zip with an image or an update in it by its maker's name
   for (const auto& in : inputs)
   {
      const PbGame* pb = pb_game_of_image(in);
      if (!pb)
         pb = pb_game_of_set(in);
      std::vector<std::string> names { name_of(in) };
      if (!pb && ends_with_i(names[0], ".zip"))
         try
         {
            std::error_code ec;
            const auto length = fs::file_size(in, ec);
            if (!ec)
               for (const ZipMember& m : list_zip(*open_file_stream(in), static_cast<int64_t>(length), names[0]))
                  names.push_back(m.name.substr(m.name.rfind('/') + 1));
         }
         catch (const std::exception&)
         {
            // no zip that can be read: the build says so
         }
      for (size_t i = 0; !pb && i < pb_game_count; i++)
         for (const std::string& n : names)
            if (iequals(n, pb_games[i].image) || (pb_games[i].update && iequals(n, pb_games[i].update)))
               pb = &pb_games[i];
      if (pb)
         return std::string(pb->name) + " runs on Windows and Linux PCs only for now.";
      if (pb_is_update(in))
         return "The game this updates runs on Windows and Linux PCs only for now.";
   }
#endif
#endif
#if defined(__APPLE__) && VPMU_MACOS_TANK_BUILD && !VPMU_SPOOKY_PROC
   // Only the known Galactic Tank Force update is enabled by this experiment.
   if (inputs.size() == 1)
   {
      const std::string name = name_of(inputs.front());
      for (size_t i = 0; i < proc_game_count; i++)
      {
         const ProcGame& game = proc_games[i];
         if (!iequals(game.set, "tank_260727b"))
            continue;
         if (iequals(name, game.package) || (ends_with_i(name, ".zip")
               && (proc_game_of_zip(inputs.front()) == &game || proc_game_of_set(inputs.front()) == &game)))
            return "";
      }
   }
#endif
#if VPMU_SPOOKY_PROC
   (void)inputs;
#else
   const char* const only = " on Windows and Linux PCs only for now.";
   for (const auto& in : inputs)
   {
      const std::string n = name_of(in);
      for (size_t i = 0; i < spooky_game_count; i++)
         if (ends_with_i(n, spooky_games[i].extension) && !iequals(spooky_games[i].extension, ".pkg"))   // a .pkg: below
            return std::string(spooky_games[i].name) + " runs" + only;
      for (size_t i = 0; i < proc_game_count; i++)
      {
         // the update's name up to its version: ac-gamecode, houdini-gamecode
         const std::string package = proc_games[i].package;
         if (spooky_is_pkg(n) && begins_with_i(n, package.substr(0, package.find_first_of("_."))))
            return std::string(proc_games[i].name) + " runs" + only;
      }
      if (ends_with_i(n, ".zip"))
      {
         const ProcGame* game = proc_game_of_zip(in);   // its update already decrypted, or its set made already
         if (!game)
            game = proc_game_of_set(in);
         if (game)
            return std::string(game->name) + " runs" + only;
      }
      if (spooky_is_pkg(n) || unity_is_installer(n))
         return std::string("Spooky Pinball's and American Pinball's games run") + only;
   }
#endif
   return "";
}

// What the builder keeps once beside VPMU for the games that need it, in no set (its Python, Unity's player): a folder
// and its record there. The record's lines: "file <SHA-256> <size> <path>", a file the builder put there, and others by
// their first word ("part", "asked"), each with what it names
Builder::Installed::Installed(const fs::path& folder, const std::string& record) : dir(folder)
{
   std::ifstream r(dir / path_u8(record), std::ios::binary);
   std::string line;
   while (std::getline(r, line))
   {
      if (!line.empty() && line.back() == '\r')
         line.pop_back();
      std::istringstream s(line);
      std::string kind, word;
      s >> kind >> word;
      if (kind != "file")
      {
         lines.emplace(kind, word);
         continue;
      }
      int64_t size = -1;
      std::string path;
      s >> size;
      std::getline(s >> std::ws, path);
      if (size >= 0 && !path.empty())
         files[path] = { size, word };
   }
}

std::set<std::string> Builder::Installed::of(const std::string& kind) const
{
   std::set<std::string> words;
   for (const auto& [k, word] : lines)
      if (k == kind)
         words.insert(word);
   return words;
}

bool Builder::Installed::all_there() const
{
   std::error_code ec;
   for (const auto& [path, was] : files)
   {
      const auto size = fs::file_size(dir / path_u8(path), ec);
      if (ec || static_cast<int64_t>(size) != was.first)
         return false;
   }
   return !files.empty();
}

// `files` into had.dir: each one that is not there as made is written; a file of the old record no longer made is
// removed. `record` (its head) gets a line for each. The record goes first and comes back last: a build stopped halfway
// leaves none, and the next one looks at every file again. `what`: its name; `made_of`: the same, for the last line
void Builder::install_files(const Installed& had, const std::string& record_name, std::string record, const std::vector<PlayerFile>& files,
   const std::string& what, const std::string& made_of)
{
   std::error_code ec;
   const fs::path& dir = had.dir;
   const fs::path record_path = dir / path_u8(record_name);
   stage("Installing " + what, 0);
   fs::create_directories(dir, ec);
   if (ec)
      throw BuildError(what + " can not be installed: " + u8(dir) + " can not be made (" + ec.message() + ").");
   fs::remove(record_path, ec);
   std::set<std::string> made;
   int written = 0;
   int64_t bytes = 0;
   for (size_t i = 0; i < files.size(); i++)
   {
      check();
      const PlayerFile& f = files[i];
      const std::string sha = sha256_hex(std::string_view(reinterpret_cast<const char*>(f.data.data()), f.data.size()));
      const int64_t size = static_cast<int64_t>(f.data.size());
      record += "file " + sha + " " + std::to_string(size) + " " + f.path + "\n";
      made.insert(f.path);
      bytes += size;
      const fs::path to = dir / path_u8(f.path);
      bool same = false;
      if (static_cast<int64_t>(fs::file_size(to, ec)) == size && !ec)
      {
         std::ifstream in(to, std::ios::binary);
         std::vector<uint8_t> was(static_cast<size_t>(size));
         same = in.read(reinterpret_cast<char*>(was.data()), size).gcount() == size && was == f.data;
      }
      const auto may_start = [&f, &ec](const fs::path& file) {
#ifndef _WIN32
         if (f.program)
            fs::permissions(file, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add, ec);
#else
         (void)file;
#endif
      };
      if (same)
      {
         may_start(to);
         continue;
      }
      fs::create_directories(to.parent_path(), ec);
      fs::path part = to;
      part += ".vpmu-new";
      {
         std::ofstream o(part, std::ios::binary | std::ios::trunc);
         o.write(reinterpret_cast<const char*>(f.data.data()), size);
         if (!o)
            throw BuildError(u8(part) + " can not be written: " + what + " is not installed.");
      }
      may_start(part);
      fs::rename(part, to, ec);
      if (ec)
      {
         std::error_code ignored;
         fs::remove(part, ignored);
         throw BuildError(u8(to) + " can not be replaced (" + ec.message() + "): is a game running on " + what + "? Close Visual Pinball X "
            "and build again.");
      }
      written++;
      stage("Installing " + what, static_cast<double>(i + 1) / static_cast<double>(files.size()));
   }
   for (const auto& entry : had.files)
      if (!made.count(entry.first))
         fs::remove(dir / path_u8(entry.first), ec);
   {
      fs::path part = record_path;
      part += ".vpmu-new";
      std::ofstream o(part, std::ios::binary | std::ios::trunc);
      o.write(record.data(), static_cast<std::streamsize>(record.size()));
      o.close();
      if (!o)
         throw BuildError(u8(part) + " can not be written: " + what + " is not installed.");
      fs::rename(part, record_path, ec);
      if (ec)
         throw BuildError(u8(record_path) + " can not be written (" + ec.message() + "): " + what + " is not installed.");
   }
   say(made_of + ": " + std::to_string(files.size()) + " files, " + std::to_string((bytes + 524288) / 1048576) + " MB in "
      + u8(dir) + " (" + std::to_string(written) + " written, the others as they were)");
}

// Unity's player for Windows of the game's Unity version, installed once in unity_dir/<version>/ for every game made
// with that version and in no set (the library looks for it there). Its record,
// vpmu-unity.txt, lists every file VPMU put there and the class library files asked for (`managed`, the game's own
// names: Unity's installer has Windows's of some of them). A game whose names were all asked for, each file there at
// its size, needs nothing. Else the player is fetched again with the names of every game before it
void Builder::install_unity(const std::string& game, const std::string& unity, const std::string& changeset,
   const std::vector<std::string>& managed, const fs::path& installer, const fs::path& package)
{
   if (unity_dir.empty())
   {
      say(game + " runs on Unity's player for Windows, which goes beside VPMU: this build installed none (it was given no VPMU folder), "
         "and the game does not start until a build does (Add a game, or VPMU --build with --unity <VPMU's folder>/unity).");
      return;
   }
   const char* const record_name = "vpmu-unity.txt";
   const Installed had(unity_dir / path_u8(unity), record_name);
   std::set<std::string> asked = had.of("asked");
   if (had.all_there() && std::all_of(managed.begin(), managed.end(), [&asked](const std::string& name) { return asked.count(name) > 0; }))
   {
      say(game + " runs on Unity " + unity + "'s player, which VPMU has: " + u8(had.dir) + " (" + std::to_string(had.files.size()) + " files)");
      return;
   }
   asked.insert(managed.begin(), managed.end());
   const std::vector<PlayerFile> files = unity_player_of(game, unity, changeset, { asked.begin(), asked.end() }, installer, package);
   std::string record = "# Unity " + unity + "'s player for Windows, out of Unity's own installer, put here by VPMU's ROM builder for the games made with "
                        "that version. VPMU writes this file.\n"
                        "# asked <name>: a class library file of a game's, Windows's of that name taken when Unity has it. file <SHA-256> <size> <path>: a "
                        "file VPMU put here\n";
   for (const std::string& name : asked)
      record += "asked " + name + "\n";
   install_files(had, record_name, record, files, "Unity " + unity + "'s player", "Unity " + unity + "'s player for Windows");
}

// Unity's player for Windows of the game's Unity version, out of Unity's installer: a copy the user chose with the
// package or that lies beside it, else read from Unity's server in parts once the user agrees (may_download)
std::vector<PlayerFile> Builder::unity_player_of(const std::string& game, const std::string& unity, const std::string& changeset,
   const std::vector<std::string>& managed, fs::path installer, const fs::path& package)
{
   std::error_code ec;
   const std::string wanted_installer = unity_installer_name(unity);
   if (installer.empty())
      installer = find_ci(fs::absolute(package, ec).parent_path(), wanted_installer);
   std::unique_ptr<RangeSource> source;
   if (!installer.empty())
   {
      if (!iequals(name_of(installer), wanted_installer))
         throw BuildError(name_of(installer) + " is not the installer of the Unity version " + game + " was made with: that is "
            + wanted_installer + ".");
      source = open_local_range(installer);
      say("Unity's installer: " + name_of(installer) + " (" + mb_of(u8(installer)) + " MB)");
   }
   else
   {
      const std::string url = unity_installer_url(unity, changeset);
      const std::string question = game + " runs on Unity's player for Windows, of Unity " + unity
         + ", the version the game was made with. VPMU does not ship it: it reads it out of Unity's own installer, " + wanted_installer
         + ", on Unity's server (download.unity3d.com). The installer is over 1 GB; VPMU fetches only the parts that hold the player, "
         "about 20 MB, and keeps the player once, in its own folder, for every game made with that version. Fetch them from Unity now?";
      if (!may_download || !may_download(question))
         throw BuildError(game + " runs on Unity's player for Windows (Unity " + unity + "), which VPMU does not ship. "
            "Agree to fetch it from Unity's server when the builder asks, or download " + wanted_installer + " from Unity yourself ("
            + url + ") and choose it with " + as_chosen("the package") + ", or put it beside " + as_chosen("the package") + ".");
      say("Unity's installer: " + url + " (read in parts)");
      source = open_https_range(url, user_agent, [this] { check(); });
   }
   UnityPlayerRequest rq;
   rq.version = unity;
   rq.managed = managed;
   rq.log = [this](const std::string& s) { say(s); };
   rq.progress = [this](const std::string& s, double f) { stage(s, f); };
   rq.check = [this] { check(); };
   std::vector<PlayerFile> player = unity_player(*source, rq);
   for (const char* needed : { "UnityPlayer.dll", "MonoBleedingEdge/EmbedRuntime/mono-2.0-bdwgc.dll" })
      if (std::none_of(player.begin(), player.end(), [needed](const PlayerFile& f) { return iequals(f.path, needed); }))
         throw BuildError(std::string("Unity's installer gave no ") + needed + " for the player.");
   return player;
}

// Files the build holds in memory, each under `prefix` in the set: one more input, the files' data moved into it
void Builder::add_memory_files(std::vector<PlayerFile>& held, const std::string& prefix, std::map<std::string, std::shared_ptr<FoundFile>>& files_by_name)
{
   auto blob = std::make_shared<Bytes>();
   int64_t bytes = 0;
   for (const PlayerFile& p : held)
      bytes += static_cast<int64_t>(p.data.size());
   blob->reserve(static_cast<size_t>(bytes));
   const int input = static_cast<int>(m_inputs.size());
   for (PlayerFile& p : held)
   {
      auto f = std::make_shared<FoundFile>();
      f->name = prefix + p.path;
      f->size = static_cast<int64_t>(p.data.size());
      f->source = static_cast<int64_t>(blob->size());
      f->input = input;
      blob->insert(blob->end(), p.data.begin(), p.data.end());
      p.data = {};
      files_by_name[f->name] = f;
   }
   std::shared_ptr<const Bytes> data = blob;
   m_inputs.push_back([data] { return std::make_unique<ForwardReader>(std::make_unique<MemoryStream>(data)); });
}

// ---------- Spooky Pinball's P-ROC games

namespace
{

// A gzip file in memory, inflated (a source package: small)
Bytes gunzip(const Bytes& gz, const std::string& what)
{
   z_stream z {};
   if (inflateInit2(&z, 16 + MAX_WBITS) != Z_OK)
      throw BuildError("zlib could not start.");
   Bytes out;
   z.next_in = const_cast<Bytef*>(gz.data());
   z.avail_in = static_cast<uInt>(gz.size());
   for (int r = Z_OK; r != Z_STREAM_END;)
   {
      const size_t was = out.size(), chunk = 1 << 20;
      if (was > (size_t(256) << 20))
      {
         inflateEnd(&z);
         throw InvalidData(what + " unpacks to more than 256 MB: it is not the file VPMU knows.");
      }
      out.resize(was + chunk);
      z.next_out = out.data() + was;
      z.avail_out = static_cast<uInt>(chunk);
      r = inflate(&z, Z_NO_FLUSH);
      out.resize(was + chunk - z.avail_out);
      if ((r != Z_OK && r != Z_STREAM_END) || (r == Z_OK && z.avail_in == 0 && z.avail_out != 0))
      {
         inflateEnd(&z);
         throw InvalidData(what + " is damaged (its gzip stream).");
      }
   }
   inflateEnd(&z);
   return out;
}

// Whether a '/'-separated path has a part named so (ASCII case ignored)
bool has_part(const std::string& path, std::initializer_list<const char*> names)
{
   for (size_t at = 0; at <= path.size();)
   {
      size_t end = path.find('/', at);
      if (end == std::string::npos)
         end = path.size();
      const std::string_view part(path.data() + at, end - at);
      if (std::any_of(names.begin(), names.end(), [part](const char* n) { return iequals(part, n); }))
         return true;
      at = end + 1;
   }
   return false;
}

// An attribute of the <assemblyIdentity> that names `assembly` in a manifest (in a file, or a program's resource)
std::string assembly_attribute(const Bytes& d, const std::string& assembly, const std::string& attribute)
{
   const std::string text(d.begin(), d.end()), tag = "<assemblyIdentity", name = "name=\"" + assembly + "\"";
   for (size_t at = text.find(tag); at != std::string::npos; at = text.find(tag, at + 1))
   {
      const size_t end = text.find('>', at);
      if (end == std::string::npos)
         break;
      const std::string t = text.substr(at, end - at);
      if (t.find(name) == std::string::npos)
         continue;
      const size_t v = t.find(" " + attribute + "=\"");
      if (v == std::string::npos)
         return {};
      const size_t from = v + attribute.size() + 3, to = t.find('"', from);
      return to == std::string::npos ? std::string() : t.substr(from, to - from);
   }
   return {};
}

} // namespace

namespace
{

// The ELF library's own name (DT_SONAME), the one the other libraries ask for: empty when it has none or is no
// 64-bit little-endian ELF
std::string elf_soname(const Bytes& b)
{
   const auto u16 = [&b](size_t at) { return at + 2 <= b.size() ? uint32_t(b[at] | b[at + 1] << 8) : 0u; };
   const auto u32 = [&b](size_t at) { return at + 4 <= b.size() ? uint32_t(b[at]) | uint32_t(b[at + 1]) << 8 | uint32_t(b[at + 2]) << 16 | uint32_t(b[at + 3]) << 24 : 0u; };
   const auto u64 = [&u32](size_t at) { return uint64_t(u32(at)) | uint64_t(u32(at + 4)) << 32; };
   if (b.size() < 64 || b[0] != 0x7f || b[1] != 'E' || b[2] != 'L' || b[3] != 'F' || b[4] != 2 || b[5] != 1)
      return {};
   const uint64_t shoff = u64(0x28);
   const uint32_t shentsize = u16(0x3a), shnum = u16(0x3c);
   if (shentsize < 64 || shoff >= b.size() || shnum > (b.size() - shoff) / shentsize)
      return {};
   for (uint32_t i = 0; i < shnum; i++)
   {
      const size_t sh = size_t(shoff) + size_t(i) * shentsize;
      if (u32(sh + 4) != 6)   // SHT_DYNAMIC
         continue;
      const uint64_t off = u64(sh + 0x18), size = u64(sh + 0x20);
      const uint32_t link = u32(sh + 0x28);
      if (link >= shnum || off > b.size() || size > b.size() - off)
         return {};
      const uint64_t strtab = u64(size_t(shoff) + size_t(link) * shentsize + 0x18);
      for (uint64_t at = off; at + 16 <= off + size; at += 16)
      {
         const uint64_t tag = u64(size_t(at)), val = u64(size_t(at) + 8);
         if (tag == 0)
            break;
         if (tag == 14 && strtab + val < b.size())   // DT_SONAME
         {
            std::string name;
            for (size_t k = size_t(strtab + val); k < b.size() && b[k]; k++)
               name += char(b[k]);
            return name;
         }
      }
   }
   return {};
}

} // namespace

// The files of a kit (KitPart, sets.h), in its order: each file chosen with the update or lying beside it, else fetched
// whole from its maker once the user agrees (may_download); each taken only at its SHA-256, checked as it arrives, so
// that nothing after a wrong one is fetched. `what`: the kit, for the log's lines ("Python"); `question`: asked before
// the download, of the files that are missing; `refused`: what the build says when the answer is no
std::vector<Bytes> Builder::kit_files_of(const std::string& what, const std::vector<KitPart>& kit_parts, const std::vector<fs::path>& given,
   const fs::path& package, const KitQuestion& question, const std::string& refused)
{
   std::error_code ec;
   const fs::path beside = fs::absolute(package, ec).parent_path();
   std::vector<Bytes> data(kit_parts.size());
   std::vector<size_t> missing;
   const auto verify = [&kit_parts, &data](size_t i) {
      const KitPart& part = kit_parts[i];
      if (sha256_hex(std::string_view(reinterpret_cast<const char*>(data[i].data()), data[i].size())) != part.sha256)
         throw BuildError(std::string(part.file) + " is not the file VPMU knows: its SHA-256 is not " + part.sha256 + " (" + part.url + ").");
   };
   for (size_t i = 0; i < kit_parts.size(); i++)
   {
      const KitPart& part = kit_parts[i];
      fs::path p;
      for (const fs::path& g : given)
         if (iequals(name_of(g), part.file))
            p = g;
      if (p.empty())
         p = find_ci(beside, part.file);
      if (p.empty())
      {
         missing.push_back(i);
         continue;
      }
      File f(p);
      if (f.length() != part.size)
         throw BuildError(u8(p) + " is not the " + part.file + " VPMU knows: that one is " + std::to_string(part.size) + " bytes, from "
            + part.maker + " (" + part.url + ").");
      data[i].resize(static_cast<size_t>(part.size));
      if (f.read(data[i].data(), data[i].size()) != data[i].size())
         throw BuildError(u8(p) + " could not be read.");
      verify(i);
      say(what + ": " + std::string(part.file) + " (" + u8(p) + ")");
   }
   if (!missing.empty())
   {
      int64_t bytes = 0;
      std::string urls;
      std::vector<const KitPart*> parts;
      for (const size_t i : missing)
      {
         bytes += kit_parts[i].size;
         parts.push_back(&kit_parts[i]);
         urls += std::string("\n  ") + kit_parts[i].url;
      }
      if (!may_download || !may_download(question(parts, bytes)))
         throw BuildError(refused + urls);
      if (!plat::http_available())
         throw BuildError("This VPMU can not fetch files (libcurl was not found). Download these yourself and put them beside " + as_chosen("the update") + ":" + urls);
      for (const size_t i : missing)
      {
         const KitPart& part = kit_parts[i];
         const std::string its = std::string(part.file) + " from " + part.maker;
         for (int attempt = 1;; attempt++)
         {
            Bytes& b = data[i];
            b.clear();
            plat::Transfer transfer;
            int status = 0;
            std::string error;
            bool stopped = false, too_big = false;
            stage("Fetching " + its, 0);
            const bool ok = plat::http_fetch(part.url, user_agent, "application/octet-stream", [&](const char* p, size_t k) {
               try
               {
                  check();
               }
               catch (const Cancelled&)
               {
                  stopped = true;
                  return false;
               }
               if (static_cast<int64_t>(b.size() + k) > part.size)
               {
                  too_big = true;
                  return false;
               }
               b.insert(b.end(), p, p + k);
               stage("Fetching " + its, static_cast<double>(b.size()) / static_cast<double>(part.size));
               return true;
            }, status, error, &transfer, 0);
            if (stopped)
               throw Cancelled();
            if (ok && status == 200 && static_cast<int64_t>(b.size()) == part.size)
               break;
            // ended early, and no error said: a broken connection too
            if (ok && status == 200 && !too_big)
               error = "the connection ended after " + std::to_string(b.size()) + " of " + std::to_string(part.size) + " bytes";
            if (too_big)
               throw BuildError(its + " is not the file VPMU knows: that one is " + std::to_string(part.size) + " bytes (" + part.url + ").");
            if (status == 404 || status == 403 || status == 410)
               throw BuildError(std::string(part.maker) + " no longer has " + part.file + " (HTTP " + std::to_string(status) + "): " + part.url);
            if (attempt == 3)
               throw BuildError(its + " could not be fetched: " + (error.empty() ? "HTTP " + std::to_string(status) : error) + ".");
         }
         verify(i);
         say(what + ": " + its + " (" + (part.size < 1048576 ? std::to_string((part.size + 512) / 1024) + " KB)" : std::to_string((part.size + 524288) / 1048576) + " MB)"));
      }
   }
   return data;
}

// What the disk gets out of a kit's files (KitPart's kinds, sets.h), by its path below the kit's folder; the packages go
// in `site`. Nothing is run: the installers, VPMU's Python for Linux and the packages are read in memory, each let go
// once it is unpacked. `taken`: each file's paths, in the kit's order
std::map<std::string, Bytes> Builder::unpack_kit(const std::vector<KitPart>& kit_parts, std::vector<Bytes>& data, const std::string& site,
   std::vector<std::vector<std::string>>* taken)
{
   if (taken)
      taken->assign(kit_parts.size(), {});
   size_t at_part = 0;
   std::map<std::string, Bytes> out;
   // (packages of one name space each bring its __init__.py: the same file)
   const auto put = [&out, taken, &at_part](const std::string& path, Bytes b, const char* from) {
      if (taken)
         (*taken)[at_part].push_back(path);
      const auto was = out.find(path);
      if (was == out.end())
         out.emplace(path, std::move(b));
      else if (was->second != b)
         throw BuildError(path + " comes from two of the files Python is made of (" + from + " and another).");
   };
   for (size_t i = 0; i < kit_parts.size(); i++)
   {
      check();
      const KitPart& part = kit_parts[i];
      at_part = i;
      stage("Unpacking " + std::string(part.file), -1);
      if (part.kind == KitPart::python_msi)
      {
         const MsiPackage msi(std::move(data[i]), part.file);
         static const char* const top[] = { "python.exe", "pythonw.exe", "python27.dll", "msvcr90.dll", "Microsoft.VC90.CRT.manifest", "LICENSE.txt" };
         std::vector<std::string> keys;
         for (const MsiFile& f : msi.files())
         {
            const std::string& p = f.path;
            const bool take = p.find('/') == std::string::npos
               ? std::any_of(std::begin(top), std::end(top), [&p](const char* t) { return iequals(p, t); })
               : begins_with_i(p, "DLLs/") || (begins_with_i(p, "Lib/") && !begins_with_i(p, "Lib/idlelib/") && !has_part(p, { "test", "tests" }));
            if (take)
               keys.push_back(f.key);
         }
         msi.extract(keys, [&](const MsiFile& f, Bytes& b) { put(f.path, std::move(b), part.file); }, [this] { check(); });
         for (const char* needed : { "python.exe", "python27.dll", "msvcr90.dll", "Microsoft.VC90.CRT.manifest", "Lib/site.py", "Lib/os.py" })
            if (!out.count(needed))
               throw BuildError(std::string(part.file) + " holds no " + needed + ": it is not the installer VPMU knows.");
         // Python asks for the C runtime of one version (python.exe's and python27.dll's manifests) and its installer
         // puts another beside it; Windows takes a copy beside a program only at the version asked for, unless the
         // program's configuration redirects it (a .config for each: python27.dll's manifest is its resource 2).
         // Where the runtime is installed, Windows' own policy does the same
         const std::string crt = "Microsoft.VC90.CRT", asked = assembly_attribute(out["python27.dll"], crt, "version"),
                           shipped = assembly_attribute(out["Microsoft.VC90.CRT.manifest"], crt, "version"),
                           arch = assembly_attribute(out["Microsoft.VC90.CRT.manifest"], crt, "processorArchitecture"),
                           token = assembly_attribute(out["Microsoft.VC90.CRT.manifest"], crt, "publicKeyToken");
         if (asked.empty() || shipped.empty() || arch.empty() || token.empty())
            throw BuildError(std::string(part.file) + "'s Python does not name its C runtime as VPMU knows it.");
         if (asked != shipped)
         {
            const std::string config = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
               "<!-- VPMU: Python asks for the C runtime " + asked + "; its installer puts " + shipped + " beside it -->\n"
               "<configuration>\n  <windows>\n    <assemblyBinding xmlns=\"urn:schemas-microsoft-com:asm.v1\">\n      <dependentAssembly>\n"
               "        <assemblyIdentity type=\"win32\" name=\"" + crt + "\" processorArchitecture=\"" + arch + "\" publicKeyToken=\"" + token + "\"/>\n"
               "        <bindingRedirect oldVersion=\"" + asked + "\" newVersion=\"" + shipped + "\"/>\n"
               "      </dependentAssembly>\n    </assemblyBinding>\n  </windows>\n</configuration>\n";
            for (const char* name : { "python.exe.config", "pythonw.exe.config", "python27.dll.2.config" })
               put(name, Bytes(config.begin(), config.end()), "VPMU");
         }
         continue;
      }
      if (part.kind == KitPart::python3_msi)
      {
         // a package of Python 3's installer: every file of it
         const MsiPackage msi(std::move(data[i]), part.file);
         std::vector<std::string> keys;
         for (const MsiFile& f : msi.files())
         {
            if (package_path(f.path).empty())
               throw BuildError(std::string(part.file) + " holds " + f.path + ", a file outside its folder: it is not the file VPMU knows.");
            keys.push_back(f.key);
         }
         msi.extract(keys, [&](const MsiFile& f, Bytes& b) { put(f.path, std::move(b), part.file); }, [this] { check(); });
         continue;
      }
      if (part.kind == KitPart::python_embed)
      {
         // python.org's embeddable Python for Windows: its files as the zip holds them (its own library in
         // python3XX.zip; the packages go in Lib/site-packages, which the library's host puts on its path)
         auto blob = std::make_shared<const Bytes>(std::move(data[i]));
         const auto open = [blob]() -> std::unique_ptr<Stream> { return std::make_unique<MemoryStream>(blob); };
         std::vector<ZipMember> members;
         {
            const std::unique_ptr<Stream> s = open();
            members = list_zip(*s, static_cast<int64_t>(blob->size()), part.file);
         }
         for (const ZipMember& m : members)
         {
            const std::string p = package_path(m.name);
            if (p.empty())
               throw BuildError(std::string(part.file) + " holds " + m.name + ", a file outside its folder: it is not the file VPMU knows.");
            if (p.back() != '/')
               put(p, read_zip_member(open, m, part.file), part.file);
         }
         for (const char* needed : { "python.exe", "python3.dll", "LICENSE.txt" })
            if (!out.count(needed))
               throw BuildError(std::string(part.file) + " holds no " + needed + ": it is not the file VPMU knows.");
         continue;
      }
      if (part.kind == KitPart::python_zip)
      {
         // VPMU's own build of Python: its folder as it is
         auto blob = std::make_shared<const Bytes>(std::move(data[i]));
         const auto open = [blob]() -> std::unique_ptr<Stream> { return std::make_unique<MemoryStream>(blob); };
         std::vector<ZipMember> members;
         {
            const std::unique_ptr<Stream> s = open();
            members = list_zip(*s, static_cast<int64_t>(blob->size()), part.file);
         }
         for (const ZipMember& m : members)
         {
            const std::string p = package_path(m.name);
            if (p.empty())
               throw BuildError(std::string(part.file) + " holds " + m.name + ", a file outside its folder: it is not the file VPMU knows.");
            put(p, read_zip_member(open, m, part.file), part.file);
         }
         // `site` is lib/python<version>/site-packages/ of the Python the kit is for
         const std::string python = site.substr(0, site.find("/site-packages/")).substr(site.find('/') + 1), lib = "lib/" + python + "/";
         for (const std::string& needed : { "bin/" + python, lib + "os.py", lib + "site.py", std::string("LICENSE.txt") })
            if (!out.count(needed))
               throw BuildError(std::string(part.file) + " holds no " + needed + ": it is not the file VPMU knows.");
         continue;
      }
      if (part.kind == KitPart::sdl_wheel)
      {
         // pysdl2-dll's libraries: SDL2's own under the names PySDL2 loads (libSDL2-2.0.so; the others then find
         // it by its own name, libSDL2-2.0.so.0, as it is loaded already), the rest under their own names
         auto blob = std::make_shared<const Bytes>(std::move(data[i]));
         const auto open = [blob]() -> std::unique_ptr<Stream> { return std::make_unique<MemoryStream>(blob); };
         std::vector<ZipMember> members;
         {
            const std::unique_ptr<Stream> s = open();
            members = list_zip(*s, static_cast<int64_t>(blob->size()), part.file);
         }
         const std::string project = std::string(part.file).substr(0, std::string(part.file).find('-'));
         bool sdl2 = false;
         for (const ZipMember& m : members)
         {
            const std::string p = package_path(m.name);
            const size_t slash = p.rfind('/');
            if (p.empty() || slash == std::string::npos)
               continue;
            const std::string folder = p.substr(0, slash), name = p.substr(slash + 1);
            if (ends_with_i(folder, ".dist-info") && begins_with_i(name, "LICENSE"))
               put("sdl2/licences/" + project + "-" + name, read_zip_member(open, m, part.file), part.file);
            else if (ends_with_i(folder, "/dll") && name.find(".so") != std::string::npos)
            {
               Bytes b = read_zip_member(open, m, part.file);
               std::string as = elf_soname(b);
               if (as.empty())
                  throw BuildError(std::string(part.file) + "'s " + name + " is no library VPMU knows.");
               // libSDL2-2.0.so.0, libSDL2_image-2.0.so.0...: PySDL2 looks for lib<name>.so
               const size_t so = as.find(".so.");
               if (begins_with_i(as, "libSDL2") && so != std::string::npos)
                  as = as.substr(0, so + 3);
               sdl2 |= as == "libSDL2-2.0.so";
               put("sdl2/" + as, std::move(b), part.file);
            }
         }
         if (!sdl2)
            throw BuildError(std::string(part.file) + " holds no SDL2 library: it is not the file VPMU knows.");
         continue;
      }
      if (part.kind == KitPart::wheel || part.kind == KitPart::sdl || part.kind == KitPart::wheel_data || part.kind == KitPart::wheel_modules)
      {
         auto blob = std::make_shared<const Bytes>(std::move(data[i]));
         const auto open = [blob]() -> std::unique_ptr<Stream> { return std::make_unique<MemoryStream>(blob); };
         std::vector<ZipMember> members;
         {
            const std::unique_ptr<Stream> s = open();
            members = list_zip(*s, static_cast<int64_t>(blob->size()), part.file);
         }
         const std::string project = std::string(part.file).substr(0, std::string(part.file).find('-'));
         for (const ZipMember& m : members)
         {
            const std::string p = package_path(m.name);
            if (p.empty())
               throw BuildError(std::string(part.file) + " holds " + m.name + ", a file outside its folder: it is not the file VPMU knows.");
            std::string to;
            if (part.kind == KitPart::wheel)
            {
               if (!ends_with_i(p.substr(0, p.find('/')), ".data"))
                  to = site + p;
            }
            else if (part.kind == KitPart::wheel_modules)
            {
               if (ends_with_i(p, ".pyd"))
                  to = site + p;
            }
            else if (part.kind == KitPart::wheel_data)
            {
               // <package>.data/<where>/...: where pip puts the rest; its scripts start a program from a command line
               const size_t top = p.find('/'), below = top == std::string::npos ? top : p.find('/', top + 1);
               if (p.back() == '/')
                  continue;
               if (!ends_with_i(p.substr(0, top), ".data"))
                  to = site + p;
               else
               {
                  const std::string where = below == std::string::npos ? std::string() : p.substr(top + 1, below - top - 1);
                  if (where == "data")
                     to = p.substr(below + 1);
                  else if (where == "purelib" || where == "platlib")
                     to = site + p.substr(below + 1);
                  else if (where != "scripts")
                     throw BuildError(std::string(part.file) + " holds " + p + ", which VPMU does not know where to put.");
               }
            }
            else if (p.find('/') == std::string::npos && ends_with_i(p, ".dll"))
               to = "sdl2/" + p;
            else if (p.find('/') == std::string::npos && ends_with_i(p, ".txt"))
               to = "sdl2/licences/" + project + "-" + p;
            if (!to.empty())
               put(to, read_zip_member(open, m, part.file), part.file);
         }
         continue;
      }
      // a source package: the folder or file it is for, and its licence
      auto tar = std::make_shared<const Bytes>(gunzip(data[i], part.file));
      const std::vector<TarEntry> entries = list_tar_of([tar] { return std::make_unique<ForwardReader>(std::make_unique<MemoryStream>(tar)); }, part.file,
         [this] { check(); }, [](const std::string&) {}, "a source package (a gzipped tar)");
      const std::string take = part.take ? part.take : "", licence = part.licence ? part.licence : "";
      if (part.kind == KitPart::sdist_package)
      {
         // the package's top folder is the module itself (ruamel.yaml-0.15.100/*.py: ruamel/yaml/)
         bool its = false;
         for (const TarEntry& e : entries)
         {
            const std::string p = package_path(e.name);
            const size_t slash = p.find('/');
            if (p.empty() || p.back() == '/' || slash == std::string::npos || e.at < 0)
               continue;
            if (e.size < 0 || static_cast<uint64_t>(e.at + e.size) > tar->size())
               throw BuildError(std::string(part.file) + " ends early: it is not the file VPMU knows.");
            const std::string top = p.substr(0, slash), rel = p.substr(slash + 1);
            const size_t below = rel.find('/');
            std::string to;
            if (below == std::string::npos && ends_with_i(rel, ".py") && rel != "setup.py")
               to = take + "/" + rel;
            else if (below != std::string::npos && ends_with_i(rel.substr(0, below), ".egg-info"))
               to = rel;
            else if (!licence.empty() && rel == licence)
               to = "licences/" + top.substr(0, top.rfind('-')) + "-" + rel;
            else
               continue;
            its |= to == take + "/__init__.py";
            put(site + to, Bytes(tar->begin() + static_cast<std::ptrdiff_t>(e.at), tar->begin() + static_cast<std::ptrdiff_t>(e.at + e.size)), part.file);
         }
         if (!its)
            throw BuildError(std::string(part.file) + " holds no " + take + ": it is not the file VPMU knows.");
         continue;
      }
      if (part.kind == KitPart::sdist_folders)
      {
         // the folders `take` names, whole; the licence under the package's name (mpf-mc-0.57.0: mpf-mc)
         std::map<std::string, int> folders;
         std::istringstream names(take);
         for (std::string f; names >> f;)
            folders[f] = 0;
         for (const TarEntry& e : entries)
         {
            const std::string p = package_path(e.name);
            const size_t slash = p.find('/');
            if (p.empty() || p.back() == '/' || slash == std::string::npos || e.at < 0)
               continue;
            if (e.size < 0 || static_cast<uint64_t>(e.at + e.size) > tar->size())
               throw BuildError(std::string(part.file) + " ends early: it is not the file VPMU knows.");
            const std::string top = p.substr(0, slash), rel = p.substr(slash + 1);
            const auto folder = folders.find(rel.substr(0, rel.find('/')));
            const bool its = folder != folders.end() && rel.find('/') != std::string::npos;
            if (!its && (licence.empty() || rel != licence))
               continue;
            if (its)
               folder->second++;
            put(site + (its ? rel : "licences/" + top.substr(0, top.rfind('-')) + "-" + rel),
               Bytes(tar->begin() + static_cast<std::ptrdiff_t>(e.at), tar->begin() + static_cast<std::ptrdiff_t>(e.at + e.size)), part.file);
         }
         for (const auto& [f, n] : folders)
            if (n == 0)
               throw BuildError(std::string(part.file) + " holds no " + f + ": it is not the file VPMU knows.");
         continue;
      }
      bool took = false;
      for (const TarEntry& e : entries)
      {
         const std::string p = package_path(e.name);
         const size_t slash = p.find('/');
         if (p.empty() || slash == std::string::npos)
            continue;
         const std::string top = p.substr(0, slash), rel = p.substr(slash + 1);
         if (e.at < 0 || e.size < 0 || static_cast<uint64_t>(e.at + e.size) > tar->size())
            throw BuildError(std::string(part.file) + " ends early: it is not the file VPMU knows.");
         const Bytes bytes(tar->begin() + static_cast<std::ptrdiff_t>(e.at), tar->begin() + static_cast<std::ptrdiff_t>(e.at + e.size));
         if ((rel == take || rel.rfind(take + "/", 0) == 0) && !has_part(rel, { "test", "tests" }))
         {
            put(site + rel, bytes, part.file);
            took = true;
         }
         else if (!licence.empty() && rel == licence)
            put(site + "licences/" + top.substr(0, top.find('-')) + "-" + rel.substr(rel.rfind('/') + 1), bytes, part.file);
      }
      if (!took)
         throw BuildError(std::string(part.file) + " holds no " + take + ": it is not the file VPMU knows.");
   }
   return out;
}

// A P-ROC game's Python, its files by their paths below its folder (KitPart, sets.h; for the system the build runs on),
// out of these parts of its kit (kit_files_of, unpack_kit)
std::vector<PlayerFile> Builder::python_kit_of(const std::string& game, const std::vector<KitPart>& kit_parts, const std::vector<fs::path>& given,
   const fs::path& package, const std::string& version)
{
#ifdef _WIN32
   const char* const kept = "once, in its own folder, for every game that runs on them";
   const std::string site = "Lib/site-packages/";
#else
   const char* const kept = "only in the set";
   const std::string site = "lib/python" + version + "/site-packages/";
#endif
   std::vector<Bytes> data = kit_files_of("Python", kit_parts, given, package,
      [&](const std::vector<const KitPart*>& missing, int64_t bytes) {
         std::string files;
         for (const KitPart* part : missing)
            files += std::string(files.empty() ? "" : ", ") + part->file + " (" + part->maker + ")";
         return game + " runs on Python " + version + " and the packages it imports, which VPMU does not ship: " + files + ", "
            + std::to_string((bytes + 524288) / 1048576) + " MB in all. VPMU fetches them from their makers and keeps what it takes of them "
            + kept + ". Fetch them now?";
      },
      game + " runs on Python " + version + " and the packages it imports, which VPMU does not ship. "
         "Agree to fetch them from their makers when the builder asks, or download them yourself and put them beside " + as_chosen("the update") + ":");
   std::map<std::string, Bytes> out = unpack_kit(kit_parts, data, site);
   std::vector<PlayerFile> files;
   int64_t bytes = 0;
   for (auto& [path, b] : out)
   {
      bytes += static_cast<int64_t>(b.size());
      files.push_back({ path, std::move(b) });
   }
#ifdef _WIN32
   const char* const system = "Windows";
#else
   const char* const system = "Linux";
#endif
   say("Python " + version + " for " + system + ": " + std::to_string(files.size()) + " files, " + std::to_string((bytes + 524288) / 1048576) + " MB, out of "
      + std::to_string(kit_parts.size()) + " files from their makers");
   return files;
}

// The game's folder in its set: game/<folder>/, or game/ for an update that is the cabinet's /game itself (folder "")
static std::string proc_folder(const ProcGame& g)
{
   return *g.folder ? std::string("game/") + g.folder + "/" : std::string("game/");
}

// Where the game's Python goes beside VPMU: python_dir (python/: Python 2.7), or python<version>/ beside it for a game
// made for another (python3.14/)
fs::path Builder::python_dir_of(const ProcGame& game) const
{
   if (!game.python || python_dir.empty())
      return python_dir;
   return python_dir.parent_path() / path_u8(std::string("python") + game.python);
}

#if defined(__APPLE__) && VPMU_MACOS_TANK_BUILD
namespace {
bool macos_python_executable(const fs::path& dir)
{
   const fs::path python = dir / "bin/python";
   std::error_code ec;
   const fs::file_status incomplete = fs::symlink_status(dir / ".vpmu-python-incomplete", ec);
   if ((!ec && (fs::exists(incomplete) || fs::is_symlink(incomplete)))
         || (ec && ec != std::errc::no_such_file_or_directory))
      return false;
   ec.clear();
   return fs::is_regular_file(python, ec) && !ec && ::access(u8(python).c_str(), X_OK) == 0;
}
}

void Builder::install_macos_tank_python()
{
   if (python_dir.empty())
   {
      say("Experimental macOS set construction: the game needs the separate macOS test runtime; no plugin folder was supplied.");
      return;
   }
   const fs::path dir = python_dir.parent_path() / "python3.14";
   std::error_code ec;
   if (macos_python_executable(dir))
   {
      say("An existing Python executable is beside VPMU and was left unchanged (its modules were not checked): " + u8(dir));
      return;
   }
   ec.clear();
   const fs::file_status existing = fs::symlink_status(dir, ec);
   if (ec && ec != std::errc::no_such_file_or_directory)
      throw BuildError("Cannot inspect the existing Python folder: " + ec.message());
   if (fs::exists(existing) || fs::is_symlink(existing))
      throw BuildError("The existing Python folder is incomplete and was not changed: " + u8(dir));
   if (plat::cpu() != "arm64")
      throw BuildError("The experimental macOS Python runtime is available for Apple Silicon only.");

   if (!may_download || !may_download("Galactic Tank Force needs Python 3.14 and its modules. Download the pinned macOS runtime "
         "from Astral and PyYAML/oscpy from PyPI (about 24 MB) and install it beside the VPMU plugin? "
         "FFmpeg 9 with libvpx is still required separately."))
      throw BuildError("Python 3.14 was not installed; agree to the download to set it up beside VPMU.");
   check();
   stage("Installing Python 3.14 for macOS", -1);
#if defined(VPMU_MACOS_RUNTIME_TEST)
   if (test_macos_python_install)
      test_macos_python_install(dir);
   else
#endif
   {
      const fs::path exe = plat::exe_path();
      const fs::path installer = exe.parent_path().parent_path() / "Resources" / "install-python314-macos.sh";
      if (exe.empty() || !fs::is_regular_file(installer, ec))
         throw BuildError("The macOS Python installer is missing from the VPMU app; reinstall the experimental app.");
      int code = 0;
      std::string why;
      if (!plat::spawn({ "/bin/bash", u8(installer), u8(dir) }, true, &code, why) || code != 0)
         throw BuildError("The macOS Python installer failed" + (why.empty() ? std::string() : ": " + why)
            + "; an incomplete folder, if present, was left in " + u8(dir) + ".");
   }
   check();
   if (!macos_python_executable(dir))
      throw BuildError("The macOS Python installer did not produce bin/python in " + u8(dir));
   say("Python 3.14 for macOS is installed beside VPMU: " + u8(dir));
}
#endif

// What VPMU installs beside itself for the game is there: its Python with the game's parts, Unity's player of the
// game's version. True where this build installs none (no folder given, or a system whose sets hold their own)
bool Builder::runs_already([[maybe_unused]] const ProcGame& game) const
{
#if defined(__APPLE__) && VPMU_MACOS_TANK_BUILD
   if (!python_dir.empty() && std::string(game.set) == "tank_260727b")
   {
      return macos_python_executable(python_dir.parent_path() / "python3.14");
   }
   return true;
#elif !defined(_WIN32)
   return true;
#else
   if (!python_dir.empty() && !(game.kit.empty() && game.more_kit.empty()))
   {
      const Installed python(python_dir_of(game), "vpmu-python.txt");
      const std::set<std::string> parts = python.of("part");
      if (!python.all_there())
         return false;
      for (const std::span<const KitPart>& kit : { game.kit, game.more_kit })
         for (const KitPart& k : kit)
            if (!parts.count(k.sha256))
               return false;
   }
   if (game.maker_pinmame && !pinmame_dir.empty())
   {
      const std::string path = proc_folder(game) + game.maker_pinmame;
      for (const KnownFile& rom : game.roms)
         if (rom.name == path && !Installed(pinmame_dir / hex8(rom.crc), "vpmu-pinmame.txt").all_there())
            return false;
   }
   return !game.unity || unity_dir.empty() || Installed(unity_dir / path_u8(game.unity), "vpmu-unity.txt").all_there();
#endif
}

#ifndef _WIN32
// What the log says of a game whose menu runs the maker's own PinMAME, a Windows program (ProcGame::maker_pinmame)
static std::string original_game_here(const ProcGame& game)
{
   return std::string("The original game in ") + game.name + "'s menu is played by VPX's own PinMAME on this system: leave VPX's PinMAME "
      "plugin on. (The maker's PinMAME, which plays it on Windows, is a Windows program.)";
}
#endif

// The maker's own PinMAME, for a game whose menu runs it (ProcGame::maker_pinmame: Bride of Pinbot 2.0's, for the
// 1991 game), installed once in pinmame_dir/<its CRC>/ with VPMU's 32-bit stand-in for the USB chip's library beside
// it (FTD2XX.dll: the program loads it from its own folder before any other), in no set: the library's host runs it
// from there with the game's own command line. Its record, vpmu-pinmame.txt. Windows only (the program is Windows's):
// elsewhere the host's own PinMAME plays the original game (original_game_here; src/proc/proc_original.h)
void Builder::install_maker_pinmame(const ProcGame& game, const Bytes& program)
{
   if (!game.maker_pinmame)
      return;
   const std::string name = file_name_of(game.maker_pinmame);
   const std::string what = std::string(game.name) + "'s PinMAME";
   if (pinmame_dir.empty())
   {
      say(std::string(game.name) + "'s menu runs the maker's PinMAME (" + name + ") for the original game, which goes beside VPMU: this build "
         "installed none (it was given no VPMU folder), and the menu's original game does not start until a build does (Add a game).");
      return;
   }
   const fs::path stand_in = pinmame_dir.parent_path() / "ftd2xx32.dll";
   Bytes ftd2xx;
   {
      std::ifstream in(stand_in, std::ios::binary);
      ftd2xx.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
   }
   if (ftd2xx.empty())
   {
      say(std::string(game.name) + "'s menu runs the maker's PinMAME for the original game, which needs VPMU's 32-bit stand-in for the USB "
         "chip's library, " + u8(stand_in) + ": it is not there, so the PinMAME is not installed and the menu's original game does not start. "
         "Install VPMU again (its package has it), then build again.");
      return;
   }
   const uint32_t crc = static_cast<uint32_t>(crc32(0L, program.data(), static_cast<uInt>(program.size())));
   const char* const record_name = "vpmu-pinmame.txt";
   const Installed had(pinmame_dir / hex8(crc), record_name);
   const std::string record = "# " + std::string(game.name) + "'s own PinMAME, out of its set, with VPMU's 32-bit stand-in for the USB chip's "
                              "library (FTD2XX.dll), put here by VPMU's ROM builder: the game's menu runs it for the original game. VPMU "
                              "writes this file.\n"
                              "# file <SHA-256> <size> <path>: a file VPMU put here\n";
   install_files(had, record_name, record, { { name, program }, { "FTD2XX.dll", ftd2xx } }, what, what + " for Windows");
}

// VPMU's Python, installed once in python_dir for every game that runs on it and in no set. Its record,
// vpmu-python.txt, lists the parts of the kit it is made of and every file VPMU put there. A game whose parts the
// record has, each file there at its size, needs nothing. Else the record's parts and the game's are put together again
// (python_kit_of) and each file that is not as made is written; a file of the record no longer made is removed. The
// record goes first and comes back last: a build stopped halfway leaves none, and the next one looks at every file
// again. Windows only: a set made on Linux holds its Python (build_proc)
void Builder::install_python(const ProcGame& game, const std::vector<fs::path>& given, const fs::path& package)
{
   std::vector<KitPart> parts(game.kit.begin(), game.kit.end());   // kit, then more_kit
   parts.insert(parts.end(), game.more_kit.begin(), game.more_kit.end());
   if (parts.empty())
      return;   // a game that runs on no Python (one under VPMU's ELF host)
   const std::string version = game.python ? game.python : "2.7";
   const fs::path dir = python_dir_of(game);
   if (python_dir.empty())
   {
      say(std::string(game.name) + " runs on VPMU's Python, which goes beside VPMU: this build installed none (it was given no VPMU folder), "
         "and the game does not start until a build does (Add a game, or VPMU --build with --python <VPMU's folder>/python).");
      return;
   }
   const char* const record_name = "vpmu-python.txt";
   const Installed had(dir, record_name);
   const std::set<std::string> had_parts = had.of("part");   // by SHA-256
   const bool whole = had.all_there()
      && std::all_of(parts.begin(), parts.end(), [&had_parts](const KitPart& k) { return had_parts.count(k.sha256) > 0; });
   if (whole)
   {
      say(std::string(game.name) + " runs on VPMU's Python, which has what it needs: " + u8(dir) + " (" + std::to_string(had.files.size())
         + " files)");
      return;
   }
   // the parts the record has besides the game's stay: the Python of every game built before that runs on this one
   for (const std::string& sha : had_parts)
      for (size_t g = 0; g < proc_game_count; g++)
      {
         if (python_dir_of(proc_games[g]) != dir)
            continue;
         for (const std::span<const KitPart>& kit : { proc_games[g].kit, proc_games[g].more_kit })
            for (const KitPart& k : kit)
               if (k.sha256 == sha && std::none_of(parts.begin(), parts.end(), [&k](const KitPart& p) { return std::strcmp(p.sha256, k.sha256) == 0; }))
                  parts.push_back(k);
      }
   std::vector<PlayerFile> files = python_kit_of(game.name, parts, given, package, version);

   std::sort(parts.begin(), parts.end(), [](const KitPart& a, const KitPart& b) { return std::strcmp(a.file, b.file) < 0; });
   std::string record = "# VPMU's Python " + version + " for Windows, installed by VPMU's ROM builder for the games that run on it. VPMU writes this file.\n"
                        "# part <SHA-256> <file>: a file it is made of, from its maker. file <SHA-256> <size> <path>: a file VPMU put here\n";
   for (const KitPart& k : parts)
      record += std::string("part ") + k.sha256 + " " + k.file + "\n";
   install_files(had, record_name, record, files, "VPMU's Python", "VPMU's Python " + version + " for Windows");
}

const MpfKit* Builder::mpf_kit_of(const MpfGame& game) const
{
   for (const MpfKit& k : mpf_kit_rows)
      if (std::string(game.mpf) == k.version)
         return &k;
   return nullptr;
}

// What runs the game (MpfKit) is beside VPMU: made of the kit's files as this build knows them, each file of it there
bool Builder::has_mpf(const MpfGame& game) const
{
   const MpfKit* kit = mpf_kit_of(game);
   if (!kit || mpf_dir.empty())
      return false;
   const Installed had(mpf_dir / path_u8(kit->version), "vpmu-mpf.txt");
   const std::set<std::string> parts = had.of("part");
   return std::all_of(kit->parts, kit->parts + kit->part_count, [&parts](const KitPart& p) { return parts.count(p.sha256) > 0; }) && had.all_there();
}

// "a", "a and b", "a, b and c"
static std::string in_a_row(const std::vector<std::string>& words)
{
   std::string s;
   for (size_t i = 0; i < words.size(); i++)
      s += (i == 0 ? "" : i + 1 == words.size() ? " and " : ", ") + words[i];
   return s;
}

// a file of a program, no licence's text, whatever its name
static const char* const code_endings[] = { ".py", ".pyc", ".pyd", ".pyi", ".dll", ".exe", ".pdb", ".h", ".json" };

// licences.txt, VPMU's list of the licences in a kit's folder: first the parts under the GNU GPL, then every file the
// kit is made of, its licence as its maker states it and where its text is (`taken`: each file's paths in the folder)
static std::string kit_licences(const MpfKit& kit, const std::vector<std::vector<std::string>>& taken)
{
   std::string gpl, texts, all;
   for (size_t i = 0; i < kit.part_count; i++)
   {
      const KitPart& part = kit.parts[i];
      std::set<std::string> where;
      for (const std::string& path : taken[i])
      {
         const std::string name = file_name_of(path);
         const size_t dot = name.rfind('.');
         const std::string end = dot == std::string::npos ? std::string() : name.substr(dot);
         if (std::any_of(std::begin(code_endings), std::end(code_endings), [&end](const char* e) { return iequals(end, e); }))
            continue;
         for (const char* version : { "2", "3" })
            if (name.rfind(std::string("GPL-") + version, 0) == 0 && texts.find(std::string("Version ") + version) == std::string::npos)
               texts += std::string("Version ") + version + "'s text: " + path + "\n";
         const size_t folder = path.find("/licenses/");
         if (folder != std::string::npos)
            where.insert(path.substr(0, folder + 10));
         else if (begins_with_i(name, "licen") || begins_with_i(name, "copying") || path.find("/licences/") != std::string::npos)
            where.insert(path);
      }
      if (part.gpl)
         gpl += std::string("- ") + part.gpl + "\n  in " + part.file + "\n";
      all += std::string("- ") + part.file + " (" + part.maker + ", " + std::to_string(part.size) + " bytes)\n  Licence: "
         + (part.terms ? part.terms : "see its maker's page") + "\n";
      for (const std::string& w : where)
         all += "  Text: " + w + "\n";
      if (part.licence_url)
         all += std::string(where.empty() ? "  Its file holds no licence text. Text: " : "  Text: ") + part.licence_url + "\n";
      all += std::string("  From: ") + part.url + "\n  SHA-256: " + part.sha256 + "\n";
   }
   std::string s = std::string("The licences of what is in this folder\n\n") + kit.made_of + ".\n\n"
      "VPMU's ROM builder put this folder together out of the files below, each as its maker publishes it and checked by its\n"
      "SHA-256. No part of them comes with VPMU. Each belongs to its makers, under the licence given here.\n\n";
   if (!gpl.empty())
      s += "Under the GNU General Public License (GPL)\n\n" + gpl + texts + "\n";
   return s + "The files\n\n" + all;
}

// What runs an MPF game (MpfKit, sets.h), installed once in mpf_dir/<MPF's version>/ for every game of that MPF and in no
// set (the library looks for it there). Its record, vpmu-mpf.txt, lists the files it is made of and every file VPMU put
// there; a kit whose record and files are as this build makes them needs nothing. All of it is fetched and checked
// before anything there is written: a download that fails leaves the folder as it was
void Builder::install_mpf(const MpfGame& game, const std::vector<fs::path>& given, const fs::path& update)
{
   const std::string what = std::string("MPF ") + game.mpf;
   if (mpf_dir.empty())
   {
      say(std::string(game.name) + " runs on " + what + ", which goes beside VPMU: this build installed none (it was given no VPMU folder), and "
         "the game does not start until a build does (Add a game, or VPMU --build with --mpf <VPMU's folder>/mpf).");
      return;
   }
   const MpfKit* kit = mpf_kit_of(game);
   if (!kit)
      throw BuildError(std::string(game.name) + " runs on " + what + ", which VPMU does not know yet.");
   const char* const record_name = "vpmu-mpf.txt";
   const Installed had(mpf_dir / path_u8(kit->version), record_name);
   if (has_mpf(game))
   {
      say(std::string(game.name) + " runs on " + what + ", which VPMU has: " + u8(had.dir) + " (" + std::to_string(had.files.size()) + " files)");
      return;
   }
   if (had.files.empty())
   {
      std::error_code ec;
      fs::path at = fs::absolute(had.dir, ec);
      while (!fs::exists(at, ec) && at != at.parent_path())
         at = at.parent_path();
      const fs::space_info room = fs::space(at, ec);
      if (!ec && room.available < static_cast<uintmax_t>(kit->bytes))
         throw BuildError(std::string(game.name) + " runs on " + what + ", which takes about " + mb(kit->bytes) + " MB in " + u8(had.dir) + ": there are "
            + mb(static_cast<int64_t>(room.available)) + " MB free.");
   }
   const std::vector<KitPart> parts(kit->parts, kit->parts + kit->part_count);
   std::vector<Bytes> data = kit_files_of("MPF", parts, given, update,
      [&](const std::vector<const KitPart*>& missing, int64_t bytes) {
         std::vector<std::string> makers;
         std::string gpl;
         for (const KitPart* part : missing)
         {
            if (std::find(makers.begin(), makers.end(), part->maker) == makers.end())
               makers.push_back(part->maker);
            if (part->gpl)
               gpl += std::string(gpl.empty() ? "" : "; ") + part->gpl;
         }
         return std::string(game.name) + " runs on the Mission Pinball Framework (MPF), which VPMU does not ship: " + kit->made_of
            + ". VPMU fetches what it is made of from " + in_a_row(makers) + ", as its makers publish it: " + std::to_string(missing.size())
            + (missing.size() == 1 ? " file, " : " files, ") + mb(bytes + 524288) + " MB in all. It takes about " + mb(kit->bytes)
            + " MB in VPMU's own folder, once, for every game that runs on it. "
            + (gpl.empty() ? std::string() : "Some parts are under the GNU GPL: " + gpl + ". ")
            + "Every part's licence is listed there, in licences.txt. Fetch them now?";
      },
      std::string(game.name) + " runs on MPF (" + kit->made_of + "), which VPMU does not ship. Agree to fetch it from its makers when the builder asks, "
         "or download these yourself and put them beside " + as_chosen("the update") + ":");
   std::vector<std::vector<std::string>> taken;
   std::map<std::string, Bytes> out = unpack_kit(parts, data, "Lib/site-packages/", &taken);
   if (!out.count("python.exe"))
      throw BuildError("The files " + what + " is made of hold no python.exe: they are not those VPMU knows.");
   const std::string licences = kit_licences(*kit, taken);
   out["licences.txt"] = Bytes(licences.begin(), licences.end());
   std::vector<PlayerFile> files;
   for (auto& [path, b] : out)
      files.push_back({ path, std::move(b) });
   std::string record = "# " + what + " for Windows (" + kit->made_of + "), put together by VPMU's ROM builder for the games that run on it. VPMU "
                        "writes this file.\n"
                        "# part <SHA-256> <file>: a file it is made of, from its maker. file <SHA-256> <size> <path>: a file VPMU put here\n";
   for (const KitPart& p : parts)
      record += std::string("part ") + p.sha256 + " " + p.file + "\n";
   install_files(had, record_name, record, files, what, what + " for Windows");
}

static std::string ascii_lower(std::string s)
{
   for (char& c : s)
      if (c >= 'A' && c <= 'Z')
         c = static_cast<char>(c - 'A' + 'a');
   return s;
}

// A ROM the build makes out of the game's PyInstaller program (a script, a module), not one the update holds
static bool proc_rom_of_program(const ProcGame& g, const std::string& name)
{
   return g.program && (name.size() > 3 && (name.compare(name.size() - 3, 3, ".py") == 0 || name.compare(name.size() - 4, 4, ".pyc") == 0));
}

// The P-ROC game whose ROMs (sizes and CRCs) an update's directory lists, by their paths below its code folder (below
// its own folder in the zip, for Dutch Pinball's); those the build makes of the game's program are checked as it writes.
// A game whose set is its installer image's root file system (ProcImage) by those of its ROMs the update holds, at
// least one: the others come from the image, and are checked as the set is written
static const ProcGame* proc_game_listed(const std::map<std::string, const ZipMember*>& code)
{
   for (size_t i = 0; i < proc_game_count; i++)
   {
      const ProcGame& g = proc_games[i];
      const std::string prefix = proc_folder(g);
      const std::string in_zip = g.update_folder ? std::string(g.update_folder) + "/" : std::string();
      if (g.image)
      {
         const std::string to = std::string("game/") + g.folder + g.image->update_to + "/";
         int held = 0;
         const bool agree = std::all_of(g.roms.begin(), g.roms.end(), [&code, &to, &in_zip, &held](const KnownFile& rom) {
            const std::string name = rom.name;
            if (name.rfind(to, 0) != 0)
               return true;
            const auto it = code.find(in_zip + name.substr(to.size()));
            if (it == code.end())
               return true;
            held++;
            return it->second->size == rom.size && it->second->crc == rom.crc;
         });
         if (agree && held > 0)
            return &g;
         continue;
      }
      if (std::all_of(g.roms.begin(), g.roms.end(), [&code, &prefix, &in_zip, &g](const KnownFile& rom) {
             const std::string name = rom.name;
             if (name.rfind(prefix, 0) != 0)
                return false;
             if (proc_rom_of_program(g, name))
                return true;
             const auto it = code.find(in_zip + name.substr(prefix.size()));
             return it != code.end() && it->second->size == rom.size && it->second->crc == rom.crc;
          })
          && (!g.program || code.count(in_zip + g.program)))
         return &g;
   }
   return nullptr;
}

// A copy of a cabinet's /game (Dutch Pinball's): the assets the set takes from it besides the update's, in the order
// they win: the version folder's (a folder holding the program and assets/: what the earlier updates brought, carried
// forward; the newest, the one whose delta lists the most updates, when there are several), then the shared ones (an
// assets/ folder beside no program: the cabinet's /game/assets), which the game reads as ../assets. Each as
// (its path below assets/, the member)
static std::vector<std::pair<std::string, const ZipMember*>> proc_cabinet_assets(const ProcGame& g, const std::vector<ZipMember>& members,
   std::function<std::unique_ptr<Stream>()> open, const std::string& file, std::string& version_folder)
{
   std::map<std::string, const ZipMember*> by_path;
   for (const ZipMember& m : members)
      if (const std::string p = package_path(m.name); !p.empty() && p.back() != '/')
         by_path.emplace(p, &m);
   // where a path's first folder named assets begins: its parent is "" or "game/" or "1.12/"
   const auto assets_at = [](const std::string& p) {
      for (size_t at = p.find("assets/"); at != std::string::npos; at = p.find("assets/", at + 1))
         if (at == 0 || p[at - 1] == '/')
            return at;
      return std::string::npos;
   };
   std::map<std::string, size_t> versions;   // a version folder, its delta's length
   for (const auto& [p, m] : by_path)
   {
      const size_t at = assets_at(p);
      if (at == std::string::npos)
         continue;
      const std::string parent = p.substr(0, at);
      if (!versions.count(parent) && by_path.count(parent + g.program))
      {
         const auto delta = by_path.find(parent + "delta");
         versions[parent] = delta == by_path.end() ? 0 : read_zip_member(open, *delta->second, file).size();
      }
   }
   if (versions.empty())
      throw BuildError(file + " holds no folder of the game's (its program " + g.program + " and assets/): it is not a copy of a cabinet's /game.");
   version_folder = std::max_element(versions.begin(), versions.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first;
   std::vector<std::pair<std::string, const ZipMember*>> version, shared;
   for (const auto& [p, m] : by_path)
   {
      const size_t at = assets_at(p);
      if (at == std::string::npos)
         continue;
      const std::string parent = p.substr(0, at);
      if (parent == version_folder)
         version.emplace_back(p.substr(at + 7), m);
      else if (!versions.count(parent))
         shared.emplace_back(p.substr(at + 7), m);   // an older version folder's are left: the newest has them all
   }
   if (shared.empty() && g.shared_assets)
      throw BuildError(file + " holds no shared assets (the cabinet's /game/assets): the game's set needs them too.");
   version.insert(version.end(), shared.begin(), shared.end());
   return version;
}

// An update's files by their paths below its code folder. A file the zip holds twice, the same both times (size and
// CRC), is kept once: the cabinet's unzip writes the same bytes twice (Houdini 21.10.25's zip has one such file, Hot
// Wheels 21.10.24's six). Throws for a file outside the folder, or one held twice with different contents
static std::map<std::string, const ZipMember*> proc_code_of(std::vector<ZipMember>& members, const std::string& file)
{
   std::map<std::string, size_t> first;
   std::vector<ZipMember> kept;
   kept.reserve(members.size());
   for (const ZipMember& m : members)
   {
      const std::string path = package_path(m.name);
      if (path.empty())
         throw BuildError(file + " holds " + m.name + ", a file outside the update's folder: it is not an update VPMU takes.");
      const auto it = first.find(path);
      if (it == first.end())
      {
         first.emplace(path, kept.size());
         kept.push_back(m);
      }
      else if (kept[it->second].size != m.size || kept[it->second].crc != m.crc)
         throw BuildError(file + " holds " + m.name + " twice, different each time: VPMU does not choose one.");
   }
   members = std::move(kept);
   std::map<std::string, const ZipMember*> code;
   for (const ZipMember& m : members)
      code.emplace(package_path(m.name), &m);
   return code;
}

const ProcGame* proc_game_of_zip(const fs::path& p)
{
   try
   {
      std::error_code ec;
      const auto length = fs::file_size(p, ec);
      if (ec || length < 22)
         return nullptr;
      std::unique_ptr<Stream> zip = open_file_stream(p);
      std::vector<ZipMember> members = list_zip(*zip, static_cast<int64_t>(length), name_of(p));
      return proc_game_listed(proc_code_of(members, name_of(p)));
   }
   catch (const std::exception&)
   {
      return nullptr;
   }
}

// A file of a P-ROC game's Python (a part of its kit, from its maker), by its name
static bool proc_python_part(const std::string& n)
{
   return std::any_of(proc_games, proc_games + proc_game_count, [&n](const ProcGame& g) {
      return std::any_of(g.kit.begin(), g.kit.end(), [&n](const KitPart& k) { return iequals(n, k.file); })
         || std::any_of(g.more_kit.begin(), g.more_kit.end(), [&n](const KitPart& k) { return iequals(n, k.file); });
   });
}

// A P-ROC game's set made already: the game whose ROMs its directory lists at their paths in the set, their sizes and
// CRCs, else nullptr
static const ProcGame* proc_game_of_set_members(const std::vector<ZipMember>& members)
{
   std::map<std::string, const ZipMember*> by_name;
   for (const ZipMember& m : members)
      by_name.emplace(m.name, &m);
   for (size_t i = 0; i < proc_game_count; i++)
   {
      const ProcGame& g = proc_games[i];
      if (!g.roms.empty() && std::all_of(g.roms.begin(), g.roms.end(), [&by_name](const KnownFile& rom) {
             const auto it = by_name.find(rom.name);
             return it != by_name.end() && it->second->size == rom.size && it->second->crc == rom.crc;
          }))
         return &g;
   }
   return nullptr;
}

const ProcGame* proc_game_of_set(const fs::path& p)
{
   try
   {
      std::error_code ec;
      const auto length = fs::file_size(p, ec);
      if (ec || length < 22)
         return nullptr;
      std::unique_ptr<Stream> zip = open_file_stream(p);
      return proc_game_of_set_members(list_zip(*zip, static_cast<int64_t>(length), name_of(p)));
   }
   catch (const std::exception&)
   {
      return nullptr;
   }
}

// The files `files` names at their paths in a set (after `prefix`), sizes and CRCs: all of them there (by_name: the set's
// directory)
static bool holds_all(const std::map<std::string, const ZipMember*>& by_name, std::span<const KnownFile> files, const std::string& prefix = {})
{
   return std::all_of(files.begin(), files.end(), [&by_name, &prefix](const KnownFile& f) {
      const auto it = by_name.find(prefix + f.name);
      return it != by_name.end() && it->second->size == f.size && it->second->crc == f.crc;
   });
}

// The names of the class library files a Unity game's set holds, directly in a "..._Data/Managed/" folder (the game's
// and a second program's of its own: Scooby-Doo's topper), below `under` ("": anywhere): Windows's of the same names go
// with Unity's player
static std::vector<std::string> managed_of(const std::vector<ZipMember>& members, const std::string& under = {})
{
   std::vector<std::string> managed;
   for (const ZipMember& m : members)
   {
      if (m.name.rfind(under, 0) != 0)
         continue;
      const std::string dir = "_Data/Managed/";
      const size_t at = m.name.find(dir, under.size());
      if (at == std::string::npos || m.name.find('/', at + dir.size()) != std::string::npos)
         continue;
      const std::string name = m.name.substr(at + dir.size());
      if (std::find(managed.begin(), managed.end(), name) == managed.end())
         managed.push_back(name);
   }
   return managed;
}

std::string MadeSet::set() const
{
   return proc ? proc->set : spooky ? spooky->set : godot ? godot->set : mpf ? mpf->set : "";
}

std::string MadeSet::name() const
{
   return proc ? proc->name : spooky ? spooky->name : godot ? godot->name : mpf ? mpf->name : "";
}

std::string MadeSet::title() const
{
   return proc ? proc->title : spooky ? spooky->title : godot ? godot->title : mpf ? mpf->title : "";
}

// Which game's set made already this is, by its directory: the files that tell its version, at their paths in the
// set, sizes and CRCs
MadeSet Builder::made_set_of(const std::vector<ZipMember>& members) const
{
   MadeSet made;
   std::map<std::string, const ZipMember*> by_name;
   for (const ZipMember& m : members)
      by_name.emplace(m.name, &m);
   if ((made.proc = proc_game_of_set_members(members)))
      return made;
   for (size_t i = 0; i < spooky_game_count; i++)
      if (!spooky_games[i].roms.empty() && holds_all(by_name, spooky_games[i].roms))
      {
         made.spooky = &spooky_games[i];
         return made;
      }
   // a game on Godot: its program (a locked pack: the pack, unlocked) and its ROMs; a Spooky game's under game/
   for (const FastGame& g : spooky_godot_rows)
      if (holds_all(by_name, { &g.program, 1 }, "game/") && holds_all(by_name, g.roms, "game/"))
      {
         made.godot = &g;
         made.spooky_godot = true;
         return made;
      }
#if VPMU_FAST
   for (const FastGame& g : fast_rows)
      if (holds_all(by_name, { g.lock.pack_at >= 0 ? &g.lock.pack : &g.program, 1 }) && holds_all(by_name, g.roms))
      {
         made.godot = &g;
         return made;
      }
   for (const MpfGame& g : mpf_rows)
      if (!g.roms.empty() && holds_all(by_name, g.roms) && !(g.script && by_name.count(g.script)))   // its script: the update itself
      {
         made.mpf = &g;
         return made;
      }
#endif
   return made;
}

MadeSet Builder::made_set(const fs::path& zip) const
{
   try
   {
      std::error_code ec;
      const auto length = fs::file_size(zip, ec);
      if (ec || length < 22)
         return {};
      std::unique_ptr<Stream> z = open_file_stream(zip);
      return made_set_of(list_zip(*z, static_cast<int64_t>(length), name_of(zip)));
   }
   catch (const std::exception&)
   {
      return {};
   }
}

// A player put there some other way - by hand, or by the library out of an older set that held it - has no record of
// VPMU's files; the file the library starts the game with being there, the game starts with it
bool Builder::put_otherwise(const fs::path& dir, const char* record, std::initializer_list<const char*> starts_with)
{
   std::error_code ec;
   return !dir.empty() && Installed(dir, record).files.empty()
      && std::any_of(starts_with.begin(), starts_with.end(), [&](const char* f) { return fs::is_regular_file(dir / path_u8(f), ec); });
}

// What the game of the set `set` (at `zip`) runs on beside VPMU that is not there now, as a build of the set would
// install it (build_made_set); a folder this builder is given none of is not looked at
std::vector<Builder::Need> Builder::needs(const std::string& set, const fs::path& zip) const
{
   std::vector<Need> out;
   std::vector<ZipMember> members;   // the set's directory, read only when a part needs it
   bool listed = false;
   const auto list = [&]() -> const std::vector<ZipMember>& {
      if (!listed)
      {
         listed = true;
         try
         {
            std::error_code ec;
            const auto length = fs::file_size(zip, ec);
            if (!ec)
               members = list_zip(*open_file_stream(zip), static_cast<int64_t>(length), name_of(zip));
         }
         catch (const std::exception&)
         {
            members.clear();   // a set that can not be read: PinMAME's check says so
         }
      }
      return members;
   };
   const auto makers_of = [](const std::vector<const KitPart*>& parts) {
      std::vector<std::string> makers;
      int64_t bytes = 0;
      for (const KitPart* p : parts)
      {
         if (std::find(makers.begin(), makers.end(), p->maker) == makers.end())
            makers.push_back(p->maker);
         bytes += p->size;
      }
      return std::make_pair(in_a_row(makers), bytes);
   };
   // the parts a record (Installed) lacks: all of them when a file of it is not there (they are fetched again)
   const auto missing_parts = [](const Installed& had, const std::vector<const KitPart*>& parts) {
      const std::set<std::string> have = had.of("part");
      std::vector<const KitPart*> missing;
      for (const KitPart* p : parts)
         if (!had.all_there() || !have.count(p->sha256))
            missing.push_back(p);
      return missing;
   };
#ifdef _WIN32
   const auto unity = [&](const std::string& version, const std::vector<std::string>& managed) {
      if (unity_dir.empty() || put_otherwise(unity_dir / path_u8(version), "vpmu-unity.txt", { "UnityPlayer.dll" }))
         return;
      const Installed had(unity_dir / path_u8(version), "vpmu-unity.txt");
      const std::set<std::string> asked = had.of("asked");
      if (had.all_there() && std::all_of(managed.begin(), managed.end(), [&asked](const std::string& n) { return asked.count(n) > 0; }))
         return;
      out.push_back({ "Unity " + version + "'s player", "Unity's server", 20 << 20 });
   };
#endif
   for (size_t i = 0; i < proc_game_count; i++)
   {
      const ProcGame& g = proc_games[i];
      if (set != g.set)
         continue;
      std::vector<const KitPart*> parts;
      for (const std::span<const KitPart>& kit : { g.kit, g.more_kit })
         for (const KitPart& k : kit)
            parts.push_back(&k);
#ifdef _WIN32
      if (!parts.empty() && !python_dir.empty() && !put_otherwise(python_dir_of(g), "vpmu-python.txt", { "python.exe" }))
      {
         const std::vector<const KitPart*> missing = missing_parts(Installed(python_dir_of(g), "vpmu-python.txt"), parts);
         if (!missing.empty())
         {
            const auto [makers, bytes] = makers_of(missing);
            out.push_back({ std::string("VPMU's Python ") + (g.python ? g.python : "2.7"), makers, bytes });
         }
      }
      if (g.maker_pinmame && !pinmame_dir.empty())
         for (const KnownFile& rom : g.roms)
            if (rom.name == proc_folder(g) + g.maker_pinmame && !Installed(pinmame_dir / hex8(rom.crc), "vpmu-pinmame.txt").all_there())
               out.push_back({ std::string(g.name) + "'s PinMAME", "its set", 0 });
      if (g.unity)
         unity(g.unity, managed_of(list(), proc_folder(g) + g.player + "/"));
#elif defined(__APPLE__) && VPMU_MACOS_TANK_BUILD
      if (set == "tank_260727b" && !python_dir.empty())
      {
         const fs::path dir = python_dir.parent_path() / "python3.14";
         std::error_code ec;
         if (!macos_python_executable(dir))
         {
            ec.clear();
            const fs::file_status status = fs::symlink_status(dir, ec);
            const bool exists = fs::exists(status) || fs::is_symlink(status);
            out.push_back({ "Python 3.14 for macOS", "Astral and PyPI", 25 << 20,
               exists ? "The existing Python folder is incomplete and will not be overwritten: " + u8(dir) : std::string() });
         }
      }
#elif defined(__linux__)
      // the set holds its Python on this system: one made on Windows holds none, and nothing beside VPMU stands in for it
      if (!parts.empty() && !list().empty()
         && std::none_of(list().begin(), list().end(), [](const ZipMember& m) { return m.name.rfind("player/linux/python/", 0) == 0; }))
         out.push_back({ "Python for this system", "", 0, "It was made on Windows: it holds no Python for this system. Make it here from the "
            "game's update (Add a game)." });
#endif
      return out;
   }
#ifdef _WIN32
   for (size_t i = 0; i < spooky_game_count; i++)
      if (set == spooky_games[i].set)
      {
         // an older set that holds Unity's player for Windows itself: VPMU takes it from there when the game starts
         if (std::none_of(list().begin(), list().end(), [](const ZipMember& m) { return m.name == "player/windows/UnityPlayer.dll"; }))
            unity(spooky_games[i].unity, managed_of(list()));
         return out;
      }
#endif
   const auto godot = [&](const FastGame& g) {
      for (const GodotEngine& e : godot_rows)
         if (e.here() && std::string(g.godot) == e.version && !godot_dir.empty() && !has_godot(g)
            && !put_otherwise(godot_dir / path_u8(g.godot), "vpmu-godot.txt",
               { "windows_release_x86_64.exe", "linux_release.x86_64", ("Godot_v" + std::string(g.godot) + "-stable_win64.exe").c_str() }))
            out.push_back({ std::string("Godot ") + g.godot + "'s release build", "GitHub (Godot's releases)", e.packed });
   };
   for (const FastGame& g : spooky_godot_rows)
      if (set == g.set)
      {
         godot(g);
         return out;
      }
#if VPMU_FAST
   for (const FastGame& g : fast_rows)
      if (set == g.set)
      {
         godot(g);
         return out;
      }
#ifdef _WIN32
   for (const MpfGame& g : mpf_rows)
      if (set == g.set && !mpf_dir.empty() && !has_mpf(g))
         if (const MpfKit* kit = mpf_kit_of(g); kit && !put_otherwise(mpf_dir / path_u8(kit->version), "vpmu-mpf.txt", { "python.exe" }))
         {
            std::vector<const KitPart*> parts;
            for (size_t p = 0; p < kit->part_count; p++)
               parts.push_back(&kit->parts[p]);
            const auto [makers, bytes] = makers_of(missing_parts(Installed(mpf_dir / path_u8(kit->version), "vpmu-mpf.txt"), parts));
            out.push_back({ std::string("MPF ") + g.mpf, makers, bytes });
         }
#endif
#endif
   return out;
}

// A game's set made already - a build's, here or on another computer, shared or downloaded (MadeSet): the game's own
// set when its maker no longer offers its software (Dutch Pinball's), or a set moved to another computer without what
// it runs on. Add a game takes it as it takes the game's update: what the game runs on besides its set is installed
// beside VPMU first (VPMU's Python with the game's packages and the maker's PinMAME for a P-ROC game; Unity's player,
// for a game whose display is a Unity program; Godot's release build; MPF), as a build of the update installs it; then
// the set goes where a build puts it (with its table, when `place` says so), copied there - the file chosen is not
// changed - and every file of it checked against the CRC its directory gives, the ROMs that tell the version against
// PinMAME's set. A set that is there already is only checked; with players_only it is not read at all. Besides the
// set: the files of what the game runs on, if the user has them (the files of its Python or MPF, Unity's installer,
// Godot's export templates). On Linux a P-ROC set holds its own Python (player/linux/python/): one made on Windows holds
// none; a Spooky Unity set holds the game's own Linux player
std::string Builder::build_made_set(const std::vector<fs::path>& inputs, const fs::path& out_dir)
{
   // the messages of what the game runs on name the set, which is what the user chose
   m_given = "the set";
   struct Given
   {
      std::string& word;
      ~Given() { word.clear(); }
   } given_back { m_given };
   std::error_code ec;
   fs::path set_file, installer, templates;
   std::vector<fs::path> kit;
   const auto mpf_part = [this](const std::string& n) {
      return std::any_of(mpf_kit_rows.begin(), mpf_kit_rows.end(), [&n](const MpfKit& k) {
         return std::any_of(k.parts, k.parts + k.part_count, [&n](const KitPart& p) { return iequals(n, p.file); });
      });
   };
   for (const auto& given : inputs)
   {
      const std::string n = name_of(given);
      if (proc_python_part(n) || mpf_part(n))
         kit.push_back(given);
      else if (unity_is_installer(n))
      {
         if (!installer.empty())
            throw BuildError("Choose one Unity installer: " + name_of(installer) + " and " + n + " are both.");
         installer = given;
      }
      else if (godot_is_templates(n))
      {
         if (!templates.empty())
            throw BuildError("Choose one of Godot's export templates: " + name_of(templates) + " and " + n + " are both.");
         templates = given;
      }
      else if (ends_with_i(n, ".zip") && made_set(given))
      {
         if (!set_file.empty())
            throw BuildError("Choose one set: " + name_of(set_file) + " and " + n + " are both a game's set.");
         set_file = given;
      }
      else
         throw BuildError(n + " is not part of a game's set made already: choose the set (a .zip), and the files of what the game runs on "
            "if you have them (Unity's installer, Godot's export templates, the files of its Python or MPF).");
   }
   if (set_file.empty())
      throw BuildError("Choose the game's set too (a .zip).");
   const std::string file = name_of(set_file);
   const auto length = static_cast<int64_t>(fs::file_size(set_file, ec));
   if (ec)
      throw BuildError(u8(set_file) + " can not be read.");
   const std::function<std::unique_ptr<Stream>()> open = [set_file] { return open_file_stream(set_file); };
   stage("Reading the set's directory", -1);
   std::vector<ZipMember> members;
   {
      std::unique_ptr<Stream> zip = open();
      members = list_zip(*zip, length, file);
   }
   const MadeSet made = made_set_of(members);
   if (!made)
      throw BuildError(file + " is not a game's set PinMAME knows.");
   std::set<std::string> seen;
   for (const ZipMember& m : members)
   {
      if (package_path(m.name) != m.name)
         throw BuildError(file + " holds " + m.name + ", a name no set has: it is not a set VPMU takes.");
      if (!seen.insert(ascii_lower(m.name)).second)
         throw BuildError(file + " holds " + m.name + " twice: it is not a set VPMU takes.");
   }
   std::sort(members.begin(), members.end(), [](const ZipMember& a, const ZipMember& b) { return a.header_at < b.header_at; });
   const std::string name = made.name();
   say((made.proc ? std::string(made.proc->maker) + "'s " + made.proc->name + " " + made.proc->code : made.title()) + ": the set made already, "
      + file + " (" + mb_of(u8(set_file)) + " MB, " + std::to_string(members.size()) + " files)");
   const auto left_out = [this, &name](const fs::path& f, const std::string& why) {
      if (!f.empty())
         say(name_of(f) + " is left out: " + why);
   };
   // what the game runs on, put beside VPMU some other way (put_otherwise): the library starts the game with it
   const auto as_it_is = [this, &name](const std::string& what, const fs::path& where) {
      say(name + " runs on " + what + ", which is beside VPMU already (not put there by VPMU's builder): left as it is, " + u8(where));
   };

   // What it runs on besides the set
   if (const ProcGame* game = made.proc)
   {
#ifdef _WIN32
      if (game->unity && !unity_dir.empty() && put_otherwise(unity_dir / path_u8(game->unity), "vpmu-unity.txt", { "UnityPlayer.dll" }))
         as_it_is("Unity " + std::string(game->unity) + "'s player", unity_dir / path_u8(game->unity));
      else if (game->unity)
         install_unity(game->name, game->unity, game->changeset, managed_of(members, proc_folder(*game) + game->player + "/"),
            installer, set_file);
      else
         left_out(installer, name + "'s display is not made with Unity.");
      if (!python_dir.empty() && put_otherwise(python_dir_of(*game), "vpmu-python.txt", { "python.exe" }))
         as_it_is(std::string("VPMU's Python ") + (game->python ? game->python : "2.7"), python_dir_of(*game));
      else
         install_python(*game, kit, set_file);
      if (game->maker_pinmame)
      {
         const std::string path = proc_folder(*game) + game->maker_pinmame;
         const auto m = std::find_if(members.begin(), members.end(), [&path](const ZipMember& z) { return package_path(z.name) == path; });
         if (m == members.end())
            throw BuildError(file + " has no " + path + ": it is not a set VPMU takes.");
         Bytes program;
         try
         {
            program = read_zip_member(open, *m, file);
         }
         catch (const InvalidData& x)
         {
            throw BuildError(x.what() + std::string(" Get ") + game->set + ".zip again.");
         }
         install_maker_pinmame(*game, program);
      }
#elif defined(__APPLE__) && VPMU_MACOS_TANK_BUILD
      if (std::string(game->set) != "tank_260727b")
         throw BuildError("This experimental macOS build supports Galactic Tank Force only.");
      if (!kit.empty() || !installer.empty())
         throw BuildError("This experimental macOS setup accepts only the Galactic Tank Force set.");
      install_macos_tank_python();
#else
      if (game->maker_pinmame)
         say(original_game_here(*game));
      if (std::none_of(members.begin(), members.end(), [](const ZipMember& m) { return m.name.rfind("player/linux/python/", 0) == 0; }))
         throw BuildError(file + " was made on Windows: it holds no Python for this system. Make the set here from the game's update.");
      if (!installer.empty())
         say(game->unity ? std::string("(Unity's installer is not needed on Linux: the set runs the display's own Linux player.)")
                         : name_of(installer) + " is left out: " + game->name + "'s display is not made with Unity.");
#endif
      left_out(templates, name + " is not made with Godot.");
   }
   else if (const SpookyGame* game = made.spooky)
   {
#if defined(_WIN32)
      // an older set holds Unity's player for Windows itself (player/windows/), which VPMU takes out of it when the game starts
      if (std::any_of(members.begin(), members.end(), [](const ZipMember& m) { return m.name == "player/windows/UnityPlayer.dll"; }))
      {
         say("(The set holds Unity's player for Windows: VPMU takes it from there when the game starts.)");
         left_out(installer, "the set holds Unity's player.");
      }
      else if (!unity_dir.empty() && put_otherwise(unity_dir / path_u8(game->unity), "vpmu-unity.txt", { "UnityPlayer.dll" }))
         as_it_is("Unity " + std::string(game->unity) + "'s player", unity_dir / path_u8(game->unity));
      else
         install_unity(game->name, game->unity, game->changeset, managed_of(members), installer, set_file);
#elif defined(__APPLE__)
      throw BuildError(name + " can not run on a Mac yet: Unity's player for the Mac is still to come.");
#else
      if (std::none_of(members.begin(), members.end(), [game](const ZipMember& m) { return m.name.find(std::string(game->player) + "/main.x86_64") != std::string::npos; }))
         throw BuildError(file + " holds no Linux player for the game (" + game->player + "/main.x86_64): make the set here from the game's package.");
      say("(The set runs the game's own Linux player: nothing to install for it.)");
      left_out(installer, "Unity's installer is not needed on Linux.");
#endif
      left_out(templates, name + " is not made with Godot.");
   }
   else if (const FastGame* game = made.godot)
   {
      const bool here = std::any_of(godot_rows.begin(), godot_rows.end(), [game](const GodotEngine& e) { return e.here() && std::string(game->godot) == e.version; });
#ifdef _WIN32
      (void)here;
#else
      if (!here)
         throw BuildError(name + only_where_godot(game->godot));
#endif
      const fs::path engine = godot_dir.empty() ? fs::path() : godot_dir / path_u8(game->godot);
      if (!has_godot(*game) && put_otherwise(engine, "vpmu-godot.txt",
             { "windows_release_x86_64.exe", "linux_release.x86_64", ("Godot_v" + std::string(game->godot) + "-stable_win64.exe").c_str() }))
         as_it_is("Godot " + std::string(game->godot), engine);
      else
         install_godot(*game, templates, set_file);
      left_out(installer, name + " is not made with Unity.");
   }
   else if (const MpfGame* game = made.mpf)
   {
#ifndef _WIN32
      throw BuildError(name + " runs on Windows only for now.");
#endif
      const MpfKit* mpf_kit = mpf_kit_of(*game);
      const fs::path mpf = mpf_dir.empty() || !mpf_kit ? fs::path() : mpf_dir / path_u8(mpf_kit->version);
      if (!has_mpf(*game) && put_otherwise(mpf, "vpmu-mpf.txt", { "python.exe" }))
         as_it_is("MPF " + std::string(game->mpf), mpf);
      else
         install_mpf(*game, kit, set_file);
      left_out(installer, name + " is not made with Unity.");
      left_out(templates, name + " is not made with Godot.");
   }
   if (players_only)
   {
      say("The set is left as it is: " + u8(set_file));
      stage("Done", 1);
      return u8(set_file);
   }

   // Where it goes: there already, each file is checked where it is; else it is copied there, and checked. The set's
   // files are read through open_zip_members, which checks each against the CRC the directory gives (InvalidData)
   const std::string set_name = made.set();
   const fs::path dir = set_folder(out_dir, set_name);
   const fs::path target = dir / path_u8(set_name + ".zip");
   say("Set: " + set_name + " - " + made.title());
   const std::string again = " Get " + set_name + ".zip again.";
   if (fs::exists(target, ec) && fs::equivalent(set_file, target, ec) && !ec)
   {
      say("It is where the set goes already: " + u8(dir) + ". Checking its files");
      int64_t sizes = 0;
      for (const ZipMember& m : members)
         sizes += m.size;
      try
      {
         ForwardReader data(open_zip_members(open, members, file, [this] { check(); }));
         Bytes buf(1 << 20);
         for (int64_t checked = 0; checked < sizes;)
         {
            check();
            const size_t n = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(buf.size()), sizes - checked));
            data.read_exactly(buf.data(), n);
            checked += static_cast<int64_t>(n);
            stage("Checking the set's files", static_cast<double>(checked) / static_cast<double>(std::max<int64_t>(1, sizes)));
         }
      }
      catch (const InvalidData& x)
      {
         throw BuildError(x.what() + again);
      }
      say("Done: " + u8(target) + " (" + mb_of(u8(target)) + " MB, " + std::to_string(members.size())
         + " files, each as its directory says; the files that tell the version match the set)");
      stage("Done", 1);
      return u8(target);
   }
   if (keep_existing && fs::exists(target, ec))
      throw SetSkipped(set_name + ".zip is in " + (dir == out_dir ? std::string("the output folder") : u8(dir)) + " already.");

   // A set whose zip is more than its files - its folders' entries (an MPF game's), a comment Godot reads and a pack
   // directory placed by its offset (a game on Godot's) - is copied byte for byte, a Unity game's too; then every file
   // of the copy is checked against the CRC its directory gives. A P-ROC game's: below
   if (!made.proc)
   {
      fs::create_directories(dir, ec);
      const fs::path partial = path_u8(u8(target) + ".partial");
      m_partial = u8(partial);
      int64_t sizes = 0;
      for (const ZipMember& m : members)
         sizes += m.size;
      try
      {
         {
            std::unique_ptr<Stream> from = open();
            std::ofstream to(partial, std::ios::binary | std::ios::trunc);
            for (int64_t done = 0; done < length;)
            {
               check();
               const size_t n = static_cast<size_t>(std::min<int64_t>(1 << 20, length - done));
               const Bytes part = read_stream_at(*from, done, n);
               to.write(reinterpret_cast<const char*>(part.data()), static_cast<std::streamsize>(n));
               if (!to)
                  throw BuildError(u8(partial) + " can not be written: is the disk full?");
               done += static_cast<int64_t>(n);
               stage("Copying the set", static_cast<double>(done) / static_cast<double>(std::max<int64_t>(1, length)));
            }
            to.close();
            if (!to)
               throw BuildError(u8(partial) + " can not be written: is the disk full?");
         }
         ForwardReader data(open_zip_members([partial] { return open_file_stream(partial); }, members, file, [this] { check(); }));
         Bytes buf(1 << 20);
         for (int64_t checked = 0; checked < sizes;)
         {
            check();
            const size_t n = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(buf.size()), sizes - checked));
            data.read_exactly(buf.data(), n);
            checked += static_cast<int64_t>(n);
            stage("Checking the copy's files", static_cast<double>(checked) / static_cast<double>(std::max<int64_t>(1, sizes)));
         }
      }
      catch (const InvalidData& x)
      {
         fs::remove(partial, ec);
         m_partial.clear();
         throw BuildError(x.what() + std::string(" Nothing is copied.") + again);
      }
      catch (const BuildError&)
      {
         fs::remove(partial, ec);
         m_partial.clear();
         throw;
      }
      fs::remove(target, ec);
      fs::rename(partial, target, ec);
      if (ec)
         throw BuildError("The set can not be named " + u8(target.filename()) + ": " + ec.message());
      m_partial.clear();
      say("Done: " + u8(target) + " (" + mb_of(u8(target)) + " MB, " + std::to_string(members.size()) + " files, copied byte for byte from "
         + u8(set_file) + ", which is not changed: each file as its directory says; the files that tell the version match the set)");
      stage("Done", 1);
      return u8(target);
   }

   // The copy: the set's files in its own order, as one input, written by write_zip (which checks what landed)
   std::map<std::string, std::shared_ptr<FoundFile>> files_by_name;
   std::vector<std::shared_ptr<FoundFile>> files;
   const int input = static_cast<int>(m_inputs.size());
   int64_t at = 0;
   for (const ZipMember& m : members)
   {
      auto f = std::make_shared<FoundFile>();
      f->name = m.name;
      f->size = m.size;
      f->source = at;
      f->input = input;
      files_by_name[f->name] = f;
      files.push_back(f);
      at += m.size;
   }
   m_inputs.push_back([this, open, members, file] {
      return std::make_unique<ForwardReader>(open_zip_members(open, members, file, [this] { check(); }));
   });
   std::string written;
   try
   {
      written = write_zip(out_dir, set_name, files, [&members, &files_by_name, &target](OutFile&) -> std::string {
         for (const ZipMember& m : members)
            if (files_by_name[m.name]->crc != m.crc)
               return m.name + " is not as it was read, in the copy written to " + u8(target.parent_path()) + ": the disk wrote it wrong.";
         return {};
      });
   }
   catch (const InvalidData& x)
   {
      if (!m_partial.empty())
         fs::remove(path_u8(m_partial), ec);
      m_partial.clear();
      throw BuildError(x.what() + std::string(" Nothing is copied.") + again);
   }
   say("Done: " + written + " (" + mb_of(written) + " MB, " + std::to_string(files.size()) + " files, copied from " + u8(set_file)
      + ", which is not changed: each file as its directory says; the files that tell the version match the set)");
   stage("Done", 1);
   return written;
}

// The set (ProcGame, sets.h): the game's update under game/<folder>/ (code for Alice Cooper, the game's own folder for
// the others), each file of the zip in the maker's .pkg as the cabinet's update program puts it in that folder.
// What the game runs on is in no set on Windows: VPMU's own Python (install_python) and, for a game whose display is a
// Unity program, Unity's player for Windows (install_unity), each once beside VPMU. On Linux the set holds its Python,
// under player/linux/python/, and a Unity display is the update's own Linux player. A Mac: not yet. The package is
// encrypted: the user types its key, which the build uses for its reads and keeps nowhere. An update already
// decrypted (the same zip, as a .zip) needs no key. Which set: the one whose ROMs the zip's directory lists at their
// sizes and CRCs
std::string Builder::build_proc(const std::vector<fs::path>& inputs, const fs::path& out_dir)
{
   fs::path package, installer, cabinet, image;
   bool encrypted = true;
   std::vector<fs::path> kit;   // files of a game's Python the user chose with the update
   for (const auto& given : inputs)
   {
      const std::string n = name_of(given);
      const bool of_kit = proc_python_part(n);
      const bool plain = !of_kit && ends_with_i(n, ".zip") && proc_game_of_zip(given);
      if (of_kit)
         kit.push_back(given);
      else if ((spooky_is_pkg(n) && !openpgp_is_passphrase_file(given) && !spooky_pkg_is_gzip(given)) || plain)
      {
         if (!package.empty())
            throw BuildError("Choose one game's update: " + name_of(package) + " and " + n + " are both updates.");
         package = given;
         encrypted = !plain;
      }
      else if (unity_is_installer(n))
      {
         if (!installer.empty())
            throw BuildError("Choose one Unity installer: " + name_of(installer) + " and " + n + " are both.");
         installer = given;
      }
      else if (ends_with_i(n, ".zip") && cabinet.empty())
         cabinet = given;   // a copy of a cabinet's /game, for Dutch Pinball's games: checked when the game is known
      else if ((ends_with_i(n, ".img") || ends_with_i(n, ".7z")) && image.empty())
         image = given;     // an installer image, for a game whose set is made of it (ProcImage): checked when the game is known
      else
         throw BuildError(n + " is not part of a P-ROC game's set (Spooky Pinball's, American Pinball's, Dutch Pinball's): choose the game's "
            "update (such as ac-gamecode.pkg, houdini-gamecode_21.10.25.pkg or TBL-v1.15.zip), and Unity's installer, a copy of the cabinet's "
            "/game (Dutch Pinball's) and the files of the game's Python if you have them.");
   }
   if (package.empty())
      throw BuildError("Choose the game's update too (the maker's .pkg, such as ac-gamecode.pkg or houdini-gamecode_21.10.25.pkg): the set "
         "is made of it.");
#if defined(__APPLE__) && !VPMU_MACOS_TANK_BUILD
   throw BuildError("A P-ROC game's set (such as Alice Cooper's Nightmare Castle or Houdini) can not be made on a Mac yet: "
      "the game's Python 2.7 and Unity's player for the Mac are still to come.");
#endif
   std::error_code ec;
   if (!fs::exists(package, ec))
      throw BuildError(u8(package) + " is not there.");
   const std::string file = name_of(package);
   std::function<std::unique_ptr<Stream>()> open;
   int64_t zip_length = 0;
   if (encrypted)
   {
      zip_length = spooky_pkg_zip_length(package);
      if (zip_length < 0)
         throw BuildError(file + " is not a P-ROC game's update (a Spooky Pinball or American Pinball .pkg): its length does not agree with "
            "its header.");
      say("Package: " + file + " (" + mb_of(u8(package)) + " MB, encrypted)");

      // The key, typed for this build: the game's, when the file has its update's name
      std::string games;
      for (size_t i = 0; i < proc_game_count; i++)
         if (iequals(file, proc_games[i].package))
         {
            games = proc_games[i].name;
            // a folder's build keeps a set that is there: no key to ask for, when what it runs on is there too
            const fs::path dir = keep_existing ? set_folder(out_dir, proc_games[i].set) : fs::path();
            if (keep_existing && fs::exists(dir / path_u8(std::string(proc_games[i].set) + ".zip"), ec) && runs_already(proc_games[i]))
               throw SetSkipped(std::string(proc_games[i].set) + ".zip is in " + (dir == out_dir ? std::string("the output folder") : u8(dir))
                  + " already.");
         }
      if (games.empty())
         for (size_t i = 0; i < proc_game_count; i++)
            games += std::string(i ? ", " : "") + proc_games[i].name + " (" + proc_games[i].package + ")";
      if (!ask_key)
         throw BuildError(file + " is encrypted with a key VPMU does not have: build the set in VPMU's window, which asks for the key, or "
            "with VPMU --build, which reads it.");
      KeyRequest ask;
      ask.question = file + " is encrypted. Type or paste its key: the one the cabinet's update program uses for " + games
         + ". VPMU does not have it: you obtain it yourself. It is used for this build only and kept nowhere.";
      ask.format = spooky_pkg_key_format;
      while (!open)
      {
         std::string typed = ask_key(ask);
         check();
         if (typed.empty())
            throw BuildError(ask.wrong.empty() ? std::string("No key was given: the set is not built.") : ask.wrong);
         try
         {
            const std::array<uint8_t, 32> key = spooky_pkg_key(typed);
            open_spooky_pkg(package, key);   // throws when the key does not open it
            open = [package, key] { return open_spooky_pkg(package, key); };
         }
         catch (const BuildError& x)
         {
            ask.wrong = x.what();
            say(ask.wrong);
         }
         std::fill(typed.begin(), typed.end(), '\0');
      }
   }
   else
   {
      zip_length = static_cast<int64_t>(fs::file_size(package, ec));
      if (ec)
         throw BuildError(u8(package) + " can not be read.");
      say("Update: " + file + " (" + mb_of(u8(package)) + " MB, already decrypted: no key)");
      open = [package] { return open_file_stream(package); };
   }
   stage("Reading the update's directory", -1);
   std::vector<ZipMember> members;
   {
      std::unique_ptr<Stream> zip = open();
      members = list_zip(*zip, zip_length, file);
   }
   if (encrypted)
      say("The key opens it: " + std::to_string(members.size()) + " files");
   std::sort(members.begin(), members.end(), [](const ZipMember& a, const ZipMember& b) { return a.header_at < b.header_at; });
   const std::map<std::string, const ZipMember*> code = proc_code_of(members, file);

   // Which game, which version: by the ROMs' sizes and CRCs in the zip's directory
   const ProcGame* game = proc_game_listed(code);
   if (!game)
   {
      std::string known;
      for (size_t i = 0; i < proc_game_count; i++)
         known += std::string(i ? ", " : "") + proc_games[i].set + " (" + proc_games[i].code + ")";
      const std::string why = "The update's files are not those of a version PinMAME has a set for (PinMAME's: " + known + ").";
      if (known_sets_only)
         throw SetSkipped(why);
      throw BuildError(why);
   }
#if defined(__APPLE__) && VPMU_MACOS_TANK_BUILD
   if (!iequals(game->set, "tank_260727b"))
      throw BuildError("This experimental macOS builder accepts only Galactic Tank Force 26.07.27B.");
#endif
   const std::string folder = proc_folder(*game);
   if (game->image)
   {
      say(std::string(game->maker) + "'s " + game->name + " " + game->code + ": " + std::to_string(code.size()) + " files, a Linux program");
      if (!installer.empty())
         throw BuildError(name_of(installer) + " is not part of " + game->name + "'s set: its display is not made with Unity.");
      if (image.empty() && !cabinet.empty())
         image = cabinet;   // the installer image, zipped
      else if (!cabinet.empty())
         throw BuildError(name_of(cabinet) + " is not part of " + game->name + "'s set: choose its update and the maker's installer image.");
#ifndef _WIN32
      throw BuildError(std::string(game->name) + "'s set can be made on Windows only for now: VPMU does not run it on this system yet.");
#else
      return build_proc_image(*game, image, open, members, file, out_dir);
#endif
   }
   if (!image.empty())
      throw BuildError(name_of(image) + " is not part of " + game->name + "'s set: choose its update, and Unity's installer and the files of its "
         "Python if you have them.");
   say(std::string(game->maker) + "'s " + game->name + " " + game->code + ": " + std::to_string(code.size()) + " files"
      + (game->unity ? std::string(", its display made with Unity ") + game->unity : std::string(", no Unity display")));
   if (!cabinet.empty() && !game->cabinet_assets)
      throw BuildError(name_of(cabinet) + " is not part of " + game->name + "'s set: choose its update, and Unity's installer and the files "
         "of its Python if you have them.");
   if (cabinet.empty() && game->cabinet_assets)
      throw BuildError(std::string(game->name) + "'s updates hold only the files that changed: choose a copy of a cabinet's /game too (a zip "
         "of it, with its version folder and assets/)"
         + (game->full_version ? std::string(", or the full version ") + game->full_version + "'s update" : std::string())
         + ", which the set takes the rest of the game's assets from. Or choose the game's set, " + game->set + ".zip, if you have it.");
   const std::string in_zip = game->update_folder ? std::string(game->update_folder) + "/" : std::string();
   const auto set_path = [&in_zip, &file](const ZipMember& m) {
      std::string p = package_path(m.name);
      if (p.rfind(in_zip, 0) != 0)
         throw BuildError(file + " holds " + m.name + ", a file outside its folder " + in_zip + ": it is not an update VPMU takes.");
      return p.substr(in_zip.size());
   };

#ifndef _WIN32
   if (game->maker_pinmame)
      say(original_game_here(*game));
#endif
   std::vector<PlayerFile> python;   // Linux: the set's own
#ifdef _WIN32
   if (game->unity)
   {
      // the display's class library files: Windows's of the same names go with Unity's player, in its Managed/
      std::vector<std::string> managed;
      const std::string managed_dir = std::string(game->player) + "/main_Data/Managed/";
      for (const auto& entry : code)
         if (entry.first.rfind(managed_dir, 0) == 0 && entry.first.find('/', managed_dir.size()) == std::string::npos)
            managed.push_back(entry.first.substr(managed_dir.size()));
      install_unity(game->name, game->unity, game->changeset, managed, installer, package);
   }
   else if (!installer.empty())
      say(name_of(installer) + " is left out: " + game->name + "'s display is not made with Unity.");
   install_python(*game, kit, package);
   if (game->maker_pinmame)
      install_maker_pinmame(*game, read_zip_member(open, *code.at(in_zip + game->maker_pinmame), file));
#elif defined(__APPLE__) && VPMU_MACOS_TANK_BUILD
   if (game->unity || game->maker_pinmame || !kit.empty() || !installer.empty() || !cabinet.empty() || !image.empty())
      throw BuildError("This experimental macOS builder accepts only the Galactic Tank Force update.");
   install_macos_tank_python();
#else
   if (game->unity)
   {
      // the display: the update's own Linux player
      if (!code.count(std::string(game->player) + "/main.x86_64"))
         throw BuildError("The update has no Linux player for the game's display (" + std::string(game->player) + "/main.x86_64).");
      if (!installer.empty())
         say("(Unity's installer is not needed on Linux: the set runs the display's own Linux player.)");
   }
   else if (!installer.empty())
      say(name_of(installer) + " is left out: " + game->name + "'s display is not made with Unity.");
   std::vector<KitPart> parts(game->kit.begin(), game->kit.end());
   parts.insert(parts.end(), game->more_kit.begin(), game->more_kit.end());
   python = python_kit_of(game->name, parts, kit, package, game->python ? game->python : "2.7");
#endif

   // The set's files: the update's, decrypted and inflated in the zip's order as one input; Linux's Python from memory
   std::map<std::string, std::shared_ptr<FoundFile>> files_by_name;
   std::vector<ZipMember> order;
   int64_t at = 0;
   const int code_input = static_cast<int>(m_inputs.size());
   for (const ZipMember& m : members)
   {
      auto f = std::make_shared<FoundFile>();
      f->name = folder + set_path(m);
      f->size = m.size;
      f->source = at;
      f->input = code_input;
      files_by_name[f->name] = f;
      at += m.size;
      order.push_back(m);
   }
   m_inputs.push_back([this, open, order, file] {
      return std::make_unique<ForwardReader>(open_zip_members(open, order, file, [this] { check(); }));
   });
   const size_t python_count = python.size();
   add_memory_files(python, "player/linux/python/", files_by_name);   // none on Windows

   // Dutch Pinball's: the program's own Python, as files beside it; then the assets the update does not hold, from the
   // copy of a cabinet's /game, each where no file of the same name (in any case) is already
   size_t program_count = 0, version_count = 0, shared_count = 0;
   std::string version_folder;
   if (game->program)
   {
      stage("Taking the game's Python out of its program", -1);
      const ZipMember& program = *code.at(in_zip + game->program);
      const std::set<std::string> tops(game->modules.begin(), game->modules.end());
      std::vector<PlayerFile> modules;
      for (PythonFile& p : pyinstaller_python(read_zip_member(open, program, file), tops, file + "'s " + game->program))
         modules.push_back({ std::move(p.path), std::move(p.data) });
      program_count = modules.size();
      add_memory_files(modules, folder, files_by_name);
   }
   if (game->cabinet_assets)
   {
      const std::string cabinet_file = name_of(cabinet);
      const auto cabinet_length = static_cast<int64_t>(fs::file_size(cabinet, ec));
      if (ec)
         throw BuildError(u8(cabinet) + " can not be read.");
      say("The cabinet's /game: " + cabinet_file + " (" + mb_of(u8(cabinet)) + " MB)");
      stage("Reading the cabinet's /game", -1);
      const std::function<std::unique_ptr<Stream>()> open_cabinet = [cabinet] { return open_file_stream(cabinet); };
      std::vector<ZipMember> cabinet_members;
      {
         std::unique_ptr<Stream> zip = open_cabinet();
         cabinet_members = list_zip(*zip, cabinet_length, cabinet_file);
      }
      std::set<std::string> taken;   // lower case: the set's files are found by name on Windows
      for (const auto& entry : files_by_name)
         taken.insert(ascii_lower(entry.first));
      std::vector<ZipMember> chosen;
      const auto assets = proc_cabinet_assets(*game, cabinet_members, open_cabinet, cabinet_file, version_folder);
      for (const auto& [rel, m] : assets)
      {
         const std::string name = folder + "assets/" + rel;
         if (!taken.insert(ascii_lower(name)).second)
            continue;
         (package_path(m->name).rfind(version_folder + "assets/", 0) == 0 ? version_count : shared_count)++;
         chosen.push_back(*m);
         chosen.back().name = name;   // where it goes; its place in the zip is header_at
      }
      std::sort(chosen.begin(), chosen.end(), [](const ZipMember& a, const ZipMember& b) { return a.header_at < b.header_at; });
      const int cabinet_input = static_cast<int>(m_inputs.size());
      int64_t from = 0;
      for (const ZipMember& m : chosen)
      {
         auto f = std::make_shared<FoundFile>();
         f->name = m.name;
         f->size = m.size;
         f->source = from;
         f->input = cabinet_input;
         files_by_name[f->name] = f;
         from += m.size;
      }
      m_inputs.push_back([this, open_cabinet, chosen, cabinet_file] {
         return std::make_unique<ForwardReader>(open_zip_members(open_cabinet, chosen, cabinet_file, [this] { check(); }));
      });
      say("From it: " + std::to_string(version_count) + " assets of its version folder" + (version_folder.empty() ? "" : " (" + version_folder + ")")
         + ", " + std::to_string(shared_count) + " shared ones");
   }
   std::vector<std::shared_ptr<FoundFile>> files;
   for (const auto& entry : files_by_name)   // the paths in ordinal order
      files.push_back(entry.second);
   say(std::string("Set: ") + game->set + " - " + game->title);

   const std::string target = write_zip(out_dir, game->set, files, [this, game, &files_by_name](OutFile&) -> std::string {
      bool ok = true;
      for (const KnownFile& rom : game->roms)
      {
         const auto& landed = files_by_name[rom.name];
         if (landed->crc != rom.crc)
         {
            ok = false;
            say(std::string("CRC MISMATCH: ") + rom.name + " is " + hex8(landed->crc) + ", the set needs " + hex8(rom.crc));
         }
      }
      return ok ? "" : std::string("The files do not match the set. PinMAME's ") + game->set + " is " + game->code + ".";
   });
   say("Done: " + target + " (" + mb_of(target) + " MB, " + std::to_string(files.size()) + " files: the update's " + std::to_string(code.size())
      + (python_count ? ", Python's " + std::to_string(python_count) : std::string())
      + (program_count ? ", its program's Python " + std::to_string(program_count) : std::string())
      + (game->cabinet_assets ? ", the cabinet's assets " + std::to_string(version_count + shared_count) : std::string())
      + "; the files that tell the version match the set)");
   stage("Done", 1);
   return target;
}

// ---------- a P-ROC game made of its installer image's root file system (ProcImage)

// The set (ProcImage, sets.h): the folders and the files the image says, out of the root file system's backup on the
// maker's installer image, each under game/<folder> at its path on the machine (the program's libraries under the
// names it opens, their links followed), then the update's files over the folder it goes in, as the cabinet's update
// puts them there. Read in three steps, each in forward passes, nothing unpacked to disk: the installer image's Linux
// partition, for where the backup lies on it; the backup, unpacked as it is read (partclone.h), for the root file
// system's directories and the files' blocks; then, as the zip is written, the backup once more and the update
std::string Builder::build_proc_image(const ProcGame& game, const fs::path& image, std::function<std::unique_ptr<Stream>()> open_update,
   const std::vector<ZipMember>& members, const std::string& update_file, const fs::path& out_dir)
{
   const ProcImage* const im = game.image;
   const std::string version = std::string("PinMAME's ") + game.set + " is " + game.name + " " + game.code + ", its update over the root file "
      "system the maker's installer image for " + im->version + " puts on the machine.";
   std::error_code ec;
   if (keep_existing)
   {
      const fs::path dir = set_folder(out_dir, game.set);
      if (fs::exists(dir / path_u8(std::string(game.set) + ".zip"), ec))
         throw SetSkipped(std::string(game.set) + ".zip is in " + (dir == out_dir ? std::string("the output folder") : u8(dir)) + " already.");
   }
   if (image.empty())
      throw BuildError(std::string(game.name) + "'s update holds only what changed: choose the maker's installer image for " + im->version
         + " too (a USB stick's image, .img, or a zip or .7z of it), which the set takes the rest of the game from.");
   if (!fs::exists(image, ec))
      throw BuildError(u8(image) + " is not there.");

   // 1. where the backup lies on the installer image
   m_image = image_of(image);
   say("Installer image: " + name_of(image) + (m_image->entry_name != name_of(image) ? " (" + m_image->entry_name + " in it)" : std::string())
      + ", " + std::to_string(m_image->length >> 20) + " MB");
   auto backup = std::make_shared<std::shared_ptr<Nest>>();
   m_root_listed = [this, im, backup](const std::shared_ptr<Partition>& p, DirList&) {
      resolve(p, im->backup, 0, [this, p, backup](uint32_t inode) {
         read_inode(p, inode, [this, p, backup](Bytes& fi) {
            if ((U16(fi, 0) & 0xF000) != 0x8000 || *backup)
               return;
            const int64_t size = size_of(fi);
            map_blocks(p, fi, [p, backup, size](std::vector<uint32_t>& blocks) {
               if (!*backup)
                  *backup = Nest::of(blocks, p->start, p->block_size, size);
            });
         });
      });
   };
   want(0, 512, [this](Bytes& mbr) { read_mbr(mbr, nullptr); });
   run_metadata_passes();
   if (!*backup)
      throw BuildError(name_of(image) + " holds no " + im->backup + " on a Linux partition: it is not the maker's installer image for "
         + game.name + " " + im->version + ".");

   // 2. the root file system, out of the backup: its directories, the files' blocks
   const std::shared_ptr<ImageSource> outer = m_image;
   const std::shared_ptr<Nest> nest = *backup;
   const std::string what = name_of(image) + "'s " + file_name_of(im->backup);
   auto open_backup = [outer, nest, what]() {
      std::vector<std::array<int64_t, 3>> runs(nest->runs.begin(), nest->runs.end());
      return std::make_unique<PartcloneStream>(open_zstd(open_runs([outer] { return outer->open(); }, std::move(runs), nest->length), what), what);
   };
   int64_t device = 0;
   {
      stage("Reading the root file system's backup", -1);
      const auto head = open_backup();
      if (head->file_system() != "EXTFS")
         throw BuildError(what + " is a backup of a file system of another kind (" + head->file_system() + "): the set needs the machine's root "
            "file system, ext4.");
      device = head->length();
      say("The root file system's backup: " + file_name_of(im->backup) + ", " + std::to_string(nest->length >> 20) + " MB packed, of a "
         + std::to_string(device >> 20) + " MB partition (" + std::to_string((head->used_blocks() * head->block_size()) >> 20) + " MB in use)");
   }
   const std::string base = std::string("game/") + game.folder;
   RootFiles root = take_root(what, device, [open_backup]() -> std::unique_ptr<Stream> { return open_backup(); }, im->trees, im->files, base,
      std::string(game.name) + " " + im->version, version);
   auto& by_name = root.by_name;
   const size_t tree_count = root.tree_count;
   const size_t image_count = by_name.size();

   // 3. the update's files over the folder they go in, in the zip's order as one input
   const std::string in_zip = game.update_folder ? std::string(game.update_folder) + "/" : std::string();
   const std::string to = base + im->update_to + "/";
   const int update_input = static_cast<int>(m_inputs.size());
   std::vector<ZipMember> order;
   int64_t at = 0;
   size_t over = 0;
   for (const ZipMember& m : members)
   {
      const std::string p = package_path(m.name);
      if (p.rfind(in_zip, 0) != 0)
         throw BuildError(update_file + " holds " + m.name + ", a file outside its folder " + in_zip + ": it is not an update VPMU takes.");
      auto f = std::make_shared<FoundFile>();
      f->name = to + p.substr(in_zip.size());
      f->size = m.size;
      f->source = at;
      f->input = update_input;
      over += by_name.count(f->name);
      by_name[f->name] = f;
      at += m.size;
      order.push_back(m);
   }
   m_inputs.push_back([this, open_update, order, update_file] {
      return std::make_unique<ForwardReader>(open_zip_members(open_update, order, update_file, [this] { check(); }));
   });
   // VPMU finds a set's files by name in any letter case: of two names that differ only in it, the update's stays
   drop_case_twins(by_name, base, [update_input](const FoundFile& f) { return f.input == update_input; });
   for (const KnownFile& rom : game.roms)
   {
      const auto it = by_name.find(rom.name);
      if (it == by_name.end())
         throw BuildError(std::string("The set has no ") + rom.name + ". " + version);
      if (it->second->size != rom.size)
      {
         const std::string why = std::string(rom.name) + " is " + std::to_string(it->second->size) + " bytes here and " + std::to_string(rom.size)
            + " in the set. " + version;
         if (known_sets_only)
            throw SetSkipped("PinMAME has no set for this version yet (" + why + ")");
         throw BuildError(why);
      }
   }
   std::vector<std::shared_ptr<FoundFile>> files;
   for (const auto& entry : by_name)   // the paths in ordinal order
      files.push_back(entry.second);
   say("From the root file system: " + std::to_string(tree_count) + " files of " + im->trees[0] + ", " + std::to_string(image_count - tree_count)
      + " libraries; the update's " + std::to_string(order.size()) + " files (" + std::to_string(over) + " of them over the image's)");
   say(std::string("Set: ") + game.set + " - " + game.title);

   const std::string target = write_zip(out_dir, game.set, files, [this, &game, &by_name, &version](OutFile&) -> std::string {
      bool ok = true;
      for (const KnownFile& rom : game.roms)
      {
         const auto& landed = by_name[rom.name];
         if (landed->crc != rom.crc)
         {
            ok = false;
            say(std::string("CRC MISMATCH: ") + rom.name + " is " + hex8(landed->crc) + ", the set needs " + hex8(rom.crc));
         }
      }
      return ok ? "" : "The files do not match the set. " + version;
   });
   say("Done: " + target + " (" + mb_of(target) + " MB, " + std::to_string(files.size()) + " files; the files that tell the version match "
      "the set)");
   stage("Done", 1);
   return target;
}

// ---------- a machine's root file system, out of its partition's backup (Pinball Brothers' Alien)

// Every file of `trees` and the files `files` names (the program's libraries, by the names it opens: their links
// followed), each under `base` at its path on the machine, out of the root file system `open` gives (`device` long: a
// backup unpacked a pass at a time). `whose` names the game and its version in a message, `version` says what the set
// is
Builder::RootFiles Builder::take_root(const std::string& what, int64_t device, std::function<std::unique_ptr<Stream>()> open,
   std::span<const char* const> trees, std::span<const char* const> files, const std::string& base, const std::string& whose,
   const std::string& version)
{
   m_image = std::make_shared<ImageSource>(what, device, std::move(open));
   m_partitions.clear();
   m_whole_up_front = true;   // a pass unpacks the backup up to what it reads: its inode tables and directories, all in one or two
   RootFiles r;
   r.input = static_cast<int>(m_inputs.size());
   m_inputs.push_back([root = m_image] { return root->open(); });
   auto tree = std::make_shared<Tree>();
   auto named = std::make_shared<std::map<std::string, std::shared_ptr<FoundFile>>>();   // the files the image says, by their paths
   auto trees_found = std::make_shared<std::set<std::string>>();
   auto listed = std::make_shared<bool>(false);
   m_root_listed = [this, trees, files, tree, named, trees_found, listed, base](const std::shared_ptr<Partition>& p, DirList&) {
      if (*listed)
         return;
      *listed = true;
      for (const char* t : trees)
      {
         const std::string path = t;
         resolve(p, path, 0, [this, p, path, tree, trees_found, base](uint32_t inode) {
            if (trees_found->insert(path).second)
               add_tree(p, inode, base + path + "/", tree);
         });
      }
      for (const char* f : files)
      {
         const std::string guest = f;
         resolve(p, guest, 0, [this, p, guest, named, base](uint32_t inode) {
            read_inode(p, inode, [this, p, guest, named, base](Bytes& fi) {
               if ((U16(fi, 0) & 0xF000) != 0x8000 || named->count(guest))
                  return;
               auto found = std::make_shared<FoundFile>();
               found->name = base + guest;
               found->size = size_of(fi);
               found->part_start = p->start;
               found->block_size = p->block_size;
               (*named)[guest] = found;
               map_blocks(p, fi, [found](std::vector<uint32_t>& blocks) {
                  found->blocks = std::move(blocks);
                  found->mapped = true;
               });
            });
         });
      }
   };
   add_linux(0, nullptr);
   run_metadata_passes();
   if (!*listed)
      throw BuildError(what + " holds no file system this builder reads (ext4, its features as a Linux machine's root has them).");
   for (const char* t : trees)
      if (!trees_found->count(t))
         throw BuildError(what + " has no " + t + ": it is not " + whose + "'s root file system. " + version);
   for (const char* f : files)
      if (!named->count(f) || !(*named)[f]->mapped)
         throw BuildError(what + " has no " + f + " (a library the game loads): it is not " + whose + "'s root file system. " + version);
   for (const auto& f : tree->files)
   {
      if (!f->mapped)
         throw BuildError(what + "'s " + f->name.substr(base.size()) + " can not be read: the file system is damaged.");
      f->input = r.input;
      r.by_name[f->name] = f;
   }
   r.tree_count = r.by_name.size();
   for (const auto& [guest, f] : *named)
   {
      f->input = r.input;
      r.by_name[f->name] = f;
   }
   if (!tree->links.empty())
      say(std::to_string(tree->links.size()) + " symbolic links under " + trees[0] + " left out (the set holds files only): "
         + tree->links.front().substr(base.size()) + (tree->links.size() > 1 ? ", ..." : ""));
   return r;
}

// VPMU finds a set's files by name in any letter case: of two names that differ only in it, one `keep` says stays
// (over one it does not), else the first
void Builder::drop_case_twins(std::map<std::string, std::shared_ptr<FoundFile>>& by_name, const std::string& base,
   const std::function<bool(const FoundFile&)>& keep)
{
   std::map<std::string, std::string> lower;
   std::vector<std::string> dropped;
   for (const auto& [name, f] : by_name)
   {
      const auto [it, fresh] = lower.emplace(ascii_lower(name), name);
      if (fresh)
         continue;
      const bool newer = keep && keep(*f) && !keep(*by_name[it->second]);
      dropped.push_back(newer ? it->second : name);
      if (newer)
         it->second = name;
   }
   for (const std::string& name : dropped)
   {
      say(name.substr(base.size()) + " is left out: the set holds a file whose name differs from it only in letter case.");
      by_name.erase(name);
   }
}

// ---------- Pinball Brothers' games

namespace
{

// A whole disk's image, packed with gzip or not, from its first byte
std::unique_ptr<Stream> open_disk(const fs::path& path)
{
   if (ends_with_i(name_of(path), ".gz"))
      return open_inflate(std::make_unique<File>(path), true);
   return open_file_stream(path);
}

// the bytes from where the stream is, fewer at its end
size_t read_up_to(Stream& s, uint8_t* b, size_t want)
{
   size_t got = 0;
   while (got < want)
   {
      const size_t n = s.read(b + got, want - got);
      if (n == 0)
         break;
      got += n;
   }
   return got;
}

uint32_t le32(const uint8_t* b) { return b[0] | b[1] << 8 | b[2] << 16 | static_cast<uint32_t>(b[3]) << 24; }

// Files that lie apart on an image, read as one, in their order: a backup's pieces
class PiecesStream : public Stream
{
public:
   PiecesStream(const fs::path& image, std::vector<IsoExtent> pieces) : m_file(image), m_pieces(std::move(pieces)) {}
   size_t read(uint8_t* b, size_t n) override
   {
      while (m_left == 0)
      {
         if (m_next == m_pieces.size())
            return 0;
         m_file.seek(m_pieces[m_next].at);
         m_left = m_pieces[m_next++].length;
      }
      const size_t got = m_file.read(b, static_cast<size_t>(std::min<int64_t>(m_left, static_cast<int64_t>(n))));
      if (got == 0)
      {
         // the image ends inside a piece
         m_next = m_pieces.size();
         m_left = 0;
         return 0;
      }
      m_left -= static_cast<int64_t>(got);
      return got;
   }

private:
   File m_file;
   std::vector<IsoExtent> m_pieces;
   size_t m_next = 0;
   int64_t m_left = 0;
};

const PbGame* pb_game_named(const char* set)
{
   for (size_t i = 0; set && i < pb_game_count; i++)
      if (std::string(pb_games[i].set) == set)
         return &pb_games[i];
   return nullptr;
}

// What a version's set is made from, by the maker's names: "x.iso", "x.iso and a.upd", "x.iso, a.upd and b.upd"
std::string pb_software(const PbGame& game)
{
   std::vector<std::string> names;
   for (const PbGame* g = &game; g; g = pb_game_named(g->over))
      if (g->update)
         names.insert(names.begin(), g->update);
   names.insert(names.begin(), game.image);
   std::string all = names[0];
   for (size_t i = 1; i < names.size(); i++)
      all += (i + 1 == names.size() ? " and " : ", ") + names[i];
   return all;
}

} // namespace

const PbGame* pb_game_of_image(const fs::path& path)
{
   const std::string name = name_of(path);
   if (ends_with_i(name, ".img") || (ends_with_i(name, ".gz") && spooky_pkg_is_gzip(path)))
   {
      try
      {
         uint8_t mbr[512];
         const auto disk = open_disk(path);
         if (read_up_to(*disk, mbr, sizeof(mbr)) != sizeof(mbr) || mbr[510] != 0x55 || mbr[511] != 0xAA)
            return nullptr;
         for (size_t i = 0; i < pb_game_count; i++)
            if (!pb_games[i].over && pb_games[i].disk && le32(mbr + 440) == pb_games[i].disk)
               return &pb_games[i];
      }
      catch (const std::exception&)
      {
      }
      return nullptr;
   }
   if (!ends_with_i(name, ".iso"))
      return nullptr;
   for (size_t i = 0; i < pb_game_count; i++)
      if (!pb_games[i].over && pb_games[i].backup && iso_find(path, pb_games[i].backup).at >= 0)
         return &pb_games[i];
   return nullptr;
}

bool pb_is_update(const fs::path& p) { return ends_with_i(name_of(p), ".upd") && spooky_pkg_is_gzip(p); }

const PbGame* pb_game_of_set(const fs::path& p)
{
   if (!ends_with_i(name_of(p), ".zip"))
      return nullptr;
   try
   {
      std::error_code ec;
      const auto length = fs::file_size(p, ec);
      if (ec || length < 22)
         return nullptr;
      std::unique_ptr<Stream> zip = open_file_stream(p);
      const std::vector<ZipMember> members = list_zip(*zip, static_cast<int64_t>(length), name_of(p));
      for (size_t i = 0; i < pb_game_count; i++)
         if (std::all_of(pb_games[i].roms.begin(), pb_games[i].roms.end(), [&members](const KnownFile& rom) {
                return std::any_of(members.begin(), members.end(),
                   [&rom](const ZipMember& m) { return m.name == rom.name && m.size == rom.size && m.crc == rom.crc; });
             }))
            return &pb_games[i];
   }
   catch (const std::exception&)
   {
   }
   return nullptr;
}

bool pb_set_lacks_update(const PbGame& game, const fs::path& set_file)
{
   if (!game.between.name || !*game.between.name)
      return false;
   try
   {
      std::unique_ptr<Stream> zip = open_file_stream(set_file);
      const std::vector<ZipMember> members = list_zip(*zip, static_cast<int64_t>(fs::file_size(set_file)), name_of(set_file));
      return std::none_of(members.begin(), members.end(), [&game](const ZipMember& m) {
         return m.name == game.between.name && m.size == game.between.size && m.crc == game.between.crc;
      });
   }
   catch (const std::exception&)
   {
      return false;
   }
}

// What to do with such a set
static std::string pb_lacks_update_text(const PbGame& game, const std::string& file)
{
   const PbGame* before = pb_game_named(game.over);
   return file + " was made without " + before->update + ", which " + game.name + " " + game.version + " needs first: it plays, but some of its "
      "videos and sounds are older ones. Make it again from " + pb_software(game) + ".";
}

// The set (PbGame, sets.h), out of the maker's restore image
std::string Builder::build_pb(const PbGame& game, const fs::path& image, const fs::path& out_dir)
{
   const std::string version = std::string("PinMAME's ") + game.set + " is " + game.name + " " + game.version + ", the root file system "
      + (game.backup ? "the maker's restore image " + std::string(game.image) + " puts on the machine." : "of the machine's disk, " + std::string(game.image) + ".");
   std::error_code ec;
   if (keep_existing)
   {
      const fs::path dir = set_folder(out_dir, game.set);
      if (fs::exists(dir / path_u8(std::string(game.set) + ".zip"), ec))
         throw SetSkipped(std::string(game.set) + ".zip is in " + (dir == out_dir ? std::string("the output folder") : u8(dir)) + " already.");
   }
   RootFiles root = pb_image_files(game, image, version);
   return write_pb(game, root.by_name, out_dir, version);
}

// The game's files off the restore image: the root partition's backup on it (a file of the .iso's), unpacked as it is
// read, in forward passes, nothing unpacked to disk: its directories and the files' blocks; the files themselves as the
// zip is written
Builder::RootFiles Builder::pb_image_files(const PbGame& game, const fs::path& image, const std::string& version)
{
   const std::string base = "game/root", whose = std::string(game.name) + " " + game.version;
   auto taken = [this, &game](RootFiles& root) {
      say("From the root file system: " + std::to_string(root.tree_count) + " files of " + game.trees[0]
         + (game.trees.size() > 1 ? " and the like" : "") + ", " + std::to_string(root.by_name.size() - root.tree_count) + " libraries");
   };
   if (!game.backup)
   {
      // the whole disk: its root partition, where the disk's table has it. A pass unpacks the image from its start
      say("Disk image: " + name_of(image) + ", " + std::to_string(File(image).length() >> 20) + " MB");
      const std::string what = name_of(image) + "'s partition " + std::to_string(game.root);
      stage("Reading the disk's image", -1);
      uint8_t b[2048];
      const auto head = open_disk(image);
      if (read_up_to(*head, b, 512) != 512)
         throw BuildError(name_of(image) + " ends too soon: it is damaged.");
      const int64_t start = int64_t(le32(b + 446 + 16 * (game.root - 1) + 8)) * 512;
      auto skip = [start](Stream& s, int64_t at) {
         std::vector<uint8_t> junk(1 << 20);
         while (at < start)
         {
            const size_t n = s.read(junk.data(), static_cast<size_t>(std::min<int64_t>(start - at, int64_t(junk.size()))));
            if (n == 0)
               throw BuildError("The disk's image ends before its root partition: it is damaged.");
            at += int64_t(n);
         }
      };
      skip(*head, 512);
      const int64_t device = ext_length(b, read_up_to(*head, b, sizeof(b)));
      if (device <= 0)
         throw BuildError(what + " is not an ext file system: the set needs the machine's root file system.");
      say("The root file system: partition " + std::to_string(game.root) + ", " + std::to_string(device >> 20) + " MB");
      RootFiles root = take_root(what, device, [image, skip] {
            std::unique_ptr<Stream> s = open_disk(image);
            skip(*s, 0);
            return s;
         }, game.trees, game.files, base, whose, version);
      drop_case_twins(root.by_name, base, nullptr);
      taken(root);
      return root;
   }
   const IsoExtent backup = iso_find(image, game.backup);
   if (backup.at < 0)
      throw BuildError(name_of(image) + " holds no " + std::string(game.backup).substr(1) + ": it is not " + game.name + "'s restore image, "
         + game.image + ".");
   // Clonezilla splits a backup into pieces (.aa, .ab, ...) past its size limit: one gzip stream across them
   std::vector<IsoExtent> pieces { backup };
   int64_t packed = backup.length;
   for (std::string next = game.backup; next.back() < 'z';)
   {
      next.back()++;
      const IsoExtent piece = iso_find(image, next);
      if (piece.at < 0)
         break;
      pieces.push_back(piece);
      packed += piece.length;
   }
   say("Restore image: " + name_of(image) + ", " + std::to_string(File(image).length() >> 20) + " MB");
   const std::string what = name_of(image) + "'s " + file_name_of(game.backup);
   auto open_backup = [image, pieces]() -> std::unique_ptr<Stream> {
      return open_inflate(std::make_unique<PiecesStream>(image, pieces), true);   // to the end of the gzip stream, which is the backup's end
   };
   int64_t device = 0;
   {
      stage("Reading the root file system's backup", -1);
      const auto head = open_backup();
      uint8_t b[2048];
      size_t got = 0;
      while (got < sizeof(b))
      {
         const size_t n = head->read(b + got, sizeof(b) - got);
         if (n == 0)
            break;
         got += n;
      }
      device = ext_length(b, got);
      if (device <= 0)
         throw BuildError(what + " is not a backup of an ext file system: the set needs the machine's root file system, ext4.");
      say("The root file system's backup: " + file_name_of(game.backup)
         + (pieces.size() > 1 ? " and the " + std::to_string(pieces.size() - 1) + " after it" : std::string()) + ", "
         + std::to_string(packed >> 20) + " MB packed, of a "
         + std::to_string(device >> 20) + " MB partition");
   }
   RootFiles root = take_root(what, device, open_backup, game.trees, game.files, base, whose, version);
   drop_case_twins(root.by_name, base, nullptr);
   taken(root);
   return root;
}

namespace
{

// An update's first file, with its size: the game's program, by which a whole game's updates are told
TarEntry pb_first_file(const fs::path& path)
{
   try
   {
      const auto r = open_gzip(path);
      uint8_t h[512];
      r->read_exactly(h, sizeof(h));
      return { package_path(tar_text(h, 100)), tar_number(h + 124, 12), 0 };
   }
   catch (const std::exception&)
   {
      return { "", 0, 0 };
   }
}

bool pb_begins_with(const PbGame& g, const TarEntry& first, int64_t size)
{
   return g.whole && first.size == size && "game/root/" + first.name == g.roms[0].name;
}

// The files of a Debian package the set takes (KitPart::deb): the package is an `ar` archive, its files in the tar in
// it, packed with xz
std::vector<PlayerFile> deb_files(const KitPart& part, const Bytes& deb)
{
   const std::string what = part.file, no = what + " is not the Debian package VPMU knows";
   static const char magic[] = "!<arch>\n";
   if (deb.size() < 8 || std::memcmp(deb.data(), magic, 8) != 0)
      throw BuildError(no + ".");
   std::shared_ptr<const Bytes> tar;
   for (size_t at = 8; at + 60 <= deb.size() && !tar;)
   {
      const std::string name = tar_text(&deb[at], 16);
      int64_t size = 0;
      if (!parse_number(tar_text(&deb[at + 48], 10), size) || size < 0 || size > static_cast<int64_t>(deb.size() - at - 60))
         throw BuildError(no + ": it is damaged.");
      at += 60;
      if (name.rfind("data.tar.xz", 0) == 0)
      {
         try
         {
            tar = std::make_shared<Bytes>(unxz(&deb[at], static_cast<size_t>(size), size_t(256) << 20));
         }
         catch (const InvalidData& x)
         {
            throw BuildError(what + ": " + x.what());
         }
      }
      at += static_cast<size_t>(size + (size & 1));
   }
   if (!tar)
      throw BuildError(no + ": it holds no data.tar.xz.");
   const std::vector<TarEntry> held = list_tar_of([tar] { return std::make_unique<ForwardReader>(std::make_unique<MemoryStream>(tar)); }, what,
      [] { }, [](const std::string&) { }, "a Debian package");
   std::vector<PlayerFile> files;
   std::istringstream takes(part.take);
   for (std::string take; takes >> take;)
   {
      const size_t eq = take.find('=');
      const std::string path = take.substr(0, eq), file = eq == std::string::npos ? take.substr(take.rfind('/') + 1) : take.substr(eq + 1);
      const auto it = std::find_if(held.begin(), held.end(), [&file](const TarEntry& e) { return e.name.substr(e.name.rfind('/') + 1) == file; });
      if (it == held.end())
         throw BuildError(no + ": it holds no " + file + ".");
      files.push_back({ path, Bytes(tar->begin() + it->at, tar->begin() + it->at + it->size) });
   }
   return files;
}

} // namespace

bool pb_goes_with_another(const fs::path& p)
{
   for (size_t i = 0; i < pb_game_count; i++)
      if (pb_games[i].whole && iequals(name_of(p), pb_games[i].image))
      {
         std::error_code ec;
         const fs::path newer = find_ci(fs::absolute(p, ec).parent_path(), pb_games[i].update);
         return !newer.empty() && pb_is_update(newer);
      }
   return false;
}

// A game whose maker gives it out as updates: the one that holds it whole, the newer one's files over it, and the
// libraries its programs open out of Debian's packages. Whichever of the two is not given is taken from beside the other
std::string Builder::build_pb_whole(const PbGame& game, fs::path whole, fs::path update, const std::vector<fs::path>& packages, const fs::path& out_dir)
{
   std::error_code ec;
   const std::string base = "game/root", what = std::string(game.name) + " " + game.version;
   const std::string version = std::string("PinMAME's ") + game.set + " is " + what + ", the maker's update " + game.update + " over "
      + game.image + ".";
   if (keep_existing)
   {
      const fs::path dir = set_folder(out_dir, game.set);
      if (fs::exists(dir / path_u8(std::string(game.set) + ".zip"), ec))
         throw SetSkipped(std::string(game.set) + ".zip is in " + (dir == out_dir ? std::string("the output folder") : u8(dir)) + " already.");
   }
   const fs::path beside = fs::absolute(whole.empty() ? update : whole, ec).parent_path();
   if (whole.empty())
      if (const fs::path p = find_ci(beside, game.image); !p.empty() && pb_is_update(p) && pb_begins_with(game, pb_first_file(p), game.whole))
         whole = p;
   if (update.empty())
      if (const fs::path p = find_ci(beside, game.update); !p.empty() && pb_is_update(p) && pb_begins_with(game, pb_first_file(p), game.roms[0].size))
         update = p;
   if (whole.empty())
      throw BuildError(name_of(update) + " holds only what changed: choose the maker's whole game with it, " + game.image + " (about 5 GB).");
   if (update.empty())
      throw BuildError(name_of(whole) + " is an older version of " + game.name + ": choose the maker's update to " + game.version + " with it, "
         + game.update + ".");

   std::map<std::string, std::shared_ptr<FoundFile>> by_name;
   int input = 0;
   for (const fs::path& from : { whole, update })
   {
      say((from == whole ? "The whole game: " : "Update: ") + name_of(from) + " (" + mb_of(u8(from)) + " MB)");
      const std::vector<TarEntry> members = list_tar_of([&from] { return open_gzip(from); }, name_of(from), [this] { check(); },
         [this](const std::string& s) { stage(s, -1); }, "a Pinball Brothers game's update (a gzipped tar)");
      input = static_cast<int>(m_inputs.size());
      m_inputs.push_back([from] { return open_gzip(from); });
      size_t replaced = 0;
      for (const TarEntry& m : members)
      {
         const std::string path = package_path(m.name);
         if (path.empty())
            throw BuildError(name_of(from) + " holds " + m.name + ", a file outside the machine's folders: it is not an update VPMU takes.");
         auto f = std::make_shared<FoundFile>();
         f->name = base + "/" + path;
         f->size = m.size;
         f->source = m.at;
         f->input = input;
         replaced += by_name.count(f->name);
         by_name[f->name] = f;
      }
      say("Its " + std::to_string(members.size()) + " files" + (from == whole ? "" : ": " + std::to_string(replaced) + " in place of older ones"));
   }
   drop_case_twins(by_name, base, [input](const FoundFile& f) { return f.input == input; });

   const std::vector<KitPart> parts(game.packages.begin(), game.packages.end());
   std::vector<Bytes> data = kit_files_of("Debian", parts, packages, update,
      [&](const std::vector<const KitPart*>& missing, int64_t bytes) {
         return what + " runs on a Debian Linux in the machine, and its updates do not hold the libraries it uses of it (SDL, GStreamer and "
            "what they need). VPMU does not ship them: it fetches " + std::to_string(missing.size()) + " packages, "
            + std::to_string((bytes + 524288) / 1048576) + " MB in all, from Debian's archive (snapshot.debian.org), checks each and puts those "
            "libraries in the game's set only: nothing is installed on this PC. They are free software under their makers' licences, some the GNU LGPL or GPL; their source is in the same archive. "
            "Fetch them from Debian now?";
      },
      what + " needs libraries of Debian's, which VPMU does not ship. Agree to fetch them when the builder asks, or download these packages yourself and put "
         "them beside the update:");
   std::vector<PlayerFile> libraries;
   for (size_t i = 0; i < parts.size(); i++)
   {
      check();
      stage("Unpacking " + std::string(parts[i].file), -1);
      for (PlayerFile& f : deb_files(parts[i], data[i]))
         libraries.push_back(std::move(f));
      data[i] = {};
   }
   say("From Debian's packages: " + std::to_string(libraries.size()) + " libraries");
   add_memory_files(libraries, base + "/lib/", by_name);
   return write_pb(game, by_name, out_dir, version);
}

// An update's files (a gzipped tar the machine unpacks over its root), by their paths in the set. Not its /etc: the
// machine's start scripts, which neither program reads (sets.h); nor its /tmp, the maker's leftovers
std::map<std::string, TarEntry> Builder::pb_update_files(const fs::path& update)
{
   const std::string file = name_of(update);
   const std::vector<TarEntry> members = list_tar_of([&update] { return open_gzip(update); }, file, [this] { check(); },
      [this](const std::string& s) { stage(s, -1); }, "a Pinball Brothers game's update (a gzipped tar)");
   std::map<std::string, TarEntry> held;
   for (const TarEntry& m : members)
   {
      const std::string path = package_path(m.name);
      if (path.empty())
         throw BuildError(file + " holds " + m.name + ", a file outside the machine's folders: it is not an update VPMU takes.");
      if (path.rfind("etc/", 0) != 0 && path.rfind("tmp/", 0) != 0)
         held["game/root/" + path] = m;
   }
   return held;
}

// The version an update makes: the one whose programs it holds at their sizes (their CRCs are checked as the set is
// written); nullptr: none PinMAME has a set for
static const PbGame* pb_game_of_update(const std::map<std::string, TarEntry>& held)
{
   const PbGame* game = nullptr;
   for (size_t i = 0; i < pb_game_count; i++)
      if (pb_games[i].over && std::all_of(pb_games[i].roms.begin(), pb_games[i].roms.end(), [&held](const KnownFile& rom) {
             const auto it = held.find(rom.name);
             return it != held.end() && it->second.size == rom.size;
          }))
         game = &pb_games[i];
   return game;
}

// A version's files from what there is: its set or its image (`base`), or an older version's with the updates since
struct Builder::PbUnder
{
   fs::path base;
   const PbGame* game = nullptr;       // the version `base` is
   bool from_set = false;
   std::vector<std::pair<const PbGame*, fs::path>> updates;   // over it, oldest first
};

// Where `row`'s files come from: what was given, when it is that version; else its set, beside the update or where a build
// put it; else its update (given, or beside) over the version before; else its image, beside. No base: not there
Builder::PbUnder Builder::pb_find_under(const PbGame& row, const fs::path& given, const PbGame* its, const std::map<const PbGame*, fs::path>& updates,
   const fs::path& beside, const std::vector<fs::path>& set_folders) const
{
   PbUnder found;
   if (its == &row)
   {
      found.base = given;
      found.game = &row;
      found.from_set = pb_game_of_set(given) == &row;
      return found;
   }
   std::error_code ec;
   const std::string set_name = std::string(row.set) + ".zip";
   if (given.empty())
   {
      std::vector<fs::path> places { find_ci(beside, set_name) };
      for (const fs::path& folder : set_folders)
         places.push_back(folder / path_u8(set_name));
      for (const fs::path& p : places)
         if (!p.empty() && fs::exists(p, ec) && pb_game_of_set(p) == &row)
         {
            found.base = p;
            found.game = &row;
            found.from_set = true;
            return found;
         }
   }
   if (const PbGame* before = pb_game_named(row.over))
   {
      const auto it = updates.find(&row);
      const fs::path update = it != updates.end() ? it->second : find_ci(beside, row.update);
      if (!update.empty() && pb_is_update(update))
      {
         found = pb_find_under(*before, given, its, updates, beside, set_folders);
         found.updates.emplace_back(&row, update);
      }
   }
   else if (given.empty())
      if (const fs::path image = find_ci(beside, row.image); !image.empty() && pb_game_of_image(image) == &row)
      {
         found.base = image;
         found.game = &row;
      }
   return found;
}

// An update's files over those of the version it goes over; how many took an older one's place
size_t Builder::pb_lay_over(std::map<std::string, std::shared_ptr<FoundFile>>& by_name, const fs::path& update, const std::map<std::string, TarEntry>& held)
{
   const int input = static_cast<int>(m_inputs.size());
   m_inputs.push_back([update] { return open_gzip(update); });
   size_t replaced = 0;
   for (const auto& [path, member] : held)
   {
      auto f = std::make_shared<FoundFile>();
      f->name = path;
      f->size = member.size;
      f->source = member.at;
      f->input = input;
      replaced += by_name.count(path);
      by_name[path] = f;
   }
   // a name that differs only in its letters' case from one the update brings is the older version's
   drop_case_twins(by_name, "game/root", [input](const FoundFile& f) { return f.input == input; });
   return replaced;
}

// The maker's update over the version it goes over, as the machine unpacks it over its root: that version's files from
// its set (alien_40.zip) or off the restore image, whichever is given - or lies beside the update, or its set where a
// build puts it - with the update's over them. A version that is an update's itself comes from that update, given too or
// beside, when its set is not there (Queen 2.10 over 2.04 over 2.0). The set of the older version stays as it is: each
// version is a set
std::string Builder::build_pb_update(const std::vector<fs::path>& inputs, const fs::path& out_dir)
{
   std::error_code ec;
   for (size_t i = 0; i < pb_game_count; i++)
   {
      const PbGame& g = pb_games[i];
      if (!g.whole)
         continue;
      fs::path whole, newer, other;
      std::vector<fs::path> packages;
      for (const auto& given : inputs)
      {
         const TarEntry first = pb_is_update(given) ? pb_first_file(given) : TarEntry { "", 0, 0 };
         fs::path& p = pb_begins_with(g, first, g.whole) ? whole : pb_begins_with(g, first, g.roms[0].size) ? newer : other;
         if (&p == &other && ends_with_i(name_of(given), ".deb"))
            packages.push_back(given);
         else
            p = given;
      }
      if (whole.empty() && newer.empty())
         continue;
      if (!other.empty())
         throw BuildError(name_of(other) + " is not part of the game: choose " + g.name + "'s whole update (" + g.image + ") and the newest (" + g.update + ").");
      return build_pb_whole(g, whole, newer, packages, out_dir);
   }
   std::vector<fs::path> given_updates;
   fs::path under;
   for (const auto& given : inputs)
   {
      if (!fs::exists(given, ec))
         throw BuildError(u8(given) + " is not there.");
      if (pb_is_update(given))
         given_updates.push_back(given);
      else if (pb_game_of_image(given) || pb_game_of_set(given))
      {
         if (!under.empty())
            throw BuildError("Choose the game once: " + name_of(under) + " and " + name_of(given) + " are both the game the update goes over.");
         under = given;
      }
      else
         throw BuildError(name_of(given) + " is not part of the game: choose its update (.upd), and the game's set or the "
            "image of the machine's disk (.iso, .img.gz).");
   }

   // Which versions they make; of several, the one all the others lie under is the set's
   std::map<const PbGame*, fs::path> updates;
   std::map<const PbGame*, std::map<std::string, TarEntry>> contents;
   for (const fs::path& u : given_updates)
   {
      std::map<std::string, TarEntry> held = pb_update_files(u);
      const PbGame* g = pb_game_of_update(held);
      const auto two = [&](const fs::path& other) {
         return BuildError("Choose one update: " + name_of(other) + " and " + name_of(u) + " are both updates, and neither goes over the other.");
      };
      if (!g && given_updates.size() > 1)
         throw two(given_updates[0] == u ? given_updates[1] : given_updates[0]);
      if (!g)
      {
         std::string known;
         for (size_t i = 0; i < pb_game_count; i++)
            if (pb_games[i].update)
               known += std::string(known.empty() ? "" : ", ") + pb_games[i].name + " " + pb_games[i].version + " (" + pb_games[i].update + ")";
         const std::string why = name_of(u) + " is not an update PinMAME has a set for yet (it has: " + known + ").";
         if (known_sets_only)
            throw SetSkipped(why);
         throw BuildError(why);
      }
      if (const auto it = updates.find(g); it != updates.end())
         throw two(it->second);
      updates[g] = u;
      contents[g] = std::move(held);
   }
   const auto lies_under = [](const PbGame* lower, const PbGame* g) {
      while (g && g != lower)
         g = pb_game_named(g->over);
      return g != nullptr;
   };
   const PbGame* game = nullptr;
   for (const auto& [g, path] : updates)
      if (std::all_of(updates.begin(), updates.end(), [&, top = g](const auto& u) { return lies_under(u.first, top); }))
         game = g;
   if (!game)
      throw BuildError("Choose one update: " + name_of(given_updates[0]) + " and " + name_of(given_updates[1])
         + " are both updates, and neither goes over the other.");
   const fs::path update = updates[game];
   const std::string file = name_of(update);
   const std::map<std::string, TarEntry>& held = contents[game];
   const PbGame* const older = pb_game_named(game->over);
   const std::string over = game->over;
   const std::string version = std::string("PinMAME's ") + game->set + " is " + game->name + " " + game->version + ", the maker's update "
      + game->update + " over " + older->version + ".";
   if (keep_existing)
   {
      const fs::path dir = set_folder(out_dir, game->set);
      const fs::path there = dir / path_u8(std::string(game->set) + ".zip");
      if (fs::exists(there, ec))
      {
         if (!pb_set_lacks_update(*game, there))
            throw SetSkipped(std::string(game->set) + ".zip is in " + (dir == out_dir ? std::string("the output folder") : u8(dir)) + " already.");
         say(pb_lacks_update_text(*game, name_of(there)));
         keep_existing = false;   // the new one takes its place
      }
   }
   say("Update: " + file + " (" + mb_of(u8(update)) + " MB), " + game->name + " " + game->version + ": " + std::to_string(held.size()) + " files");

   // What it goes over: given, beside the update, or the set where a build put it (with the table that holds the older one,
   // when the sets are kept with their tables)
   const PbGame* its = nullptr;
   if (!under.empty())
   {
      its = pb_game_of_set(under);
      if (!its)
         its = pb_game_of_image(under);
      if (its == game || !its || !lies_under(its, game))
         throw BuildError(name_of(under) + " is " + (its ? std::string(its->name) + " " + its->version : std::string("another game")) + ": the update "
            "goes over " + older->name + " " + older->version + " (" + over + ".zip, or " + pb_software(*older) + ").");
   }
   const PbUnder from = pb_find_under(*older, under, its, updates, fs::absolute(update, ec).parent_path(), { out_dir, set_folder(out_dir, game->set) });
   if (from.base.empty())
   {
      // the game is there, an update between is not
      if (!under.empty())
         throw BuildError(file + " goes over " + older->name + " " + older->version + ", and " + name_of(under) + " is " + its->version
            + ": choose the update between them too, " + older->update + ". It brings files that " + file + " does not hold.");
      throw BuildError(file + " holds only what changed: choose the game too, " + older->name + " " + older->version + "'s set (" + over
         + ".zip) or " + (older->update ? "what that is made from (" + pb_software(*older) + ")" : "its disk's image (" + std::string(older->image) + ")") + ".");
   }

   std::map<std::string, std::shared_ptr<FoundFile>> by_name;
   if (from.from_set)
   {
      by_name = pb_set_files(from.base);
      say(std::string("Over: ") + from.game->name + " " + from.game->version + "'s set, " + name_of(from.base) + " (" + std::to_string(by_name.size())
         + " files)");
   }
   else
      by_name = pb_image_files(*from.game, from.base, version).by_name;
   for (const auto& [between, path] : from.updates)
   {
      if (!contents.count(between))
         contents[between] = pb_update_files(path);
      const auto& its_files = contents[between];
      for (const KnownFile& rom : between->roms)
         if (const auto it = its_files.find(rom.name); it == its_files.end() || it->second.size != rom.size)
            throw BuildError(name_of(path) + " is not " + between->name + " " + between->version + "'s update, which " + file + " goes over.");
      const size_t replaced = pb_lay_over(by_name, path, its_files);
      say("Then " + name_of(path) + ", " + between->name + " " + between->version + ": " + std::to_string(its_files.size()) + " files, "
         + std::to_string(replaced) + " in place of older ones");
   }
   const size_t replaced = pb_lay_over(by_name, update, held);
   say("The update's " + std::to_string(held.size()) + " files: " + std::to_string(replaced) + " in place of older ones, "
      + std::to_string(held.size() - replaced) + " new");
   const std::string made = write_pb(*game, by_name, out_dir, version);
   // what a table asks for is mostly the game's first set; scores come from the version before, else from that first one
   const PbGame* lowest = older;
   while (const PbGame* before = pb_game_named(lowest->over))
      lowest = before;
   say(std::string("Its first start goes on with ") + older->name + " " + older->version + "'s scores and settings"
      + (lowest != older ? std::string(", or ") + lowest->version + "'s if that one was never played" : "") + "; the older version keeps its own.");
   say(std::string("A table names the version it plays (cGameName in its script). One that asks for ") + lowest->set + " plays " + game->version
      + " with the line \"" + lowest->set + "," + game->set + "\" in alias.txt in the PinMAME folder (the one that holds the roms folder).");
   return made;
}

// The files of a set made already, each checked against the CRC the set's directory gives as it is read
std::map<std::string, std::shared_ptr<FoundFile>> Builder::pb_set_files(const fs::path& set_file)
{
   std::map<std::string, std::shared_ptr<FoundFile>> by_name;
   const std::string set_name = name_of(set_file);
   const std::function<std::unique_ptr<Stream>()> open = [set_file] { return open_file_stream(set_file); };
   std::vector<ZipMember> files;
   {
      std::unique_ptr<Stream> zip = open();
      files = list_zip(*zip, static_cast<int64_t>(fs::file_size(set_file)), set_name);
   }
   std::sort(files.begin(), files.end(), [](const ZipMember& a, const ZipMember& b) { return a.header_at < b.header_at; });
   const int input = static_cast<int>(m_inputs.size());
   int64_t at = 0;
   for (const ZipMember& m : files)
   {
      if (package_path(m.name) != m.name)
         throw BuildError(set_name + " holds " + m.name + ", a name no set has: it is not a set VPMU takes.");
      auto f = std::make_shared<FoundFile>();
      f->name = m.name;
      f->size = m.size;
      f->source = at;
      f->input = input;
      if (!by_name.emplace(f->name, f).second)
         throw BuildError(set_name + " holds " + m.name + " twice: it is not a set VPMU takes.");
      at += m.size;
   }
   m_inputs.push_back([this, open, files, set_name] {
      return std::make_unique<ForwardReader>(open_zip_members(open, files, set_name, [this] { check(); }));
   });
   return by_name;
}

// A set made already - a build's, here or on another computer: it goes where a build puts it, copied; the file chosen
// is not changed
std::string Builder::build_pb_set(const PbGame& game, const fs::path& set_file, const fs::path& out_dir)
{
   std::error_code ec;
   const fs::path dir = set_folder(out_dir, game.set);
   const fs::path target = dir / path_u8(std::string(game.set) + ".zip");
   if (fs::exists(target, ec) && fs::equivalent(set_file, target, ec) && !ec)
   {
      say(std::string("Set: ") + game.set + " - " + game.title + ". It is where the set goes already: " + u8(target));
      if (pb_set_lacks_update(game, set_file))
         say(pb_lacks_update_text(game, name_of(set_file)));
      stage("Done", 1);
      return u8(target);
   }
   std::map<std::string, std::shared_ptr<FoundFile>> by_name = pb_set_files(set_file);
   say(std::string(game.name) + " " + game.version + ": the set made already, " + name_of(set_file) + " (" + mb_of(u8(set_file)) + " MB, "
      + std::to_string(by_name.size()) + " files)");
   const std::string made = write_pb(game, by_name, out_dir, std::string("PinMAME's ") + game.set + " is " + game.name + " " + game.version + ".");
   if (pb_set_lacks_update(game, set_file))
      say(pb_lacks_update_text(game, name_of(set_file)));
   return made;
}

std::string Builder::write_pb(const PbGame& game, std::map<std::string, std::shared_ptr<FoundFile>>& by_name, const fs::path& out_dir,
   const std::string& version)
{
   for (const KnownFile& rom : game.roms)
   {
      const auto it = by_name.find(rom.name);
      if (it == by_name.end())
         throw BuildError(std::string("The set has no ") + rom.name + ". " + version);
      if (it->second->size != rom.size)
      {
         const std::string why = std::string(rom.name) + " is " + std::to_string(it->second->size) + " bytes here and " + std::to_string(rom.size)
            + " in the set. " + version;
         if (known_sets_only)
            throw SetSkipped("PinMAME has no set for this version yet (" + why + ")");
         throw BuildError(why);
      }
   }
   // one of two twins stays, under the name the game opens: on Linux the letters' case counts
   for (const char* name : game.spelled)
      for (const auto& entry : by_name)
         if (entry.first != name && iequals(entry.first, name))
         {
            const std::shared_ptr<FoundFile> f = entry.second;
            by_name.erase(entry.first);
            say(f->name.substr(9) + " goes in as " + file_name_of(name) + ", the name the game opens.");
            f->name = name;
            by_name[name] = f;
            break;
         }
   // the programs' threads library: Windows' ELF host has its own, so a set made before sets held it plays there without
   const bool threads = std::any_of(by_name.begin(), by_name.end(), [](const auto& f) {
      return ends_with_i(f.first, "/libpthsem.so.20") || ends_with_i(f.first, "/libpth.so.20");
   });
   const std::string lacks = std::string("This set of ") + game.name + " plays on Windows only: it lacks a library the game needs on Linux. ";
   const std::string software = "from the maker's " + pb_software(game) + ".";
#ifdef __linux__
   if (!threads)
      throw BuildError(lacks + "Make the set here " + software);
#endif
   std::vector<std::shared_ptr<FoundFile>> files;
   for (const auto& entry : by_name)   // the paths in ordinal order
      files.push_back(entry.second);
   say(std::string("Set: ") + game.set + " - " + game.title);

   const std::string target = write_zip(out_dir, game.set, files, [this, &game, &by_name, &version](OutFile&) -> std::string {
      bool ok = true;
      for (const KnownFile& rom : game.roms)
      {
         const auto& landed = by_name[rom.name];
         if (landed->crc != rom.crc)
         {
            ok = false;
            say(std::string("CRC MISMATCH: ") + rom.name + " is " + hex8(landed->crc) + ", the set needs " + hex8(rom.crc));
         }
      }
      return ok ? "" : "The files do not match the set. " + version;
   });
   say("Done: " + target + " (" + mb_of(target) + " MB, " + std::to_string(files.size()) + " files; the files that tell the version match "
      "the set)");
   if (!threads)
      say(lacks + "To play it on Linux too, make it again " + software);
   stage("Done", 1);
   return target;
}

// ---------- Tales of the Arabian Nights (Pedretti's remake)

// The set is the files the game loads, each under root/ at its path on the machine, out of the root file system of
// the machine's SD card image (ext4, the image's Linux partition): the program and its data (/home/pi/pp), the
// dynamic linker and the libraries, their links followed, so that a library is stored under the name the game
// opens. Nothing else of the card is read. Tried on an image that holds none of the other machines' games
std::string Builder::build_totan(const fs::path& path, const fs::path& out_dir)
{
   m_image = image_of(path);
   m_inputs.push_back([this] { return m_image->open(); });
   auto wanted = std::make_shared<std::map<std::string, std::shared_ptr<FoundFile>>>();
   auto root = std::make_shared<std::shared_ptr<Partition>>();
   m_root_listed = [this, wanted, root](const std::shared_ptr<Partition>& p, DirList& list) {
      if (std::none_of(list.entries.begin(), list.entries.end(), [](const auto& e) { return e.first == "home"; }))
         return;
      // the machine's root file system: the one with the program
      resolve(p, totan_files[0].name, 0, [this, p, wanted, root](uint32_t) {
         if (*root)
            return;
         *root = p;
         for (const KnownFile& file : totan_files)
         {
            const std::string guest = file.name;
            resolve(p, guest, 0, [this, p, wanted, guest](uint32_t inode) {
               read_inode(p, inode, [this, p, wanted, guest](Bytes& fi) {
                  if ((U16(fi, 0) & 0xF000) != 0x8000 || wanted->count(guest))
                     return;
                  auto found = std::make_shared<FoundFile>();
                  found->name = "root" + guest;
                  found->size = size_of(fi);
                  found->part_start = p->start;
                  found->block_size = p->block_size;
                  (*wanted)[guest] = found;
                  map_blocks(p, fi, [found](std::vector<uint32_t>& blocks) {
                     found->blocks = std::move(blocks);
                     found->mapped = true;
                  });
               });
            });
         }
      });
   };
   want(0, 512, [this](Bytes& mbr) { read_mbr(mbr, nullptr); });
   run_metadata_passes();
   if (!*root)
      throw NoGame(std::string("No Tales of the Arabian Nights program (") + totan_files[0].name + ") on the card.");

   // The set PinMAME knows is the game's version 0.9.92, with the libraries of the card it came on
   const std::string version = std::string("PinMAME's ") + totan::set + " is the game's version " + totan::version + ".";
   for (const KnownFile& file : totan_files)
   {
      const auto it = wanted->find(file.name);
      if (it == wanted->end() || !it->second->mapped)
         throw BuildError(std::string("The card has no ") + file.name + ". " + version);
      if (it->second->size != file.size)
      {
         if (known_sets_only)
            throw SetSkipped(std::string("PinMAME has no set for this code version yet (Tales of the Arabian Nights: ") + file.name + " is "
               + std::to_string(it->second->size) + " bytes, " + totan::version + "'s " + std::to_string(file.size) + ").");
         throw BuildError(std::string(file.name) + " is " + std::to_string(it->second->size) + " bytes here and " + std::to_string(file.size)
            + " in the set. " + version);
      }
   }
   std::vector<std::shared_ptr<FoundFile>> files;
   for (const auto& entry : *wanted)   // the paths in ordinal order
      files.push_back(entry.second);
   say(std::to_string(files.size()) + " files from the card's root file system");
   say(std::string("Set: ") + totan::set + " - " + totan::title);

   const std::string target = write_zip(out_dir, totan::set, files, [this, wanted, &version](OutFile&) -> std::string {
      bool ok = true;
      for (const KnownFile& file : totan_files)
      {
         const auto& landed = (*wanted)[file.name];
         if (landed->crc != file.crc)
         {
            ok = false;
            say(std::string("CRC MISMATCH: ") + file.name + " is " + hex8(landed->crc) + ", the set needs " + hex8(file.crc));
         }
      }
      return ok ? "" : "The files do not match the set. " + version;
   });
   say("Done: " + target + " (" + mb_of(target) + " MB, " + std::to_string(files.size()) + " files, each matches the set)");
   stage("Done", 1);
   return target;
}

} // namespace rombuild
