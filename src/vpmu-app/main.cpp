// license:BSD-3-Clause

// VPMU app: what a player opens. Games (which ones VPMU runs, which ones they have, add one, watch one), Check (is
// everything right, and its fixes) and About (version, licences, Check for updates).
//
//    VPMU [--vpx-user <folder>] [--vpx-app <folder>]       the window
//    VPMU --report [--out <file>] [...]                      the Check page's report, with the games' sets
//    VPMU --games [...]                                      the games and their sets' status, one a line
//    VPMU --fix <enable|pinmame|roms|unquarantine|repair> [...]
//    VPMU --version
//
// --vpx-user names VPX's user folder (the one holding VPinballX.ini) and --vpx-app its program folder, as the
// installers take them; else both are found as the installers find them.

#include "app.h"

#include "platform.h"

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <cstdio>
#include <cstring>

namespace
{

struct Options
{
   Overrides where;
   bool report = false, games = false, version = false, help = false;
   std::string fix, out, bad;
};

const char* const usage_text =
   "usage: VPMU [--vpx-user <folder>] [--vpx-app <folder>]\n"
   "       VPMU --report [--out <file>] [--vpx-user <folder>] [--vpx-app <folder>]\n"
   "       VPMU --games [--vpx-user <folder>] [--vpx-app <folder>]\n"
   "       VPMU --fix <enable|pinmame|roms|unquarantine|repair> [--vpx-user <folder>] [--vpx-app <folder>]\n"
   "       VPMU --version\n";

Options parse(int argc, char** argv)
{
   Options o;
   for (int i = 1; i < argc; i++)
   {
      const std::string a = argv[i];
      const bool has_value = i + 1 < argc;
      if (a == "--vpx-user" && has_value)
         o.where.user = path_u8(argv[++i]);
      else if (a == "--vpx-app" && has_value)
         o.where.app = path_u8(argv[++i]);
      else if (a == "--out" && has_value)
         o.out = argv[++i];
      else if (a == "--fix" && has_value)
         o.fix = argv[++i];
      else if (a == "--report")
         o.report = true;
      else if (a == "--games")
         o.games = true;
      else if (a == "--version")
         o.version = true;
      else if (a == "--help" || a == "-h" || a == "/?")
         o.help = true;
      else if (a.rfind("-psn_", 0) == 0) // macOS hands an app started from the Finder its process serial number
         continue;
      else
         o.bad = a;
   }
   return o;
}

void print(const std::string& s)
{
   std::fwrite(s.data(), 1, s.size(), stdout);
   std::fflush(stdout);
}

LibraryState load(Library& lib, const Vpx& x)
{
   LibraryState s;
   if (x.plugins.empty())
      return s;
   s.tried = true;
   s.file = x.plugin() / library_file();
   s.loaded = lib.open(s.file, s.error);
   return s;
}

int command_line(const Options& o)
{
   if (!o.bad.empty() || o.help)
   {
      if (!o.bad.empty())
         std::fprintf(stderr, "VPMU: what is %s?\n", o.bad.c_str());
      std::fputs(usage_text, o.help ? stdout : stderr);
      return o.help ? 0 : 2;
   }
   if (o.version)
   {
      print(std::string("VPMU ") + VPMU_VERSION + "\n");
      return 0;
   }
   const Vpx x = locate_vpx(o.where);
   if (!o.fix.empty())
   {
      std::string text;
      if (o.fix == "repair")
      {
         const std::vector<std::string> cmd = repair_command(x, false);
         if (cmd.empty())
         {
            std::fprintf(stderr, "VPMU: the installer's copy is gone: download VPMU again (%s)\n", releases_url);
            return 1;
         }
         // Windows: the setup replaces this program, so it is started and this one ends (its log says when it is done)
         int code = 0;
         std::error_code ec;
         fs::remove(repair_log(), ec);
         if (!plat::spawn(cmd, plat::os != plat::Os::Windows, &code, text))
         {
            std::fprintf(stderr, "VPMU: the repair did not start: %s\n", text.c_str());
            return 1;
         }
         if constexpr (plat::os == plat::Os::Windows)
            print("VPMU's setup is repairing VPMU (its log: " + u8(repair_log()) + ")\n");
         else
            print(code == 0 ? "VPMU is repaired\n" : "the repair failed\n");
         return code == 0 ? 0 : 1;
      }
      const bool ok = apply_fix(o.fix, x, text);
      print(text + "\n");
      return ok ? 0 : 1;
   }
   Library lib;
   const LibraryState ls = load(lib, x);
   std::vector<GameRow> rows;
   std::string error;
   const bool scanned = ls.loaded && lib.scan(x.pinmame, rows, error);
   if (o.games)
   {
      if (!ls.loaded)
      {
         std::fprintf(stderr, "VPMU: the library is not loaded: %s\n", ls.tried ? ls.error.c_str() : "VPMU is not installed for this VPX");
         return 1;
      }
      std::string s;
      for (const GameRow& g : rows)
      {
         s += g.name + "\t" + (g.status == SetStatus::Wrong ? std::to_string(g.wrong.size()) + " ROMs wrong" : status_text(g)) + "\t" + g.title + "\n";
         for (const std::string& w : g.wrong)
            s += "\t" + w + "\n";
      }
      print(s);
      return scanned ? 0 : 1;
   }
   const std::string r = make_report(x, run_checks(x, ls), scanned ? &rows : nullptr);
   if (!o.out.empty())
   {
      if (!write_file(path_u8(o.out), r))
      {
         std::fprintf(stderr, "VPMU: %s could not be written\n", o.out.c_str());
         return 1;
      }
      return 0;
   }
   print(r);
   return 0;
}

void setup_style(float scale)
{
   ImGuiStyle& style = ImGui::GetStyle();
   style = ImGuiStyle();
   ImGui::StyleColorsDark(&style);
   style.FontSizeBase = 16.0f;
   style.WindowPadding = ImVec2(12, 10);
   style.FramePadding = ImVec2(8, 4);
   style.ItemSpacing = ImVec2(8, 6);
   style.FrameRounding = 4.0f;
   style.GrabRounding = 4.0f;
   style.TabRounding = 4.0f;
   style.WindowBorderSize = 0.0f;
   style.ScaleAllSizes(scale);
   style.FontScaleDpi = scale;
}

int window(const Options& o)
{
   SDL_SetAppMetadata("VPMU", VPMU_VERSION, "io.github.vpmunleashed.vpmu");
   if (!SDL_Init(SDL_INIT_VIDEO))
   {
      std::fprintf(stderr, "VPMU: no window: %s\n", SDL_GetError());
      return 1;
   }
   float scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
   if (scale <= 0.0f)
      scale = 1.0f;
   SDL_Window* win = SDL_CreateWindow("VPMU", static_cast<int>(1040 * scale), static_cast<int>(700 * scale),
      SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN | SDL_WINDOW_HIGH_PIXEL_DENSITY);
   SDL_Renderer* renderer = win ? SDL_CreateRenderer(win, nullptr) : nullptr;
   if (!renderer)
   {
      SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "VPMU", (std::string("VPMU could not open its window: ") + SDL_GetError()).c_str(), nullptr);
      SDL_Quit();
      return 1;
   }
   SDL_SetRenderVSync(renderer, 1);
   SDL_SetWindowMinimumSize(win, static_cast<int>(640 * scale), static_cast<int>(420 * scale));
   SDL_SetWindowPosition(win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
   SDL_ShowWindow(win);

   IMGUI_CHECKVERSION();
   ImGui::CreateContext();
   ImGuiIO& io = ImGui::GetIO();
   io.IniFilename = nullptr;   // VPMU writes no files of its own
   io.LogFilename = nullptr;
   io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
   setup_style(scale);
   ImFontConfig font;
   font.FontDataOwnedByAtlas = false;
   io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(font_noto_sans), static_cast<int>(font_noto_sans_size), 0.0f, &font);
   ImGui_ImplSDL3_InitForSDLRenderer(win, renderer);
   ImGui_ImplSDLRenderer3_Init(renderer);

   int code = 0;
   {
      App app(o.where);
      app.set_open_url([](const std::string& url) { SDL_OpenURL(url.c_str()); });
      bool done = false;
      while (!done && !app.wants_quit())
      {
         // a frame when something happens, and a few a second for the work beside the window
         SDL_WaitEventTimeout(nullptr, 100);
         SDL_Event e;
         while (SDL_PollEvent(&e))
         {
            ImGui_ImplSDL3_ProcessEvent(&e);
            if (e.type == SDL_EVENT_QUIT || (e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && e.window.windowID == SDL_GetWindowID(win)))
               done = true;
            if (e.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED)
            {
               const float s = SDL_GetWindowDisplayScale(win);
               if (s > 0.0f && s != scale)
               {
                  scale = s;
                  setup_style(scale);
               }
            }
         }
         if (SDL_GetWindowFlags(win) & SDL_WINDOW_MINIMIZED)
            continue;
         ImGui_ImplSDLRenderer3_NewFrame();
         ImGui_ImplSDL3_NewFrame();
         ImGui::NewFrame();
         app.draw(io.DisplaySize.x, io.DisplaySize.y);
         ImGui::Render();
         SDL_SetRenderScale(renderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
         SDL_SetRenderDrawColorFloat(renderer, 0.06f, 0.06f, 0.07f, 1.0f);
         SDL_RenderClear(renderer);
         ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
         SDL_RenderPresent(renderer);
      }
   }
   ImGui_ImplSDLRenderer3_Shutdown();
   ImGui_ImplSDL3_Shutdown();
   ImGui::DestroyContext();
   SDL_DestroyRenderer(renderer);
   SDL_DestroyWindow(win);
   SDL_Quit();
   return code;
}

} // namespace

int main(int argc, char** argv)
{
   const Options o = parse(argc, argv);
   if (o.report || o.games || o.version || o.help || !o.fix.empty() || !o.bad.empty())
   {
      plat::attach_console();
      return command_line(o);
   }
   plat::hold_app_mutex();
   const int code = window(o);
   plat::release_app_mutex();
   return code;
}
