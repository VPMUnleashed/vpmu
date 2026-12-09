// license:BSD-3-Clause

// VPMU app: the window's pages. Games (opens here), Check, About

#include "app.h"

#include "platform.h"

#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <map>

namespace
{

const ImVec4 green(0.40f, 0.80f, 0.45f, 1.0f);
const ImVec4 red(0.95f, 0.40f, 0.35f, 1.0f);
const ImVec4 amber(0.95f, 0.75f, 0.30f, 1.0f);
const ImVec4 blue(0.55f, 0.70f, 0.95f, 1.0f);

// "game 1.10" after "game 1.9": numbers compared as numbers
bool natural_less(const std::string& a, const std::string& b)
{
   size_t i = 0, j = 0;
   while (i < a.size() && j < b.size())
   {
      const bool da = a[i] >= '0' && a[i] <= '9', db = b[j] >= '0' && b[j] <= '9';
      if (da && db)
      {
         size_t ie = i, je = j;
         while (ie < a.size() && a[ie] >= '0' && a[ie] <= '9')
            ie++;
         while (je < b.size() && b[je] >= '0' && b[je] <= '9')
            je++;
         const std::string na = a.substr(i, ie - i), nb = b.substr(j, je - j);
         const std::string ta = na.substr(std::min(na.find_first_not_of('0'), na.size())), tb = nb.substr(std::min(nb.find_first_not_of('0'), nb.size()));
         if (ta.size() != tb.size())
            return ta.size() < tb.size();
         if (ta != tb)
            return ta < tb;
         i = ie;
         j = je;
         continue;
      }
      const char ca = static_cast<char>(lower(std::string(1, a[i]))[0]), cb = static_cast<char>(lower(std::string(1, b[j]))[0]);
      if (ca != cb)
         return ca < cb;
      i++;
      j++;
   }
   return a.size() - i < b.size() - j;
}

// A folder for the system to open: its path on Windows, a file:// URL elsewhere
std::string folder_url(const fs::path& p)
{
   if constexpr (plat::os == plat::Os::Windows)
      return u8(p);
   std::string url = "file://";
   for (const unsigned char c : u8(p))
   {
      if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' || c == '-' || c == '_' || c == '.' || c == '~')
         url += static_cast<char>(c);
      else
      {
         static const char hex[] = "0123456789ABCDEF";
         url += '%';
         url += hex[c >> 4];
         url += hex[c & 15];
      }
   }
   return url;
}

bool contains_i(const std::string& text, const char* what)
{
   return !*what || lower(text).find(lower(what)) != std::string::npos;
}

std::string wrong_text(const GameRow& g)
{
   return std::to_string(g.wrong.size()) + (g.wrong.size() == 1 ? " ROM wrong" : " ROMs wrong");
}

std::string tail(const std::string& text, size_t lines)
{
   size_t p = text.size();
   while (p > 0 && (text[p - 1] == '\n' || text[p - 1] == '\r'))
      p--;
   size_t start = p;
   for (size_t n = 0; start > 0 && n < lines; n++)
   {
      start = text.rfind('\n', start - 1);
      if (start == std::string::npos)
      {
         start = 0;
         break;
      }
   }
   return trim(text.substr(start, p - start));
}

void help_text(const char* text)
{
   ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
   ImGui::TextWrapped("%s", text);
   ImGui::PopStyleColor();
}

void license_text(const char* id, const unsigned char* data, size_t size)
{
   ImGui::BeginChild(id, ImVec2(0, ImGui::GetTextLineHeight() * 14), ImGuiChildFlags_Borders);
   ImGui::PushTextWrapPos(0.0f);
   ImGui::TextUnformatted(reinterpret_cast<const char*>(data), reinterpret_cast<const char*>(data) + size);
   ImGui::PopTextWrapPos();
   ImGui::EndChild();
}

} // namespace

// ---------- Job ----------

Job::~Job()
{
   if (m_thread.joinable())
   {
      if (m_finished && *m_finished)
         m_thread.join();
      else
         m_thread.detach();
   }
}

void Job::start(std::function<void()> work, std::function<void()> then)
{
   if (m_thread.joinable())
      m_thread.join();
   m_finished = std::make_shared<std::atomic<bool>>(false);
   m_busy = true;
   m_then = std::move(then);
   m_thread = std::thread([finished = m_finished, work = std::move(work)] {
      work();
      *finished = true;
   });
}

void Job::poll()
{
   if (!m_busy || !*m_finished)
      return;
   m_thread.join();
   m_busy = false;
   std::function<void()> then = std::move(m_then);
   m_then = nullptr;
   if (then)
      then();
}

// ---------- App ----------

App::App(const Overrides& o)
   : m_overrides(o)
{
   refresh();
}

App::~App() = default;

void App::open_url(const std::string& url)
{
   if (m_open_url)
      m_open_url(url);
}

void App::message(std::string text, bool error)
{
   m_message = std::move(text);
   m_message_error = error;
}

void App::refresh()
{
   m_vpx = locate_vpx(m_overrides);
   const fs::path lib = m_vpx.plugins.empty() ? fs::path() : m_vpx.plugin() / library_file();
   m_lib_state = {};
   if (lib.empty())
      m_lib.close();
   else
   {
      m_lib_state.tried = true;
      m_lib_state.file = lib;
      if (m_lib.is_open() && m_lib.file() == lib)
         m_lib_state.loaded = true;
      else
         m_lib_state.loaded = m_lib.open(lib, m_lib_state.error);
   }
   m_checks = run_checks(m_vpx, m_lib_state);
   m_problems = problems(m_checks);
   if (m_lib.is_open())
      m_lib.start_scan(m_vpx.pinmame);
   m_rows_generation = ~0ull;
}

std::string App::report()
{
   const bool done = m_lib.is_open() && !m_lib.scanning();
   return make_report(m_vpx, m_checks, done ? &m_rows : nullptr);
}

void App::rebuild_groups()
{
   m_groups.clear();
   std::map<std::string, size_t> by_parent;
   for (size_t i = 0; i < m_rows.size(); i++)
   {
      const GameRow& g = m_rows[i];
      const std::string parent = g.clone_of.empty() ? g.name : g.clone_of;
      auto it = by_parent.find(parent);
      if (it == by_parent.end())
      {
         it = by_parent.emplace(parent, m_groups.size()).first;
         m_groups.push_back({});
      }
      GameGroup& grp = m_groups[it->second];
      grp.sets.push_back(i);
      if (g.name == parent || grp.title.empty())
         grp.title = g.title;
      if (g.status == SetStatus::Ready || g.status == SetStatus::Wrong)
         grp.have++;
      if (g.status == SetStatus::Ready)
         grp.ready++;
   }
   for (GameGroup& grp : m_groups)
      std::sort(grp.sets.begin(), grp.sets.end(), [this](size_t a, size_t b) {
         if (m_rows[a].title != m_rows[b].title)
            return natural_less(m_rows[b].title, m_rows[a].title);
         return natural_less(m_rows[b].name, m_rows[a].name);
      });
   std::sort(m_groups.begin(), m_groups.end(), [](const GameGroup& a, const GameGroup& b) { return natural_less(a.title, b.title); });
}

void App::draw(float width, float height)
{
   m_builder.poll();
   m_repair.poll();
   m_update.poll();
   if (m_lib.generation() != m_rows_generation)
   {
      m_rows_generation = m_lib.generation();
      m_rows = m_lib.rows();
      rebuild_groups();
   }

   ImGui::SetNextWindowPos(ImVec2(0, 0));
   ImGui::SetNextWindowSize(ImVec2(width, height));
   ImGui::Begin("VPMU", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
   const float footer = m_message.empty() ? 0.0f : ImGui::GetFrameHeightWithSpacing() * 1.6f;
   if (ImGui::BeginTabBar("pages"))
   {
      if (ImGui::BeginTabItem("Games"))
      {
         ImGui::BeginChild("games", ImVec2(0, -footer));
         draw_games();
         ImGui::EndChild();
         ImGui::EndTabItem();
      }
      const std::string check = m_problems ? "Check (" + std::to_string(m_problems) + ")###check" : "Check###check";
      if (m_problems)
         ImGui::PushStyleColor(ImGuiCol_Text, red);
      const bool open = ImGui::BeginTabItem(check.c_str(), nullptr, m_select_check ? ImGuiTabItemFlags_SetSelected : 0);
      if (m_problems)
         ImGui::PopStyleColor();
      m_select_check = false;
      if (open)
      {
         ImGui::BeginChild("check", ImVec2(0, -footer));
         draw_check();
         ImGui::EndChild();
         ImGui::EndTabItem();
      }
      if (ImGui::BeginTabItem("About"))
      {
         ImGui::BeginChild("about", ImVec2(0, -footer));
         draw_about();
         ImGui::EndChild();
         ImGui::EndTabItem();
      }
      ImGui::EndTabBar();
   }
   if (!m_message.empty())
   {
      ImGui::Separator();
      ImGui::PushStyleColor(ImGuiCol_Text, m_message_error ? red : blue);
      ImGui::TextWrapped("%s", m_message.c_str());
      ImGui::PopStyleColor();
   }
   draw_repair_popup();
   ImGui::End();
}

// ---------- Games ----------

void App::draw_games()
{
   const fs::path roms = m_vpx.pinmame.first_roms();
   ImGui::TextUnformatted("roms folder:");
   ImGui::SameLine();
   if (roms.empty())
      ImGui::TextColored(red, "none (see the Check page)");
   else
   {
      ImGui::TextUnformatted(u8(roms).c_str());
      if (is_dir(roms))
      {
         ImGui::SameLine();
         if (ImGui::SmallButton("Open"))
            open_url(folder_url(roms));
      }
      else
      {
         ImGui::SameLine();
         ImGui::TextColored(red, "(not there yet)");
      }
   }
   if (m_vpx.pinmame.rom_folders().size() > 1)
      help_text(("Visual PinMAME's rompath lists more folders: " + m_vpx.pinmame.roms + ". New sets go in the first one.").c_str());

   if constexpr (plat::os == plat::Os::Windows)
   {
      ImGui::BeginDisabled(m_builder.busy() || roms.empty());
      if (ImGui::Button(m_builder.busy() ? "The ROM Builder is open..." : "Add a game"))
         add_game();
      ImGui::EndDisabled();
      ImGui::SameLine();
   }
   ImGui::BeginDisabled(!m_lib.is_open() || m_lib.scanning());
   if (ImGui::Button("Check the sets again"))
      refresh();
   ImGui::EndDisabled();
   ImGui::SameLine();
   ImGui::Checkbox("Only the ones I have", &m_only_mine);
   ImGui::SameLine();
   ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
   ImGui::InputTextWithHint("##filter", "Find a game", m_filter, sizeof(m_filter));
   if constexpr (plat::os == plat::Os::Windows)
      help_text("Add a game: the ROM Builder makes a game's set from the game's software for your machine, which you obtain yourself.");
   else
      help_text("Add a game: the ROM Builder, which makes a game's set from the game's software for your machine (which you obtain yourself), "
                "runs on Windows for now. Build the set there and copy it (<set>.zip) into the roms folder above.");

   if (!m_lib.is_open())
   {
      ImGui::Spacing();
      ImGui::TextColored(red, "VPMU's library is not loaded, so its games can not be listed.");
      ImGui::TextWrapped("%s", m_lib_state.tried ? (u8(m_lib_state.file) + ": " + m_lib_state.error).c_str() : "VPMU is not installed for this Visual Pinball X.");
      if (ImGui::Button("See the Check page"))
         m_select_check = true;
      return;
   }
   if (const std::string e = m_lib.scan_error(); !e.empty())
      ImGui::TextColored(red, "%s", e.c_str());
   if (m_lib.scanning())
   {
      int done = 0, total = 0;
      m_lib.progress(done, total);
      const std::string t = "Checking the sets: " + std::to_string(done) + " of " + std::to_string(total);
      ImGui::ProgressBar(total ? static_cast<float>(done) / static_cast<float>(total) : 0.0f, ImVec2(-FLT_MIN, 0), t.c_str());
   }

   int shown = 0, have = 0;
   for (const GameGroup& grp : m_groups)
      have += grp.have;
   const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable
      | ImGuiTableFlags_SizingStretchProp;
   if (ImGui::BeginTable("sets", 4, flags, ImVec2(0, -ImGui::GetTextLineHeightWithSpacing() * 1.5f)))
   {
      ImGui::TableSetupScrollFreeze(0, 1);
      ImGui::TableSetupColumn("Game", ImGuiTableColumnFlags_WidthStretch, 5.0f);
      ImGui::TableSetupColumn("Set", ImGuiTableColumnFlags_WidthStretch, 1.6f);
      ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthStretch, 1.6f);
      ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Watch").x + ImGui::GetStyle().FramePadding.x * 4);
      ImGui::TableHeadersRow();
      for (size_t gi = 0; gi < m_groups.size(); gi++)
      {
         const GameGroup& grp = m_groups[gi];
         std::vector<size_t> sets;
         for (const size_t i : grp.sets)
         {
            const GameRow& g = m_rows[i];
            if (m_only_mine && g.status != SetStatus::Ready && g.status != SetStatus::Wrong)
               continue;
            if (!contains_i(g.title, m_filter) && !contains_i(g.name, m_filter) && !contains_i(grp.title, m_filter) && !contains_i(g.maker, m_filter))
               continue;
            sets.push_back(i);
         }
         if (sets.empty())
            continue;
         ImGui::TableNextRow();
         ImGui::TableNextColumn();
         ImGui::PushID(static_cast<int>(gi));
         const bool open = ImGui::TreeNodeEx(grp.title.c_str(), ImGuiTreeNodeFlags_SpanAllColumns | (m_only_mine || *m_filter ? ImGuiTreeNodeFlags_DefaultOpen : 0));
         ImGui::TableNextColumn();
         ImGui::TextDisabled("%d set%s", static_cast<int>(grp.sets.size()), grp.sets.size() == 1 ? "" : "s");
         ImGui::TableNextColumn();
         if (grp.ready)
            ImGui::TextColored(green, "%d ready", grp.ready);
         else if (grp.have)
            ImGui::TextColored(red, "ROMs wrong");
         if (open)
         {
            for (const size_t i : sets)
            {
               const GameRow& g = m_rows[i];
               shown++;
               ImGui::TableNextRow();
               ImGui::TableNextColumn();
               ImGui::Indent();
               ImGui::TextUnformatted(g.title.c_str());
               if (!g.maker.empty() || !g.year.empty())
                  ImGui::SetItemTooltip("%s %s", g.maker.c_str(), g.year.c_str());
               ImGui::Unindent();
               ImGui::TableNextColumn();
               ImGui::TextUnformatted(g.name.c_str());
               ImGui::TableNextColumn();
               switch (g.status)
               {
               case SetStatus::Ready: ImGui::TextColored(green, "Ready"); break;
               case SetStatus::Missing: ImGui::TextDisabled("Missing"); break;
               case SetStatus::Wrong:
               {
                  ImGui::TextColored(red, "%s", wrong_text(g).c_str());
                  if (ImGui::BeginItemTooltip())
                  {
                     ImGui::TextUnformatted("PinMAME's check of the set, as when the game starts:");
                     for (const std::string& w : g.wrong)
                        ImGui::BulletText("%s", w.c_str());
                     ImGui::EndTooltip();
                  }
                  break;
               }
               default: ImGui::TextDisabled("Checking"); break;
               }
               ImGui::TableNextColumn();
               if (plat::os == plat::Os::Windows && g.status == SetStatus::Ready)
               {
                  ImGui::PushID(static_cast<int>(i));
                  if (ImGui::SmallButton("Watch"))
                     watch(g);
                  ImGui::SetItemTooltip("Runs the game in a window of its own, without VPX: its displays, its sound, and the keys of a cabinet");
                  ImGui::PopID();
               }
            }
            ImGui::TreePop();
         }
         ImGui::PopID();
      }
      ImGui::EndTable();
   }
   if (m_only_mine && have == 0 && !m_lib.scanning())
      help_text("You have no game's set yet. Add a game makes one; or turn off \"Only the ones I have\" to see every game VPMU runs.");
   else
      ImGui::TextDisabled("%d of %d games' sets shown", shown, static_cast<int>(m_rows.size()));
}

void App::add_game()
{
   const fs::path here = plat::exe_path().parent_path();
   const fs::path script = here / "rom-builder" / "Build-RomSet.ps1";
   const fs::path roms = m_vpx.pinmame.first_roms();
   if (!is_file(script))
   {
      message("The ROM Builder is not beside VPMU (" + u8(script) + "): repair VPMU on the Check page.", true);
      return;
   }
   std::error_code ec;
   fs::create_directories(roms, ec);
   const fs::path ps = path_u8(plat::env("SystemRoot")) / "System32" / "WindowsPowerShell" / "v1.0" / "powershell.exe";
   const std::vector<std::string> cmd = { u8(ps), "-NoProfile", "-ExecutionPolicy", "Bypass", "-STA", "-File", u8(script), "-Gui", "-OutDir", u8(roms) };
   auto result = std::make_shared<std::string>();
   message("The ROM Builder is open: its sets go in " + u8(roms) + ". The list is checked again when it closes.");
   m_builder.start(
      [cmd, result] {
         int code = 0;
         std::string error;
         if (!plat::spawn(cmd, true, &code, error, {}, true))
            *result = "The ROM Builder did not start: " + error;
      },
      [this, result] {
         if (result->empty())
            message("The ROM Builder is closed: the sets are checked again.");
         else
            message(*result, true);
         refresh();
      });
}

void App::watch(const GameRow& g)
{
   std::string running;
   if (vpx_running(running))
   {
      message("Visual Pinball X is running: close it first (a game and VPX would share its NVRAM).", true);
      return;
   }
   const fs::path viewer = m_vpx.plugin() / "vpmu_view.exe";
   if (!is_file(viewer))
   {
      message("vpmu_view.exe is not in " + u8(m_vpx.plugin()) + ": repair VPMU on the Check page.", true);
      return;
   }
   std::vector<std::string> cmd = { u8(viewer), g.name, "--library", u8(m_lib.file()), "--vpm", u8(m_vpx.pinmame.vpm) };
   if (!m_vpx.pinmame.roms.empty())
   {
      cmd.push_back("--roms");
      cmd.push_back(m_vpx.pinmame.roms);
   }
   if (!m_vpx.pinmame.nvram.empty())
   {
      cmd.push_back("--nvram");
      cmd.push_back(u8(m_vpx.pinmame.nvram_folder()));
   }
   std::string error;
   if (plat::spawn(cmd, false, nullptr, error, plat::temp_dir() / "vpmu-view.log", true))
      message("Starting " + g.title + " (" + g.name + "): a big set takes a while to load. Esc closes its window.");
   else
      message("The viewer did not start: " + error, true);
}

// ---------- Check ----------

void App::draw_check()
{
   if (ImGui::Button("Check again"))
   {
      refresh();
      message("Checked again.");
   }
   ImGui::SameLine();
   if (ImGui::Button("Copy report"))
   {
      ImGui::SetClipboardText(report().c_str());
      message(std::string("The report is copied: paste it in your post. Its paths name no user") + (m_lib.scanning() ? " (the sets are still being checked: copy it again after for their list)." : "."));
   }
   ImGui::SameLine();
   help_text("The report lists all of this as text for a support post.");
   ImGui::Spacing();
   if (ImGui::BeginTable("checks", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY))
   {
      ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Problem").x);
      ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
      ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Use PinMAME's for VPMU too").x + ImGui::GetStyle().FramePadding.x * 2);
      for (size_t i = 0; i < m_checks.size(); i++)
      {
         const Check& c = m_checks[i];
         ImGui::TableNextRow();
         ImGui::TableNextColumn();
         switch (c.level)
         {
         case Level::Ok: ImGui::TextColored(green, "OK"); break;
         case Level::Info: ImGui::TextColored(blue, "Note"); break;
         case Level::Warn: ImGui::TextColored(amber, "Check"); break;
         default: ImGui::TextColored(red, "Problem"); break;
         }
         ImGui::TableNextColumn();
         ImGui::TextUnformatted(c.title.c_str());
         ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
         ImGui::TextWrapped("%s", c.text.c_str());
         ImGui::PopStyleColor();
         ImGui::TableNextColumn();
         if (!c.fix.empty())
         {
            ImGui::PushID(static_cast<int>(i));
            ImGui::BeginDisabled(m_repair.busy());
            if (ImGui::Button(c.fix_label.c_str()))
               fix(c.fix);
            ImGui::EndDisabled();
            ImGui::PopID();
         }
      }
      ImGui::EndTable();
   }
}

void App::fix(const std::string& id)
{
   if (id == "repair")
   {
      m_ask_repair = true;
      return;
   }
   if (id == "download")
   {
      open_url(releases_url);
      message("VPMU's download page is open: run its setup (Windows) or install.sh (Linux, macOS) again.");
      return;
   }
   std::string text;
   const bool ok = apply_fix(id, m_vpx, text);
   refresh();
   message(text, !ok);
}

void App::draw_repair_popup()
{
   if (m_ask_repair)
   {
      ImGui::OpenPopup("Repair VPMU");
      m_ask_repair = false;
   }
   ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 34, 0));
   if (!ImGui::BeginPopupModal("Repair VPMU", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
      return;
   if constexpr (plat::os == plat::Os::Windows)
      ImGui::TextWrapped("VPMU's setup runs again from the copy it kept (%s) and puts VPMU's files back as VPMU %s has them. "
                         "VPMU closes while it runs, and opens again when it is done.",
         u8(m_vpx.setup.kept).c_str(), m_vpx.setup.get("version").c_str());
   else
      ImGui::TextWrapped("install.sh runs again from the package it kept (%s) and puts VPMU's files back as VPMU %s has them.",
         u8(m_vpx.setup.kept).c_str(), m_vpx.setup.get("version").c_str());
   std::string running;
   const bool vpx = vpx_running(running);
   if (vpx)
      ImGui::TextColored(red, "Close Visual Pinball X first: %s", running.c_str());
   ImGui::Spacing();
   ImGui::BeginDisabled(vpx);
   if (ImGui::Button("Repair"))
   {
      ImGui::CloseCurrentPopup();
      start_repair();
   }
   ImGui::EndDisabled();
   ImGui::SameLine();
   if (ImGui::Button("Cancel"))
      ImGui::CloseCurrentPopup();
   ImGui::EndPopup();
}

void App::start_repair()
{
   const std::vector<std::string> cmd = repair_command(m_vpx, true);
   if (cmd.empty())
   {
      message("The installer's copy is gone: download VPMU again.", true);
      return;
   }
   std::string error;
   if constexpr (plat::os == plat::Os::Windows)
   {
      // the setup waits for this app (its AppMutex) and replaces it: let it, and quit
      plat::release_app_mutex();
      if (plat::spawn(cmd, false, nullptr, error))
         m_quit = true;
      else
      {
         plat::hold_app_mutex();
         message("The setup did not start: " + error, true);
      }
      return;
   }
   // the library is replaced: let go of it first
   m_lib.close();
   const fs::path log = plat::temp_dir() / "vpmu-repair.log";
   auto result = std::make_shared<std::string>();
   auto ok = std::make_shared<bool>(false);
   message("Repairing VPMU...");
   m_repair.start(
      [cmd, log, result, ok] {
         int code = 0;
         std::string error;
         if (!plat::spawn(cmd, true, &code, error, log))
            *result = "install.sh did not start: " + error;
         else
         {
            std::string text;
            read_file(log, text);
            *ok = code == 0;
            *result = tail(text, 3);
         }
      },
      [this, result, ok] {
         refresh();
         message(*ok ? "VPMU is repaired. " + *result : "The repair failed: " + *result, !*ok);
      });
}

// ---------- About ----------

void App::draw_about()
{
   ImGui::Text("VPMU %s", VPMU_VERSION);
   ImGui::TextWrapped("VPMUnleashed's PinMAME for the systems it adds (Stern SPIKE 2, Chicago Gaming, Pedretti's FunHouse 2.0), "
                      "a plugin for Visual Pinball X beside VPX's own PinMAME.");
   ImGui::Spacing();
   ImGui::BeginDisabled(m_update.busy());
   if (ImGui::Button(m_update.busy() ? "Checking..." : "Check for updates"))
   {
      auto result = std::make_shared<UpdateResult>();
      m_update.start([result] { *result = check_for_update(); },
         [this, result] {
            m_update_result = *result;
            m_update_done = true;
            if (result->no_http)
               open_url(releases_url);
         });
   }
   ImGui::EndDisabled();
   ImGui::SameLine();
   help_text("Asks GitHub for VPMU's latest release, once: nothing else is sent, and VPMU makes no other connection.");
   if (m_update_done)
   {
      const UpdateResult& u = m_update_result;
      if (u.no_http)
         ImGui::TextWrapped("%s: VPMU's releases page is open in your browser.", u.error.c_str());
      else if (!u.ok)
         ImGui::TextColored(red, "The check did not work: %s", u.error.c_str());
      else if (u.newer)
      {
         ImGui::TextColored(green, "VPMU %s is out.", u.latest.c_str());
         ImGui::SameLine();
         if (ImGui::SmallButton("Open its page") && u.url.rfind("https://github.com/VPMUnleashed/vpmu/", 0) == 0)
            open_url(u.url);
      }
      else
         ImGui::TextUnformatted(("This is the newest VPMU (" + u.latest + ").").c_str());
   }
   ImGui::Spacing();
   ImGui::Separator();
   if (ImGui::TextLink("VPMU on GitHub"))
      open_url("https://github.com/VPMUnleashed/vpmu");
   ImGui::SameLine();
   ImGui::TextUnformatted("  ");
   ImGui::SameLine();
   if (ImGui::TextLink("README"))
      open_url("https://github.com/VPMUnleashed/vpmu#readme");
   ImGui::SameLine();
   ImGui::TextUnformatted("  ");
   ImGui::SameLine();
   if (ImGui::TextLink("Report a problem"))
      open_url("https://github.com/VPMUnleashed/vpmu/issues");
   const fs::path here = plat::exe_path().parent_path();
   if (is_file(here / "THIRD_PARTY_NOTICES.md"))
   {
      ImGui::SameLine();
      ImGui::TextUnformatted("  ");
      ImGui::SameLine();
      if (ImGui::TextLink("VPMU's folder"))
         open_url(folder_url(here));
   }
   ImGui::Spacing();
   ImGui::TextUnformatted("Licences");
   help_text("VPMU's own: LICENSE and THIRD_PARTY_NOTICES.md in its folder and package. This app is built with:");
   if (ImGui::CollapsingHeader("Dear ImGui (MIT licence)"))
      license_text("imgui", license_imgui, license_imgui_size);
   if (ImGui::CollapsingHeader("SDL 3 (zlib licence)"))
      license_text("sdl3", license_sdl3, license_sdl3_size);
   if (ImGui::CollapsingHeader("Noto Sans font (SIL Open Font License 1.1)"))
      license_text("noto", license_noto_sans, license_noto_sans_size);
}
