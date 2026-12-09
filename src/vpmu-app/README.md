# The VPMU app

What a player opens: one window, three pages, on Windows, Linux and macOS (Dear ImGui on SDL3, one program file).

- **Games**: the games VPMU runs (from the library, `PinmameGetGames`), grouped by title, newest set first, each
  set's status in the roms folder VPMU uses (ready, missing, ROMs wrong: `PinmameIsGameRomsetAvailable` and
  `PinmameAuditGameRom`). "Only the ones I have", a filter, and the roms folder with an Open button. **Add a game**
  (Windows): the ROM Builder (`rom-builder/Build-RomSet.ps1 -Gui -OutDir <roms folder>`); the sets are checked again
  when it closes. **Watch** (Windows): `vpmu_view.exe <set>`, the game on its own without VPX. Both are refused
  while VPX runs (shared NVRAM).
- **Check**: each check with its fix; the tab shows how many need a look. VPX found (64-bit, 10.8.1 or newer), its
  settings, the VPMU copy VPX loads first (and others it does not), the files the installer put in (by its hash
  list), `[Plugin.VPMU] Enable = 1`, VPMU's and VPX's PinMAME folders, the roms folder, the scripts VPX finds
  first, ANGLE (Windows, macOS), OpenGL ES (Linux), the H.264 decoder (Windows, Linux), the download mark (macOS),
  and the library loading. Fixes: Turn VPMU on (the installers' byte-exact ini edit, a copy kept first), Use VPX's
  PinMAME folder, Make the roms folder, Remove the mark, Repair VPMU (from the installer's kept copy), Download.
  **Copy report**: all of it as text, paths as `%APPDATA%`, `~` and the like, no user name.
- **About**: the version, links, the licences, and **Check for updates**: one request to GitHub's latest-release API
  when clicked (User-Agent `VPMU/<version>`), nothing else; the app makes no other connection.

Where things are: found as the plugin and the installers find them (`vpx.cpp`); the installers' state file and
hash list say what they put where (`installer/README.md`, "The VPMU app"). The library is loaded at run time from
the plugin folder VPX loads, so the app and the plugin it checks are one release (its version is `plugin.cfg`'s).

## Command line

    VPMU [--vpx-user <folder>] [--vpx-app <folder>]       the window
    VPMU --report [--out <file>] [...]                    the Check page's report, with the games' sets
    VPMU --games [...]                                    the games and their sets' status, one a line
    VPMU --fix <enable|pinmame|roms|unquarantine|repair> [...]
    VPMU --version

`--vpx-user` and `--vpx-app` are VPX's user and program folders, as the installers take them. The command line opens
no window; the installers' tests use it (`installer/windows/Test-Setup.ps1`, `installer/unix/test-install.sh`).

## Building

`CMakeLists.txt`'s header has it: the app is built on its own (`cmake -S src/vpmu-app -B build-app`), SDL3 and the
font are downloaded at configure time, each pinned by its SHA-512; Linux needs the X11, Wayland, EGL and OpenGL
headers it lists. Output: `build-app/Release/VPMU.exe`, `vpmu` or `VPMU.app`. Dear ImGui is in `ext/imgui`.

Not yet: an icon (no image files in the tree yet), Watch and Add a game on Linux and macOS (the ROM Builder's engine
runs under PowerShell 7 there, its window does not), the Tables page.
