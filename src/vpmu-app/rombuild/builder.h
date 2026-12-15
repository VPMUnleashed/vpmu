// license:BSD-3-Clause

// The ROM builder: a PinMAME ROM set from the game's software for the user's machine (Stern Spike 1 and Spike 2,
// FunHouse 2.0, Whirlwind: Total Chaos, Tales of the Arabian Nights' remake, Chicago Gaming's Pulp Fiction, Cactus
// Canyon and WPC remakes), read where it lies - no temporary copy - in a few forward passes, written as <set>.zip
// (stored), every file checked against the set's CRCs. Given a folder, a set from each game's software in it and its
// subfolders, one at a time.
#pragma once

#include "sets.h"
#include "source.h"

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace rombuild
{

// A set not built, by design: it is in the output folder already, or PinMAME has no set for the code version (a
// folder's build asks for both)
struct SetSkipped : BuildError
{
   using BuildError::BuildError;
};

struct Partition;
struct Nest;
struct FoundFile;
struct Tree;
struct DirList;
struct MapState;
struct CgcContext;
class OutFile;

using Bytes = std::vector<uint8_t>;

class Builder
{
public:
   Builder();
   ~Builder();

   std::function<void(const std::string&)> log;
   std::function<void(const std::string& stage, double fraction)> progress;   // fraction < 0: not known

   // Stops the build (it throws Cancelled where it next looks); a folder's build stops the file's build under it too
   void cancel() { m_cancel = true; }
   bool cancelled() const { return m_cancel || (m_parent && m_parent->cancelled()); }
   // Holds the build where it next looks, until cleared
   void set_pause(bool pause) { m_pause = pause; }
   bool paused() const { return m_pause || (m_parent && m_parent->paused()); }

   // A folder's build sets these on each file's build: keep a set the output folder holds, and build no zip for a
   // code version PinMAME has no set for (SetSkipped)
   bool keep_existing = false, known_sets_only = false;
   // A folder's build: go on where the earlier build of the same folder into the same output folder left off
   bool continue_run = false;
   // Where each set goes, by its name, once the software is known (the output folder when it is not set or returns
   // that or nothing): the app's placement by the user's setup, a table's own roms folder. It may throw BuildError
   std::function<fs::path(const std::string& set)> place;
   // Where a folder's build keeps its record of the files it finished (RunRecord)
   static fs::path records_dir;

   // The game's software: one file, a Pedretti kit's files, or one folder. Returns the set's zip (a folder: the
   // output folder). Throws BuildError (SetSkipped) or Cancelled
   std::string build(const std::vector<fs::path>& inputs, const fs::path& out_dir);

   // A folder's build: how many sets it built, kept or passed over, how many files gave none, each file's line
   // ("built", "skipped", "failed"), and its last line
   struct Result
   {
      std::string kind, file, text;
   };
   int built = 0, skipped = 0, failed = 0;
   std::vector<Result> results;
   std::string summary;

   // The game's software in a folder and its subfolders, in the order a folder's build reads it
   static std::vector<fs::path> find_software(const fs::path& folder);
   // The earlier build of this folder into this output folder that did not finish, in a few words; empty if none
   static std::string earlier_run(const fs::path& folder, const fs::path& out_dir);

private:
   struct Request;
   using OnBytes = std::function<void(Bytes&)>;
   using OnDir = std::function<void(DirList&)>;
   using OnInode = std::function<void(uint32_t)>;
   using OnBlocks = std::function<void(std::vector<uint32_t>&)>;
   using RootListed = std::function<void(const std::shared_ptr<Partition>&, DirList&)>;

   void check();
   void say(const std::string& line) { if (log) log(line); }
   void stage(const std::string& s, double f) { if (progress) progress(s, f); }

   // reads: queued, then served in forward passes
   void want(int64_t offset, int length, OnBytes done);
   void read(const std::shared_ptr<Nest>& nest, int64_t offset, int length, OnBytes done);
   bool try_serve(Request& q);
   void run_metadata_passes();
   void advance(ForwardReader& r, int64_t offset, const std::string& stage, int64_t end);

   // partitions and file systems
   void read_mbr(Bytes& mbr, const std::shared_ptr<Nest>& nest);
   void read_ebr(int64_t ext_start, int64_t ebr, const std::shared_ptr<Nest>& nest);
   void add_linux(int64_t lba, const std::shared_ptr<Nest>& nest);
   void preload(const std::shared_ptr<Partition>& p);
   void read_inode(const std::shared_ptr<Partition>& p, uint32_t n, OnBytes done);
   void map_blocks(const std::shared_ptr<Partition>& p, const Bytes& inode, OnBlocks done, bool lenient = false);
   void map_extent_node(const std::shared_ptr<MapState>& st, const Bytes& d, int at);
   void map_indirect(const std::shared_ptr<MapState>& st, uint32_t block, int64_t first, int depth);
   void map_finish(const std::shared_ptr<MapState>& st);
   void read_dir(const std::shared_ptr<Partition>& p, const Bytes& inode, OnDir done);
   void add_file(const std::shared_ptr<Partition>& p, const std::string& name, uint32_t inode);
   void lookup(const std::shared_ptr<Partition>& p, uint32_t dir, const std::string& name, OnInode found);
   void read_link(const std::shared_ptr<Partition>& p, const Bytes& inode, std::function<void(const std::string&)> done);
   void resolve(const std::shared_ptr<Partition>& p, const std::string& path, int depth, OnInode found);
   void resolve_step(const std::shared_ptr<Partition>& p, const std::shared_ptr<std::vector<std::string>>& parts, uint32_t dir, size_t i,
      int depth, OnInode found);
   void elg_games(const std::shared_ptr<Partition>& p, uint32_t games);
   void root_listed(const std::shared_ptr<Partition>& p, DirList& list);
   void fat_root_file(int64_t lba, const std::string& name, std::function<void(std::shared_ptr<FoundFile>)> found);
   void add_tree(const std::shared_ptr<Partition>& p, uint32_t dir, const std::string& prefix, const std::shared_ptr<Tree>& tree);
   void read_spk(const fs::path& path);

   // the zip
   std::string write_zip(const fs::path& out_dir, const std::string& set_name, std::vector<std::shared_ptr<FoundFile>>& files,
      const std::function<std::string(OutFile&)>& verify);

   // the machines
   std::string build_one(const std::vector<fs::path>& inputs, const fs::path& out_dir);
   std::string build_folder(const fs::path& folder, const fs::path& out_dir);
   std::string tally() const;
   std::shared_ptr<ImageSource> image_of(const fs::path& path);
   std::string build_spike1(const fs::path& image, const fs::path& out_dir);
   std::string build_spike2(const fs::path& image, const fs::path& out_dir);
   std::string build_cactus_canyon(const fs::path& image, const fs::path& out_dir, bool again);
   std::string build_cgc(const CgcGame& game, const fs::path& image, const fs::path& out_dir, bool again);
   void cgc_data(const std::shared_ptr<CgcContext>& c, const std::shared_ptr<Partition>& p, const std::string& dir, const Bytes& di);
   void cgc_take(const std::shared_ptr<CgcContext>& c, const std::shared_ptr<Partition>& p, uint32_t inode, const std::string& guest);
   std::string build_kit(const PedrettiKit& kit, const std::vector<fs::path>& inputs, const fs::path& out_dir);
   std::string build_totan(const fs::path& image, const fs::path& out_dir);

   std::atomic<bool> m_cancel { false }, m_pause { false };
   Builder* m_parent = nullptr;
   std::string m_partial;   // the zip write_zip is writing, until it is finished

   std::vector<std::unique_ptr<Request>> m_pending;
   std::vector<std::shared_ptr<Partition>> m_partitions;
   // what the files are copied from, each opened anew for its pass: the image or the .spk first, then FunHouse
   // 2.0's packages
   std::vector<std::function<std::unique_ptr<ForwardReader>()>> m_inputs;
   // what a partition's root directory is handed to: Spike 1's search for the game folder, unless another
   // machine's build has set its own
   RootListed m_root_listed;
   // a Spike 2 card's ways, each off unless its build sets it: a FAT partition is handed to m_fat_found; the
   // extended partition is set aside in m_logical, to be read only when the primary ones hold no game; and a file
   // system is read whole up front (preload)
   std::function<void(int64_t)> m_fat_found;
   std::vector<int64_t> m_logical;
   bool m_set_aside_logical = false;
   bool m_whole_up_front = false;
   // Chicago Gaming's: a file system in a nested image is read whole up front
   bool m_preload_nested = false;
   std::shared_ptr<ImageSource> m_image;
   std::shared_ptr<ImageSource> m_listed;   // a .7z build() listed to read its card image's name
   std::shared_ptr<Partition> m_game_part;
   std::string m_folder;
   bool m_has_folder = false;
   std::vector<std::shared_ptr<FoundFile>> m_files;
   std::unordered_map<int64_t, Bytes> m_windows;
};

} // namespace rombuild
