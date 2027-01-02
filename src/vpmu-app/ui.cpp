// license:BSD-3-Clause

// VPMU app: the window's pages. Games (opens here), Check, About

#include "app.h"

#include "customs.h"
#include "platform.h"
#include "rombuild/builder.h"
#include "rombuild/choices.h"

#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <condition_variable>
#include <cstring>
#include <map>
#include <mutex>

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

// Add a game's build, beside the window: the builder, and what it says (its log, its stage) for the window to show
struct App::BuildRun
{
   rombuild::Builder builder;
   bool folder = false;
   bool players_only = false;   // the Games list's Install
   std::string game;            //  for that game
   std::mutex m;   // the log and the stage
   std::string log, stage;
   double fraction = -1.0;
   // once it has ended
   bool stopped = false;
   std::string target, error, summary;
   // the build's question before it fetches a part of the set from its maker's server: asked by the window, the
   // build waiting for the answer (-1 while there is none) or its stop
   std::condition_variable answered;
   std::string question;
   bool asking = false, shown = false;
   int answer = -1;
   // or for a key (an encrypted update's, a Spike 1 game's videos'): typed in the window, handed to the build, then wiped
   bool asking_key = false, show_key = false;
   rombuild::KeyRequest ask;
   std::string key;
   char typed[256] = {};
   // or for a custom's name: what was typed stays for the next time it is asked
   bool asking_custom = false;
   rombuild::CustomRequest custom;
   rombuild::CustomAnswer custom_answer;
   std::string custom_base;   // the build's thread: what the last question said (for where the set goes)
   int custom_choice = -1;    // an update of m_rows[...] by its name below, or a new one
   std::string custom_of;
   char custom_name[64] = {}, custom_title[128] = {}, custom_version[64] = {};
};

// What a dialog chose, until the window picks it up
struct App::Picked
{
   std::mutex m;
   bool has = false;
   std::vector<std::string> paths;
};

// Download and install: the download and its check beside the window, then the installer. The stage is the
// window's; the rest is written by the job and read once it has ended (transfer: while it runs)
struct App::UpdateRun
{
   enum class Stage { Ask, Downloading, Installing, Done, Failed };
   Stage stage = Stage::Ask;
   plat::Transfer transfer;
   fs::path file;
   std::vector<std::string> cmd;
   std::string error, result;
};

App::App(const Overrides& o)
   : m_overrides(o), m_picked(std::make_shared<Picked>()), m_sets_picked(std::make_shared<Picked>()), m_roms_picked(std::make_shared<Picked>()),
     m_vpx_picked(std::make_shared<Picked>()), m_ini_picked(std::make_shared<Picked>())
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

void App::refresh(std::function<void()> then)
{
   if (then)
      m_refresh_then.push_back(std::move(then));
   if (looking())   // what is being found may be out of date already: once more after it
   {
      m_refresh_again = true;
      return;
   }
   m_lib.stop_scan();
   auto found = std::make_shared<Vpx>();
   m_refresh.start([found, where = m_overrides] { *found = locate_vpx(where); }, [this, found] { m_found = found; });
}

// A refresh's VPX, once the library is free (its scan checks the sets of the one before): the library, then the checks
void App::take_found()
{
   if (!m_found || m_lib.scanning())
      return;
   const bool first = !m_ready;
   const fs::path sets = m_vpx.sets.dir;
   m_vpx = std::move(*m_found);
   m_found.reset();
   m_ready = true;
   // the folder for new sets: the one remembered at the start; chosen or forgotten while this looked, that counts
   if (first)
      m_place = m_vpx.sets.dir.empty() ? 0 : place_chosen;
   else if (sets != m_vpx.sets.dir)
      m_vpx.sets = sets_folder(m_vpx, sets);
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
   if (m_lib.is_open())
      m_lib.start_scan(m_vpx.pinmame, m_vpx.tables);
   if (m_place >= 2 + static_cast<int>(m_vpx.tables.size()) || (m_place == place_chosen && m_vpx.sets.dir.empty()))
      m_place = m_vpx.sets.dir.empty() ? 0 : place_chosen;
   m_rows_generation = ~0ull;
   start_checks();
}

// The Check page's checks of the VPX found, beside the window; then what waited for the refresh() runs
void App::start_checks()
{
   auto checks = std::make_shared<std::vector<Check>>();
   m_refresh.start([checks, x = m_vpx, state = m_lib_state] { *checks = run_checks(x, state); },
      [this, checks] {
         m_checks = std::move(*checks);
         m_problems = problems(m_checks);
         if (m_refresh_again)
         {
            m_refresh_again = false;
            refresh();
            return;
         }
         const std::vector<std::function<void()>> then = std::move(m_refresh_then);
         m_refresh_then.clear();
         for (const std::function<void()>& f : then)
            f();
      });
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
      if (g.name == parent || (grp.title.empty() && !g.is_custom()))
         grp.title = g.title;
      if (g.status == SetStatus::Ready || g.status == SetStatus::Wrong)
         grp.have++;
      if (g.status == SetStatus::Ready)
         grp.ready++;
   }
   for (GameGroup& grp : m_groups)
   {
      std::sort(grp.sets.begin(), grp.sets.end(), [this](size_t a, size_t b) {
         if (m_rows[a].is_custom() != m_rows[b].is_custom())
            return m_rows[a].is_custom();   // the user's own first
         if (m_rows[a].title != m_rows[b].title)
            return natural_less(m_rows[b].title, m_rows[a].title);
         return natural_less(m_rows[b].name, m_rows[a].name);
      });
      // the heading names the machine, not a version (its sets below name theirs): its sets' titles without their
      // version when they agree (one model), else the game's name alone
      std::string heading;
      for (const size_t i : grp.sets)
      {
         if (m_rows[i].is_custom())
            continue;
         const std::string t = machine_title(m_rows[i].title);
         if (heading.empty())
            heading = t;
         else if (t != heading)
         {
            const size_t open = grp.title.rfind(" (");
            heading = open == std::string::npos ? grp.title : grp.title.substr(0, open);
            break;
         }
      }
      if (!heading.empty())
         grp.title = heading;
   }
   std::sort(m_groups.begin(), m_groups.end(), [](const GameGroup& a, const GameGroup& b) { return natural_less(a.title, b.title); });
}

void App::draw(float width, float height)
{
   m_refresh.poll();
   take_found();
   m_search.poll();
   m_builder.poll();
   m_repair.poll();
   m_update.poll();
   m_download.poll();
   m_needs_job.poll();
   if (m_lib.generation() != m_rows_generation)
   {
      m_rows_generation = m_lib.generation();
      m_rows = m_lib.rows();
      rebuild_groups();
   }
   if (!m_lib.scanning() && !looking() && m_needs_generation != m_rows_generation && !m_needs_job.busy() && !m_builder.busy())
      start_needs();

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
   draw_build_popups();
   draw_vpx_popup();
   draw_ini_popup();
   draw_roms_popup();
   draw_update_popup();
   ImGui::End();
}

// ---------- Visual Pinball X: the one in use, and choosing another ----------

// The window's start, until VPX is found
void App::draw_looking()
{
   static const char* const dots[] = { "", ".", "..", "..." };
   ImGui::Text("Looking for Visual Pinball X and its tables%s", dots[static_cast<int>(ImGui::GetTime() * 3) % 4]);
   help_text("A drive that was asleep takes a few seconds. A folder that does not answer (its server is off, say) is left out.");
}

void App::draw_vpx_line()
{
   ImGui::TextUnformatted("Visual Pinball X:");
   ImGui::SameLine();
   if (m_vpx.app.empty())
      ImGui::TextColored(red, "not found");
   else
   {
      ImGui::TextUnformatted(u8(m_vpx.app).c_str());
      if (const std::string from = vpx_from_text(m_vpx); !from.empty())
         ImGui::SetItemTooltip("%s", from.c_str());
      if (m_vpx.version_known())
      {
         ImGui::SameLine();
         ImGui::TextDisabled("(%s)", m_vpx.version_text().c_str());
      }
      if (!m_vpx.app_problem.empty())
      {
         ImGui::SameLine();
         ImGui::TextColored(red, "not usable: see the Check page");
      }
   }
   if (m_vpx.app_from != VpxFrom::CommandLine)
   {
      ImGui::SameLine();
      if (ImGui::SmallButton(m_vpx.app.empty() ? "Choose..." : "Change..."))
         m_ask_vpx = true;
   }
}

void App::use_vpx(const fs::path& dir)
{
   std::string error;
   if (!choose_vpx(dir, error))
   {
      message("Not changed: " + error, true);
      return;
   }
   message(dir.empty() ? "Looking for Visual Pinball X..." : "Looking at the Visual Pinball X in " + u8(dir) + "...");
   refresh([this, dir] {
      message(dir.empty() ? "VPMU finds Visual Pinball X itself again: " + (m_vpx.app.empty() ? std::string("none found") : u8(m_vpx.app)) + "."
                          : "VPMU uses the Visual Pinball X in " + u8(dir) + " now: its checks, its games and VPMU's installs and updates are for it.");
   });
}

// Where a folder is in the "Change..." window's list; -1 if it is not
int App::listed_vpx(const fs::path& dir) const
{
   for (size_t i = 0; i < m_vpx_list.size(); i++)
      if (iequals(u8(m_vpx_list[i].dir.lexically_normal()), u8(dir.lexically_normal())))
         return static_cast<int>(i);
   return -1;
}

// The "Change..." window's list: the ones found, the one in use and the ones picked in it; the one selected stays so
void App::list_vpx(const std::vector<VpxInstall>& found)
{
   const std::vector<VpxInstall> before = std::move(m_vpx_list);
   const fs::path selected = m_vpx_selected >= 0 && m_vpx_selected < static_cast<int>(before.size()) ? before[static_cast<size_t>(m_vpx_selected)].dir : m_vpx.app;
   m_vpx_list = found;
   if (!m_vpx.app.empty() && listed_vpx(m_vpx.app) < 0)   // chosen or named by the setup, though the search does not find it
   {
      VpxInstall in;
      std::string why;
      if (vpx_in_folder(m_vpx.app, in, why))
      {
         in.found_by = vpx_from_text(m_vpx);
         m_vpx_list.insert(m_vpx_list.begin(), in);
      }
   }
   for (const VpxInstall& in : before)
      if (listed_vpx(in.dir) < 0)
         m_vpx_list.push_back(in);
   m_vpx_selected = std::max(0, listed_vpx(selected));
}

void App::draw_vpx_popup()
{
   // the folder dialog's answer: the VPX in that folder joins the list, chosen
   std::string picked;
   {
      std::lock_guard<std::mutex> lock(m_vpx_picked->m);
      if (m_vpx_picked->has && !m_vpx_picked->paths.empty())
         picked = m_vpx_picked->paths.front();
      m_vpx_picked->has = false;
   }
   if (!picked.empty())
   {
      VpxInstall in;
      std::string why;
      if (vpx_in_folder(path_u8(picked), in, why))
      {
         m_vpx_error.clear();
         m_vpx_selected = listed_vpx(in.dir);
         if (m_vpx_selected < 0)
         {
            m_vpx_list.push_back(in);
            m_vpx_selected = static_cast<int>(m_vpx_list.size() - 1);
         }
      }
      else
         m_vpx_error = why;
   }
   if (m_ask_vpx)
   {
      m_ask_vpx = false;
      m_vpx_error.clear();
      m_vpx_list.clear();
      m_vpx_selected = -1;
      list_vpx(m_vpx.installs);
      // the folder was known at the start, so the others on this computer are looked for now
      if (!m_vpx.searched && !m_search.busy())
      {
         auto search = std::make_shared<VpxSearch>();
         m_search.start([search] { *search = find_vpx_installs(); },
            [this, search] {
               m_vpx.installs = std::move(search->found);
               m_vpx.not_looked = std::move(search->not_looked);
               m_vpx.searched = true;
               list_vpx(m_vpx.installs);
            });
      }
      ImGui::OpenPopup("Visual Pinball X");
   }
   ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 40, 0));
   if (!ImGui::BeginPopupModal("Visual Pinball X", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
      return;
   ImGui::TextWrapped("The Visual Pinball X that VPMU checks, lists the games for, and installs and updates VPMU for. VPMU picks one "
                      "itself: one VPMU runs in, the newest, and of those the one used last (it is running, or VPX's recent tables are "
                      "in it). Choose another if that is not the one you play with.");
   ImGui::Spacing();
   if (m_vpx_list.empty() && !m_search.busy())
      ImGui::TextColored(amber, "No Visual Pinball X was found on this computer: choose its folder.");
   for (size_t i = 0; i < m_vpx_list.size(); i++)
   {
      const VpxInstall& in = m_vpx_list[i];
      ImGui::PushID(static_cast<int>(i));
      const std::string label = u8(in.dir) + (in.version_text().empty() ? std::string() : "   (" + in.version_text() + ")");
      ImGui::BeginDisabled(!in.problem.empty());
      if (ImGui::RadioButton(label.c_str(), m_vpx_selected == static_cast<int>(i)))
         m_vpx_selected = static_cast<int>(i);
      ImGui::EndDisabled();
      ImGui::Indent(ImGui::GetFrameHeight());
      std::string how = in.found_by;
      if (in.recency < 0 && how != "it is running")
         how += "; it is running";
      else if (in.recency == 0 && how.find("recent tables") == std::string::npos)
         how += "; VPX's last table is in it";
      else if (in.recency > 0 && in.recency < (1 << 30) && how.find("recent tables") == std::string::npos)
         how += "; VPX's recent tables are in it";
      if (!m_vpx.app.empty() && iequals(u8(in.dir.lexically_normal()), u8(m_vpx.app.lexically_normal())))
         how += " (in use now)";
      help_text(how.c_str());
      if (!in.problem.empty())
         ImGui::TextColored(red, "%s", in.problem.c_str());
      ImGui::Unindent(ImGui::GetFrameHeight());
      ImGui::PopID();
   }
   if (m_search.busy())
      ImGui::TextDisabled("Looking for others on this computer...");
   if (!m_vpx_error.empty())
      ImGui::TextColored(red, "%s", m_vpx_error.c_str());
   ImGui::Spacing();
   const bool can_use = m_vpx_selected >= 0 && m_vpx_selected < static_cast<int>(m_vpx_list.size()) && m_vpx_list[m_vpx_selected].problem.empty();
   ImGui::BeginDisabled(!can_use);
   if (ImGui::Button("Use this one"))
   {
      use_vpx(m_vpx_list[m_vpx_selected].dir);
      ImGui::CloseCurrentPopup();
   }
   ImGui::EndDisabled();
   ImGui::SameLine();
   if (ImGui::Button("Choose folder...") && m_picker)
      m_picker(Pick::Folder, [box = m_vpx_picked](std::vector<std::string> paths) {
         std::lock_guard<std::mutex> lock(box->m);
         box->paths = std::move(paths);
         box->has = true;
      });
   ImGui::SetItemTooltip("The folder that holds VPinballX_BGFX64.exe or VPinballX_GL64.exe (Linux: VPinballX_BGFX; macOS: the folder with VPinballX.app)");
   if (m_vpx.app_from == VpxFrom::Chosen)
   {
      ImGui::SameLine();
      if (ImGui::Button("Let VPMU find it"))
      {
         use_vpx({});
         ImGui::CloseCurrentPopup();
      }
      ImGui::SetItemTooltip("Forgets your choice: VPMU picks one itself again");
   }
   ImGui::SameLine();
   if (ImGui::Button("Cancel"))
      ImGui::CloseCurrentPopup();
   ImGui::EndPopup();
}

// ---------- Visual Pinball X's settings files: the ones in use, and choosing others ----------

void App::use_inis(const std::vector<fs::path>& files)
{
   std::string error;
   if (!choose_inis(files, error))
   {
      message("Not changed: " + error, true);
      return;
   }
   message(files.empty() ? "Looking for Visual Pinball X's settings..." : "Looking at the settings you chose...");
   refresh([this, chosen = !files.empty()] {
      std::string names;
      for (const SettingsFile& s : m_vpx.settings)
         names += (names.empty() ? "" : ", ") + u8(s.file);
      message(chosen ? "VPMU goes by the settings you chose now: " + names + ". Its checks and fixes are for them."
                     : "VPMU finds Visual Pinball X's settings itself again: " + (names.empty() ? std::string("none found") : names) + ".");
   });
}

void App::draw_ini_popup()
{
   // the file dialog's answer: each settings file joins the list
   std::vector<std::string> picked;
   {
      std::lock_guard<std::mutex> lock(m_ini_picked->m);
      if (m_ini_picked->has)
         picked = m_ini_picked->paths;
      m_ini_picked->has = false;
   }
   for (const std::string& p : picked)
   {
      const fs::path f = path_u8(p);
      std::string why;
      if (!settings_file_ok(f, why))
      {
         m_ini_error = why;
         continue;
      }
      m_ini_error.clear();
      if (std::none_of(m_ini_list.begin(), m_ini_list.end(), [&f](const auto& e) { return iequals(u8(e.first.lexically_normal()), u8(f.lexically_normal())); }))
         m_ini_list.push_back({ f, "you chose it" });
   }
   if (m_ask_ini)
   {
      m_ask_ini = false;
      m_ini_error.clear();
      m_ini_list.clear();
      for (const SettingsFile& s : m_vpx.settings)
         m_ini_list.push_back({ s.file, s.exists ? s.from : s.from + "; not there" });
      ImGui::OpenPopup("Visual Pinball X's settings");
   }
   ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 42, 0));
   if (!ImGui::BeginPopupModal("Visual Pinball X's settings", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
      return;
   ImGui::TextWrapped("Visual Pinball X reads its settings from VPinballX.ini in its settings folder, unless it is started with "
                      "-ini <file>: a front-end or a shortcut may name another file. VPMU is turned on in the file Visual Pinball X "
                      "starts with, and its tables and PinMAME folder are read from it. List the files your Visual Pinball X "
                      "starts with: VPMU checks them, and its fixes change each.");
   ImGui::Spacing();
   if (m_ini_list.empty())
      ImGui::TextColored(amber, "No settings file: add the one Visual Pinball X starts with.");
   int remove = -1;
   for (size_t i = 0; i < m_ini_list.size(); i++)
   {
      ImGui::PushID(static_cast<int>(i));
      ImGui::Bullet();
      ImGui::TextUnformatted(u8(m_ini_list[i].first).c_str());
      ImGui::SameLine();
      if (ImGui::SmallButton("Remove"))
         remove = static_cast<int>(i);
      ImGui::Indent(ImGui::GetFrameHeight());
      help_text(m_ini_list[i].second.c_str());
      ImGui::Unindent(ImGui::GetFrameHeight());
      ImGui::PopID();
   }
   if (remove >= 0)
      m_ini_list.erase(m_ini_list.begin() + remove);
   if (!m_ini_error.empty())
      ImGui::TextColored(red, "%s", m_ini_error.c_str());
   ImGui::Spacing();
   ImGui::BeginDisabled(m_ini_list.empty());
   if (ImGui::Button("Use these"))
   {
      std::vector<fs::path> files;
      for (const auto& e : m_ini_list)
         files.push_back(e.first);
      use_inis(files);
      ImGui::CloseCurrentPopup();
   }
   ImGui::EndDisabled();
   ImGui::SetItemTooltip("VPMU remembers them, for its checks, its fixes, its games and its setup");
   ImGui::SameLine();
   if (ImGui::Button("Add a file...") && m_picker)
      m_picker(Pick::Settings, [box = m_ini_picked](std::vector<std::string> paths) {
         std::lock_guard<std::mutex> lock(box->m);
         box->paths = std::move(paths);
         box->has = true;
      });
   ImGui::SetItemTooltip("The file Visual Pinball X's -ini names (a front-end's or a shortcut's settings show it), or its VPinballX.ini");
   if (m_vpx.ini_from == IniFrom::Chosen)
   {
      ImGui::SameLine();
      if (ImGui::Button("Let VPMU find them"))
      {
         use_inis({});
         ImGui::CloseCurrentPopup();
      }
      ImGui::SetItemTooltip("Forgets your choice: VPMU goes by Visual Pinball X's own VPinballX.ini, and the files its shortcuts name with -ini");
   }
   ImGui::SameLine();
   if (ImGui::Button("Cancel"))
      ImGui::CloseCurrentPopup();
   ImGui::EndPopup();
}

// ---------- The roms folders ----------

// The folder Add a game's sets go to, remembered; none: they go as the user's setup has them again
void App::use_sets(const fs::path& dir)
{
   std::string error;
   if (!choose_sets(dir, error))
   {
      message("Not changed: " + error, true);
      return;
   }
   m_vpx.sets = sets_folder(m_vpx, dir);
   if (!dir.empty())
      m_place = place_chosen;
   // the Check page's line
   if (looking())
      m_refresh_again = true;
   else
      start_checks();
}

void App::draw_roms_popup()
{
   // the folder dialogs' answers
   auto answer = [](Picked& p) {
      std::lock_guard<std::mutex> lock(p.m);
      const std::string one = p.has && !p.paths.empty() ? p.paths.front() : std::string();
      p.has = false;
      return one;
   };
   if (const std::string sets = answer(*m_sets_picked); !sets.empty())
      use_sets(path_u8(sets));
   if (const std::string roms = answer(*m_roms_picked); !roms.empty())
   {
      std::string why;
      if (!pinmame_for_roms(path_u8(roms), m_roms_pinmame, why))
         message("Not changed: " + why + ".", true);
      else if (iequals(u8((m_roms_pinmame / "roms").lexically_normal()), u8(m_vpx.pinmame.first_roms().lexically_normal())))
         message("VPMU loads its sets from that folder already.");
      else
      {
         m_roms_text = pinmame_change_text(m_roms_pinmame, m_vpx);
         ImGui::OpenPopup("VPMU's roms folder");
      }
   }
   ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 42, 0));
   if (!ImGui::BeginPopupModal("VPMU's roms folder", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
      return;
   ImGui::TextWrapped("%s", m_roms_text.c_str());
   ImGui::Spacing();
   if (ImGui::Button("Use this folder"))
   {
      std::string text;
      const bool ok = use_pinmame_folder(m_roms_pinmame, m_vpx, text);
      refresh();
      message((ok ? "" : "Not changed: ") + text + ".", !ok);
      ImGui::CloseCurrentPopup();
   }
   ImGui::SameLine();
   if (ImGui::Button("Cancel"))
      ImGui::CloseCurrentPopup();
   ImGui::EndPopup();
}

// ---------- Games ----------

void App::draw_games()
{
   if (!m_ready)
   {
      draw_looking();
      return;
   }
   if (m_adding)
   {
      draw_add_game();
      return;
   }
   draw_vpx_line();
   const fs::path roms = m_vpx.pinmame.first_roms();
   const int own = m_vpx.tables_with_roms();
   if (own > 0)
   {
      ImGui::Text("ROMs with the tables: %d of your %d tables have their own (pinmame\\roms beside the table)", own,
         static_cast<int>(m_vpx.tables.size()));
      ImGui::SetItemTooltip("VPX 10.9 can keep a table's ROMs with it: VPMU then loads that table's sets from its own folder only.\n"
                            "The tables without one load from the shared roms folder.");
   }
   ImGui::TextUnformatted(own > 0 ? "Shared roms folder:" : "roms folder:");
   ImGui::SameLine();
   if (roms.empty())
   {
      if (own > 0)
         ImGui::TextDisabled("none");
      else
         ImGui::TextColored(red, "none (see the Check page)");
   }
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
   ImGui::SameLine();
   if (ImGui::SmallButton("Change...##roms"))
      fix("choose-roms");
   if (m_vpx.pinmame.rom_folders().size() > 1)
      help_text(("Visual PinMAME's rompath lists more folders: " + m_vpx.pinmame.roms + ". New sets go in the first one.").c_str());

   ImGui::BeginDisabled(roms.empty() && m_vpx.tables.empty() && !m_builder.busy());
   const bool installing = m_builder.busy() && m_run && m_run->players_only;
   if (ImGui::Button(installing ? "Installing..." : m_builder.busy() ? "Building a set..." : "Add a game"))
   {
      m_adding = true;
      m_install_page = installing;
   }
   ImGui::EndDisabled();
   ImGui::SameLine();
   ImGui::BeginDisabled(!m_lib.is_open() || m_lib.scanning() || looking());
   if (ImGui::Button("Check the sets again"))
      refresh();
   ImGui::EndDisabled();
   ImGui::SameLine();
   ImGui::Checkbox("Only the ones I have", &m_only_mine);
   ImGui::SameLine();
   ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
   ImGui::InputTextWithHint("##filter", "Find a game", m_filter, sizeof(m_filter));
   help_text(own > 0 && m_vpx.sets_with_tables()
         ? "Add a game makes a game's set from the game's software for your machine, which you obtain yourself, into its table's folder."
         : "Add a game makes a game's set from the game's software for your machine, which you obtain yourself, into the roms folder above.");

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
   if (ImGui::BeginTable("sets", 5, flags, ImVec2(0, -ImGui::GetTextLineHeightWithSpacing() * 1.5f)))
   {
      ImGui::TableSetupScrollFreeze(0, 1);
      ImGui::TableSetupColumn("Game", ImGuiTableColumnFlags_WidthStretch, 5.0f);
      ImGui::TableSetupColumn("Set", ImGuiTableColumnFlags_WidthStretch, 1.6f);
      ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthStretch, 1.6f);
      ImGui::TableSetupColumn("Where", ImGuiTableColumnFlags_WidthStretch, 2.4f);
      ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Install").x + ImGui::GetStyle().FramePadding.x * 4);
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
         // a ready set whose game lacks what it runs on is not counted ready: its own row says what it needs
         int ready = 0;
         const SetNeeds* lacks = nullptr;
         for (const size_t i : sets)
            if (m_rows[i].status == SetStatus::Ready)
            {
               const auto need = m_needs.find(m_rows[i].name);
               if (need == m_needs.end())
                  ready++;
               else if (!lacks)
                  lacks = &need->second;
            }
         if (ready)
            ImGui::TextColored(green, "%d ready", ready);
         else if (lacks)
            ImGui::TextColored(lacks->can_install ? amber : red, "%s", lacks->label.c_str());
         else if (grp.have)
            ImGui::TextColored(red, "ROMs wrong");
         ImGui::TableNextColumn();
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
               if (g.is_custom())
                  ImGui::SetItemTooltip("%s", g.custom_text().c_str());
               else if (!g.maker.empty() || !g.year.empty())
                  ImGui::SetItemTooltip("%s %s", g.maker.c_str(), g.year.c_str());
               if (g.is_custom())
               {
                  ImGui::SameLine();
                  ImGui::TextDisabled("custom");
               }
               ImGui::Unindent();
               ImGui::TableNextColumn();
               ImGui::TextUnformatted(g.name.c_str());
               ImGui::TableNextColumn();
               const auto need = g.status == SetStatus::Ready ? m_needs.find(g.name) : m_needs.end();
               if (need != m_needs.end())
               {
                  ImGui::TextColored(need->second.can_install ? amber : red, "%s", need->second.label.c_str());
                  ImGui::SetItemTooltip("%s", need->second.tip.c_str());
               }
               else switch (g.status)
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
               if (!g.places.empty())
               {
                  ImGui::TextUnformatted(g.where().c_str());
                  if (ImGui::BeginItemTooltip())
                  {
                     for (const SetPlace& p : g.places)
                        ImGui::BulletText("%s%s: %s", p.table.empty() ? "The shared roms folder" : ("The table " + p.table).c_str(),
                           p.status == SetStatus::Ready ? "" : (" (" + std::to_string(p.wrong.size()) + " ROMs wrong)").c_str(), u8(p.roms).c_str());
                     ImGui::EndTooltip();
                  }
               }
               ImGui::TableNextColumn();
               if (need != m_needs.end())
               {
                  if (need->second.can_install)
                  {
                     ImGui::PushID(static_cast<int>(i));
                     ImGui::BeginDisabled(m_builder.busy());
                     if (ImGui::SmallButton("Install"))
                        install_for(g);
                     ImGui::EndDisabled();
                     ImGui::SetItemTooltip("Puts what the game runs on beside VPMU. It asks before it downloads anything.");
                     ImGui::PopID();
                  }
               }
               else if (g.is_custom())
               {
                  ImGui::PushID(static_cast<int>(i));
                  if (ImGui::SmallButton("Open"))
                  {
                     m_custom = g.name;
                     m_show_custom = true;
                  }
                  ImGui::SetItemTooltip("Which tables play it, update it, remove it");
                  ImGui::PopID();
               }
               else if (plat::os == plat::Os::Windows && g.status == SetStatus::Ready)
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

// ---------- Add a game ----------

namespace
{

// What to choose for each maker's games: one short row each (rombuild/choices.h). The rest is said where it applies: an
// encrypted update's key in the key's window, Unity's player and Python in the question before their download, a folder's
// build in Folder...'s tooltip
const char* const add_game_footer = "Nothing in the game's files is changed. Stern SPIKE 1 sets are played by PinMAME, not VPMU: the list of games "
                                    "leaves them out.";

void draw_choices()
{
   ImGui::SeparatorText("What to choose");
   if (!ImGui::BeginTable("choices", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH))
      return;
   ImGui::TableSetupColumn("machine", ImGuiTableColumnFlags_WidthFixed);
   ImGui::TableSetupColumn("choose", ImGuiTableColumnFlags_WidthStretch);
   static const std::vector<rombuild::Choice> choices = rombuild::add_game_choices();
   for (const rombuild::Choice& c : choices)
   {
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(c.maker.c_str());
      if (!c.only.empty())
         ImGui::TextDisabled("%s", c.only.c_str());
      ImGui::TableNextColumn();
      ImGui::TextWrapped("%s", c.choose.c_str());
      if (!c.games.empty())
         help_text(c.games.c_str());
   }
   ImGui::EndTable();
}

// The software named in the box: one file or folder, or files separated by ';' (a Pedretti kit's set takes two or three)
std::vector<fs::path> software_of(const std::string& box)
{
   auto unquote = [](const std::string& s) {
      std::string t = trim(s);
      while (!t.empty() && t.front() == '"')
         t.erase(0, 1);
      while (!t.empty() && t.back() == '"')
         t.pop_back();
      return t;
   };
   std::vector<fs::path> list;
   const std::string whole = unquote(box);
   if (whole.empty())
      return list;
   if (::exists(path_u8(whole)))
   {
      list.push_back(path_u8(whole));
      return list;
   }
   for (const std::string& part : split(box, ';'))
      if (const std::string one = unquote(part); !one.empty())
         list.push_back(path_u8(one));
   return list;
}

void set_box(char* box, size_t size, const std::vector<std::string>& paths)
{
   std::string text;
   for (const std::string& p : paths)
      text += (text.empty() ? "" : "; ") + p;
   std::snprintf(box, size, "%s", text.c_str());
}

} // namespace

void App::dropped(const std::string& path)
{
   if (m_builder.busy())
      return;
   m_drops.push_back(path);
   set_box(m_software, sizeof(m_software), m_drops);
   if (!m_adding)
      m_update_custom.clear();
   m_adding = true;
   m_install_page = false;
}

bool App::close_requested()
{
   // install.sh replacing VPMU: it ends on its own, and is not stopped half way
   if (m_update_run && m_update_run->stage == UpdateRun::Stage::Installing)
   {
      m_ask_update = true;
      return false;
   }
   if (!m_builder.busy() || !m_run)
      return true;
   if (!m_close_when_stopped)
      m_ask_close = true;
   return false;
}

void App::draw_add_game()
{
   const fs::path roms = m_vpx.pinmame.first_roms();
   const bool running = m_builder.busy() && m_run;
   {
      std::lock_guard<std::mutex> lock(m_picked->m);
      if (m_picked->has && !m_picked->paths.empty() && !running)
         set_box(m_software, sizeof(m_software), m_picked->paths);
      m_picked->has = false;
   }
   if (ImGui::Button("< Games"))
   {
      m_adding = false;   // a build goes on beside the list
      if (!running)
      {
         m_update_custom.clear();
         m_as_custom = false;
      }
   }
   ImGui::SameLine();
   const bool install = m_install_page && m_run && m_run->players_only;
   if (install)
   {
      ImGui::TextUnformatted("Install");
      ImGui::TextWrapped("What %s runs on, beside VPMU. Its set stays as it is.", m_run->game.c_str());
   }
   else
   {
      ImGui::TextUnformatted(m_update_custom.empty() ? "Add a game" : "Update a custom version");
      if (m_update_custom.empty())
         ImGui::TextWrapped("Make a game's ROM set from the game's software for your machine, which you obtain yourself.");
      else
         ImGui::TextWrapped("Choose the newer file of %s. It takes the place of the one you have; its settings and scores stay, and so do your tables.",
            m_update_custom.c_str());
   }
   ImGui::Spacing();

   ImGui::BeginDisabled(running || install);
   ImGui::AlignTextToFramePadding();
   ImGui::TextUnformatted(install ? "Set" : "Game software");
   ImGui::SameLine();
   const float picks = ImGui::CalcTextSize("Files...Folder...").x + ImGui::GetStyle().FramePadding.x * 4 + ImGui::GetStyle().ItemSpacing.x * 2;
   ImGui::SetNextItemWidth(-picks);
   ImGui::InputTextWithHint("##software", "choose a file or a folder, or drop it on this window", m_software, sizeof(m_software));
   ImGui::SameLine();
   if (ImGui::Button("Files...") && m_picker)
      m_picker(Pick::Software, [box = m_picked](std::vector<std::string> paths) {
         std::lock_guard<std::mutex> lock(box->m);
         box->paths = std::move(paths);
         box->has = true;
      });
   ImGui::SameLine();
   if (ImGui::Button("Folder...") && m_picker)
      m_picker(Pick::Folder, [box = m_picked](std::vector<std::string> paths) {
         std::lock_guard<std::mutex> lock(box->m);
         box->paths = std::move(paths);
         box->has = true;
      });
   ImGui::SetItemTooltip("A set is made from each game's software in the folder and its subfolders, one at a time.\n"
                         "A set already in the roms folder is kept, and a stopped build goes on where it left off.");
   ImGui::EndDisabled();
   ImGui::Spacing();
   if (!running && !install)   // the list makes the page taller than the window: a build's progress and Stop would be out of sight
   {
      draw_choices();
      ImGui::Spacing();
   }

   // where the sets go: as the user's setup has it, or a folder they pick (Install leaves the set where it is)
   const BuildTarget target = install ? BuildTarget() : build_target();
   if (!install)
   {
      ImGui::BeginDisabled(running);
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted("The sets go in");
      ImGui::SameLine();
      const bool with_tables = m_vpx.sets_with_tables();
      auto place_label = [&](int i) -> std::string {
         if (i == place_chosen)
            return "the folder you chose: " + u8(m_vpx.sets.dir);
         if (i == 0)
            return with_tables ? "each game's table folder (as your tables keep their ROMs)"
                               : (roms.empty() ? std::string("the roms folder: none (see the Check page)") : "the roms folder: " + u8(roms));
         if (i == 1)
            return "the shared roms folder: " + u8(roms);
         const TableFolder& t = m_vpx.tables[static_cast<size_t>(i - 2)];
         return "the roms folder of the table " + t.name() + (t.roms.empty() ? " (made for it)" : "");
      };
      ImGui::SetNextItemWidth(-FLT_MIN);
      if (ImGui::BeginCombo("##place", place_label(m_place).c_str()))
      {
         for (int i = 0; i < 2 + static_cast<int>(m_vpx.tables.size()); i++)
         {
            if (i == 1 && (!with_tables || roms.empty()))
               continue;   // the first choice is the shared folder already, or there is none
            if (i == 2)
               ImGui::Separator();
            if (ImGui::Selectable(place_label(i).c_str(), m_place == i))
            {
               m_place = i;
               // back to the setup's own: the folder chosen is forgotten. A table is for this time only
               if (i < 2 && !m_vpx.sets.dir.empty())
                  use_sets({});
            }
         }
         ImGui::Separator();
         if (!m_vpx.sets.dir.empty() && ImGui::Selectable(place_label(place_chosen).c_str(), m_place == place_chosen))
            m_place = place_chosen;
         if (ImGui::Selectable("Choose a folder...") && m_picker)
            m_picker(Pick::Folder, [box = m_sets_picked](std::vector<std::string> paths) {
               std::lock_guard<std::mutex> lock(box->m);
               box->paths = std::move(paths);
               box->has = true;
            });
         ImGui::EndCombo();
      }
      ImGui::EndDisabled();
      help_text(target.text.c_str());
      if (!target.warning.empty())
      {
         ImGui::PushStyleColor(ImGuiCol_Text, amber);
         ImGui::TextWrapped("%s", target.warning.c_str());
         ImGui::PopStyleColor();
      }
   }

   if (!running)
   {
      if (!install)
      {
         ImGui::BeginDisabled(target.out.empty());
         if (ImGui::Button("Build"))
            build_clicked();
         ImGui::EndDisabled();
         if (m_update_custom.empty())
         {
            ImGui::SameLine();
            ImGui::Checkbox("It is a custom version", &m_as_custom);
            ImGui::SetItemTooltip("For a changed version of a Stern SPIKE 2 game: other videos, sounds or rules. It gets a name of its own beside the\n"
                                  "original, with its own settings and scores. VPMU also asks by itself when it does not know a version.");
         }
      }
   }
   else
   {
      ImGui::BeginDisabled(m_stopping);
      const bool paused = m_run->builder.paused();
      if (ImGui::Button(paused ? "Resume" : "Pause"))
      {
         m_run->builder.set_pause(!paused);
         std::lock_guard<std::mutex> lock(m_run->m);
         m_run->log += paused ? "Resumed.\n" : "Paused.\n";
      }
      ImGui::SameLine();
      if (ImGui::Button("Stop"))
         stop_build();
      ImGui::EndDisabled();
   }

   // one grey line at the page's foot, under the log of the last build
   const float footer = ImGui::CalcTextSize(add_game_footer, nullptr, false, ImGui::GetContentRegionAvail().x).y + ImGui::GetStyle().ItemSpacing.y;
   if (!m_run)
   {
      if (ImGui::GetContentRegionAvail().y > footer)
         ImGui::Dummy(ImVec2(0, ImGui::GetContentRegionAvail().y - footer));
      help_text(add_game_footer);
      return;
   }
   {
      std::lock_guard<std::mutex> lock(m_run->m);
      if (running)
      {
         std::string text = m_stopping ? "Stopping..." : (m_run->builder.paused() ? "Paused: " : "") + m_run->stage;
         const float f = m_run->fraction < 0 || m_stopping ? -1.0f * static_cast<float>(ImGui::GetTime()) : static_cast<float>(m_run->fraction);
         ImGui::ProgressBar(f, ImVec2(-FLT_MIN, 0), text.c_str());
      }
      else if (m_run->stopped)
         ImGui::TextWrapped("%s", m_run->summary.empty() ? "Stopped." : m_run->summary.c_str());
      else if (!m_run->error.empty())
         ImGui::TextColored(red, m_run->players_only ? "Not installed." : "Not built.");
      else
         ImGui::TextColored(green, "%s", m_run->folder ? m_run->summary.c_str()
            : m_run->players_only ? ("Done: what " + m_run->game + " runs on is installed.").c_str()
                                  : ("Done: " + u8(path_u8(m_run->target).filename())).c_str());
      ImGui::BeginChild("log", ImVec2(0, -footer), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
      ImGui::TextUnformatted(m_run->log.data(), m_run->log.data() + m_run->log.size());
      if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY())
         ImGui::SetScrollHereY(1.0f);
      ImGui::EndChild();
   }
   help_text(add_game_footer);
}

void App::build_clicked()
{
   const std::vector<fs::path> software = software_of(m_software);
   const bool folder = software.size() == 1 && is_dir(software[0]);
   const bool files = !software.empty() && std::all_of(software.begin(), software.end(), [](const fs::path& p) { return is_file(p); });
   if (!folder && !files)
   {
      message("Choose the game's software first (What to choose lists it for each maker), or a folder that holds it.", true);
      return;
   }
   // a folder's build that did not finish: go on with it, or start over
   if (folder)
   {
      m_earlier = rombuild::Builder::earlier_run(software[0], build_target().out);
      if (!m_earlier.empty())
      {
         m_ask_earlier = true;
         return;
      }
   }
   start_build(false);
}

// Where the sets go, by the choice in Add a game: as the user's setup has it (with the tables when most of them keep
// their own ROMs, else the shared roms folder), the shared roms folder, one table's own folder, or a folder they chose
App::BuildTarget App::build_target() const
{
   BuildTarget t;
   const fs::path roms = m_vpx.pinmame.first_roms();
   const bool with_tables = m_vpx.sets_with_tables();
   if (m_place == place_chosen && !m_vpx.sets.dir.empty())
   {
      const SetsFolder& s = m_vpx.sets;
      t.out = s.dir;
      t.text = "Into " + u8(s.dir) + (s.there ? "" : " (it is not there now: a build makes it)") + (s.loads.empty() ? "." : ". " + s.loads);
      if (s.loads.empty())
         t.warning = "VPMU does not load sets from this folder. To play a set, move it to "
            + (roms.empty() ? std::string("its table's pinmame/roms folder") : u8(roms) + (m_vpx.tables_with_roms() > 0 ? ", or to its table's own roms folder" : "")) + ".";
      return t;
   }
   if (m_place >= 2 && m_place - 2 < static_cast<int>(m_vpx.tables.size()))
   {
      const TableFolder& tf = m_vpx.tables[static_cast<size_t>(m_place - 2)];
      t.out = tf.roms.empty() ? tf.dir / "pinmame" / "roms" : tf.roms;
      t.text = "Into " + u8(t.out) + ": the table " + tf.name() + " loads its sets from there only.";
      return t;
   }
   if (m_place == 0 && with_tables)
   {
      // the output folder names the build (a folder's build keeps its record by it); a set no table has goes there
      t.by_game = true;
      t.out = roms.empty() ? m_vpx.tables.front().dir.parent_path() : roms;
      t.text = "Each set goes in the roms folder of the table that has another version of its game (the same model first)";
      t.text += roms.empty() ? "; a game no table has yet is not built: choose its table above." : "; a game no table has yet goes in the shared roms folder, " + u8(roms) + ".";
      return t;
   }
   t.out = roms;
   if (roms.empty())
      t.text = "There is no roms folder: see the Check page.";
   else
      t.text = "Into " + u8(roms) + (m_vpx.tables_with_roms() > 0 ? ": the tables with a roms folder of their own do not load from there." : ".");
   return t;
}

void App::start_build(bool go_on, std::vector<fs::path> software, fs::path out, bool players_only)
{
   BuildTarget target;
   if (software.empty())
   {
      software = software_of(m_software);
      target = build_target();
   }
   else
      target.out = out;
   const fs::path roms = target.out;
   if (software.empty() || roms.empty())
      return;
   auto run = std::make_shared<BuildRun>();
   run->folder = software.size() == 1 && is_dir(software[0]);
   run->builder.continue_run = go_on;
   run->builder.players_only = run->players_only = players_only;
   run->builder.user_agent = std::string("VPMU/") + VPMU_VERSION;
   BuildRun* r = run.get();   // the builder is the run's: what it is handed holds no reference to the run
   run->builder.may_download = [r](const std::string& question) {
      std::unique_lock<std::mutex> lock(r->m);
      r->question = question;
      r->answer = -1;
      r->shown = false;
      r->asking = true;
      r->answered.wait(lock, [r] { return r->answer >= 0 || r->builder.cancelled(); });
      r->asking = false;
      const bool yes = r->answer == 1 && !r->builder.cancelled();
      r->log += question + (yes ? " Yes.\n" : " No.\n");
      return yes;
   };
   run->builder.ask_key = [r](const rombuild::KeyRequest& ask) {
      std::unique_lock<std::mutex> lock(r->m);
      r->question = ask.question;
      r->ask = ask;
      r->answer = -1;
      r->shown = false;
      r->key.clear();
      r->asking_key = true;
      r->asking = true;
      r->answered.wait(lock, [r] { return r->answer >= 0 || r->builder.cancelled(); });
      r->asking = false;
      r->asking_key = false;
      std::string key = r->answer == 1 && !r->builder.cancelled() ? r->key : std::string();
      std::fill(r->key.begin(), r->key.end(), '\0');
      r->key.clear();
      if (ask.wrong.empty())
         r->log += ask.question + "\n" + ask.format + "\n";
      r->log += ask.field + (key.empty() ? ": none.\n" : ": typed.\n");
      return key;
   };
   run->builder.as_custom = (m_as_custom || !m_update_custom.empty()) && !run->folder && !players_only;
   if (!run->folder && !players_only)
      run->builder.ask_custom = [r](const rombuild::CustomRequest& ask) {
         std::unique_lock<std::mutex> lock(r->m);
         r->custom = ask;
         r->custom_base = ask.base;
         r->answer = -1;
         r->shown = false;
         r->asking_custom = true;
         r->asking = true;
         r->answered.wait(lock, [r] { return r->answer >= 0 || r->builder.cancelled(); });
         r->asking = false;
         r->asking_custom = false;
         return r->answer == 1 && !r->builder.cancelled() ? r->custom_answer : rombuild::CustomAnswer();
      };
   if (!m_update_custom.empty())
      run->custom_of = m_update_custom;
   run->builder.log = [r](const std::string& line) {
      std::lock_guard<std::mutex> lock(r->m);
      r->log += line;
      r->log += '\n';
   };
   run->builder.progress = [r](const std::string& stage, double f) {
      std::lock_guard<std::mutex> lock(r->m);
      r->stage = stage + (f >= 0 && f < 1 ? " (" + std::to_string(static_cast<int>(f * 100)) + "%)" : "");
      r->fraction = f;
   };
   // VPMU's Python, Unity's player, Godot's release build and MPF, for a game that runs on them: once, beside the VPMU VPX uses
   // (in no set)
   if (!m_vpx.plugin().empty())
   {
      run->builder.python_dir = m_vpx.plugin() / "python";
      run->builder.unity_dir = m_vpx.plugin() / "unity";
      run->builder.pinmame_dir = m_vpx.plugin() / "pinmame";
      run->builder.godot_dir = m_vpx.plugin() / "godot";
      run->builder.mpf_dir = m_vpx.plugin() / "mpf";
   }
   // each set with its table: placed once the build knows which set it is (the games and tables as they are now)
   if (target.by_game)
      run->builder.place = [r, x = m_vpx, rows = m_rows](const std::string& set) {
         std::string why;
         fs::path p = place_set(x, rows, set, why, r->custom_base);
         if (p.empty())
            throw rombuild::BuildError(set + ": " + why);
         std::lock_guard<std::mutex> lock(r->m);
         r->log += set + ".zip goes in " + why + ": " + u8(p) + "\n";
         return p;
      };
   if (!target.warning.empty())
      run->log += target.warning + "\n";
   m_run = run;
   m_stopping = false;
   if (players_only)
   {
      run->game = m_install_title.empty() ? u8(software[0].stem()) : m_install_title;
      message("Installing what " + run->game + " runs on. The list of games is checked again when it ends.");
   }
   else
      message("Building. " + target.text + " The list of games is checked again when it ends.");
   m_builder.start(
      [run, software, roms] {
         try
         {
            run->target = run->builder.build(software, roms);
         }
         catch (const rombuild::Cancelled&)
         {
            run->stopped = true;
         }
         catch (const std::exception& e)
         {
            run->error = e.what();
         }
         std::lock_guard<std::mutex> lock(run->m);
         run->summary = run->builder.summary;
         if (run->stopped)
            run->log += "Stopped.\n";
         else if (!run->error.empty())
            run->log += "ERROR: " + run->error + "\n";
      },
      [this, run] {
         m_stopping = false;
         if (run->stopped)
            message(run->summary.empty() ? "Stopped." : run->summary);
         else if (!run->error.empty())
            message((run->players_only ? "Not installed: " : "Not built: ") + run->error, true);
         else if (run->players_only)
            message("Installed what " + run->game + " runs on. The list of games is checked again.");
         else if (run->folder)
            message(run->summary + " The list of games is checked again.");
         else
            message("Built " + u8(path_u8(run->target).filename()) + ". The list of games is checked again.");
         refresh();
         if (m_close_when_stopped)
            m_quit = true;
      });
}

// The Games list's Install: the builder takes the set where it is and installs only what its game runs on beside VPMU,
// asking before any download as Add a game does; Add a game's page shows its progress and its log
void App::install_for(const GameRow& g)
{
   const SetPlace* p = g.ready_place();
   if (!p || m_builder.busy())
      return;
   const fs::path zip = p->roms / path_u8(g.name + ".zip");
   set_box(m_software, sizeof(m_software), { u8(zip) });
   m_adding = true;
   m_install_page = true;
   m_install_title = machine_title(g.title);
   start_build(false, { zip }, p->roms, true);
}

// Which ready sets' games lack what they run on beside VPMU (Unity's player, VPMU's Python, Godot's release build, MPF,
// a maker's PinMAME): beside the window, once the sets are checked
void App::start_needs()
{
   m_needs_generation = m_rows_generation;
   if (m_vpx.plugin().empty())
   {
      m_needs.clear();
      return;
   }
   auto found = std::make_shared<std::map<std::string, SetNeeds>>();
   std::vector<std::pair<std::string, fs::path>> sets;
   for (const GameRow& g : m_rows)
      if (const SetPlace* p = g.status == SetStatus::Ready ? g.ready_place() : nullptr)
         sets.emplace_back(g.name, p->roms / path_u8(g.name + ".zip"));
   m_needs_job.start(
      [found, sets, plugin = m_vpx.plugin()] {
         rombuild::Builder b;
         b.python_dir = plugin / "python";
         b.unity_dir = plugin / "unity";
         b.pinmame_dir = plugin / "pinmame";
         b.godot_dir = plugin / "godot";
         b.mpf_dir = plugin / "mpf";
         for (const auto& [set, zip] : sets)
         {
            const std::vector<rombuild::Builder::Need> needs = b.needs(set, zip);
            if (needs.empty())
               continue;
            SetNeeds n;
            std::string what;
            for (const rombuild::Builder::Need& need : needs)
            {
               if (!need.cannot.empty())
               {
                  n.can_install = false;
                  n.label = "Make it again";
                  n.tip = need.cannot;
                  break;
               }
               const std::string& w = need.what;
               const std::string word = w.rfind("Unity", 0) == 0 ? "Unity" : w.find("Python") != std::string::npos ? "Python"
                  : w.rfind("Godot", 0) == 0 ? "Godot" : w.rfind("MPF", 0) == 0 ? "MPF" : "its PinMAME";
               what += what.empty() ? word : " and " + word;
               n.tip += w + (need.from == "its set" ? ": out of the set\n"
                  : ": from " + need.from + ", about " + std::to_string((need.bytes + 524288) / 1048576) + " MB\n");
            }
            if (n.can_install)
            {
               n.label = "Needs " + what;
               n.tip += "The game does not start without it. Install puts it beside VPMU.";
            }
            (*found)[set] = n;
         }
      },
      [this, found] { m_needs = std::move(*found); });
}

// Stop: the build in hand ends and its unfinished zip is deleted; a folder's build goes on from there when that folder
// is built again
void App::stop_build()
{
   if (!m_run || !m_builder.busy() || m_stopping)
      return;
   m_stopping = true;
   m_run->builder.cancel();
   m_run->builder.set_pause(false);
   {
      std::lock_guard<std::mutex> lock(m_run->m);
      m_run->answered.notify_all();
   }
}

void App::draw_build_popups()
{
   const float wrap = ImGui::GetFontSize() * 30;
   // the build asks before it fetches a part of the set from its maker's server
   std::string question;
   rombuild::KeyRequest ask;
   if (m_run && m_builder.busy())
   {
      std::lock_guard<std::mutex> lock(m_run->m);
      if (m_run->asking && !m_run->shown)
      {
         m_run->shown = true;
         m_run->show_key = false;
         ImGui::OpenPopup(m_run->asking_custom ? "A custom version" : m_run->asking_key ? "###key" : "Download from the maker?");
      }
      question = m_run->question;
      ask = m_run->ask;
   }
   draw_custom_question();
   draw_custom_popup();
   // the build asks for a key: typed or pasted here, shown only when the user wants to see it, and not kept. One that
   // is not taken is asked for again, with what was wrong with it
   if (ImGui::BeginPopupModal((ask.title + "###key").c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
   {
      ImGui::PushTextWrapPos(wrap);
      ImGui::TextWrapped("%s", question.c_str());
      if (!ask.wrong.empty())
      {
         ImGui::Spacing();
         ImGui::TextColored(red, "%s", ask.wrong.c_str());
      }
      ImGui::Spacing();
      ImGui::PopTextWrapPos();
      if (m_run && ImGui::IsWindowAppearing())
         ImGui::SetKeyboardFocusHere();
      static char none[1] = {};
      static bool no_show = false;
      char* typed = m_run ? m_run->typed : none;
      bool& show = m_run ? m_run->show_key : no_show;
      ImGui::SetNextItemWidth(ImGui::GetFontSize() * 22);
      const bool enter = ImGui::InputText((ask.field + "###typed").c_str(), typed, m_run ? sizeof(m_run->typed) : sizeof(none),
         (show ? 0 : ImGuiInputTextFlags_Password) | ImGuiInputTextFlags_EnterReturnsTrue);
      ImGui::SameLine();
      ImGui::Checkbox("Show", &show);
      const size_t length = std::strlen(typed);
      ImGui::PushTextWrapPos(wrap);
#ifdef __APPLE__
      const char* const paste = "Cmd+V";
#else
      const char* const paste = "Ctrl+V";
#endif
      help_text(ask.format.c_str());
      help_text((length == 0 ? std::string(paste) + " pastes it." : std::to_string(length) + (length == 1 ? " character" : " characters") + " typed.").c_str());
      ImGui::Spacing();
      ImGui::PopTextWrapPos();
      auto answer = [this](int a) {
         ImGui::CloseCurrentPopup();
         if (!m_run)
            return;
         std::lock_guard<std::mutex> lock(m_run->m);
         m_run->key = a == 1 ? std::string(m_run->typed) : std::string();
         std::memset(m_run->typed, 0, sizeof(m_run->typed));
         m_run->answer = a;
         m_run->answered.notify_all();
      };
      ImGui::BeginDisabled(length == 0);
      if (ImGui::Button(ask.optional ? "Save the key" : ask.more ? "Next" : "Build") || (enter && length > 0))
         answer(1);
      ImGui::EndDisabled();
      ImGui::SameLine();
      if (ImGui::Button(ask.optional ? "Not now" : m_run && m_run->folder ? "Leave this game out" : "Stop"))
         answer(0);
      ImGui::EndPopup();
   }
   if (ImGui::BeginPopupModal("Download from the maker?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
   {
      ImGui::PushTextWrapPos(wrap);
      ImGui::TextWrapped("%s", question.c_str());
      help_text(m_run && m_run->players_only ? "Don't download: nothing is installed, and VPMU says which file to download yourself."
                                             : "Don't download: the build stops, and says which file to download yourself and choose with the game's package.");
      ImGui::PopTextWrapPos();
      auto answer = [this](int a) {
         ImGui::CloseCurrentPopup();
         if (!m_run)
            return;
         std::lock_guard<std::mutex> lock(m_run->m);
         m_run->answer = a;
         m_run->answered.notify_all();
      };
      if (ImGui::Button("Download"))
         answer(1);
      ImGui::SameLine();
      if (ImGui::Button("Don't download"))
         answer(0);
      ImGui::EndPopup();
   }
   if (m_ask_earlier)
   {
      ImGui::OpenPopup("Go on with the earlier build?");
      m_ask_earlier = false;
   }
   if (ImGui::BeginPopupModal("Go on with the earlier build?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
   {
      ImGui::PushTextWrapPos(wrap);
      ImGui::TextWrapped("A build of this folder into the roms folder did not finish: %s.", m_earlier.c_str());
      help_text("Go on: the files it finished are not read again. Start over: every file is read; the sets already in the roms folder are "
                "still kept.");
      ImGui::PopTextWrapPos();
      if (ImGui::Button("Go on where it left off"))
      {
         ImGui::CloseCurrentPopup();
         start_build(true);
      }
      ImGui::SameLine();
      if (ImGui::Button("Start over"))
      {
         ImGui::CloseCurrentPopup();
         start_build(false);
      }
      ImGui::SameLine();
      if (ImGui::Button("Cancel"))
         ImGui::CloseCurrentPopup();
      ImGui::EndPopup();
   }
   if (m_ask_close)
   {
      ImGui::OpenPopup("Stop the build?");
      m_ask_close = false;
   }
   if (ImGui::BeginPopupModal("Stop the build?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
   {
      ImGui::PushTextWrapPos(wrap);
      ImGui::TextWrapped("A set is being built. Stop it and close VPMU? A folder's build goes on where it left off when that folder is built again.");
      ImGui::PopTextWrapPos();
      if (ImGui::Button("Stop and close"))
      {
         ImGui::CloseCurrentPopup();
         m_close_when_stopped = true;
         stop_build();
         if (!m_builder.busy())
            m_quit = true;
      }
      ImGui::SameLine();
      if (ImGui::Button("Keep building"))
         ImGui::CloseCurrentPopup();
      ImGui::EndPopup();
   }
}

// The build found a custom version: an update of one that is there, or a new one with its name. The machine's facts are the
// build's (Builder::plan_custom); what it does not take is asked again, with what was typed
void App::draw_custom_question()
{
   ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 36, 0));
   if (!ImGui::BeginPopupModal("A custom version", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
      return;
   if (!m_run || !m_builder.busy())
   {
      ImGui::CloseCurrentPopup();
      ImGui::EndPopup();
      return;
   }
   BuildRun& r = *m_run;
   rombuild::CustomRequest ask;
   std::string answered;   // the name that was not taken
   {
      std::lock_guard<std::mutex> lock(r.m);
      ask = r.custom;
      answered = r.custom_answer.name;
   }
   // the customs of this machine that are there
   const std::vector<std::string> machine = sets_of_machine(ask.base);
   std::vector<const GameRow*> there;
   for (const GameRow& g : m_rows)
      if (g.is_custom() && std::find(machine.begin(), machine.end(), g.custom.base) != machine.end())
         there.push_back(&g);
   if (r.custom_choice < 0)
   {
      r.custom_choice = 0;   // a new one
      for (const GameRow* g : there)
         if (g->name == r.custom_of)
            r.custom_choice = 1;
      if (!r.custom_choice)
         r.custom_of.clear();
   }
   ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34);
   // of a version VPMU has a set of it is changed for sure; of another it may be Stern's own
   const std::string date = ask.date.empty() ? "" : " Its newest file is from " + ask.date + ".";
   if (ask.title == ask.base_title)
      ImGui::TextWrapped("This is not %s as Stern made it.%s VPMU can run it as a custom version: on the same machine and the same tables, with a name, "
                         "settings and scores of its own. The original stays as it is.", ask.title.c_str(), date.c_str());
   else
      ImGui::TextWrapped("This is %s, as Stern made it or changed.%s VPMU can run it as a custom version: on the machine and the tables of %s, "
                         "with a name, settings and scores of its own.", ask.title.c_str(), date.c_str(), ask.base_title.c_str());
   if (!ask.differ.empty())
   {
      std::string files;
      for (const std::string& f : ask.differ)
         files += (files.empty() ? "" : ", ") + f;
      ImGui::Spacing();
      ImGui::TextColored(amber, "Only this is not Stern's: %s. If the file came from Stern itself, it is damaged: stop, and download it again.", files.c_str());
   }
   ImGui::Spacing();
   for (const GameRow* g : there)
   {
      const std::string label = "An update of " + g->name + " (" + g->title + (g->custom.version.empty() ? "" : ", " + g->custom.version)
         + (g->custom.date.empty() ? "" : ", from " + g->custom.date) + ")";
      if (ImGui::RadioButton(label.c_str(), r.custom_choice == 1 && r.custom_of == g->name))
      {
         r.custom_choice = 1;
         r.custom_of = g->name;
      }
   }
   if (!there.empty() && ImGui::RadioButton("A new one", r.custom_choice == 0))
   {
      r.custom_choice = 0;
      r.custom_of.clear();
   }
   const bool update = r.custom_choice == 1;
   ImGui::PopTextWrapPos();
   const float label_width = ImGui::GetStyle().WindowPadding.x + ImGui::CalcTextSize("Version").x + 2 * ImGui::GetStyle().ItemSpacing.x;
   auto field = [label_width](const char* label, const char* id, char* text, size_t size, const char* hint) {
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted(label);
      ImGui::SameLine(label_width);
      ImGui::SetNextItemWidth(ImGui::GetFontSize() * 24);
      return ImGui::InputTextWithHint(id, hint, text, size, ImGuiInputTextFlags_EnterReturnsTrue);
   };
   bool enter = false;
   if (!update)
   {
      enter = field("Name", "##name", r.custom_name, sizeof(r.custom_name), "a short one: dino") || enter;
      std::string wrong;
      const std::string name = rombuild::custom_set_name(ask.game, r.custom_name, wrong);
      if (wrong.empty() && std::any_of(there.begin(), there.end(), [&name](const GameRow* g) { return g->name == name; }))
         ImGui::TextColored(amber, "You have %s already: this takes its place, as an update of it.", name.c_str());
      else
         help_text(*r.custom_name == 0 ? ("Its set is called " + ask.game + "_ and this name.").c_str() : wrong.empty() ? ("Its set: " + name).c_str() : wrong.c_str());
      enter = field("Title", "##title", r.custom_title, sizeof(r.custom_title), "as the list of games shows it (may stay empty)") || enter;
   }
   enter = field("Version", "##version", r.custom_version, sizeof(r.custom_version), "its maker's version (may stay empty)") || enter;
   if (!ask.wrong.empty())
   {
      ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34);
      ImGui::TextColored(red, "%s", ask.wrong.c_str());
      ImGui::PopTextWrapPos();
   }
   ImGui::Spacing();
   auto answer = [&](int a, bool older) {
      ImGui::CloseCurrentPopup();
      std::lock_guard<std::mutex> lock(r.m);
      r.custom_answer = { update ? r.custom_of : std::string(r.custom_name), update ? std::string() : std::string(r.custom_title), r.custom_version, older };
      r.answer = a;
      r.answered.notify_all();
   };
   ImGui::BeginDisabled(!update && *r.custom_name == 0);
   const bool older = ask.older && answered == (update ? r.custom_of : std::string(r.custom_name));   // not for another name
   if (older ? ImGui::Button("Use the older one") : ImGui::Button(update ? "Update it" : "Add it") || (enter && (update || *r.custom_name)))
      answer(1, older);
   ImGui::EndDisabled();
   ImGui::SameLine();
   if (ImGui::Button("Stop"))
      answer(0, false);
   ImGui::EndPopup();
}

// A custom's window: the tables that play it (customs.h), and its update, removal and Watch
void App::draw_custom_popup()
{
   if (m_show_custom)
   {
      m_show_custom = false;
      m_custom_remove = false;
      ImGui::OpenPopup("###custom");
   }
   const auto at = std::find_if(m_rows.begin(), m_rows.end(), [this](const GameRow& g) { return g.name == m_custom; });
   const std::string title = at == m_rows.end() ? m_custom : at->title;
   ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 36, 0));
   if (!ImGui::BeginPopupModal((title + "###custom").c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
      return;
   if (at == m_rows.end())
   {
      ImGui::CloseCurrentPopup();
      ImGui::EndPopup();
      return;
   }
   const GameRow g = *at;
   ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34);
   ImGui::Text("%s%s%s%s%s", g.name.c_str(), g.custom.version.empty() ? "" : ", version ", g.custom.version.c_str(), g.custom.date.empty() ? "" : ", from ",
      g.custom.date.c_str());
   help_text(("It runs on the machine of " + g.custom.base + ", with its own settings and scores.").c_str());
   if (g.status == SetStatus::Wrong)
      for (const std::string& w : g.wrong)
         ImGui::TextColored(red, "%s", w.c_str());
   ImGui::PopTextWrapPos();
   ImGui::SeparatorText("What your tables play");
   for (size_t i = 0; i < g.places.size(); i++)
   {
      const SetPlace& p = g.places[i];
      const std::string now = version_played(p.pinmame, g.custom.base);
      std::string where = p.table.empty() ? "The tables that use the shared roms folder" : p.table;
      std::string chosen;
      bool pick = false;
      ImGui::PushID(static_cast<int>(i));
      ImGui::TextUnformatted(where.c_str());
      ImGui::SetNextItemWidth(ImGui::GetFontSize() * 30);
      if (ImGui::BeginCombo("##played", now.empty() ? "the version the table asks for" : now.c_str()))
      {
         if (ImGui::Selectable("the version the table asks for", now.empty()))
            pick = true;
         const std::vector<std::string> machine = sets_of_machine(g.custom.base);
         for (const GameRow& o : m_rows)
         {
            const bool here = o.is_custom() && std::find(machine.begin(), machine.end(), o.custom.base) != machine.end()
               && std::any_of(o.places.begin(), o.places.end(), [&p](const SetPlace& q) { return q.roms == p.roms && q.status == SetStatus::Ready; });
            if (here && ImGui::Selectable((o.name + " (" + o.title + ")").c_str(), now == o.name))
            {
               pick = true;
               chosen = o.name;
            }
         }
         ImGui::EndCombo();
      }
      ImGui::PopID();
      std::string error;
      if (pick && !play_version(p.pinmame, g.custom.base, chosen, error))
         message("Not changed: " + error + ".", true);
      else if (pick)
         message(where + (chosen.empty() ? ": the version the table asks for is played." : ": " + chosen + " is played."));
   }
   help_text("The table itself is not changed: alias.txt beside its roms folder holds the choice.");
   ImGui::Spacing();
   if (m_custom_remove)
   {
      ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34);
      ImGui::TextWrapped("Delete %s.zip? Your tables play the original again. Its settings and scores are kept, for when you add it again.", g.name.c_str());
      ImGui::PopTextWrapPos();
      if (ImGui::Button("Delete it"))
      {
         std::string error;
         const bool ok = remove_custom(g, error);
         message(ok ? "Removed " + g.name + ". The list of games is checked again." : "Not removed: " + error + ".", !ok);
         ImGui::CloseCurrentPopup();
         refresh();
      }
      ImGui::SameLine();
      if (ImGui::Button("Keep it"))
         m_custom_remove = false;
      ImGui::EndPopup();
      return;
   }
   if (plat::os == plat::Os::Windows && g.status == SetStatus::Ready)
   {
      if (ImGui::Button("Watch"))
      {
         watch(g);
         ImGui::CloseCurrentPopup();
      }
      ImGui::SetItemTooltip("Runs the game in a window of its own, without VPX: its displays, its sound, and the keys of a cabinet");
      ImGui::SameLine();
   }
   ImGui::BeginDisabled(m_builder.busy());
   if (ImGui::Button("Update..."))
   {
      m_update_custom = g.name;
      m_as_custom = false;
      *m_software = 0;
      m_adding = true;
      m_install_page = false;
      ImGui::CloseCurrentPopup();
   }
   ImGui::SetItemTooltip("Takes a newer file of it. Its name, its scores and your tables stay");
   ImGui::SameLine();
   if (ImGui::Button("Remove..."))
      m_custom_remove = true;
   ImGui::EndDisabled();
   ImGui::SameLine();
   if (ImGui::Button("Close"))
      ImGui::CloseCurrentPopup();
   ImGui::EndPopup();
}

void App::watch(const GameRow& g)
{
   std::string running;
   if (vpx_running(running))
   {
      message("Visual Pinball X is running: close it first (a game and VPX would share its NVRAM).", true);
      return;
   }
   const fs::path here = plat::exe_path().parent_path();
   const fs::path viewer = viewer_path(m_vpx, here);
   if (viewer.empty())
   {
      message("vpmu_view.exe is not beside VPMU.exe in " + u8(here) + ": repair VPMU on the Check page.", true);
      return;
   }
   // the PinMAME folder the set is ready in, as the plugin uses it: a table's own (<table>/pinmame: its roms, its
   // NVRAM), else the shared one with Visual PinMAME's folder settings
   const SetPlace* at = g.ready_place();
   std::vector<std::string> cmd = { u8(viewer), g.name, "--library", u8(m_lib.file()), "--vpm", u8(at && !at->table.empty() ? at->pinmame : m_vpx.pinmame.vpm) };
   if (!at || at->table.empty())
   {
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
   if (!m_ready)
   {
      draw_looking();
      return;
   }
   ImGui::BeginDisabled(looking());
   if (ImGui::Button(looking() ? "Checking...###again" : "Check again###again"))
   {
      message({});
      refresh([this] { message("Checked again."); });
   }
   ImGui::EndDisabled();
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
            ImGui::BeginDisabled(m_repair.busy() || looking());
            const std::string id = c.fix, other = c.other_fix;   // a fix may check again
            if (ImGui::Button(c.fix_label.c_str()))
               fix(id);
            if (!other.empty() && ImGui::Button(c.other_label.c_str()))
               fix(other);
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
      // the newest VPMU, downloaded and installed for this VPX: the update's window asks first
      start_update_check(true);
      return;
   }
   if (id == "choose-vpx")
   {
      m_ask_vpx = true;
      return;
   }
   if (id == "choose-ini")
   {
      m_ask_ini = true;
      return;
   }
   if (id == "choose-roms")
   {
      if (m_picker)
         m_picker(Pick::Folder, [box = m_roms_picked](std::vector<std::string> paths) {
            std::lock_guard<std::mutex> lock(box->m);
            box->paths = std::move(paths);
            box->has = true;
         });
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

// ---------- Updates: the check, then the download and its install ----------

void App::start_update_check(bool then_ask)
{
   if (m_update.busy())
      return;
   auto result = std::make_shared<UpdateResult>();
   if (then_ask)
      message("Asking GitHub for VPMU's latest release...");
   m_update.start([result] { *result = check_for_update(); },
      [this, result, then_ask] {
         m_update_result = *result;
         m_update_done = true;
         if (result->no_http)
         {
            open_url(releases_url);
            if (then_ask)
               message(result->error + ": VPMU's releases page is open in your browser. Run its setup (Windows) or install.sh (Linux, macOS).", true);
            return;
         }
         if (!then_ask)
            return;
         // asked from a check's fix: the latest release, newer or not (it puts VPMU's files back)
         if (!result->ok)
            message("The check did not work: " + result->error, true);
         else if (result->asset.empty())
            message("VPMU " + result->latest + "'s release has no VPMU for this system yet: see its page.", true);
         else
         {
            message({});
            ask_update();
         }
      });
}

// The update's window, from its start (unless one is downloading or installing)
void App::ask_update()
{
   if (!m_download.busy())
      m_update_run = std::make_shared<UpdateRun>();
   m_ask_update = true;
}

void App::start_download()
{
   std::string running;
   if (vpx_running(running))
      return;
   auto run = std::make_shared<UpdateRun>();
   run->stage = UpdateRun::Stage::Downloading;
   m_update_run = run;
   const UpdateResult u = m_update_result;
   const Vpx x = m_vpx;
   m_download.start(
      [run, u, x] {
         if (!download_update(u, run->transfer, run->file, run->error))
            return;
         // Linux, macOS: the package is unpacked here, before VPMU's library is let go
         run->cmd = update_command(x, run->file, true, run->error);
      },
      [this, run] {
         if (run->cmd.empty())
         {
            run->stage = UpdateRun::Stage::Failed;
            if (run->transfer.cancel)
               run->error = "the download was stopped";
            return;
         }
         install_update();
      });
}

void App::install_update()
{
   const std::shared_ptr<UpdateRun> run = m_update_run;
   std::error_code ec;
   fs::remove(update_log(), ec);
   std::string error;
   if constexpr (plat::os == plat::Os::Windows)
   {
      // the setup waits for this app (its AppMutex), replaces it and opens it again: let it, and quit
      plat::release_app_mutex();
      if (plat::spawn(run->cmd, false, nullptr, error))
         m_quit = true;
      else
      {
         plat::hold_app_mutex();
         run->stage = UpdateRun::Stage::Failed;
         run->error = "the setup did not start: " + error;
      }
      return;
   }
   // install.sh replaces VPMU's library: let go of it first
   m_lib.close();
   run->stage = UpdateRun::Stage::Installing;
   const std::vector<std::string> cmd = run->cmd;
   auto ok = std::make_shared<bool>(false);
   m_download.start(
      [run, cmd, ok] {
         int code = 0;
         std::string why;
         if (!plat::spawn(cmd, true, &code, why, update_log()))
         {
            run->error = "install.sh did not start: " + why;
            return;
         }
         std::string text;
         read_file(update_log(), text);
         *ok = code == 0;
         run->result = tail(text, 3);
         if (!*ok)
            run->error = "install.sh failed: " + run->result;
      },
      [this, run, ok] {
         run->stage = *ok ? UpdateRun::Stage::Done : UpdateRun::Stage::Failed;
         refresh();
         m_ask_update = true;
      });
}

void App::draw_update_popup()
{
   if (m_ask_update)
   {
      m_ask_update = false;
      if (!m_update_run)
         m_update_run = std::make_shared<UpdateRun>();
      ImGui::OpenPopup("Update VPMU");
   }
   ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 36, 0));
   if (!m_update_run || !ImGui::BeginPopupModal("Update VPMU", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
      return;
   const UpdateResult& u = m_update_result;
   UpdateRun& run = *m_update_run;
   using Stage = UpdateRun::Stage;
   switch (run.stage)
   {
   case Stage::Ask:
   {
      if (u.newer)
         ImGui::TextColored(green, "VPMU %s is out (this is VPMU %s).", u.latest.c_str(), VPMU_VERSION);
      else
         ImGui::TextWrapped("VPMU %s is the newest: installing it again puts its files back as its release has them.", u.latest.c_str());
      std::string size;
      if (u.asset_size > 0)
         size = " (" + std::to_string((u.asset_size + (1 << 19)) >> 20) + " MB)";
      ImGui::TextWrapped("VPMU downloads %s%s from its release on GitHub, checks that its SHA-256 is the one the release lists, and "
                         "installs it for the Visual Pinball X in %s.",
         u.asset.c_str(), size.c_str(), m_vpx.app.empty() ? u8(m_vpx.user).c_str() : u8(m_vpx.app).c_str());
      if constexpr (plat::os == plat::Os::Windows)
         ImGui::TextWrapped("VPMU closes while its setup runs, and opens again when it is done.");
      else
         ImGui::TextWrapped("Its install.sh runs as it does from the package, for the same folders.");
      if (ImGui::TextLink("What is new in it"))
         open_url(u.url);
      std::string running;
      const bool vpx = vpx_running(running);
      if (vpx)
         ImGui::TextColored(red, "Close Visual Pinball X first: %s", running.c_str());
      ImGui::Spacing();
      ImGui::BeginDisabled(vpx || u.asset.empty() || m_download.busy() || !m_ready);
      if (ImGui::Button("Download and install"))
         start_download();
      ImGui::EndDisabled();
      ImGui::SameLine();
      if (ImGui::Button("Cancel"))
         ImGui::CloseCurrentPopup();
      break;
   }
   case Stage::Downloading:
   {
      const uint64_t got = run.transfer.got, total = run.transfer.total;
      ImGui::Text("Downloading %s...", u.asset.c_str());
      const float f = total > 0 ? static_cast<float>(static_cast<double>(got) / static_cast<double>(total)) : -1.0f * static_cast<float>(ImGui::GetTime());
      const std::string text = std::to_string(got >> 20) + (total > 0 ? " of " + std::to_string((total + (1 << 19)) >> 20) : std::string()) + " MB";
      ImGui::ProgressBar(f, ImVec2(-1, 0), text.c_str());
      ImGui::BeginDisabled(run.transfer.cancel);
      if (ImGui::Button(run.transfer.cancel ? "Stopping..." : "Stop"))
         run.transfer.cancel = true;
      ImGui::EndDisabled();
      break;
   }
   case Stage::Installing:
      ImGui::Text("Installing VPMU %s...", u.latest.c_str());
      ImGui::ProgressBar(-1.0f * static_cast<float>(ImGui::GetTime()), ImVec2(-1, 0), "install.sh");
      help_text("It ends on its own; VPMU's window stays open until it has.");
      break;
   case Stage::Done:
      ImGui::TextColored(green, "VPMU %s is installed.", u.latest.c_str());
      if (!run.result.empty())
         help_text(run.result.c_str());
      ImGui::TextWrapped("This window is still the VPMU it was: open the new one.");
      if (ImGui::Button("Open the new VPMU"))
      {
         std::string why;
         const std::string app = m_vpx.setup.get("app");
         std::vector<std::string> cmd;
         if constexpr (plat::os == plat::Os::MacOS)
            cmd = { "/usr/bin/open", "-n", app.empty() ? u8(plat::home() / "Applications" / "VPMU.app") : app };
         else
            cmd = { app.empty() ? u8(plat::exe_path()) : app };
         if (plat::spawn(cmd, false, nullptr, why))
            m_quit = true;
         else
            message("The new VPMU did not start: " + why, true);
         ImGui::CloseCurrentPopup();
      }
      ImGui::SameLine();
      if (ImGui::Button("Close"))
         ImGui::CloseCurrentPopup();
      break;
   case Stage::Failed:
      ImGui::TextColored(red, "VPMU %s was not installed:", u.latest.c_str());
      ImGui::TextWrapped("%s", run.error.c_str());
      if (is_file(update_log()) && ImGui::TextLink("The installer's log"))
         open_url(folder_url(update_log()));
      ImGui::Spacing();
      if (ImGui::Button("Close"))
         ImGui::CloseCurrentPopup();
      break;
   }
   ImGui::EndPopup();
}

// ---------- About ----------

void App::draw_about()
{
   ImGui::Text("VPMU %s", VPMU_VERSION);
   ImGui::TextWrapped("VPMUnleashed's PinMAME for the systems it adds (Stern SPIKE 2, Chicago Gaming, Pedretti Gaming, Spooky Pinball, American Pinball, Dutch Pinball), "
                      "a plugin for Visual Pinball X beside VPX's own PinMAME.");
   ImGui::Spacing();
   ImGui::BeginDisabled(m_update.busy());
   if (ImGui::Button(m_update.busy() ? "Checking..." : "Check for updates"))
      start_update_check(false);
   ImGui::EndDisabled();
   ImGui::SameLine();
   help_text("Asks GitHub for VPMU's latest release, only when you click: nothing else is sent. VPMU downloads it only "
             "when you click Download and install.");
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
         ImGui::BeginDisabled(u.asset.empty() || m_download.busy() || !m_ready);
         if (ImGui::SmallButton("Download and install..."))
            ask_update();
         ImGui::EndDisabled();
         ImGui::SameLine();
         if (ImGui::SmallButton("Open its page") && u.url.rfind("https://github.com/VPMUnleashed/vpmu/", 0) == 0)
            open_url(u.url);
         if (u.asset.empty())
            help_text("Its release has no VPMU for this system yet: see its page.");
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
   if (ImGui::CollapsingHeader("zlib, with its Deflate64 decoder (zlib licence)"))
      license_text("zlib", license_zlib, license_zlib_size);
   if (ImGui::CollapsingHeader("LZMA SDK (public domain)"))
      license_text("lzma", license_lzma, license_lzma_size);
   if (ImGui::CollapsingHeader("zstd's decoder (BSD licence)"))
      license_text("zstd", license_zstd, license_zstd_size);
}
