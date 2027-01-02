// license:BSD-3-Clause

// VPMU app: VPMU's library (vpmu64.dll, libvpmu.so, libvpmu.dylib), loaded at run time from the plugin folder VPX
// uses: the games it runs and the check PinMAME makes of a game's set when the game starts
#pragma once

#include "common.h"
#include "vpx.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>

enum class SetStatus { Unknown, Ready, Missing, Wrong };

// Where a set is: a table's own roms folder (VPX 10.9's layout), or the shared roms folder
struct SetPlace
{
   std::string table;               // the table folder's name; empty: the shared roms folder
   fs::path roms;                   // the folder the set is in
   fs::path pinmame;                // the PinMAME folder the plugin uses there (a table's: <table>/pinmame)
   SetStatus status = SetStatus::Unknown;
   std::vector<std::string> wrong;  // "<file>: <what is wrong>"
};

struct GameRow
{
   std::string name, clone_of, title, year, maker;
   SetStatus status = SetStatus::Unknown;   // Ready if it is ready somewhere, else ROMs wrong if it is somewhere
   int roms = 0;                    // ROM files in the set
   std::vector<std::string> wrong;  // "<file>: <what is wrong>" (the first place it is wrong in)
   std::vector<SetPlace> places;    // where it is: the tables' own roms folders holding it, then the shared one
   // A custom set: a changed version of one of the games, in no driver of the library's. Its zip says what it is
   // (src/libpinmame/customs.h); the library lists those in the folders it is given
   struct Custom
   {
      std::string base;             // the library's set whose machine it runs on
      std::string version, date;    // its maker's version, the day its files are from ("2026-12-30"); empty: not known
   };
   std::string custom_text() const;   // "a custom version of jpark_116h, version 3, from 2026-12-30"
   bool is_custom() const { return !custom.base.empty(); }
   Custom custom;
   std::string where() const;       // the tables' names and "roms folder", for a list
   const SetPlace* ready_place() const;
};

// A game's name and model without the version: "Iron Maiden (Limited Edition 1.17.0)" -> "Iron Maiden (Limited
// Edition)"; a title without one as it is
std::string machine_title(const std::string& title);

// Where Add a game puts a set, by the user's setup. Sets kept with the tables (Vpx::sets_with_tables): the roms folder
// of the table that holds another version of the same game (the same model first: LE, Pro, ...); if no table does,
// the shared roms folder. Otherwise the shared roms folder. Empty if there is none; why says where and why, or why not.
// A custom set that is there stays where it is; a new one goes where its base's would (`custom_base`: VPMU's set it runs
// on the machine of, for a set the library does not list)
fs::path place_set(const Vpx& x, const std::vector<GameRow>& games, const std::string& set, std::string& why, const std::string& custom_base = {});

class Library
{
public:
   Library();
   ~Library();
   Library(const Library&) = delete;
   Library& operator=(const Library&) = delete;

   bool open(const fs::path& file, std::string& error);
   void close();
   bool is_open() const { return m_lib != nullptr; }
   const fs::path& file() const { return m_file; }

   // Lists the games and checks every set on a worker thread, where the plugin would load it: each table's own roms
   // folder (the sets in it), then the shared roms folder; rows() has what is done so far
   void start_scan(const PinmameFolders& f, const std::vector<TableFolder>& tables);
   bool scanning() const { return m_running.load(); }
   void stop_scan() { if (scanning()) m_stop = true; }   // it ends after the set in hand: scanning() says when
   void progress(int& done, int& total) const { done = m_done.load(); total = m_total.load(); }
   std::vector<GameRow> rows() const;
   uint64_t generation() const { return m_generation.load(); }   // changes whenever rows() does
   std::string scan_error() const;

   // The same, here and now (the command line)
   bool scan(const PinmameFolders& f, const std::vector<TableFolder>& tables, std::vector<GameRow>& out, std::string& error);
   // The games alone, their sets not checked
   bool games(const PinmameFolders& f, std::vector<GameRow>& out, std::string& error);

private:
   struct Api;
   bool configure(const PinmameFolders& f, std::string& error);
   void run_scan(bool publish, std::vector<GameRow>* out);
   void add_customs(const SetPlace* of_table, std::vector<GameRow>& rows);   // of the roms folder the library has now
   void wait();

   PinmameFolders m_shared;
   std::vector<TableFolder> m_tables;

   void* m_lib = nullptr;
   fs::path m_file;
   std::unique_ptr<Api> m_api;
   std::thread m_thread;
   mutable std::mutex m_mutex;
   std::vector<GameRow> m_rows;
   std::string m_error;
   std::atomic<bool> m_running { false };
   std::atomic<bool> m_stop { false };
   std::atomic<int> m_done { 0 }, m_total { 0 };
   std::atomic<uint64_t> m_generation { 0 };
};

const char* status_text(const GameRow& g);
