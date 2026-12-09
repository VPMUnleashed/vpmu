// license:BSD-3-Clause

// VPMU app: VPMU's library (vpmu64.dll, libvpmu.so, libvpmu.dylib), loaded at run time from the plugin folder VPX
// uses: the games it runs and the check PinMAME makes of a game's set when the game starts
#pragma once

#include "common.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>

struct PinmameFolders;

enum class SetStatus { Unknown, Ready, Missing, Wrong };

struct GameRow
{
   std::string name, clone_of, title, year, maker;
   SetStatus status = SetStatus::Unknown;
   int roms = 0;                    // ROM files in the set
   std::vector<std::string> wrong;  // "<file>: <what is wrong>"
};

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

   // Lists the games and checks every set on a worker thread; rows() has what is done so far
   void start_scan(const PinmameFolders& f);
   bool scanning() const { return m_running.load(); }
   void progress(int& done, int& total) const { done = m_done.load(); total = m_total.load(); }
   std::vector<GameRow> rows() const;
   uint64_t generation() const { return m_generation.load(); }   // changes whenever rows() does
   std::string scan_error() const;

   // The same, here and now (the command line)
   bool scan(const PinmameFolders& f, std::vector<GameRow>& out, std::string& error);

private:
   struct Api;
   bool configure(const PinmameFolders& f, std::string& error);
   void run_scan(bool publish, std::vector<GameRow>* out);
   void wait();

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
