// license:BSD-3-Clause

// The ROM builder: a PinMAME ROM set from the game's software for the user's machine (Stern Spike 1 and Spike 2,
// FunHouse 2.0, Whirlwind: Total Chaos, Tales of the Arabian Nights' remake, Chicago Gaming's Pulp Fiction, Cactus
// Canyon and WPC remakes, Spooky Pinball's Unity games, Barrels of Fun's Godot games, Haggis Pinball's and HEXA Pinball's
// MPF games), read where it lies - no temporary copy - in a few forward passes, written as <set>.zip (stored), every file
// checked against the set's CRCs. Given a folder, a set from each game's software in it and its subfolders, one at a time.
#pragma once

#include "custom_set.h"
#include "sets.h"
#include "source.h"
#include "spike2_tables.h"

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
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

// A key the build asks the user for (ask_key)
struct KeyRequest
{
   std::string question;    // what it opens, and what becomes of it
   std::string format;      // what such a key looks like
   std::string wrong;       // why the key given last was not taken; empty the first time it is asked
   std::string title = "The update's key";   // which key it is, in a few words
   std::string field = "Key";                // what is typed: "Key", "Passphrase"
   bool more = false;       // another is asked for after it: a passphrase, then the game's key
   bool optional = false;   // the set is made without it: the key goes in a file beside the set
};

// Asked when the software is a custom: a changed version of a game VPMU has a set for, in no set of its own (ask_custom).
// Its set gets a name of its own, <game>_<name>, and runs on the machine of `base` (custom_set.h)
struct CustomRequest
{
   std::string game;                 // what its set's name starts with: "jpark"
   std::string base, base_title;     // VPMU's set it is a version of: the same game and model, with the same devices
   std::string title;                // the game with the card's own code version, which VPMU may have no set of: base_title
                                     // with that version in it
   std::string version, date;        // the code version the card says it is, and the day of its newest file; empty: not known
   std::vector<std::string> differ;  // the files that are not Stern's, when everything else is a set's of VPMU's: a file
                                     // from Stern itself is damaged then
   std::string wrong;                // why the last answer was not taken; empty the first time it is asked
   bool older = false;               // it was not taken because the custom that is there is newer
};
struct CustomAnswer
{
   std::string name;                 // as typed (custom_set_name); empty: do not build it. A custom's that is there: an update of it
   std::string title, version;       // as lists show it, and its version as its maker names it; empty: an update's stays as
                                     // it is, a new one gets a title of the game's and its name
   bool older_too = false;           // an older one takes the place of the newer
};

// A game's set made already (a build's, here or on another computer, shared or downloaded) of a game that runs on
// something VPMU keeps beside itself, in no set: which game, by the files that tell its version at their paths in the
// set, sizes and CRCs. One of them, or none
struct MadeSet
{
   const ProcGame* proc = nullptr;       // VPMU's Python; Unity's player for a Unity display; the maker's PinMAME
   const SpookyGame* spooky = nullptr;   // Unity's player (Windows; on Linux the set holds the game's own)
   const FastGame* godot = nullptr;      // Godot's release build: a Barrels of Fun game, or a Spooky game on Godot
   bool spooky_godot = false;            //  (Looney Tunes)
   const MpfGame* mpf = nullptr;         // MPF (Windows)
   explicit operator bool() const { return proc || spooky || godot || mpf; }
   std::string set() const;
   std::string name() const;
   std::string title() const;
};

struct Partition;
struct Nest;
struct FoundFile;
struct Tree;
struct DirList;
struct MapState;
struct CgcContext;
class OutFile;
struct PlayerFile;
// A file of a gzipped tar (a Pedretti kit's game package, a Pinball Brothers update): the path, the size, and where the
// data starts in the unpacked stream
struct TarEntry
{
   std::string name;
   int64_t size = 0, at = 0;
};
struct ZipMember;
struct GodotUnlocked;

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

   // A folder's build sets these on each file's build: keep a set the output folder holds, and pass over software of
   // a version PinMAME has no set for (SetSkipped). Without them such software is not built either (BuildError): no
   // build writes a zip no set of PinMAME's is
   bool keep_existing = false, known_sets_only = false;
   // A folder's build: go on where the earlier build of the same folder into the same output folder left off
   bool continue_run = false;
   // Where each set goes, by its name, once the software is known (the output folder when it is not set or returns
   // that or nothing): the app's placement by the user's setup, a table's own roms folder. It may throw BuildError
   std::function<fs::path(const std::string& set)> place;
   // Where VPMU's Python goes, for a game that runs on it (a P-ROC game's): VPMU's own folder's python/, beside its
   // library (the app sets it: the plugin folder of VPX's VPMU). It is installed once there for every such game and is
   // in no set: a set is one file, the game's. Empty: the set is built, and the build says that it installed no Python
   fs::path python_dir;
   // Where Unity's player goes, for a game made with Unity (Spooky Pinball's), on Windows: VPMU's own folder's unity/,
   // the player of each Unity version in <version>/ there, where the library looks for it. As python_dir: installed
   // once, in no set; empty: the build says that it installed none
   fs::path unity_dir;
   // Where the maker's own PinMAME goes, for a game whose menu runs it (ProcGame::maker_pinmame: Bride of Pinbot
   // 2.0's): VPMU's own folder's pinmame/, each one in <its CRC>/ there with VPMU's 32-bit stand-in for the USB chip's
   // library (FTD2XX.dll, from VPMU's folder's ftd2xx32.dll), where the library's host looks for it. As python_dir:
   // installed once, in no set; empty: the build says that it installed none
   fs::path pinmame_dir;
   // Where Godot's release build goes, for a game made with Godot (Barrels of Fun's), on Windows: VPMU's own folder's
   // godot/, each version's in <version>/ there, where the library looks for it. As unity_dir: installed once, in no
   // set; empty: the build says that it installed none
   fs::path godot_dir;
   // Where what runs an MPF game goes (Haggis Pinball's, HEXA Pinball's: Python, MPF and MPF-MC), on Windows: VPMU's own
   // folder's mpf/, each MPF version's in <version>/ there, where the library looks for it. As unity_dir: installed once,
   // in no set; empty: the build says that it installed none
   fs::path mpf_dir;
   // The Barrels of Fun games the build knows, and the Godot releases they run on: PinMAME's (sets.h). A test gives
   // its own
   std::span<const FastGame> fast_rows { fast_games, fast_game_count };
   std::span<const GodotEngine> godot_rows { godot_engines, godot_engine_count };
   // The MPF games the build knows (Haggis Pinball's, HEXA Pinball's), and what runs them: PinMAME's (sets.h). A test
   // gives its own
   std::span<const MpfGame> mpf_rows { mpf_games, mpf_game_count };
   std::span<const MpfKit> mpf_kit_rows { mpf_kits, mpf_kit_count };
   std::span<const FastGame> spooky_godot_rows { spooky_godot_games };
   // The Stern Spike 1 and Spike 2 sets a card's game folder is matched with, and the Spike 2 root partition's files:
   // PinMAME's (sets.h). A test gives its own
   std::span<const KnownSet> spike1_rows { spike1_sets, spike1_set_count };
   std::span<const Spike2Set> spike2_rows { spike2_sets, spike2_set_count };
   std::span<const KnownFile> spike2_root_rows { spike2_root };
   // Asked before the build reads a part VPMU does not ship from its maker's server (Unity's player, for a Spooky
   // Pinball game; Python 2.7 and its packages, for a P-ROC game; Godot's release build, for a Barrels of Fun game;
   // MPF with its Python and packages, for an MPF game):
   // the question says what, from where and how much.
   // true: go ahead. Not set, or false: the build stops and says how to give that part instead. Called on the
   // build's thread
   std::function<bool(const std::string& question)> may_download;
#if defined(__APPLE__) && VPMU_MACOS_TANK_BUILD && defined(VPMU_MACOS_RUNTIME_TEST)
   // Synthetic tests only: avoid downloading or executing a real installer.
   std::function<void(const fs::path&)> test_macos_python_install;
#endif
   // Asked when the game's software is encrypted with a key that is the user's (a P-ROC game's .pkg): the build uses
   // it and keeps it nowhere. And, once the set is made, when PinMAME reads a key from a file beside it (optional: a
   // Spike 1 game's LCD videos), but not in a folder's build, which goes on by itself. The answer is the key as typed,
   // empty for none; one that is not taken is asked for again, with what was wrong. Not set: the build stops, or for
   // an optional key goes on, and says how to give the key. Called on the build's thread
   std::function<std::string(const KeyRequest&)> ask_key;
   // Asked when a Stern Spike 2 card holds a custom of a game VPMU has: what its set is to be called. Not set, or no
   // answer: the build stops, as for software of a version VPMU has no set for. Not in a folder's build, which goes on by
   // itself. Called on the build's thread, before the files are copied; after that only when their sizes are a set's
   // and their contents are not
   std::function<CustomAnswer(const CustomRequest&)> ask_custom;
   // The software is to be a custom, also when it is a set's of VPMU's: ask_custom is asked. Refused for another game than
   // a Stern Spike 2 one
   bool as_custom = false;
   // The devices of the Spike 2 sets, which a custom's are compared with (spike2_tables.h): VPMU's. A test gives its own
   std::string_view spike2_devices = known_spike2_devices();
   // The User-Agent of those requests
   std::string user_agent = "VPMU";
   // Given a game's set made already (MadeSet), install only what the game runs on beside VPMU and leave the set where
   // it is, not read but for its directory (the app's Install, for a set that is there without it)
   bool players_only = false;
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

   // Why the game of these files can not be made on this system, by its name; empty: nothing against it
   static std::string not_on_this_system(const std::vector<fs::path>& inputs);

   // A game's set made already, by its directory; none for a zip that is no such set or can not be read
   MadeSet made_set(const fs::path& zip) const;
   // What the game of the set `set` (its zip: `zip`) runs on beside VPMU that is not there now, in the folders this
   // builder is given (python_dir, unity_dir, pinmame_dir, godot_dir, mpf_dir): what it is, where VPMU fetches it from
   // ("its set": nothing is fetched), about how many bytes; or why a build of the set can not give it (`cannot`: a set
   // to make again). Empty: nothing is missing, or the game runs on nothing beside VPMU
   struct Need
   {
      std::string what, from;
      int64_t bytes = 0;
      std::string cannot;
   };
   std::vector<Need> needs(const std::string& set, const fs::path& zip) const;

private:
#if defined(__APPLE__) && VPMU_MACOS_TANK_BUILD
   void install_macos_tank_python();
#endif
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
   // a regular file's bytes, read in the metadata passes: for a file of a few KB (a list the build reads)
   void read_small(const std::shared_ptr<Partition>& p, const Bytes& inode, OnBytes done);
   // Files of a few MB, whole, in memory: there after the next run_metadata_passes()
   std::vector<std::shared_ptr<Bytes>> want_files(const std::vector<std::shared_ptr<FoundFile>>& files);
   void resolve(const std::shared_ptr<Partition>& p, const std::string& path, int depth, OnInode found);
   void resolve_step(const std::shared_ptr<Partition>& p, const std::shared_ptr<std::vector<std::string>>& parts, uint32_t dir, size_t i,
      int depth, OnInode found);
   void elg_games(const std::shared_ptr<Partition>& p, uint32_t games);
   void root_listed(const std::shared_ptr<Partition>& p, DirList& list);
   void fat_root_file(int64_t lba, const std::string& name, std::function<void(std::shared_ptr<FoundFile>)> found);
   void add_tree(const std::shared_ptr<Partition>& p, uint32_t dir, const std::string& prefix, const std::shared_ptr<Tree>& tree);
   void read_spk(const fs::path& path);

   // Each file's digest, to tell which of them are the same: one forward pass of the input over all of them. Empty for
   // a file that is not read whole (its blocks where another file's lie: a damaged file system)
   std::vector<std::string> digest_files(const std::vector<std::shared_ptr<FoundFile>>& files);
   // the zip
   fs::path set_folder(const fs::path& out_dir, const std::string& set_name);   // where the set goes: place's, else out_dir
   // `comment`, when set: the zip's comment, made once the files are checked, from where the comment starts (it ends the zip)
   // `late`, when set: asked once the files are checked and taken, for files made out of what was checked, and for another
   // name than the set was begun with
   struct LateFiles
   {
      std::string set_name;   // empty: the same
      std::vector<std::pair<std::string, Bytes>> files;
   };
   std::string write_zip(const fs::path& out_dir, const std::string& set_name, std::vector<std::shared_ptr<FoundFile>>& files,
      const std::function<std::string(OutFile&)>& verify, const std::function<Bytes(OutFile&, int64_t comment_at)>& comment = {},
      const std::function<LateFiles()>& late = {});

   // the machines
   std::string build_one(const std::vector<fs::path>& inputs, const fs::path& out_dir);
   std::string build_folder(const fs::path& folder, const fs::path& out_dir);
   std::string tally() const;
   std::shared_ptr<ImageSource> image_of(const fs::path& path);
   std::string build_spike1(const fs::path& image, const fs::path& out_dir);
   void video_key_file(const std::string& set, const fs::path& folder);
   std::string build_spike2(const fs::path& image, const fs::path& out_dir);
   // A Spike 2 custom: the set of VPMU's it is a version of - by its programs' devices (`programs`: each code's, and what
   // the message calls it), then its version and how many of its files have the sizes of that set's - and its name and
   // texts, asked for. Throws BuildError when its machine is none of VPMU's, or there is no answer
   struct Custom
   {
      const Spike2Set* base = nullptr;
      std::string name;
      CustomSet set;
   };
   bool m_may_be_custom = false;   // it is a Spike 2 card
   Custom plan_custom(const std::string& folder, const std::string& version, const std::vector<std::shared_ptr<FoundFile>>& files,
      const std::vector<std::pair<std::string, Bytes>>& programs, std::vector<std::string> differ, const fs::path& out_dir);
   // a Spike 2 card's program that chooses the code and the codes its list gives after the first: the set's files for
   // them (none without one)
   std::vector<std::shared_ptr<FoundFile>> spike2_code_menu(const std::shared_ptr<Tree>& game, const std::shared_ptr<Tree>& menu,
      const Bytes& conf, const std::shared_ptr<FoundFile>& ld, const std::map<int, int64_t>& numbered);
   std::string build_cactus_canyon(const fs::path& image, const fs::path& out_dir, bool again);
   std::string build_cgc(const CgcGame& game, const fs::path& image, const fs::path& out_dir, bool again);
   // one machine's code versions in the same passes (Pulp Fiction's): the set is the code whose ROMs the image holds
   std::string build_cgc(std::span<const CgcGame* const> codes, const fs::path& image, const fs::path& out_dir, bool again);
   void cgc_data(const std::shared_ptr<CgcContext>& c, const std::shared_ptr<Partition>& p, const std::string& dir, const Bytes& di);
   void cgc_take(const std::shared_ptr<CgcContext>& c, const std::shared_ptr<Partition>& p, uint32_t inode, const std::string& guest);
   std::string build_kit(const PedrettiKit& kit, const std::vector<fs::path>& inputs, const fs::path& out_dir);
   std::string build_totan(const fs::path& image, const fs::path& out_dir);
   std::string build_pb(const PbGame& game, const fs::path& image, const fs::path& out_dir);
   std::string build_pb_set(const PbGame& game, const fs::path& set_file, const fs::path& out_dir);
   std::map<std::string, std::shared_ptr<FoundFile>> pb_set_files(const fs::path& set_file);
   std::string build_pb_update(const std::vector<fs::path>& inputs, const fs::path& out_dir);
   std::string build_pb_whole(const PbGame& game, fs::path whole, fs::path update, const std::vector<fs::path>& packages, const fs::path& out_dir);
   // a machine's root file system out of its partition's backup (Pinball Brothers' Alien's): the set's files from it
   struct RootFiles
   {
      std::map<std::string, std::shared_ptr<FoundFile>> by_name;   // the set's names
      size_t tree_count = 0;   // of them, the folders' files
      int input = -1;
   };
   RootFiles take_root(const std::string& what, int64_t device, std::function<std::unique_ptr<Stream>()> open,
      std::span<const char* const> trees, std::span<const char* const> files, const std::string& base, const std::string& whose,
      const std::string& version);
   // what an update goes over, lowest first: a set or an image, and the updates between (machines.cpp)
   struct PbUnder;
   PbUnder pb_find_under(const PbGame& row, const fs::path& given, const PbGame* its, const std::map<const PbGame*, fs::path>& updates,
      const fs::path& beside, const std::vector<fs::path>& set_folders) const;
   std::map<std::string, TarEntry> pb_update_files(const fs::path& update);
   size_t pb_lay_over(std::map<std::string, std::shared_ptr<FoundFile>>& by_name, const fs::path& update, const std::map<std::string, TarEntry>& held);
   // a Pinball Brothers game's files off its maker's restore image; and the set written, the version's files checked
   RootFiles pb_image_files(const PbGame& game, const fs::path& image, const std::string& version);
   std::string write_pb(const PbGame& game, std::map<std::string, std::shared_ptr<FoundFile>>& by_name, const fs::path& out_dir,
      const std::string& version);
   void drop_case_twins(std::map<std::string, std::shared_ptr<FoundFile>>& by_name, const std::string& base,
      const std::function<bool(const FoundFile&)>& keep);
   std::string build_spooky(const std::vector<fs::path>& inputs, const fs::path& out_dir);
   std::string build_fast(const std::vector<fs::path>& inputs, const fs::path& out_dir);
   std::string build_mpf(const std::vector<fs::path>& inputs, const fs::path& out_dir);
   std::string build_mpf_zip(const fs::path& update, const std::vector<fs::path>& given, const fs::path& out_dir);
   std::string write_mpf(const MpfGame& game, std::vector<std::shared_ptr<FoundFile>>& files, std::vector<std::string>& folders, const fs::path& out_dir);
   const MpfKit* mpf_kit_of(const MpfGame& game) const;   // what runs it, nullptr: a version the build does not know
   bool has_mpf(const MpfGame& game) const;               // it is beside VPMU, whole
   void install_mpf(const MpfGame& game, const std::vector<fs::path>& given, const fs::path& update);
   std::string build_spooky_godot(const std::vector<fs::path>& inputs, const fs::path& out_dir);
   // The keys of a game's locked pack that were typed where its update's passphrase was asked for: kept for that question
   // of the same build, wiped after it, or when the build stops before
   struct EarlyKeys
   {
      bool locked = false;   // the update is a locked game's, by its name: its key is asked for next
      std::vector<std::string> typed;
      void wipe();
      ~EarlyKeys() { wipe(); }
   };
   // A gzipped tar encrypted with a passphrase (OpenPGP): the passphrase asked for until it opens the file, then what
   // reads the tar with it. `whose`: whose update it is, for the question ("Halloween's"); `early`: for an update whose
   // game may be locked with a key of its own
   std::function<std::unique_ptr<ForwardReader>()> open_with_passphrase(const fs::path& package, const std::string& whose, EarlyKeys* early = nullptr);
   // A game's pack unlocked (package.h), by its header and directory: with a key typed early, else the key asked for until
   // it opens it, and kept nowhere
   GodotUnlocked unlock_pack(const Bytes& header, const Bytes& directory, const std::string& game, const EarlyKeys& early);
   void install_godot(const FastGame& game, fs::path templates, const fs::path& update);
   bool has_godot(const FastGame& game) const;   // Godot's release build of the game's version is beside VPMU
   std::string build_proc(const std::vector<fs::path>& inputs, const fs::path& out_dir);
   std::string build_made_set(const std::vector<fs::path>& inputs, const fs::path& out_dir);
   MadeSet made_set_of(const std::vector<ZipMember>& members) const;
   std::string build_proc_image(const ProcGame& game, const fs::path& image, std::function<std::unique_ptr<Stream>()> open_update,
      const std::vector<ZipMember>& members, const std::string& update_file, const fs::path& out_dir);
   std::vector<PlayerFile> unity_player_of(const std::string& game, const std::string& unity, const std::string& changeset,
      const std::vector<std::string>& managed, fs::path installer, const fs::path& package);
   void add_memory_files(std::vector<PlayerFile>& held, const std::string& prefix, std::map<std::string, std::shared_ptr<FoundFile>>& files_by_name);
   // A kit's files (KitPart): fetched from their makers but for those the user has, each at its SHA-256; and what goes
   // on the disk out of them, by its path below the kit's folder (`site`: its site-packages)
   using KitQuestion = std::function<std::string(const std::vector<const KitPart*>& missing, int64_t bytes)>;
   std::vector<Bytes> kit_files_of(const std::string& what, const std::vector<KitPart>& kit_parts, const std::vector<fs::path>& given,
      const fs::path& package, const KitQuestion& question, const std::string& refused);
   // (a python_zip's lib/ holds its version's folder, which `site` lies in)
   std::map<std::string, Bytes> unpack_kit(const std::vector<KitPart>& kit_parts, std::vector<Bytes>& data, const std::string& site,
      std::vector<std::vector<std::string>>* taken = nullptr);
   std::vector<PlayerFile> python_kit_of(const std::string& game, const std::vector<KitPart>& kit_parts, const std::vector<fs::path>& given,
      const fs::path& package, const std::string& version = "2.7");
   void install_python(const ProcGame& game, const std::vector<fs::path>& given, const fs::path& package);
   fs::path python_dir_of(const ProcGame& game) const;
   void install_unity(const std::string& game, const std::string& unity, const std::string& changeset, const std::vector<std::string>& managed,
      const fs::path& installer, const fs::path& package);
   void install_maker_pinmame(const ProcGame& game, const Bytes& program);
   // What the builder keeps once beside VPMU (its Python, Unity's player), as its record there has it
   struct Installed
   {
      fs::path dir;
      std::multimap<std::string, std::string> lines;                  // the record's lines but "file", by kind: what each names
      std::map<std::string, std::pair<int64_t, std::string>> files;   // by path below dir: size, SHA-256
      Installed(const fs::path& folder, const std::string& record);
      std::set<std::string> of(const std::string& kind) const;
      bool all_there() const;   // there are files, each at its size
   };
   void install_files(const Installed& had, const std::string& record_name, std::string record, const std::vector<PlayerFile>& files,
      const std::string& what, const std::string& made_of);
   bool runs_already(const ProcGame& game) const;   // what the game runs on besides its set is installed
   // A player put in `dir` some other way (by hand, or by the library out of an older set that held it): no record of
   // VPMU's files, but a file the library starts the game with is there
   static bool put_otherwise(const fs::path& dir, const char* record, std::initializer_list<const char*> starts_with);

   std::atomic<bool> m_cancel { false }, m_pause { false };
   Builder* m_parent = nullptr;
   std::string m_partial;   // the zip write_zip is writing, until it is finished
   std::string m_given;     // what the user chose, for the messages ("the update", "the package"); a set made already: "the set"
   std::string as_chosen(const char* usual) const { return m_given.empty() ? usual : m_given; }
   std::string m_placed;    // the set `place` was asked for last, and what it said
   fs::path m_placed_dir;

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

// A P-ROC game's update already decrypted (the zip in the maker's .pkg, as a .zip): the game whose ROMs its directory
// lists, else nullptr (machines.cpp)
const ProcGame* proc_game_of_zip(const fs::path& p);
// The Pinball Brothers game whose restore image this is: by its backup's path in it (an ISO 9660 image), or its whole
// disk's image, packed with gzip or not, by its MBR's signature; nullptr for none
const PbGame* pb_game_of_image(const fs::path& path);
// A Pinball Brothers game's update (.upd, a gzipped tar), by its name's end and its first bytes (machines.cpp)
bool pb_is_update(const fs::path& p);
// The update that holds a whole game, when the newer one the set is made with lies beside it: a folder's search takes
// that one alone (machines.cpp)
bool pb_goes_with_another(const fs::path& p);
// A Pinball Brothers game's set made already, by the files that tell its version; nullptr for none (machines.cpp)
const PbGame* pb_game_of_set(const fs::path& p);
// A set of that game made without the update its own goes over (PbGame::between): it plays, with older videos and sounds
bool pb_set_lacks_update(const PbGame& game, const fs::path& set_file);
// An MPF game's update (sets.h, MpfGame), by what it holds: a Clonezilla Live ISO image whose Clonezilla image saved a
// partition of a row's name, or that partition's own file ("<partition>.<file system>-ptcl-img.gz.aa"); or a zip of a
// game's folder with its script (MpfGame::script) (machines.cpp)
bool mpf_is_update(const fs::path& p, std::span<const MpfGame> rows = { mpf_games, mpf_game_count });
// A P-ROC game's set made already (a build's, shared or downloaded): the game whose ROMs its directory lists at their
// paths in the set, sizes and CRCs, else nullptr (machines.cpp)
const ProcGame* proc_game_of_set(const fs::path& p);

} // namespace rombuild
