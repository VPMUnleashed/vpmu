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
#include <map>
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
extern const unsigned char license_zlib[];
extern const size_t license_zlib_size;
extern const unsigned char license_lzma[];
extern const size_t license_lzma_size;
extern const unsigned char license_zstd[];
extern const size_t license_zstd_size;

// Something that runs beside the window (a set's build, a repair, the update check): its end is picked up by the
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

// What a set's game runs on beside VPMU that is not there (the ROM builder's needs()): the Games list's short word for
// it, its tooltip, and whether Install can put it there (false: the set must be made again)
struct SetNeeds
{
   std::string label, tip;
   bool can_install = true;
};

class App
{
public:
   explicit App(const Overrides& o);
   ~App();

   // Finds VPX again, checks everything, (re)loads the library, checks the sets. VPX, its tables and its folders may be
   // on a drive or a server that takes long to answer, so this runs beside the window, which shows what was found before
   // (at the start: that it looks) until it is done; then `then` runs
   void refresh(std::function<void()> then = {});
   void draw(float width, float height);
   bool wants_quit() const { return m_quit; }
   void open_url(const std::string& url);
   void set_open_url(std::function<void(const std::string&)> f) { m_open_url = std::move(f); }

   // The system's dialogs that choose a folder, the game's software (files, for Add a game) or VPX's settings files;
   // `done` gets the paths, none when the dialog was cancelled, and may run on another thread
   enum class Pick { Folder, Software, Settings };
   using Picker = std::function<void(Pick what, std::function<void(std::vector<std::string>)> done)>;
   void set_picker(Picker p) { m_picker = std::move(p); }
   // Files or a folder dropped on the window: the software for Add a game
   void drop_begin() { m_drops.clear(); }
   void dropped(const std::string& path);
   // The window's close: true when it may close now; a set being built asks first
   bool close_requested();

private:
   struct BuildRun;
   struct Picked;
   struct UpdateRun;

   bool looking() const { return m_refresh.busy() || m_found; }   // a refresh() is not done yet
   void take_found();
   void start_checks();
   void draw_looking();
   void draw_vpx_line();
   void draw_vpx_popup();
   void use_vpx(const fs::path& dir);
   void list_vpx(const std::vector<VpxInstall>& found);
   int listed_vpx(const fs::path& dir) const;
   void draw_ini_popup();
   void use_inis(const std::vector<fs::path>& files);
   void use_sets(const fs::path& dir);
   void draw_roms_popup();
   void draw_update_popup();
   void start_update_check(bool then_ask);
   void ask_update();
   void start_download();
   void install_update();
   void draw_games();
   void draw_add_game();
   void draw_build_popups();
   void draw_check();
   void draw_about();
   void draw_repair_popup();
   void rebuild_groups();
   void build_clicked();
   // Where Add a game's sets go: the output folder, and each set's own when they go with their tables
   struct BuildTarget
   {
      fs::path out;
      bool by_game = false;
      std::string text;
      std::string warning;   // VPMU does not load sets from there
   };
   BuildTarget build_target() const;
   // Add a game's build of the software chosen into build_target(); or of `software` into `out` (players_only: the
   // Games list's Install, for a set that is there without what its game runs on)
   void start_build(bool go_on, std::vector<fs::path> software = {}, fs::path out = {}, bool players_only = false);
   void install_for(const GameRow& g);
   void draw_custom_question();   // the build's, for a custom's name
   void draw_custom_popup();      // a custom's own window in the Games list
   void start_needs();
   void stop_build();
   void watch(const GameRow& g);
   void start_repair();
   void fix(const std::string& id);
   void message(std::string text, bool error = false);
   std::string report();

   Overrides m_overrides;
   Vpx m_vpx;                       // empty until the first refresh() is done (m_ready)
   bool m_ready = false;
   std::shared_ptr<Vpx> m_found;    // a refresh()'s, until the library's scan has let go
   std::vector<std::function<void()>> m_refresh_then;
   bool m_refresh_again = false;
   Library m_lib;
   LibraryState m_lib_state;
   std::vector<Check> m_checks;
   int m_problems = 0;

   std::vector<GameRow> m_rows;
   std::vector<GameGroup> m_groups;
   uint64_t m_rows_generation = ~0ull;
   std::map<std::string, SetNeeds> m_needs;   // by set: the ready sets whose game lacks what it runs on
   uint64_t m_needs_generation = ~0ull;      // the rows m_needs is of
   bool m_only_mine = true;
   char m_filter[64] = {};

   // Add a game: its view, the software chosen, the build running (or last run) and its questions
   bool m_adding = false;
   bool m_install_page = false;   // Add a game's page shows the Games list's Install (m_run): no choices, no Build
   std::string m_install_title;   // the game Install is for
   char m_software[4096] = {};
   std::vector<std::string> m_drops;
   std::shared_ptr<Picked> m_picked;
   Picker m_picker;
   std::shared_ptr<BuildRun> m_run;
   bool m_stopping = false, m_ask_earlier = false, m_ask_close = false, m_close_when_stopped = false;
   std::string m_earlier;
   bool m_as_custom = false;      // the software is to be a custom, also when VPMU has a set for it
   std::string m_update_custom;   // the Games list's Update: the custom the software is a newer version of
   // a custom's window: which one, and whether it asks before it removes it
   std::string m_custom;
   bool m_show_custom = false, m_custom_remove = false;
   // where the sets go: 0 as the user's setup has it (with their tables, or the roms folder), 1 the shared roms folder,
   // 2 + i the table m_vpx.tables[i]'s own roms folder, place_chosen the folder the user chose (m_vpx.sets)
   static constexpr int place_chosen = -1;
   int m_place = 0;
   std::shared_ptr<Picked> m_sets_picked;

   // VPMU's roms folder: the folder dialog's answer, and the PinMAME folder it means until the user agrees
   std::shared_ptr<Picked> m_roms_picked;
   fs::path m_roms_pinmame;
   std::string m_roms_text;

   // Visual Pinball X: the one in use, and the "Change..." window's list (looked for when it opens) and folder dialog
   bool m_ask_vpx = false;
   std::vector<VpxInstall> m_vpx_list;
   int m_vpx_selected = 0;
   std::string m_vpx_error;
   std::shared_ptr<Picked> m_vpx_picked;

   // VPX's settings files: the "Change..." window's list (path, how it was found), and its file dialog
   bool m_ask_ini = false;
   std::vector<std::pair<fs::path, std::string>> m_ini_list;
   std::string m_ini_error;
   std::shared_ptr<Picked> m_ini_picked;

   Job m_refresh, m_search, m_builder, m_repair, m_update, m_download, m_needs_job;
   UpdateResult m_update_result;
   bool m_update_done = false;
   bool m_ask_update = false;
   std::shared_ptr<UpdateRun> m_update_run;

   std::string m_message;
   bool m_message_error = false;
   bool m_quit = false;
   bool m_ask_repair = false;
   bool m_select_check = false;
   std::function<void(const std::string&)> m_open_url;
};
