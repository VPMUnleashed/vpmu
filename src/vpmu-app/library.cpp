// license:BSD-3-Clause

// libpinmame.h is included here only: its UINT32 / UINT8 macros clash with windows.h

#include "library.h"

#include "platform.h"
#include "vpx.h"

#include "libpinmame.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <map>

struct Library::Api
{
   decltype(&PinmameSetConfig) SetConfig = nullptr;
   decltype(&PinmameSetPath) SetPath = nullptr;
   decltype(&PinmameGetGames) GetGames = nullptr;
   decltype(&PinmameGetGameRoms) GetGameRoms = nullptr;
   decltype(&PinmameAuditGameRom) AuditGameRom = nullptr;
   decltype(&PinmameIsGameRomsetAvailable) IsGameRomsetAvailable = nullptr;
   decltype(&PinmameGetCustoms) GetCustoms = nullptr;   // none in a library before customs
};

namespace
{

std::string text_of(const char* s) { return s ? s : ""; }

void PINMAMECALLBACK on_game(PinmameGame* g, void* const user)
{
   if (!g || !g->name || (g->flags & PINMAME_GAME_DRIVER_FLAGS_NOT_A_DRIVER))
      return;
   GameRow r;
   r.name = g->name;
   r.clone_of = text_of(g->clone_of);
   r.title = text_of(g->description);
   r.year = text_of(g->year);
   r.maker = text_of(g->manufacturer);
   static_cast<std::vector<GameRow>*>(user)->push_back(std::move(r));
}

struct CustomEntry
{
   std::string name, base, title, version, date, problem;
};

void PINMAMECALLBACK on_custom(PinmameCustom* c, void* const user)
{
   if (c && c->name)
      static_cast<std::vector<CustomEntry>*>(user)->push_back(
         { lower(c->name), lower(text_of(c->base)), text_of(c->title), text_of(c->version), text_of(c->date), text_of(c->problem) });
}

struct RomName
{
   std::string name;
   uint32_t exp_checksum;
};

void PINMAMECALLBACK on_rom(PinmameRom* r, void* const user)
{
   if (r && r->name)
      static_cast<std::vector<RomName>*>(user)->push_back({ r->name, r->expChecksum });
}

std::string hex8(uint32_t v)
{
   char b[16];
   std::snprintf(b, sizeof(b), "%08x", v);
   return b;
}

std::string join(const std::vector<std::string>& v, const char* sep)
{
   std::string s;
   for (size_t i = 0; i < v.size(); i++)
      s += (i ? sep : "") + v[i];
   return s;
}

// The set's own files in one of the folders: <set>.zip, <set>.7z or a <set> folder, as PinMAME looks for them
bool own_files(const std::vector<fs::path>& folders, const std::string& set)
{
   for (const fs::path& d : folders)
   {
      if (!find_ci(d, set + ".zip").empty() || !find_ci(d, set + ".7z").empty() || !find_ci_dir(d, set).empty())
         return true;
   }
   return false;
}

} // namespace

const char* status_text(const GameRow& g)
{
   switch (g.status)
   {
   case SetStatus::Ready: return "Ready";
   case SetStatus::Missing: return "Missing";
   case SetStatus::Wrong: return "ROMs wrong";
   default: return "Checking";
   }
}

std::string GameRow::custom_text() const
{
   return "a custom version of " + custom.base + (custom.version.empty() ? "" : ", version " + custom.version) + (custom.date.empty() ? "" : ", from " + custom.date);
}

Library::Library() = default;
Library::~Library() { close(); }

bool Library::open(const fs::path& file, std::string& error)
{
   close();
   void* lib = plat::lib_open(file, error);
   if (!lib)
      return false;
   auto api = std::make_unique<Api>();
   api->SetConfig = reinterpret_cast<decltype(api->SetConfig)>(plat::lib_sym(lib, "PinmameSetConfig"));
   api->SetPath = reinterpret_cast<decltype(api->SetPath)>(plat::lib_sym(lib, "PinmameSetPath"));
   api->GetGames = reinterpret_cast<decltype(api->GetGames)>(plat::lib_sym(lib, "PinmameGetGames"));
   api->GetGameRoms = reinterpret_cast<decltype(api->GetGameRoms)>(plat::lib_sym(lib, "PinmameGetGameRoms"));
   api->AuditGameRom = reinterpret_cast<decltype(api->AuditGameRom)>(plat::lib_sym(lib, "PinmameAuditGameRom"));
   api->IsGameRomsetAvailable = reinterpret_cast<decltype(api->IsGameRomsetAvailable)>(plat::lib_sym(lib, "PinmameIsGameRomsetAvailable"));
   api->GetCustoms = reinterpret_cast<decltype(api->GetCustoms)>(plat::lib_sym(lib, "PinmameGetCustoms"));
   if (!api->SetConfig || !api->SetPath || !api->GetGames || !api->GetGameRoms || !api->AuditGameRom || !api->IsGameRomsetAvailable)
   {
      error = "it is not VPMU's library (a libpinmame call is missing in it)";
      plat::lib_close(lib);
      return false;
   }
   m_lib = lib;
   m_file = file;
   m_api = std::move(api);
   return true;
}

void Library::wait()
{
   m_stop = true;
   if (m_thread.joinable())
      m_thread.join();
   m_stop = false;
}

void Library::close()
{
   wait();
   if (m_lib)
      plat::lib_close(m_lib);
   m_lib = nullptr;
   m_api.reset();
   m_file.clear();
   std::lock_guard<std::mutex> lock(m_mutex);
   m_rows.clear();
}

bool Library::configure(const PinmameFolders& f, std::string& error)
{
   // the plugin's config with no callbacks: nothing runs, the library only lists and checks
   alignas(PinmameConfig) unsigned char raw[sizeof(PinmameConfig)] = {};
   const int rate = 44100;
   std::memcpy(raw + offsetof(PinmameConfig, sampleRate), &rate, sizeof(rate));
   std::string vpm = u8(f.vpm);
   if (!vpm.empty() && vpm.back() != '/' && vpm.back() != '\\')
      vpm += plat::os == plat::Os::Windows ? '\\' : '/';
   if (vpm.size() >= PINMAME_MAX_PATH)
   {
      error = "the PinMAME folder's path is too long";
      return false;
   }
   std::memcpy(raw + offsetof(PinmameConfig, vpmPath), vpm.c_str(), vpm.size() + 1);
   m_api->SetConfig(reinterpret_cast<const PinmameConfig*>(raw));
   // Visual PinMAME's folder settings over the vpm folder's (Windows), as the plugin applies them; none: the defaults
   m_api->SetPath(PINMAME_FILE_TYPE_ROMS, f.roms.c_str());
   return true;
}

// Each custom gets a row, after its game's others (the library lists the shared folder's with its own games, which their
// rows then say they are). One that can not run is there with the reason
void Library::add_customs(const SetPlace* of_table, std::vector<GameRow>& rows)
{
   std::vector<CustomEntry> found;
   if (!m_api->GetCustoms || m_api->GetCustoms(on_custom, &found) != PINMAME_STATUS_OK)
      return;
   auto row_of = [&rows](const std::string& name) {
      return std::find_if(rows.begin(), rows.end(), [&name](const GameRow& g) { return lower(g.name) == name; });
   };
   for (const CustomEntry& c : found)
   {
      auto it = row_of(c.name);
      if (it == rows.end())
      {
         GameRow r;
         r.name = c.name;
         if (const auto b = row_of(c.base); b != rows.end())
         {
            r = *b;
            r.name = c.name;
            r.clone_of = b->clone_of.empty() ? b->name : b->clone_of;
            r.places.clear();
         }
         rows.push_back(std::move(r));
         it = rows.end() - 1;
      }
      it->title = c.title.empty() ? c.name : c.title;
      it->custom = { c.base.empty() ? "?" : c.base, c.version, c.date };
      if (c.date.size() >= 4)
         it->year = c.date.substr(0, 4);
      if (!c.problem.empty())
      {
         SetPlace p;
         if (of_table)
            p = *of_table;
         else
         {
            const std::vector<fs::path> shared = m_shared.rom_folders();
            p.roms = shared.empty() ? fs::path() : shared.front();
            p.pinmame = m_shared.vpm;
         }
         p.status = SetStatus::Wrong;
         p.wrong = { c.name + ".zip: " + c.problem };
         it->places.push_back(std::move(p));
      }
   }
}

void Library::run_scan(bool publish, std::vector<GameRow>* out)
{
   std::vector<GameRow> rows;
   if (m_api->GetGames(on_game, &rows) != PINMAME_STATUS_OK)
   {
      std::lock_guard<std::mutex> lock(m_mutex);
      m_error = "the library did not list its games";
      return;
   }
   // the customs: the shared folder's, and each table's that holds a set the library does not list
   add_customs(nullptr, rows);
   for (const TableFolder& t : m_tables)
   {
      if (t.roms.empty() || !m_api->GetCustoms || m_stop
          || std::all_of(t.sets.begin(), t.sets.end(), [&rows](const std::string& s) {
                return std::any_of(rows.begin(), rows.end(), [&s](const GameRow& g) { return !g.is_custom() && lower(g.name) == s; });
             }))
         continue;
      SetPlace p;
      p.table = t.name();
      p.roms = t.roms;
      p.pinmame = t.roms.parent_path();
      m_api->SetPath(PINMAME_FILE_TYPE_ROMS, u8(t.roms).c_str());
      add_customs(&p, rows);
   }
   m_api->SetPath(PINMAME_FILE_TYPE_ROMS, m_shared.roms.c_str());
   std::map<std::string, size_t> index;
   for (size_t i = 0; i < rows.size(); i++)
      index[lower(rows[i].name)] = i;
   const std::vector<fs::path> shared = m_shared.rom_folders();
   int total = shared.empty() ? 0 : static_cast<int>(rows.size());
   for (const TableFolder& t : m_tables)
      for (const std::string& s : t.sets)
         total += !t.roms.empty() && index.count(s) ? 1 : 0;
   m_total = total;
   auto publish_rows = [&] {
      if (!publish)
         return;
      std::lock_guard<std::mutex> lock(m_mutex);
      m_rows = rows;
      m_generation++;
   };
   publish_rows();

   // A clone whose ROMs are its parent's, every name and checksum (Batman 66's SLE, bm66_114s, of bm66_114h): the
   // parent's card as another model, which plays from the parent's files
   auto same_card = [&](const GameRow& g) {
      if (g.clone_of.empty())
         return false;
      std::vector<RomName> mine, parents;
      m_api->GetGameRoms(g.name.c_str(), on_rom, &mine);
      m_api->GetGameRoms(g.clone_of.c_str(), on_rom, &parents);
      if (mine.empty() || mine.size() != parents.size())
         return false;
      for (size_t i = 0; i < mine.size(); i++)
         if (mine[i].name != parents[i].name || mine[i].exp_checksum != parents[i].exp_checksum)
            return false;
      return true;
   };
   // PinMAME's check of a set in the roms folders the library has (SetPath), as when the game starts. A clone's set
   // must have files of its own there: the library counts a clone as there when only its parent is, and its check
   // then finds the parent's files, which are another version's. A clone of the same card (above) may have the parent's
   // files instead
   auto check = [&](GameRow& g, const std::vector<fs::path>& folders, SetPlace p) {
      if (!m_api->IsGameRomsetAvailable(g.name.c_str()))
         return;
      if (!own_files(folders, g.name) && !(!g.clone_of.empty() && own_files(folders, g.clone_of) && same_card(g)))
         return;
      std::vector<RomName> roms;
      m_api->GetGameRoms(g.name.c_str(), on_rom, &roms);
      g.roms = static_cast<int>(roms.size());
      for (const RomName& rn : roms)
      {
         PinmameRom r {};
         if (m_api->AuditGameRom(g.name.c_str(), rn.name.c_str(), 0, &r) != PINMAME_STATUS_OK)
            continue;
         switch (r.state)
         {
         case PINMAME_ROM_STATE_NOT_FOUND:
         case PINMAME_ROM_STATE_NOT_AVAILABLE:
            if (r.expChecksum) // a ROM never dumped is not looked for
               p.wrong.push_back(rn.name + ": missing");
            break;
         case PINMAME_ROM_STATE_BAD_CHECKSUM:
            p.wrong.push_back(rn.name + ": wrong checksum (" + hex8(r.checksum) + ", should be " + hex8(r.expChecksum) + ")");
            break;
         case PINMAME_ROM_STATE_LENGTH_MISMATCH:
            p.wrong.push_back(rn.name + ": wrong size (" + std::to_string(r.length) + " bytes, should be " + std::to_string(r.expLength) + ")");
            break;
         case PINMAME_ROM_STATE_MEMORY_ERROR:
            p.wrong.push_back(rn.name + ": could not be read");
            break;
         default: // OK, or known as a bad dump / not dumped
            break;
         }
      }
      p.status = p.wrong.empty() ? SetStatus::Ready : SetStatus::Wrong;
      g.places.push_back(std::move(p));
   };
   // ready somewhere: Ready; else somewhere: ROMs wrong (as in the first place); else Missing
   auto settle = [](GameRow& g) {
      g.status = SetStatus::Missing;
      g.wrong.clear();
      for (const SetPlace& p : g.places)
         if (p.status == SetStatus::Ready)
            g.status = SetStatus::Ready;
      if (g.status != SetStatus::Ready)
         for (const SetPlace& p : g.places)
            if (p.status == SetStatus::Wrong)
            {
               g.status = SetStatus::Wrong;
               g.wrong = p.wrong;
               break;
            }
   };

   // each table's own roms folder, as the plugin loads that table's sets: from there only
   int done = 0;
   for (const TableFolder& t : m_tables)
   {
      if (t.roms.empty() || m_stop)
         continue;
      m_api->SetPath(PINMAME_FILE_TYPE_ROMS, u8(t.roms).c_str());
      for (const std::string& s : t.sets)
      {
         const auto it = index.find(s);
         if (it == index.end() || m_stop)
            continue;
         SetPlace p;
         p.table = t.name();
         p.roms = t.roms;
         p.pinmame = t.roms.parent_path();
         check(rows[it->second], { t.roms }, std::move(p));
         settle(rows[it->second]);
         m_done = ++done;
      }
      publish_rows();
   }
   // then the shared roms folder, for every game (the tables without a roms folder of their own load from there)
   m_api->SetPath(PINMAME_FILE_TYPE_ROMS, m_shared.roms.c_str());
   for (size_t i = 0; i < rows.size() && !m_stop; i++)
   {
      GameRow& g = rows[i];
      if (!shared.empty())
      {
         SetPlace p;
         p.roms = shared.front();
         p.pinmame = m_shared.vpm;
         check(g, shared, std::move(p));
         m_done = ++done;
      }
      settle(g);
      if (publish)
      {
         std::lock_guard<std::mutex> lock(m_mutex);
         if (i < m_rows.size())
            m_rows[i] = g;
         m_generation++;
      }
   }
   if (out)
      *out = std::move(rows);
}

void Library::start_scan(const PinmameFolders& f, const std::vector<TableFolder>& tables)
{
   wait();
   m_shared = f;
   m_tables = tables;
   {
      std::lock_guard<std::mutex> lock(m_mutex);
      m_rows.clear();
      m_error.clear();
      m_generation++;
   }
   m_done = 0;
   m_total = 0;
   if (!m_api)
      return;
   std::string error;
   if (!configure(f, error))
   {
      std::lock_guard<std::mutex> lock(m_mutex);
      m_error = error;
      return;
   }
   m_running = true;
   m_thread = std::thread([this] {
      run_scan(true, nullptr);
      m_running = false;
      m_generation++;
   });
}

std::vector<GameRow> Library::rows() const
{
   std::lock_guard<std::mutex> lock(m_mutex);
   return m_rows;
}

std::string Library::scan_error() const
{
   std::lock_guard<std::mutex> lock(m_mutex);
   return m_error;
}

bool Library::scan(const PinmameFolders& f, const std::vector<TableFolder>& tables, std::vector<GameRow>& out, std::string& error)
{
   wait();
   if (!m_api)
   {
      error = "the library is not loaded";
      return false;
   }
   if (!configure(f, error))
      return false;
   m_shared = f;
   m_tables = tables;
   m_error.clear();
   run_scan(false, &out);
   error = m_error;
   return error.empty();
}

bool Library::games(const PinmameFolders& f, std::vector<GameRow>& out, std::string& error)
{
   wait();
   if (!m_api)
   {
      error = "the library is not loaded";
      return false;
   }
   if (!configure(f, error))
      return false;
   out.clear();
   if (m_api->GetGames(on_game, &out) != PINMAME_STATUS_OK)
   {
      error = "the library did not list its games";
      return false;
   }
   m_shared = f;
   add_customs(nullptr, out);
   return true;
}

std::string GameRow::where() const
{
   std::vector<std::string> w;
   for (const SetPlace& p : places)
      w.push_back(p.table.empty() ? "roms folder" : p.table);
   return join(w, ", ");
}

const SetPlace* GameRow::ready_place() const
{
   for (const SetPlace& p : places)
      if (p.status == SetStatus::Ready)
         return &p;
   return nullptr;
}

// The parentheses' text from its first word that starts with a digit is dropped: "Cactus Canyon (Chicago Gaming
// remake, 1.15 Saloon)" -> "Cactus Canyon (Chicago Gaming remake)", "Pulp Fiction (1.02)" -> "Pulp Fiction"
std::string machine_title(const std::string& title)
{
   const size_t open = title.rfind(" (");
   if (open == std::string::npos || title.back() != ')')
      return title;
   std::string inner = title.substr(open + 2, title.size() - open - 3);
   size_t cut = std::string::npos;
   for (size_t i = 0; i < inner.size() && cut == std::string::npos; i++)
      if ((i == 0 || inner[i - 1] == ' ') && inner[i] >= '0' && inner[i] <= '9')
         cut = i;
   if (cut == std::string::npos)
      return title;
   inner = trim(inner.substr(0, cut));
   while (!inner.empty() && (inner.back() == ',' || inner.back() == ' '))
      inner.pop_back();
   const std::string name = title.substr(0, open);
   return inner.empty() ? name : name + " (" + inner + ")";
}

fs::path place_set(const Vpx& x, const std::vector<GameRow>& games, const std::string& set, std::string& why, const std::string& custom_base)
{
   if (!custom_base.empty())
   {
      // a custom: where it is now, else where its base would go
      const TableFolder* at = nullptr;
      std::string also;
      for (const TableFolder& t : x.tables)
         if (!t.roms.empty() && std::find(t.sets.begin(), t.sets.end(), lower(set)) != t.sets.end())
         {
            if (at)
               also += (also.empty() ? "" : ", ") + t.name();
            else
               at = &t;
         }
      if (at)
      {
         why = "the roms folder of the table " + at->name() + ", where it is now"
            + (also.empty() ? "" : " (the copy of it with " + also + " stays as it is)");
         return at->roms;
      }
      for (const fs::path& d : x.pinmame.rom_folders())
         if (!find_ci(d, set + ".zip").empty())
         {
            why = "the roms folder, where it is now";
            return d;
         }
      return place_set(x, games, custom_base, why);
   }
   const fs::path shared = x.pinmame.first_roms();
   std::map<std::string, const GameRow*> by_name;
   for (const GameRow& g : games)
      by_name[lower(g.name)] = &g;
   // a game's versions share their parent set; a set the library does not list (a Spike 1 set, for VPX's PinMAME
   // plugin) by the name before its version: "gbust_" of gbust_117h. The model is the title without the version
   auto same_game = [&](const std::string& a, const std::string& b) {
      const auto ia = by_name.find(lower(a)), ib = by_name.find(lower(b));
      if (ia != by_name.end() && ib != by_name.end())
      {
         auto parent = [](const GameRow* g) { return lower(g->clone_of.empty() ? g->name : g->clone_of); };
         return parent(ia->second) == parent(ib->second);
      }
      auto stem = [](const std::string& s) {
         const size_t u = s.rfind('_');
         return u == std::string::npos ? std::string() : lower(s.substr(0, u + 1));
      };
      return !stem(a).empty() && stem(a) == stem(b);
   };
   auto model = [&](const std::string& s) {
      const auto it = by_name.find(lower(s));
      return it == by_name.end() ? std::string() : machine_title(it->second->title);
   };
   const auto me = by_name.find(lower(set));
   const std::string game = me == by_name.end() ? set : machine_title(me->second->title);
   if (!x.sets_with_tables())
   {
      why = shared.empty() ? "there is no roms folder (see the Check page)" : "the roms folder";
      return shared;
   }

   // the table that holds another version of the game; the same model first
   const std::string mod = model(set);
   const TableFolder* best = nullptr;
   std::string best_set;
   int best_score = 0;
   std::vector<std::string> others;
   for (const TableFolder& t : x.tables)
   {
      if (t.roms.empty())
         continue;
      int score = 0;
      std::string which;
      for (const std::string& s : t.sets)
         if (same_game(s, set))
         {
            const int sc = !mod.empty() && model(s) == mod ? 2 : 1;
            if (sc > score)
            {
               score = sc;
               which = s;
            }
         }
      if (score == 0)
         continue;
      if (score > best_score)
      {
         if (best)
            others.push_back(best->name());
         best = &t;
         best_set = which;
         best_score = score;
      }
      else
         others.push_back(t.name());
   }
   if (best)
   {
      why = "the roms folder of the table " + best->name() + " (it has " + best_set + ")";
      if (!others.empty())
         why += "; " + join(others, ", ") + (others.size() == 1 ? " has" : " have") + " the game too: copy it there for "
            + (others.size() == 1 ? "that table" : "those tables");
      return best->roms;
   }
   if (shared.empty())
   {
      why = "no table of yours has " + game + " yet, and there is no shared roms folder: choose its table in Add a game";
      return {};
   }
   why = "the roms folder: no table of yours has " + game + " yet";
   return shared;
}
