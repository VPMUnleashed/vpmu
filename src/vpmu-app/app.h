// license:BSD-3-Clause

// VPMU app: the window's state and its pages (ui.cpp); main.cpp runs it, or the command line without a window
#pragma once

#include "checks.h"
#include "library.h"
#include "update.h"
#include "vpx.h"

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <thread>

// Files built into the app (embed.cmake)
extern const unsigned char font_noto_sans[];
extern const size_t font_noto_sans_size;
extern const unsigned char license_imgui[];
extern const size_t license_imgui_size;
extern const unsigned char license_sdl3[];
extern const size_t license_sdl3_size;
extern const unsigned char license_noto_sans[];
extern const size_t license_noto_sans_size;

// Something that runs beside the window (the ROM Builder, a repair, the update check): its end is picked up by the
// next frame. The work touches only what it was given: a job still running when the app quits is left to end alone
class Job
{
public:
   ~Job();
   bool busy() const { return m_busy; }
   void start(std::function<void()> work, std::function<void()> then);
   void poll();   // runs `then` on the window's thread once the work is done

private:
   std::thread m_thread;
   std::shared_ptr<std::atomic<bool>> m_finished;
   bool m_busy = false;
   std::function<void()> m_then;
};

// The games of one machine: its sets, newest first
struct GameGroup
{
   std::string title;
   std::vector<size_t> sets;        // into App's rows
   int have = 0;                    // sets found (ready or not)
   int ready = 0;
};

class App
{
public:
   explicit App(const Overrides& o);
   ~App();

   void refresh();                  // finds VPX again, checks everything, (re)loads the library, checks the sets
   void draw(float width, float height);
   bool wants_quit() const { return m_quit; }
   void open_url(const std::string& url);
   void set_open_url(std::function<void(const std::string&)> f) { m_open_url = std::move(f); }

private:
   void draw_games();
   void draw_check();
   void draw_about();
   void draw_repair_popup();
   void rebuild_groups();
   void add_game();
   void watch(const GameRow& g);
   void start_repair();
   void fix(const std::string& id);
   void message(std::string text, bool error = false);
   std::string report();

   Overrides m_overrides;
   Vpx m_vpx;
   Library m_lib;
   LibraryState m_lib_state;
   std::vector<Check> m_checks;
   int m_problems = 0;

   std::vector<GameRow> m_rows;
   std::vector<GameGroup> m_groups;
   uint64_t m_rows_generation = ~0ull;
   bool m_only_mine = true;
   char m_filter[64] = {};

   Job m_builder, m_repair, m_update;
   UpdateResult m_update_result;
   bool m_update_done = false;

   std::string m_message;
   bool m_message_error = false;
   bool m_quit = false;
   bool m_ask_repair = false;
   bool m_select_check = false;
   std::function<void(const std::string&)> m_open_url;
};
