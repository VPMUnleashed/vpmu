# VPMU's installers

VPMU is a few files in the right folders plus one setting, but people expect an installer. These do the same steps as
README.md's "Installing in Visual Pinball X", checked, and can undo them:

| | Windows | Linux, macOS |
|---|---|---|
| what | `VPMU-<version>-windows-x64-setup.exe` (Inno Setup 6, `windows/VPMU.iss`) | `install.sh` in the package (`unix/install.sh`); on macOS also `Install VPMU.command` and `Uninstall VPMU.command` to double-click |
| install | run the setup | `sh install.sh` in the unpacked package |
| uninstall | Settings > Apps > VPMU, or the Start menu | `sh install.sh --uninstall` (a copy is kept in `<VPX user folder>/vpmu-setup`) |
| rights | the user's own: no administrator | the user's own: no `sudo` |

## What they do

1. Find Visual Pinball X: its user folder (`%APPDATA%\VPinballX\<version>`, `~/.local/share/VPinballX/<version>`,
   `~/Library/Application Support/VPinballX/<version>`: the newest 10.9 or later that has a `VPinballX.ini`) and its
   program folder. On Windows the setup finds the program folder as the app does (`src/vpmu-app/README.md`, "Which
   Visual Pinball X"): the one chosen in the app, else the last install's, else the best one found (a running VPX,
   VPX's recent tables, shortcuts, the `.vpx` file association, Visual PinMAME's registration, the usual folders on
   every fixed drive; the newest, then the one used last); the setup's own page shows it and can change it. The app
   does the search (`VPMU.exe --find-vpx`, started when the setup starts), with a time limit for places that do not
   answer; if it ends with none, the user picks the folder. When it finds more than one, a page before that one lists them
   ("Which Visual Pinball X is VPMU for?"): the best one is picked, and one VPMU does not run in is there with the reason.
   The Ready page names VPX's folder, its settings files, the folders of the plugin and the scripts, and the folder VPMU
   looks for ROM sets in. Set up for another VPX than the one chosen in the app, the app goes by this one from then on. On
   Linux and macOS it is looked for on `PATH`, in the home folder, `/opt` and `/Applications`, or given with
   `--vpx-app`.
2. Put `plugins/vpmu` and the system scripts where VPX loads them. VPX loads the first plugin with id `VPMU` it finds,
   in its program folder first, and takes a system script from its program folder (root, `user`, `scripts`,
   `tables`) before the user folder (root, `user`, `scripts`). So a VPMU or a `spike2.vbs`/`cgc.vbs` that is already
   in one of those places is updated where it is (any letter case); otherwise they go in the user folder's
   `plugins/vpmu` and `scripts` (on Windows a portable VPX's own folder instead, and the user can choose another folder for
   the plugin: "The plugin's place" below). The plugin holds VPMU's system scripts and adds the
   one a table's game needs when the table names its game (VPX's `RunScript`). The packages' `scripts` are only stubs, `spike2.vbs` and `cgc.vbs`,
   for a table that loads the file itself (the older start of a table's script): a stub has the plugin run its own
   copy (`VPMU.SystemScripts`), and VPX shows a notice that the table's script is out of date.
3. Turn the plugin on: in `VPinballX.ini`, `[Plugin.VPMU]` `Enable = 1`, and `PinMAMEPath` as VPX's PinMAME has it
   when VPMU has none. Nothing else in the file changes: its bytes, line ends and text encoding stay as they were. A
   copy, `VPinballX.ini.before-vpmu-<date>-<time>`, is kept first, when something changes. VPX started with
   `-ini <file>` (a front-end or a shortcut does) reads that file instead: then the same is done in each file named
   (Windows `/VPXINI=<file>|<file>`, or the files the app names for that VPX, or one picked with "Settings file..."
   on the setup's Visual Pinball X page, which VPX's own file is turned on with; Linux and macOS `--vpx-ini <file>`,
   one each). Files named that are not there are left out (VPX makes them when it quits), and none there is refused.
   Files the user named become the app's choice too (`vpx-ini-1=`, ... in its settings file; not when the app
   named them: `/INIFROMAPP=1`, `--ini-from-app`).
4. Keep what was there: the first install copies a VPMU and system scripts already in place (installed by hand)
   to `<backup>/before-setup`, and uninstalling puts them back exactly. Later installs are upgrades of the setup's
   own files and keep nothing.

### A portable VPX (Windows)

VPX reads `VPinballX.ini` from its settings folder (`%APPDATA%\VPinballX\<version>`), and when that folder has none, the one
beside its program. VPX 10.9.0 from build 7564 on also goes by the one beside its program at its first start, when there is no
settings folder yet and the file has no version in it (an empty file the user makes for that); one with a version, and any file
with an older VPX, is brought over into the settings folder then. The setup and the app go by the same rule. With a portable VPX
a new plugin and the scripts go in its program folder (`plugins\vpmu`, `scripts`), and nothing goes in the settings folder.
Picking the `VPinballX.ini` beside a VPX ("Settings file...") picks that VPX, and VPMU goes beside it; when the settings folder
has a `VPinballX.ini` too, VPX goes by that one unless it is started with `-ini`: VPMU is turned on in both, and the pages say so.

### The plugin's place

VPX looks for plugins in two folders only: `plugins` in its program folder, then in its user folder (on Windows its
settings folder, `%APPDATA%\VPinballX\<version>`). It has no setting for another one, but a `plugin.cfg` there may name its
library with a full path: so VPMU can be in any folder on Windows, and VPX finds it by a `plugin.cfg` the setup writes in
`plugins\vpmu` of its settings folder (a portable VPX's program folder), the pointer. VPMU's plugin loads `vpmu64.dll` from its
own folder (1.4.8 on; an older plugin does not load that way). What the app fetches for some games
(Unity's player, Python, Godot) goes in the plugin's folder too, so its place decides which drive that fills.

Windows (VPMU 1.4.7 on, a folder of the user's own from 1.4.8; older setups did not ask):

- A new VPMU goes in the settings folder: every VPX of that version on the PC loads it from there, and it needs no
  administrator (a portable VPX's goes in its program folder). The setup's page "VPMU's plugin" shows both folders and lets the
  user choose the other one, or any folder: a new or an empty one, with its drive, that is not one of VPX's, nor the app's. It says that the folder can grow past 1 GB, and, when the two are on different drives, to pick
  the program folder if the settings folder's drive is short of room.
- A VPMU that is there: leaving it where it is is suggested, and it is updated there. The page can move it to another place,
  from any to any. All that is in its folder moves (players, `memmaps`, the user's own files), to another drive too: every
  file is copied, both copies are read and compared (SHA-256), then the old folder goes. `plugin.cfg`, which VPX knows a
  plugin by, is copied last and removed first, so VPX never finds two, or half of one. When a file cannot be copied, the
  copy goes and the old folder is as it was. Refused: a folder that is a link or holds one, and a drive without the room.
  What is in `plugins/vpmu` of the new place already, without a `plugin.cfg`, is kept as `vpmu.before-vpmu-<date>-<time>`.
  Uninstalling then puts an earlier VPMU back in the new place, with the user's files (for a folder of the user's own, where its
  pointer was: an older VPMU loads from VPX's folders only). The scripts stay where they are.
- A folder of the user's own that is not there (its drive is not connected): the page says so, a silent setup stops, and the app
  names the folder. VPX skips VPMU then. Two portable VPX can use one folder, each with its pointer: the setup, run for each,
  keeps them all in step (`pointer=` in `vpmu-setup.ini`), and uninstalling takes them all.
- A VPMU in both folders: VPX loads the program folder's, which is updated. The other stays, and nothing is moved over it.
- The program folder cannot be written in (`Program Files`) and the user picks it: the page says so, and the setup starts
  again as administrator (`/ASUSER=`: for the same account only, as another's settings folder is not this one's).
- A silent setup (the app's repairs and updates are) leaves VPMU where it is, puts it back where it was when it is gone
  (VPX's folder replaced by a new one), and a new one in the settings folder, for which it need not know the program folder.
  `/VPMUIN=vpx`, `/VPMUIN=user` or `/VPMUDIR=<folder>` names the place, and moves a VPMU that is elsewhere. What it cannot
  write in is refused.
- `VPMU --fix move` moves it from the settings folder to the program folder: the kept setup with `/VPMUIN=vpx`.
  `vpmu-setup.ini` has the place (`place=`).

Linux and macOS use the user folder for a new VPMU, and do not ask: on a Mac the program folder is inside VPX's signed
`.app`, whose signature a file added to it breaks, and which an update replaces; on Linux it is often the system's, or a
new folder with each VPX.

They never:

- make VPX's user folder. VPX makes it on its first start and brings an older version's settings into it; before that
  the installers stop and say "start Visual Pinball X once, then run this again".
- run while VPX is running (it would write its ini back over the change).
- touch VPX's own `plugins/pinmame`, a `memmaps` folder or any other file of the user's in `plugins/vpmu`, or files
  outside the VPX folders and their own (Windows: VPMU's folder, with the app, the viewer, the plugin's source,
  README and licences, and its Start menu entries; Linux: `vpmu.desktop` in
  `~/.local/share/applications`; macOS: `~/Applications/VPMU.app`). Another program's `vpmu.desktop` or `VPMU.app`
  is left as it is, and the app is then not added there.
- take a package for another machine: Linux x64 and ARM64 share the library's name, so the Linux and macOS installer
  reads the library's header (ELF machine, Mach-O CPU type).

Uninstalling removes what the setup put there and leaves `VPinballX.ini` as it is: VPX skips a plugin it does not
find. The ini copies stay.

## The VPMU app

Both install the VPMU app (`src/vpmu-app`) and leave what it checks VPMU's files by and repairs them from:

| | Windows | Linux | macOS |
|---|---|---|---|
| the app | `{app}\VPMU.exe`, Start menu "VPMU", "Open VPMU" on the last page | `<user>/vpmu-setup/vpmu`, and `vpmu.desktop` (applications menu) | `~/Applications/VPMU.app` (download mark removed) |
| the viewer (Watch) | `{app}\vpmu_view.exe` | none: Windows only | none |
| hash list | `{app}\vpmu-files.sha256` | `<user>/vpmu-setup/files.sha256` | the same |
| kept for repairs | the setup itself: `{app}\setup\VPMU-setup.exe` | the package's `plugins/vpmu`, `scripts` and `install.sh`: `<user>/vpmu-setup/package` | the same |

`{app}` is VPMU's folder, which the user picks on the setup's first install (suggested: `VPMU` beside VPX's program folder,
else in it, else, when the setup can write in neither, `{autopf}\VPMU`, the per-user Programs folder). Updates and repairs keep it: to move it,
uninstall and install again. Refused: VPX's program folder itself, its settings folder, a plugin folder, and a
folder the setup cannot write in without administrator rights, which it does not ask for (`Program Files`). Only
the plugin and the scripts go where VPX loads them (above).

The hash list is `sha256sum`'s format, one line per installed file: `<sha256>  plugins/vpmu/<file>`
(`plugins/vpmu/mpf/<file>` for one in a folder of it),
`scripts/spike2.vbs`, `scripts/cgc.vbs` (the state file says where each went) and, on Windows, `vpmu_view.exe` (in
`{app}`). The app's Watch starts the viewer beside the app, else the one in the plugin folder, where VPMU 1.2.6 and
older had it; the setup takes that older copy out of the plugin folder (kept with the files before the first
setup, so uninstalling puts it back). The app's Repair runs the kept copy:
Windows `VPMU-setup.exe /SILENT /NORESTART /REOPEN=1 /VPXUSER=... /VPXAPP=...` (the app lets go of its mutex and
quits: the setup replaces it, then opens it again), Linux and macOS `sh <kept>/install.sh --yes --vpx-user ...
[--vpx-app ...]` (the app closes the library first; install.sh renames new copies onto the files, so a program or
library in use keeps its old copy). A repair from the kept copy does not copy it onto itself, and leaves the app as
it is (the kept package has none). `installed.txt` also names `vpx=` (VPX's program folder), `app=` and `desktop=`.

The app's update (Download and install) runs a newer release the same way, once its SHA-256 is the one the release
lists: Windows its setup, with the same arguments and `/DIR=` VPMU's folder; Linux and macOS the package unpacked
and its `install.sh`, for the same VPX folders.

## Windows details

- Command line, besides Inno Setup's own (`/SILENT`, `/VERYSILENT`, `/DIR=`, `/LOG=`, ...): `/VPXAPP=<folder>`, VPX's
  program folder, and `/VPXUSER=<folder>`, its user folder (given alone: no program folder is looked for);
  `/REOPEN=1` opens the app when done (the app's repairs and updates); `/VPXINI=<file>[|<file>...]` the settings
  files VPX is started with, `/INIFROMAPP=1` that the app gave them, `/VPXINIPICK=<file>` as if picked with
  "Settings file..." (the tests); `/VPMUIN=vpx|user` or `/VPMUDIR=<folder>` the plugin's place (above), `/ASUSER=<name>` the account it must run
  as (it gives itself that when it starts again as administrator); `/DETECTVPX=<file>` writes the VPX folder the setup finds (`vpx=<folder>`, after an
  `ini=<file>` line for each settings file the app names for it, and, when it had to look, an
  `install=<folder>|<version>|<how>|<why VPMU does not run in it>` line for each VPX found) and quits, installing nothing (its
  `/LOG=` lists every VPX found, and the places not looked in).
- `RedirectionGuard=no`: a link the user made (a junction or symbolic link to VPX, its plugins or the roms folder) is
  followed. Inno Setup 6.7 turns on Windows' RedirectionGuard for a setup unless told not to, and what the setup
  starts inherits it: VPMU opened from the setup then said that the sets behind a link were missing (VPMU 1.2.11 and
  older). It guards setups with administrator rights against links other users made; this one has no more rights
  than its user.
- `AppMutex=VPMUnleashed.VPMU.App`: the app holds it while its window is open, so the setup and the uninstaller ask
  for the app to be closed first.
- The setup is not signed. SmartScreen says "Windows protected your PC" for a while after each
  release: "More info", then "Run anyway". The packages' `SHA256SUMS.txt` lists the setup.
- VPX 10.9 or newer, 64-bit (x64): any `VPinballX*.exe` whose own header says x64, whatever its name
  (`VPinballX_BGFX64.exe`, `VPinballX_GL64.exe`, or a copy renamed `VPinballX.exe` for a front-end). VPX's standalone
  player (its windows-standalone download, 10.9 on) has no version in the program: its version is the first line of
  its `docs\Changelog.txt` ("VP 10.9.0 Changelog"); without that it is taken as 10.9 or newer, with the newest VPX
  settings folder from 10.9 on. Older, 32-bit and ARM64 VPX are refused, naming the program found, as is VPX's
  settings folder picked instead of its program folder. The app judges a folder the same way.

## Building

Windows: Inno Setup 6.7 or newer (the `windows-2025-vs2026` runner has it), from an unpacked Windows package with
`VPMU.exe` and `vpmu_view.exe` in its top folder (the setup refuses to build without them, or with the viewer still
in `plugins\vpmu`, the older layout; its hash list is made when it is built):

    iscc /DSrc=<package folder> [/DAppVersion=1.2.3] [/DOutputDir=<folder>] [/DOutputName=<name>] VPMU.iss

`AppVersion` defaults to `plugin.cfg`'s version, `OutputName` to `VPMU-v<AppVersion>-windows-x64-setup`.

Linux and macOS: copy `unix/install.sh` into the package's top folder (and the two `.command` files into the macOS
packages), executable. The app goes in the same top folder: `vpmu` (Linux), `VPMU.app` (macOS); a package without
it installs the rest, as before.

## Testing

Both suites build scratch VPX folders of their own and never look at the PC's own VPX or settings (the app's choice
of VPX too: `VPMU_SETTINGS`), except `-ExpectVpx`, which only reads.

    pwsh -File windows/Test-Setup.ps1 -Setup <new setup.exe> -OldSetup <older setup.exe> -Package <new package> `
         -OldPackage <older package> -VpxExe <any 64-bit VPinballX*.exe> -Work <empty folder> `
         [-TestApp <VPMU.exe built with VPMU_UPDATE_TEST>] [-ExpectVpx <the VPX folder this PC's search must find>] `
         [-OtherDrive <empty folder on another drive than -Work, for the move>]
    sh unix/test-install.sh <new linux-x64 package> <older linux-x64 package> <new macos-arm64 package> <empty folder> \
         [<built vpmu> [<vpmu built with VPMU_UPDATE_TEST>]]

Cases: a fresh install; over an older VPMU installed by hand in the user folder (with the user's `memmaps`) and in
VPX's program folder (`Spike2.vbs` in another letter case); a setup upgrade (and on Windows a repair); uninstall
after each, with everything that was there before back byte for byte; `VPinballX.ini` compared byte for byte (UTF-8
with non-ASCII text, CRLF and LF); and the refusals: VPX never started, VPX running, a package for another machine,
a 32-bit, ARM64 or older VPX, VPX's settings folder picked; a portable VPX: its plugin and scripts in its own folder, before
its first start too (by a `VPinballX.ini` without a version; refused with one, or with an older VPX), its ini picked while the
settings folder has one, a VPMU an older setup put in the settings folder; and installed for:
a 64-bit VPX renamed `VPinballX.exe`, VPX's standalone player with and without its `docs\Changelog.txt`. VPMU's
folder: one in VPX's program folder (with non-ASCII text) installs and uninstalls cleanly; VPX's program folder
itself, a plugin folder and a folder this user may not write in are refused. The plugin's place (Windows): a new one in the
settings folder, also when the program folder is not known or cannot be written in, or in the program folder when that is
asked for; an older setup's or a hand-installed VPMU in the settings
folder, with a player and files of the user's, left there by an update and moved by `/VPMUIN=vpx` and by the app, from
another drive with `-OtherDrive`; moved back by `/VPMUIN=user`; uninstalled after it, with an earlier VPMU back; the program
folder, with VPMU in it, replaced by a new one, then the app's repair; and what stops a move (a file that cannot be read, a link, a folder that cannot be written in)
leaves everything as it was. A folder of the user's own for the plugin: a new VPMU, its pointer and its repair when the folder is
gone; moved there from the settings folder, on to another one, to VPX's folder and back, with the user's files; over a
hand-installed VPMU, which uninstalling puts back where it was; folders that cannot be it refused; a move from it that fails;
two portable VPX with one folder. The viewer: beside the app, an older
VPMU's copy taken out of the plugin folder (and put back with that VPMU). The app: installed, its hash list and kept
copy as the package has them; set up for another VPX than the one chosen in it, it goes by that one; its `--report` finds the files as installed, a damaged or missing one, and its `--fix repair`
puts it back from the kept copy; its `--fix enable` makes the same `VPinballX.ini` bytes as the installer in each
ini case; the setup refuses while the app is open (Windows); an update while the app runs, and another program's
`vpmu.desktop` (Linux). The VPX the Windows setup offers: the one chosen in the app, else the last install's, else (with
`-ExpectVpx`) this PC's; and its RedirectionGuard off. The settings files VPX is started with: two named, one not
there (that one left out, VPX's own left as it is, the app's choice kept with its other settings, the app installed
going by them); one picked; the app's own (not made its choice); none there (refused); a VPX running from another
folder with `-ini` that file (refused). With a test build of the app, its update: from a release in a folder whose file is the new
setup or package, a file whose SHA-256 is not the listed one refused and removed, the listed one installed over the
older setup's VPMU for the same VPX (the scratch VPX named: never the PC's own). `Test-Setup.ps1` adds and removes a
VPMU entry in Settings > Apps while it runs, and stops at once while any Visual Pinball X runs (the app's settings fixes
and its update wait for VPX to close: its versions share one settings file).
`test-install.sh` runs the macOS paths on Linux (`VPMU_TEST_OS=macos`); without a built `vpmu` it installs a
stand-in and skips the app's own checks.

2026-12-08, v1.2.2 over v1.2.1: Windows 11, 92 checks; Linux (WSL Debian 13 and Ubuntu 24.04), 57 checks each with
dash + mawk, bash `--posix` + BusyBox awk, dash + gawk. 2026-12-09, with the app (a 1.2.2 package with the app
added): Windows 11, 123 checks; Linux (WSL Ubuntu 24.04, the built `vpmu`), 92 checks each with the same three.
2026-12-10, with the app's update (a test build) and the setup's VPX search: Windows 11, 141 checks; Linux (WSL
Ubuntu 24.04), 102 checks each with the same three. 2026-12-11, 64-bit judged by the program's header (a 1.2.4
package with the new app): Windows 11, 157 checks (the setup's update and its search of this PC included). 2026-12-11,
VPX's standalone player taken (a 1.2.5 package with the new app): Windows 11, 168 checks. 2026-12-11, VPMU's folder
picked and the viewer beside the app (a 1.2.6 package laid out as 1.2.7's, with the new app and viewer): Windows 11,
209 checks; the app tests, Windows 75, Linux (WSL) 64. 2026-12-16, VPX looked for by the app with places that do not
answer left out, and RedirectionGuard off (a 1.2.11 package with the new app): Windows 11, 214 checks; the app tests,
Windows 102, Linux (WSL) 77. 2026-12-18, the stubs in VPX's scripts folder and VPX 10.9 or newer (a 1.2.14 package
with the stubs, the RunScript plugin and library, and the new app; VPX 10.9.0 Rev 7328): Windows 11, 214 checks;
Linux (WSL), 102 checks each with the same three; the app tests, Windows 102 (VPX 10.9.0 Rev 7328 and 7267, and
10.8.1 refused), Linux (WSL) 77. 2026-12-31, the plugin's place (a 1.4.7 package with the new app; from a settings folder
on another drive): Windows 11, 434 checks; the app tests, Windows 191; the setup's pages walked through on a desktop of
their own and looked at, the restart as administrator without Windows' question (`/RUNAS=open`). 2027-01-01, a portable VPX, the
plugin in any folder and more than one VPX (a 1.4.7 package with the new app and plugin): Windows 11, 630 checks; the app tests,
Windows 218, Linux (WSL) 169; the setup's pages walked through and looked at; the plugin loaded as VPX loads it by a small program
of our own, from VPX's folder and by a `plugin.cfg` that names it in another one.
Not yet run: a real VPX loading the installed plugin, and macOS's own `sh` and `awk` (the Mac app is built only by
CI).
