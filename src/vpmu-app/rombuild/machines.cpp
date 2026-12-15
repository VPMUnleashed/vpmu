// license:BSD-3-Clause

// The ROM builder's machines: what each one's set is made of, read off its software (Stern Spike 1 and Spike 2,
// Chicago Gaming's Pulp Fiction, Cactus Canyon and WPC remakes, FunHouse 2.0, Tales of the Arabian Nights' remake)

#include "internal.h"

#include <algorithm>
#include <cstring>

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

} // namespace

// ---------- Stern Spike 1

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
         return build_cgc(pulp_fiction, path, out_dir, true);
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

   // Which set: the known set from this folder whose file sizes match
   const KnownSet* set = nullptr;
   for (size_t i = 0; i < spike1_set_count && !set; i++)
   {
      const KnownSet& k = spike1_sets[i];
      if (m_folder != k.folder)
         continue;
      bool all = true;
      for (const KnownFile& kf : k.files)
      {
         const auto f = find_named(m_files, kf.name);
         if (!f || f->size != kf.size)
         {
            all = false;
            break;
         }
      }
      if (all)
         set = &k;
   }
   if (!set && known_sets_only)
      throw SetSkipped("PinMAME has no set for this code version yet (game folder " + m_folder + ").");
   const std::string set_name = set ? set->set : m_folder;
   std::vector<std::shared_ptr<FoundFile>> files;
   if (set)
      for (const KnownFile& kf : set->files)
         files.push_back(find_named(m_files, kf.name));
   else
   {
      files = m_files;
      std::stable_sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a->name < b->name; });
   }
   say(set ? std::string("Set: ") + set->set + " - " + set->title : "This code version has no PinMAME set yet; the zip is named after its folder.");

   // The CRCs of what landed, checked against the set
   const std::string target = write_zip(out_dir, set_name, files, [this, set, &files](OutFile&) -> std::string {
      if (!set)
         return "";
      bool ok = true;
      for (const auto& landed : files)
         for (const KnownFile& known : set->files)
            if (landed->name == known.name)
            {
               if (known.crc != landed->crc)
               {
                  ok = false;
                  say("CRC MISMATCH: " + landed->name + " is " + hex8(landed->crc) + ", the set needs " + hex8(known.crc));
               }
               break;
            }
      return ok ? "" : "The files do not match the set. Is the file complete?";
   });
   say("Done: " + target + " (" + mb_of(target) + " MB, " + std::to_string(files.size()) + " files" + (set ? ", all CRCs match" : "") + ")");
   if (set && set->video_key)
      say(std::string("The LCD videos also need their key: put it (32 hex digits) in ") + set->set + ".txt beside the zip.");
   say("A Stern Spike 1 set: PinMAME plays it (Visual PinMAME, or VPX's PinMAME plugin), not VPMU.");
   stage("Done", 1);
   return target;
}

// ---------- Stern Spike 2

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
   const std::vector<std::string> root_files = spike2_all_root_files();
   m_whole_up_front = true;
   m_set_aside_logical = true;
   m_logical.clear();
   m_fat_found = [this, kernel](int64_t lba) {
      fat_root_file(lba, "ZIMAGE     ", [kernel](std::shared_ptr<FoundFile> k) {
         if (!*kernel)
         {
            k->name = "boot/zImage";
            *kernel = k;
         }
      });
   };
   m_root_listed = [this, trees, root, root_part, root_files](const std::shared_ptr<Partition>& p, DirList& list) {
      // the root partition is the first that holds lib, etc and usr
      auto has = [&list](const char* name) {
         for (const auto& e : list.entries)
            if (e.first == name)
               return true;
         return false;
      };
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
   want(0, 512, [this](Bytes& mbr) { read_mbr(mbr, nullptr); });
   run_metadata_passes();
   if (trees->empty() && !m_logical.empty())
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

   // Which set: the known set from this folder whose ROM sizes match
   auto root_file = [&root](const std::string& name) -> std::shared_ptr<FoundFile> {
      const auto it = root->find(name);
      return it == root->end() ? nullptr : it->second;
   };
   const Spike2Set* set = nullptr;
   std::vector<KnownFile> roms;
   for (size_t i = 0; i < spike2_set_count && !set; i++)
   {
      const Spike2Set& k = spike2_sets[i];
      if (game->name != k.folder)
         continue;
      const std::vector<KnownFile> k_roms = spike2_roms(k);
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
   if (!set && known_sets_only)
      throw SetSkipped("PinMAME has no set for this code version yet (game folder " + game->name + ").");
   const std::string set_name = set ? set->set : game->name;
   say(set ? std::string("Set: ") + set->set + " - " + set->title : "This code version has no PinMAME set yet; the zip is named after its folder.");
   auto known_rom = [&roms](const std::string& name) -> const KnownFile* {
      for (const KnownFile& k : roms)
         if (name == k.name)
            return &k;
      return nullptr;
   };

   // The set: the game folder, the root partition's files, the kernel
   std::vector<std::shared_ptr<FoundFile>> files = game->files;
   for (const std::string& name : root_files)
   {
      if (set && !known_rom(name))
         continue;
      const auto f = root_file(name);
      if (!f)
      {
         if (set)
            throw BuildError("The root partition has no /" + name.substr(5));
         continue;
      }
      if (!f->mapped)
         throw BuildError("Could not map " + name);
      files.push_back(f);
   }
   const auto zimage = *kernel;
   if (zimage)
      files.push_back(zimage);
   else
      say("The boot partition has no zImage: the game will show \"Game validation error\" after a few idle minutes.");
   {
      std::unordered_set<std::string> names;
      for (const auto& f : files)
         if (!names.insert(lower(f->name)).second)
            throw BuildError("Two files have the same name, " + f->name);   // PinMAME matches names in a zip ignoring case
   }

   // The CRCs of what landed, the ROMs' checked against the set. A zip of this size is not left behind when it is
   // refused or the build is stopped
   std::string target;
   try
   {
      target = write_zip(out_dir, set_name, files, [this, set, &files, &known_rom, zimage](OutFile&) -> std::string {
         if (!set)
            return "";
         bool ok = true;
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
            say("CRC MISMATCH: " + landed->name + " is " + hex8(landed->crc) + ", the set needs " + hex8(known->crc));
         }
         return ok ? "" : "The files do not match the set. Is the file complete?";
      });
   }
   catch (...)
   {
      std::error_code ec;
      fs::remove(out_dir / path_u8(set_name + ".zip.partial"), ec);   // the build's own error is the one to show
      throw;
   }
   say("Done: " + target + " (" + mb_of(target) + " MB, " + std::to_string(files.size()) + " files" + (set ? ", all ROM CRCs match" : "") + ")");
   stage("Done", 1);
   return target;
}

// ---------- Chicago Gaming

struct CgcContext
{
   const CgcGame* game;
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
   m_image = image_of(path);
   m_inputs.push_back([this] { return m_image->open(); });
   if (!again)
      say(image_line("Image: ", path, *m_image));
   auto c = std::make_shared<CgcContext>();
   c->game = &game;
   m_preload_nested = true;
   m_root_listed = [this, c](const std::shared_ptr<Partition>& p, DirList& entries) {
      const CgcGame& game = *c->game;
      // the machine's root file system: the one with the program
      resolve(p, game.program, 0, [this, c, p](uint32_t) {
         if (c->root)
            return;
         c->root = p;
         for (const KnownFile& rom : c->game->roms)
         {
            const std::string guest = rom.name;
            resolve(p, guest, 0, [this, c, p, guest](uint32_t n) { cgc_take(c, p, n, guest); });
         }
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
   if (!c->root)
      throw NoGame("No " + name + " found in the image. Choose " + name + "'s software for your machine (" + game.code
         + "), the card image in it, or a dump of the machine's eMMC.");

   // The set PinMAME knows: its code version's ROMs
   const std::string version = std::string("PinMAME's ") + game.set + " is " + name + "'s " + game.code + ".";
   for (const KnownFile& rom : game.roms)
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
      if (!f->mapped)
         throw BuildError("Could not map " + guest);
      if (guest.rfind(std::string(game.data_dir) + "/", 0) == 0)
         banks++;
      files.push_back(f);
   }
   say(std::string("Root file system: ") + (c->root->nest ? "the eMMC image's" : "the image's") + "; " + std::to_string(game.roms.size()) + " ROMs and "
      + std::to_string(banks) + " " + game.data_what);
   if (banks == 0)
      say(std::string("No ") + game.data_what + " (" + game.data_dir + "/" + (*game.data_suffix ? std::string("*") + game.data_suffix : "")
         + "): the game will not have them.");
   say(std::string("Set: ") + game.set + " - " + game.title);

   const std::string target = write_zip(out_dir, game.set, files, [this, c, &game, &version](OutFile&) -> std::string {
      bool ok = true;
      for (const KnownFile& rom : game.roms)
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

// A Pedretti kit's game package is a gzipped tar. Its regular files: the path, the size, and where the data starts in
// the unpacked stream
struct TarEntry
{
   std::string name;
   int64_t size, at;
};

std::unique_ptr<ForwardReader> open_gzip(const fs::path& path)
{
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

static std::vector<TarEntry> list_tar(Builder& b, const fs::path& path, const std::function<void()>& check, const std::function<void(const std::string&)>& stage)
{
   (void)b;
   std::vector<TarEntry> list;
   const std::string file = name_of(path);
   stage("Reading " + file);
   try
   {
      auto r = open_gzip(path);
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
         r->skip_to(r->position + (size + 511) / 512 * 512);
      }
   }
   catch (const InvalidData&)
   {
      throw BuildError(file + " is not a game package (.code).");
   }
   catch (const EndOfStream&)
   {
      throw BuildError(file + " ends early. Is the file complete?");
   }
   return list;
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
