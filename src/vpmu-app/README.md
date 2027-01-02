# The VPMU app

What a player opens: one window, three pages, on Windows, Linux and macOS (Dear ImGui on SDL3, one program file).

- **Games**: the Visual Pinball X in use, with **Change...**; the games VPMU runs (from the library,
  `PinmameGetGames`), grouped by machine (the heading without a version: its sets have them), newest set first, each
  set's status where the plugin loads it (ready, missing, ROMs wrong: `PinmameIsGameRomsetAvailable` and
  `PinmameAuditGameRom`, with the set's own files there: a clone whose parent alone is there is missing) and Where:
  VPX 10.9 can keep a table's ROMs with it, `<table folder>/pinmame/roms`, and the plugin then loads that table's sets
  from there only; the others load from the shared roms folder. The tables are found under VPX's `Tables` folders and
  the folders and tables its settings name (`TableFolders`, `LoadDir`, the recent tables). "Only the ones I have"
  (missing sets hidden), a filter, and the roms folders. **Add a game**:
  the app's ROM builder (`rombuild/`) makes a game's set from the game's software for the player's machine, which
  they obtain themselves, where the user's setup keeps sets: when most tables found have a roms folder of their own,
  each set goes in the one of the table that has another version of its game (the same model first: LE, Pro, ...;
  `place_set` in `library.cpp`), else, or when no table has the game, in the shared roms folder; or in a folder
  chosen (the shared one, one table's, made if needed, or any other with Choose a folder..., which is remembered as
  `sets-folder=` beside `vpx-app=` until one of the first two is chosen again; the page says when VPMU does not load
  sets from it: `sets_folder` in `vpx.cpp`). Files or a folder chosen (the system's dialogs, a path, or
  dropped on the window), the build's stage, progress and log, Pause and Stop; the sets are checked again when it
  ends. **Watch** (Windows): `vpmu_view.exe <set>` with the PinMAME folder the set is ready in and VPX's VPMU library,
  the game on its own without VPX, refused while VPX runs (shared NVRAM). The viewer beside the app (the package and
  the setup put it there), else the plugin folder's (VPMU 1.2.6 and older).

The ROM builder reads the software where it lies, without a temporary copy, in a few forward passes: a card image
(as it is, or the largest file of a zip or a .7z), its partitions and file systems (ext2/3/4, FAT's root, an eMMC
image that is a file on the card), a Stern .spk package, the Pedretti kits' .code packages (gzipped tar). It writes
`<set>.zip` (stored, ZIP64 when a set needs it) and checks every file against the set's CRCs (`rombuild/sets_data.cpp`,
the sets PinMAME knows: Stern Spike 1 and Spike 2, Chicago Gaming's Pulp Fiction, Cactus Canyon and WPC remakes,
Pedretti Gaming's FunHouse 2.0, Whirlwind: Total Chaos and Tales of the Arabian Nights). Given a folder, it makes a
set from each game's software in it and its subfolders, one at a time,
keeps the sets already where they go, and a stopped folder's build goes on where it left off (its record, while it
runs: `%LOCALAPPDATA%\VPMU\runs`, `~/.local/share/VPMU/runs`, `~/Library/Application Support/VPMU/runs`). Stern Spike
1 sets are played by PinMAME (Visual PinMAME, or VPX's PinMAME plugin), not by VPMU; the app builds them and says so.
Decoders: zlib (`ext/zlib`; Deflate, gzip), zlib's `contrib/infback9` (`ext/infback9`; Deflate64, on a thread of
its own that feeds the reader) and the LZMA SDK's 7z reader (`ext/lzma`; LZMA, LZMA2).

**Custom versions** (`rombuild/custom_set.h`, `customs.h`): a Stern Spike 2 card with other videos, sounds or rules than
any set VPMU knows, for a machine VPMU runs, becomes a set of the user's own, `<game>_<name>`, with no change of VPMU.
Add a game asks for its name when the card is no set's (or "It is a custom version" is ticked); the original's set stays
as it is beside it. The builder finds the set it is a version of: the same game folder, and the same devices, which it
reads out of the card's program (`rombuild/spike2_tables.cpp`: switches, coils, motors and lamps, each with its board and
place) and compares with those of VPMU's sets (`rombuild/spike2_devices.txt`; made from the sets by `vpmu_rombuild_tests
--spike2-devices <folder> <file>`, again when a set is added). Of those with the same devices it takes the same version,
else the nearest. A card whose devices are others is refused, and the message names them. A card with an own set's sizes
and other contents may be a damaged download, and the question says so. The set holds `vpmu/custom.txt`: its base, title,
version, date and each ROM's size and CRC, which the library checks it by (`src/libpinmame/customs.h`). For a program of an
older SDK, which has no coil numbers, it holds the original's too.
An update is the newer card under the same name: the zip is replaced once the new one is complete, and the settings,
scores and tables stay. One from an older day than the set there is asked about first. In the list a custom has
**Open**: the tables' choice, Watch, Update, Remove (its zip; not its scores). The choice is a line for each of the
machine's versions in `alias.txt` of the PinMAME folder a table uses, so a table with its own `pinmame` folder has its own
choice and the table's script is not changed. They go before the lines the user wrote, which stay and count again without them. A name VPMU has a set for is never a custom: those keep their exact check.

- **Check**: each check with its fix; the tab shows how many need a look. VPX found (64-bit, 10.9 or newer, and why
  that one; Change...), its settings, the VPMU copy VPX loads first (and others it does not), the files the installer
  put in (by its hash list, when it installed for this VPX), `[Plugin.VPMU] Enable = 1`, VPMU's and VPX's PinMAME
  folders, the tables' own roms folders and the shared one, the scripts VPX finds first, ANGLE (Windows, macOS), OpenGL ES (Linux), the H.264
  decoder (Windows, Linux), the download mark (macOS), and the library loading. When VPX has a `VPinMAME` folder of its own and
  VPMU goes by another one (Visual PinMAME registered for an older VPX, say), the PinMAME folder's row says so and offers it. Fixes: Turn VPMU on (the installers'
  byte-exact ini edit, a copy kept first), Use VPX's PinMAME folder, Make the roms folder, Choose... or Change... the
  roms folder VPMU loads from (also on Games, and on the PinMAME folder's row: a folder called `roms`, or the one that holds it,
  a PinMAME folder that has no `roms` yet too, as `[Plugin.VPMU] PinMAMEPath` in each settings file, after a question that says what moves with it: the nvram folder), Remove the mark, Repair
  VPMU (from the installer's kept copy), else Install VPMU (the latest release, newer or not: as About's Download and
  install). On the command line only, `--fix move` (Windows): VPMU's plugin from VPX's settings folder to its program
  folder, with all that is in its folder (the kept setup does it, `installer/README.md`). **Copy report**: all of it as text, paths as
  `%APPDATA%`, `~` and the like, no user name; it lists the other VPX installs found too (`--report` always, the
  window's when VPX's folder was looked for), and where the search did not look.
- **About**: the version, links, the licences, **Check for updates** and **Download and install** (below).

**Which Visual Pinball X** (`vpx.cpp`): `--vpx-app` if given; else the one the user chose (Change...: the installs
found, or Choose folder..., the system's folder dialog; the folder, a folder in it or one it is in must hold a 64-bit
VPX, 10.9 or newer; kept in `%LOCALAPPDATA%\VPMU\settings.ini`, `~/.config/VPMU/settings.ini`, `~/Library/
Application Support/VPMU/settings.ini` as `vpx-app=`, and "Let VPMU find it" forgets it); else the one VPMU's setup
installed for; else the best one found. Found from: a running VPX, VPX's own recent tables and folders
(`VPinballX.ini`: `[Frontend] LastTable`, `TableFolders`, `[RecentDir] TableFileName0-9`, `LoadDir`; the VPX met
going up from each), the shortcuts that start it (Windows: desktop and Start menu; Linux: `.desktop` entries),
the `.vpx` file association, Visual PinMAME's folder, the usual folder names (`Visual Pinball`, `Virtual Pinball`,
`VPinball`, ..., and any folder at a drive's top with "pin" or "vp" in its name) on every fixed drive and their subfolders, a
VPX in a folder at a drive's top whatever its name, Program Files; Linux: `PATH`, home, `/opt`; macOS:
`/Applications`. Ranked: one VPMU runs in, then the newest (major.minor.revision), then the one used last (running,
then the most recent table), then as found. The setup offers the same one: it runs this search (`VPMU --find-vpx`,
`installer/windows/VPMU.iss`), which for the setup goes on past a chosen VPX that VPMU does not run in; when more than one is
found, the setup asks which. Set up for another VPX than the one chosen here, VPMU goes by that one from then on.

**Where VPX loads VPMU from** (`find_vpmu_plugins`): a folder in `plugins` of its program folder or its user folder; on Windows
the `plugin.cfg` there may name the plugin in any other folder with its full path, as the setup writes it for a folder of the
user's own (`installer/README.md`, "The plugin's place"). The checks, the library and the players are that folder's, and when it
is not there (its drive is not connected) the Check page names it.

This computer is searched only when VPX's folder is not known yet, for Change...'s list and for `--report`. Windows may
take 20 seconds or more to say that a folder on a server that is off is not there, and a failing drive longer, and
nothing can ask it only so long. So every place is looked at on a thread of its own (`looks.h`), all at once: one
that has not answered after 10 seconds is left out, and named in the report. Folders on other computers are not looked
in for VPX at all (a VPX running from one is found); tables on them are. The window opens at once and looks beside
itself, as it does for every check after.

**Which settings file** (`vpx.cpp`, `settings_files`, `own_ini`): VPX reads its settings from `VPinballX.ini` in its user folder,
or on Windows, when that has none, from the one beside its program (a portable VPX: `installer/README.md`), unless it is started with `-ini <file>` (also `/ini`; a front-end or a shortcut
gives it): then from that file, and it writes that file when it quits. VPMU goes by: the files `--vpx-ini` names;
else the ones the user chose (the Check page's settings row, Change...: a list of files, kept as `vpx-ini-1=`,
`vpx-ini-2=`, ... beside `vpx-app=`; "Let VPMU find them" forgets them); else the files VPX is started with that VPMU
finds (a running VPX's command line; the desktop's and the Start menu's shortcuts, Linux's `.desktop` entries, whose
target is in that VPX's folder and that pass `-ini`; a relative file from the shortcut's working folder), with VPX's
own `VPinballX.ini` after them; else VPX's own. Tables are read from each, "Turn VPMU on" and the PinMAME folder fix
change each (a copy of each kept first), the PinMAME folder is the first one's, and the Check page says when they
differ. A file named that is not there is a warning (VPX makes it when it quits), and none there a problem. The
installers get the files (Windows `/VPXINI=a|b /INIFROMAPP=1`, Linux and macOS `--vpx-ini a --vpx-ini b
--ini-from-app`) when they are not VPX's own alone. The VPMU plugin needs none of this: VPX hands it its settings.

Everything the app checks, lists and installs or repairs is for that VPX. The installers' state file and hash list
say what they put where (`installer/README.md`, "The VPMU app"). The library is loaded at run time from the plugin
folder VPX loads, so the app and the plugin it checks are one release (its version is `plugin.cfg`'s).

**Updates** (`update.cpp`), only when clicked (no check at start): one request to GitHub's latest-release API for
VPMUnleashed/vpmu (User-Agent `VPMU/<version>`, nothing else). Download and install fetches that release's file for
this system (`VPMU-<tag>-windows-x64-setup.exe`, `-linux-x64.tar.gz`, `-linux-aarch64.tar.gz`, `-macos-arm64.tar.gz`,
`-macos-x64.tar.gz`) and its `SHA256SUMS.txt`, from `https://github.com/VPMUnleashed/vpmu/releases/download/<tag>/`
only (a file the release's record places anywhere else is not offered; HTTPS only, redirects included), into
`<temp>/VPMU-update`. Its SHA-256 must be the one `SHA256SUMS.txt` lists, and the one GitHub's record gives when it
gives one; else it is removed and nothing runs. Not while VPX runs. Windows: the setup runs for the same VPX folders
and VPMU's folder (`/SILENT /REOPEN=1 /VPXUSER= /VPXAPP= [/DIR=]`, log `<temp>/vpmu-update.log`); the app lets go of
its mutex and quits, the setup replaces it and opens it again. Linux, macOS: the package is unpacked (`tar`) and its
`install.sh --yes --vpx-user ... [--vpx-app ...]` runs; then "Open the new VPMU". Without libcurl (Linux) the
releases page opens instead.

## Command line

    VPMU [--vpx-user <folder>] [--vpx-app <folder>] [--vpx-ini <file>...]   the window
    VPMU <file|folder>...                                 the window, Add a game with them (dropped on the program)
    VPMU --report [--out <file>] [...]                    the Check page's report, with the games' sets
    VPMU --games [...]                                    the games and their sets' status, one a line
    VPMU --fix <enable|pinmame|roms|unquarantine|repair|move> [...]
    VPMU --build <file|folder> [--build <file>...] [--out <folder>] [--continue] [...]
    VPMU --build <file> --custom <name> [--custom-title <title>] [--custom-version <version>] [--older] [...]
    VPMU --find-vpx [--state <file>] [--out <file>]       the VPX the Windows setup offers, how it was found, each VPX
                                                          found when it had to look (install=<folder>|<version>|<how>|<why
                                                          not> lines), its settings files (ini=<file>), then vpx=<folder>
    VPMU --use-vpx <folder|auto>                          Change...: the VPX used from now on (auto: the one found)
    VPMU --use-ini <file|auto> [--use-ini <file>...]      the settings files VPX starts with, from now on (auto: found)
    VPMU --check-update                                   Check for updates
    VPMU --update [...]                                   Download and install (nothing shows; Windows: the setup's log)
    VPMU --version

`--vpx-user` and `--vpx-app` are VPX's user and program folders, as the installers take them (with either, the
computer's own VPX is not looked for); `--vpx-ini`, a settings file VPX is started with (one `--vpx-ini` each). The command line opens no window; the installers' tests use it
(`installer/windows/Test-Setup.ps1`, `installer/unix/test-install.sh`).
`--build` is Add a game without the window: one file, a Pedretti kit's files (a `--build` each), or a folder; the sets
go in `--out`, else in the folder chosen in Add a game, else as its first choice puts them (with their tables, or the
shared roms folder; the log says where and why); `--continue` goes on with a folder's build that did not finish. `--key-file <file>` gives the
key of an encrypted update (32 characters, or 64 hex digits; used for that build only, kept nowhere) or of WWE
WrestleMania LE's LCD videos (32 hex digits; it goes in `wwe_135h.txt` beside the set), a line of a text file, or of
standard input for `-`; the window asks for it. Dune's and Winchester Mystery House's updates take two: the update's
passphrase, then the game's own key (64 hex digits). The window asks for one after the other; the text file has both, a
line each. `--games` adds where each set is (the tables' names, "roms folder").
`--custom <name>` makes the file a custom version (above), or with the name of one that is there an update of it;
`--custom-title` and `--custom-version` are what lists show, `--older` takes a file older than the set there.
Software of a version VPMU has no set for gives no zip without a custom's name: the build stops, says the game (a Stern
card's game folder, and its version when the card's install index gives it), VPMU's sets of that game and how this one
differs from the nearest, and that nothing was written; a folder's build passes it over.
A Spike 2 card's set is the game folder on its games partition; a card that keeps another game's worth of files in its
extended partition (Stern's keep the machine's settings, audits and scores there) is built the same, and the log says so
and which game the set is.
Its log on stdout; exit 0, 1 (a set not built), 2 (usage); Ctrl+C stops it.

## Building

`CMakeLists.txt`'s header has it: the app is built on its own (`cmake -S src/vpmu-app -B build-app`), SDL3 and the
font are downloaded at configure time, each pinned by its SHA-512; Linux needs the X11, Wayland, EGL and OpenGL
headers it lists. Output: `build-app/Release/VPMU.exe`, `vpmu` or `VPMU.app`. Dear ImGui is in `ext/imgui`.

Tests, in a build of their own (never a release's): `-DVPMU_APP_TESTS=ON` builds `vpmu_app_tests` (`tests/
app_tests.cpp`: finding VPX, places that do not answer, choosing it, its tables and where Add a game puts a set, the
update's download and checks, on scratch folders; its header says how to run it), `-DVPMU_ROMBUILD_TESTS=ON` builds
`vpmu_rombuild_tests` (`tests/rombuild_tests.cpp`: the ROM builder on files it makes itself, no game's software - the
card image's readers, files past 4 GB, a Spike 1 `.spk`'s set byte for byte, ZIP64, a folder's build, the keys a user types; CI runs it on
Windows, Linux x64 and macOS), and `-DVPMU_UPDATE_TEST=ON` makes the app read a release from the folder `VPMU_UPDATE_FROM` names instead
of GitHub (`--version` says so), for the installers' update tests. All three are off by default.

Not yet: an icon (no image files in the tree yet), Watch on Linux and macOS, the Tables page.
