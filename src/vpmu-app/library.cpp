// license:BSD-3-Clause

// libpinmame.h is included here only: its UINT32 / UINT8 macros clash with windows.h

#include "library.h"

#include "platform.h"
#include "vpx.h"

#include "libpinmame.h"

#include <cstddef>
#include <cstdio>
#include <cstring>

struct Library::Api
{
   decltype(&PinmameSetConfig) SetConfig = nullptr;
   decltype(&PinmameSetPath) SetPath = nullptr;
   decltype(&PinmameGetGames) GetGames = nullptr;
   decltype(&PinmameGetGameRoms) GetGameRoms = nullptr;
   decltype(&PinmameAuditGameRom) AuditGameRom = nullptr;
   decltype(&PinmameIsGameRomsetAvailable) IsGameRomsetAvailable = nullptr;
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

void Library::run_scan(bool publish, std::vector<GameRow>* out)
{
   std::vector<GameRow> rows;
   if (m_api->GetGames(on_game, &rows) != PINMAME_STATUS_OK)
   {
      std::lock_guard<std::mutex> lock(m_mutex);
      m_error = "the library did not list its games";
      return;
   }
   m_total = static_cast<int>(rows.size());
   if (publish)
   {
      std::lock_guard<std::mutex> lock(m_mutex);
      m_rows = rows;
      m_generation++;
   }
   for (size_t i = 0; i < rows.size() && !m_stop; i++)
   {
      GameRow& g = rows[i];
      if (!m_api->IsGameRomsetAvailable(g.name.c_str()))
         g.status = SetStatus::Missing;
      else
      {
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
                  g.wrong.push_back(rn.name + ": missing");
               break;
            case PINMAME_ROM_STATE_BAD_CHECKSUM:
               g.wrong.push_back(rn.name + ": wrong checksum (" + hex8(r.checksum) + ", should be " + hex8(r.expChecksum) + ")");
               break;
            case PINMAME_ROM_STATE_LENGTH_MISMATCH:
               g.wrong.push_back(rn.name + ": wrong size (" + std::to_string(r.length) + " bytes, should be " + std::to_string(r.expLength) + ")");
               break;
            case PINMAME_ROM_STATE_MEMORY_ERROR:
               g.wrong.push_back(rn.name + ": could not be read");
               break;
            default: // OK, or known as a bad dump / not dumped
               break;
            }
         }
         g.status = g.wrong.empty() ? SetStatus::Ready : SetStatus::Wrong;
      }
      m_done = static_cast<int>(i + 1);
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

void Library::start_scan(const PinmameFolders& f)
{
   wait();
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

bool Library::scan(const PinmameFolders& f, std::vector<GameRow>& out, std::string& error)
{
   wait();
   if (!m_api)
   {
      error = "the library is not loaded";
      return false;
   }
   if (!configure(f, error))
      return false;
   m_error.clear();
   run_scan(false, &out);
   error = m_error;
   return error.empty();
}
