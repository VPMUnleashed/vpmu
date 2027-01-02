# VPMU

## Experimental macOS Galactic Tank Force fork

This branch adds experimental Galactic Tank Force support for Apple Silicon Macs, based on the VPMU 1.4.8 development version. Galactic Tank Force was tested in VPX on one Mac with the earlier 1.4.7-based build; the 1.4.8 merge still needs an interactive play test. This is not an official release; other American Pinball P-ROC games, including Hot Wheels, are not supported by this experiment.

### Requirements

- Apple Silicon Mac, with macOS 14 as the build's minimum deployment target. macOS 14 has not been tested separately.
- Xcode command-line tools, Git, CMake, Homebrew, and internet access.
- FFmpeg 9 with the `libvpx-vp9` decoder and development headers. It is required for both building and running the game.

Install FFmpeg with Homebrew:

```sh
brew install ffmpeg
```

The build checks for FFmpeg 9 and `libvpx-vp9`. Homebrew installs its current version, which may change; a future version other than 9 will not satisfy this build. By default the script looks in `/opt/homebrew/opt/ffmpeg`. For another location, set `VPMU_PROC_FFMPEG_PREFIX` to its absolute prefix when building and `VPMU_PROC_FFMPEG_LIBDIR` to its `lib` directory when launching VPX.

### Build

Run these commands from the root of this repository:

```sh
mkdir -p build
scripts/proc/build-local-macos.sh build/tank-auto
```

`build/tank-auto` must not exist already. The script downloads pinned dependencies, including a standalone Python 3.14 with headers, builds the plugin and app, and runs synthetic tests. It does not install or modify VPX. This script is only for local builds and can be removed if GitHub Actions provides an equivalent build and test workflow. The existing macOS job does not yet build this experimental port.

The results are:

```text
build/tank-auto/artifacts/
├── VPMU.app
└── plugins/vpmu/
    ├── plugin.cfg
    ├── plugin-vpmu.dylib
    ├── libvpmu.dylib
    ├── pinproc.cpython-314-darwin.so
    └── proc_host.py
```

This is not a complete installer package. It does not include ANGLE or every file needed by other VPMU systems.

### Manual VPX installation

1. Quit VPX and back up your existing VPMU plugin and VPX settings. First test in a separate VPX configuration if possible.
2. Locate the VPMU plugin directory actually used by VPX. A typical user-directory location is `~/Library/Application Support/VPinballX/10.9/plugins/vpmu`, but VPX may load a different copy first.
3. Copy all five files from `build/tank-auto/artifacts/plugins/vpmu/` into that directory. Keep other existing files, including ANGLE libraries and Python directories. Replacing the existing VPMU plugin may affect other systems, which have not been fully tested with this build.
4. Ensure `[Plugin.VPMU]` has `Enable = 1` in the `VPinballX.ini` actually used by VPX. Install the upstream `spike2.vbs` and `cgc.vbs` stubs from `src/vpx-plugin/stubs/` if your setup requires them.
5. Use the built `VPMU.app` to create a Galactic Tank Force set or install the runtime for an existing set. If Python 3.14 is missing beside the selected plugin, the app asks before downloading and installing it. Existing Python directories are not overwritten. FFmpeg must still be installed separately.

### TODO

- Consider a Windows-style setup for video playback that does not require users to install FFmpeg through Homebrew.

The app and plugin are experimental; the build does not replace an existing `VPMU.app` automatically. Provide your own game software and ROMs. Do not distribute them. The sections below describe upstream VPMU and its official releases, not this experimental port.

---

**VPMU runs Stern SPIKE 2, Chicago Gaming's, Pedretti Gaming's, Spooky Pinball's, American Pinball's, Dutch Pinball's,
Barrels of Fun's, Pinball Brothers', Heighway Pinball's, Haggis Pinball's and HEXA Pinball's machines in Visual Pinball X, as a plugin of its own beside VPX's PinMAME.** It is built on [PinMAME](https://github.com/vpinball/pinmame)'s core (the
emulator framework and libpinmame) with only these machines: no other PinMAME game, CPU or sound chip. VPX's own
PinMAME keeps running every other machine.

VPMU is part of VPMUnleashed, an unofficial derivative of PinMAME. It is not affiliated with the PinMAME team, and not
made, approved or supported by them, nor by any pinball manufacturer.

- [Experimental macOS Galactic Tank Force fork](#experimental-macos-galactic-tank-force-fork)
- [Download](#download)
- [Supported machines](#supported-machines)
- [Making a ROM set](#making-a-rom-set)
- [Installing in Visual Pinball X](#installing-in-visual-pinball-x)
- [Making a table](#making-a-table)
- [Building](#building)

## Download

Each [release](https://github.com/VPMUnleashed/vpmu/releases) has a Windows x64 setup (`-setup.exe`, see
"Installing in Visual Pinball X") and `.zip`, a Linux x64 `.tar.gz`, a
Linux ARM64 `.tar.gz` (`linux-aarch64`: a Raspberry Pi 5, or another board VPX standalone has an ARM64 build for)
and macOS `.tar.gz`s (`macos-arm64` for Apple silicon, `macos-x64` for Intel), built by this repository's workflow
(`.github/workflows/vpmu.yml`) from the release's own source, and
`SHA256SUMS.txt`. A package holds:

| | |
|---|---|
| `plugins/vpmu` | the VPX plugin folder (below) |
| `scripts` | small stubs, `spike2.vbs` and `cgc.vbs`, for a table that loads its system script itself (the plugin holds the scripts) |
| `source/vpx-plugin` | the plugin's source (GPLv3+) |
| `VPMU.exe` (Windows), `vpmu` (Linux), `VPMU.app` (macOS) | the VPMU app (below) |
| `vpmu_view.exe` (Windows) | the viewer: a game without VPX (see "Watching a game without VPX") |
| `install.sh` (Linux, macOS), `Install VPMU.command`, `Uninstall VPMU.command` (macOS) | the installer (below) |
| `README.md`, `LICENSE`, `THIRD_PARTY_NOTICES.md` | this file and the licences |

The plugin folder:

| | Windows | Linux (x64 or ARM64) | macOS (arm64 or x64) |
|---|---|---|---|
| the emulator (PinMAME's core and the machines below) | `vpmu64.dll` | `libvpmu.so` | `libvpmu.dylib` |
| the VPX plugin that loads it (id `VPMU`) | `plugin-vpmu64.dll` | `plugin-vpmu.so` | `plugin-vpmu.dylib` |
| the plugin's description for VPX | `plugin.cfg` | `plugin.cfg` | `plugin.cfg` |
| what starts Spooky Pinball's, American Pinball's and Dutch Pinball's games | `spooky_host.exe`, `proc_host.py`, `ftd2xx.dll` (VPMU's own stand-in for the board's USB library), `pinproc.pyd` and `pinproc.cp314-win_amd64.pyd` (for Galactic Tank Force's Python 3.14) and their licences | x64: `libspooky_host.so`, `proc_host.py`, `pinproc.so` and `pinproc.cpython-314-x86_64-linux-gnu.so` (for Python 3.14) and their licences, `libvpmu_video.so` (the P-ROC games' video decoder); ARM64: not yet | not yet |
| what starts Barrels of Fun's, Pinball Brothers', Heighway Pinball's, Haggis Pinball's and HEXA Pinball's games | `vpmu_fast_gd.dll` (the Godot extension Barrels of Fun's games and Looney Tunes load), `elf_host.exe` (runs the Linux programs of Alien, Queen and Predator, and the display program of Barry O's BBQ Challenge), the `mpf` folder (starts Fathom Revisited, The 3 Musketeers and Space Hunt on MPF) | x64: `vpmu_fast_gd.so` (the Godot extension of Barrels of Fun's games and Looney Tunes), `libproc_native.so` (the pictures and the sound of Alien, Queen and Predator); the others not yet | not yet |
| ANGLE, which draws the SPIKE 2 games' screens, and its licences | `libEGL.dll`, `libGLESv2.dll`, `ANGLE-NOTICES.txt` (OpenGL ES on Direct3D 11) | none: the system's EGL and OpenGL ES | `libEGL.dylib`, `libGLESv2.dylib`, `ANGLE-NOTICES.txt` (OpenGL ES on Metal) |

It needs Visual Pinball X 10.9 or newer. Tested on Windows and on Linux x64 (VPX standalone).

- Windows: 64-bit Windows 10 or newer (version 1607 or newer for Alien, Queen and Predator). There is no Visual C++ runtime to
  install: the package has it built in.
- Linux: glibc 2.38 or newer and the libstdc++ of GCC 14 or newer (Debian 13, Ubuntu 24.04 and later; on a Raspberry Pi,
  Raspberry Pi OS based on Debian 13).
- macOS: macOS 14 or newer, as VPX does. Tested on Apple silicon (an M1 Pro), not yet on an Intel Mac.

## Supported machines

**No ROMs are included, and none will be.** You make a set yourself from the game's software for your machine (see
"Making a ROM set"). A set is one code version of one model, exactly as the maker released it: another version
needs its own entry. (SPIKE 2 games changed by other people: see "Custom versions" under "Making a ROM set".)

### Stern SPIKE 2

The game runs as Stern's own ARMv7 Linux program. VPMU emulates Linux at the system-call level and the boards
around it: the playfield's node boards, the LCD, the video clips (H.264), sound, EEPROM and NVRAM. How it works,
title by title: [src/spike2/README.md](src/spike2/README.md).

| Machine | Set |
|---|---|
| Aerosmith (Limited Edition 1.15.0) | `aero_115h` |
| Aerosmith (Limited Edition 1.16.0) | `aero_116h` |
| Aerosmith (Pro 1.15.0) | `aero_115` |
| Aerosmith (Pro 1.16.0) | `aero_116` |
| Avengers: Infinity Quest (Limited Edition 1.10.0) | `aiq_110h` |
| Avengers: Infinity Quest (Limited Edition 1.12.0) | `aiq_112h` |
| Avengers: Infinity Quest (Pro 1.12.0) | `aiq_112` |
| Batman 66 (Limited Edition 1.13.0) | `bm66_113h` |
| Batman 66 (Limited Edition 1.14.0) | `bm66_114h` |
| Batman 66 (Super Limited Edition 1.14.0) | `bm66_114s` |
| Beastie Boys (Iron Maiden: Legacy of the Beast Limited Edition 1.16.0 unofficial MOD) | `beastie_116h` |
| Beastie Boys (Iron Maiden: Legacy of the Beast Pro 1.16.0 unofficial MOD) | `beastie_116` |
| Black Knight: Sword of Rage (Limited Edition 1.19.0) | `bksor_119h` |
| Black Knight: Sword of Rage (Pro 1.19.0) | `bksor_119` |
| Deadpool (Limited Edition 1.16.0) | `dpool_116h` |
| Deadpool (Pro 1.16.0) | `dpool_116` |
| Dungeons & Dragons (Limited Edition 1.01.0) | `dnd_101h` |
| Dungeons & Dragons (Limited Edition 1.10.0) | `dnd_110h` |
| Dungeons & Dragons (Limited Edition 1.11.0) | `dnd_111h` |
| Dungeons & Dragons (Pro 1.11.0) | `dnd_111` |
| Elvira's House of Horrors (Limited Edition 1.13.0) | `ehoh_113h` |
| Foo Fighters (Limited Edition 1.04.0) | `ff_104h` |
| Foo Fighters (Limited Edition 1.05.0) | `ff_105h` |
| Foo Fighters (Limited Edition 1.06.0) | `ff_106h` |
| Foo Fighters (Pro 1.04.0) | `ff_104` |
| Foo Fighters (Pro 1.05.0) | `ff_105` |
| Foo Fighters (Pro 1.06.0) | `ff_106` |
| Godzilla (Limited Edition 1.14.0) | `godzilla_114h` |
| Godzilla (Limited Edition 1.15.0) | `godzilla_115h` |
| Godzilla (Limited Edition 1.16.0) | `godzilla_116h` |
| Godzilla (Limited Edition 1.17.0) | `godzilla_117h` |
| Godzilla (Pro 1.16.0) | `godzilla_116` |
| Godzilla (Pro 1.17.0) | `godzilla_117` |
| Guardians of the Galaxy (Limited Edition 1.15.0) | `gotg_115h` |
| Guardians of the Galaxy (Pro 1.15.0) | `gotg_115` |
| Iron Maiden: Legacy of the Beast (Limited Edition 1.17.0) | `iron_117h` |
| Iron Maiden: Legacy of the Beast (Limited Edition 1.18.0) | `iron_118h` |
| Iron Maiden: Legacy of the Beast (Pro 1.18.0) | `iron_118` |
| JAWS (Limited Edition 1.02.0) | `jaws_102h` |
| JAWS (Pro 1.02.0) | `jaws_102` |
| James Bond 007 (Limited Edition 1.06.0) | `jb007_106h` |
| James Bond 007 (Pro 1.06.0) | `jb007_106` |
| James Bond 007 60th Anniversary (Limited Edition 1.11.0) | `jb60_111h` |
| John Wick (Limited Edition 1.02.0) | `jw_102h` |
| John Wick (Pro 1.02.0) | `jw_102` |
| Jurassic Park (Home Edition 1.05.0) | `jpark_105e` |
| Jurassic Park (Limited Edition 1.15.0, unofficial custom assets MOD) | `jpark_115hc` |
| Jurassic Park (Limited Edition 1.16.0) | `jpark_116h` |
| Jurassic Park (Limited Edition 1.16.0, unofficial director's cut MOD) | `jpark_116hc` |
| Jurassic Park (Pro 1.16.0) | `jpark_116` |
| King Kong: Myth of Terror Island (Limited Edition 0.97.0) | `kkong_097h` |
| King Kong: Myth of Terror Island (Limited Edition 1.00.0) | `kkong_100h` |
| King Kong: Myth of Terror Island (Limited Edition 1.01.0) | `kkong_101h` |
| King Kong: Myth of Terror Island (Limited Edition 1.03.0) | `kkong_103h` |
| King Kong: Myth of Terror Island (Pro 1.01.0) | `kkong_101` |
| King Kong: Myth of Terror Island (Pro 1.03.0) | `kkong_103` |
| Led Zeppelin (Limited Edition 1.22.0) | `lz_122h` |
| Led Zeppelin (Pro 1.22.0) | `lz_122` |
| Metallica Remastered (Limited Edition 1.04.0) | `mtlr_104h` |
| Metallica Remastered (Limited Edition 1.05.0) | `mtlr_105h` |
| Rush (Limited Edition 1.19.0) | `rush_119h` |
| Rush (Pro 1.19.0) | `rush_119` |
| Star Wars (Home Edition 1.10.0) | `swars_110e` |
| Star Wars (Limited Edition 1.31.0) | `swars_131h` |
| Star Wars (Pro 1.31.0) | `swars_131` |
| Stranger Things (Limited Edition 1.12.0) | `stle_112h` |
| Stranger Things (Limited Edition 1.13.0) | `stle_113h` |
| Stranger Things (Pro 1.13.0) | `stp_113` |
| Teenage Mutant Ninja Turtles (Limited Edition 1.59.0) | `tmnt_159h` |
| Teenage Mutant Ninja Turtles (Pro 1.59.0) | `tmnt_159` |
| The Beatles (1.28.0) | `beatles_128h` |
| The Beatles (1.29.0) | `beatles_129h` |
| The Mandalorian (Limited Edition 1.45.0) | `mando_145h` |
| The Mandalorian (Pro 1.45.0) | `mando_145` |
| The Munsters (Limited Edition 1.28.0) | `munsters_128h` |
| The Munsters (Pro 1.28.0) | `munsters_128` |
| The Uncanny X-Men (Limited Edition 0.98.0) | `uxm_098h` |
| The Uncanny X-Men (Limited Edition 0.98.0, unofficial Animated Series MOD) | `uxm_098hc` |
| The Uncanny X-Men (Pro 0.98.0) | `uxm_098` |
| The Uncanny X-Men (Pro 0.98.0, unofficial Animated Series MOD) | `uxm_098c` |
| Venom (Limited Edition 1.07.0) | `venom_107h` |
| Venom (Pro 1.07.0) | `venom_107` |

### Chicago Gaming

Chicago Gaming's machines run an ARMv7 Linux program on a BeagleBone Black, and VPMU runs it the same way: the
program as it is, the boards around it emulated. Pulp Fiction runs Play Mechanix's program; the Cactus Canyon remake
runs Chicago Gaming's own engine; the Medieval Madness, Attack From Mars and Monster Bash remakes run Chicago
Gaming's WPC-95 emulator with the original Williams ROM. How it works: [src/cgc/README.md](src/cgc/README.md).

| Machine | Set |
|---|---|
| Attack From Mars (Chicago Gaming remake, 1.0) | `afmr_100` |
| Cactus Canyon (Chicago Gaming remake, 1.1.7 Saloon) | `ccr_117` |
| Cactus Canyon (Chicago Gaming remake, 1.15 Saloon) | `ccr_115` |
| Medieval Madness (Chicago Gaming remake, 3.0.0) | `mmr_300` |
| Monster Bash (Chicago Gaming remake, 1.0.3 B6) | `mbr_103` |
| Pulp Fiction (1.02) | `pulpf_102` |
| Pulp Fiction (1.04) | `pulpf_104` |

### Pedretti Gaming

Pedretti Gaming's kits and its remake run a Linux program on a Raspberry Pi 4. VPMU runs each as it is, with the boards
around it emulated. How it works: [src/cgc/README.md](src/cgc/README.md).

- **FunHouse 2.0 / Rudy's Nightmare**, a kit for Williams' FunHouse: its FAST board, two LCD panels and PinSound sound
  board and, for the kit's classic mode, the original FunHouse L-9 on the kit's WPC board.
- **Whirlwind: Total Chaos**, the same kit for Williams' Whirlwind: its FAST board, LCD panel and PinSound sound board
  and, for its Original game, the 1990 Whirlwind L-3 on the kit's System 11B board.
- **Tales of the Arabian Nights**, the remake of the Williams game: a 64-bit program, with its FAST controller, its LED
  boards and its LCD panel.

| Machine | Set |
|---|---|
| FunHouse 2.0: Rudy's Nightmare (1.1) | `fh2_11` |
| Tales of the Arabian Nights (Pedretti remake, 0.9.92) | `totanr_0992` |
| Whirlwind: Total Chaos (0.70) | `whirltc_070` |

### Spooky Pinball

Spooky Pinball's games run on a PC in the cabinet, their screen a Unity program (Rick and Morty's a Python one). VPMU starts the game as Spooky ships it,
in the background, under a small host program of its own, and emulates the board behind it: the Warden (Evil Dead, Scooby-Doo),
the PinHeck board (Halloween, Ultraman: Kaiju Rumble!) or Multimorphic's P3-ROC (Alice Cooper's Nightmare Castle, Rick and Morty).
On Windows; on Linux x64 Alice Cooper's Nightmare Castle and Rick and Morty, and Spooky's Unity games with Spooky's own
Linux player (Evil Dead, Beetlejuice, Scooby-Doo, Halloween and Texas Chainsaw Massacre have run there; Ultraman is not yet tested) and Looney Tunes (it has run there without a sound card or a graphics card, and not in VPX yet). On Linux the game runs inside bubblewrap (`bwrap`, which must be installed): it sees the system
read-only, its set and the VPMU files it needs read-only, its state folder, and a home of its own. `SPOOKY_SANDBOX=0` runs
it without. Each game's switches, coils, servos and lamps: the notes at the top of [src/wpc/spooky.c](src/wpc/spooky.c)
and [src/wpc/proc.c](src/wpc/proc.c).

Beetlejuice listens to its player: say his name three times. On Windows it uses the default microphone and Windows' own
English speech recogniser, which works offline. The microphone is open while the game waits for your voice and closes when
a ball is in play; Windows shows the program as `spooky_host.exe`. Only the game's own phrases are used, and no recording
is kept. Without a microphone, or with the plugin's setting Microphone switched off, press the action button instead. On
Linux the action button is the only way.

| Machine | Set |
|---|---|
| Alice Cooper's Nightmare Castle (1.1.0.5) | `acnc_1105` |
| Beetlejuice (2026.11.19) | `beetlejuice_261119` |
| Evil Dead (2026.10.30) | `evildead_261030` |
| Halloween (v1.19) | `halloween_119` |
| Looney Tunes (2026.10.16) | `looney_261016` |
| Looney Tunes (2026.11.24) | `looney_261124` |
| Rick and Morty (2023.03.22) | `rickmorty_230322` |
| Scooby-Doo, Where Are You! (2026.09.30) | `scooby_260930` |
| Texas Chainsaw Massacre (v1.21) | `tcm_121` |
| Ultraman: Kaiju Rumble! (v1.19) | `ultraman_119` |

### American Pinball

American Pinball's games are Python programs on a PC, with Multimorphic's P3-ROC board, which VPMU emulates. It runs the
game as its maker ships it, on Python 2.7, and shows both of Houdini's screens. On Windows and Linux; on Linux the
set carries its own Python 2.7 (VPMU's build of it) and the game runs inside bubblewrap, as Spooky's do. Each game's
switches, coils, servos and lamps: [src/wpc/proc.c](src/wpc/proc.c). Galactic Tank Force is made for Python 3.14: VPMU runs it on
python.org's embeddable Python 3.14 (fetched once, as below), on Linux on VPMU's own build of it, which goes in the set. Its WebM videos
play with their transparency, at their own frame rate; on Linux that needs an FFmpeg built with libvpx. Legends of Valhalla
has run on Windows only so far. Barry O's BBQ Challenge on Windows is drawn and played by the display
program that comes with the game, which `elf_host.exe` runs out of the set; VPMU's own display takes over when that program
does not run, and draws the game on Linux. `VPMU_PROC_DISPLAY_PROGRAM=0` in the environment always uses VPMU's.

| Machine | Set |
|---|---|
| Barry O's BBQ Challenge (24.07.04) | `bbq_240704` |
| Galactic Tank Force (26.07.27B) | `tank_260727b` |
| Hot Wheels (21.10.24) | `hotwheels_211024` |
| Houdini (21.10.25) | `houdini_211025` |
| Legends of Valhalla (25.08.27) | `lov_250827` |
| Oktoberfest (22.09.19) | `okto_220919` |

### Dutch Pinball

Dutch Pinball's The Big Lebowski is a Python program too, with Multimorphic's P3-ROC board, which VPMU emulates. It runs the
game's own modules, as its maker ships them, on Python 2.7. On Windows and Linux (on Linux in bubblewrap, as above). Its switches,
coils, steppers and lamps: [src/wpc/proc.c](src/wpc/proc.c). Bride of Pinbot 2.0 runs the same way. Its menu also offers the 1991
game: on Windows the maker's own PinMAME plays it; on Linux VPX's PinMAME plugin does, which must be on (`[Plugin.PinMAME]`,
`Enable = 1`) and new enough to be asked for a game. Holding Start, or pressing it with both flipper buttons, brings the menu back. On Linux, pausing VPX does not pause the 1991 game.
The Big Lebowski's set is large (about 7 GB): on a slow disk the first start takes a while, and the
rug toy may home late then, so the first START is missed; the game homes it again by itself within a minute or two.

| Machine | Set |
|---|---|
| Bride of Pinbot 2.0 (1.21) | `bop2_121` |
| The Big Lebowski (1.15) | `tbl_115` |

### Barrels of Fun

Barrels of Fun's Labyrinth, Dune and Winchester Mystery House are Godot games on a PC, with FAST Pinball's Neuron controller
and its boards, which VPMU emulates (their I/O boards' switches and drivers, the LED boards, the servos; for Dune and
Winchester also the maker's own board, with the worm's and the hall's motors). VPMU runs the game's own Godot project on
Godot's official release build of the same version, with an extension of VPMU's own (`vpmu_fast_gd`) in place of
the serial link. The game draws one picture: VPMU cuts it into the backbox screen and the playfield screen.
All three run on Windows and on Linux x64 (there in bubblewrap, as Spooky's do, and without a window: see "Good to know"
under "Installing in Visual Pinball X"). Their switches, coils, LEDs and servos: the notes at the top of
[src/wpc/fast.c](src/wpc/fast.c).

| Machine | Set |
|---|---|
| Dune (2026.11.17) | `dune_261117` |
| Labyrinth (2026.01.30) | `labyrinth_260130` |
| Winchester Mystery House (2026.11.12) | `winchester_261112` |

### Pinball Brothers

Pinball Brothers' Alien, Queen and Predator, and Heighway Pinball's Alien, the game theirs came from, each run two Linux
programs of their makers', the game and its video player. VPMU runs both as they ship: on Windows under a small loader of
its own (`elf_host.exe`), with no WSL, no virtual machine and no CPU emulation; on Linux x64 as they are, in bubblewrap, as
Spooky's games. It emulates the game's boards behind them, shows its screens (Alien two, Queen and Predator one) and plays its sound.
On Linux we have run the Aliens and Predator without a sound card, and not in VPX yet; Queen we have run on Windows only. We know of no VPX
table for Queen yet. Switches, coils, lamps, motors
and magnets: the notes in [src/wpc/pb.c](src/wpc/pb.c) (both Aliens and Queen) and [src/wpc/fast.c](src/wpc/fast.c) (Predator).

| Machine | Set |
|---|---|
| Alien (4.0) | `alien_40` |
| Alien (4.11) | `alien_411` |
| Alien (4.14) | `alien_414` |
| Queen (2.0) | `queen_20` |
| Queen (2.04) | `queen_204` |
| Queen (2.10) | `queen_210` |

| Machine | Set |
|---|---|
| Predator (1.0.2) | `predator_102` |

Heighway Pinball's:

| Machine | Set |
|---|---|
| Alien (Heighway 1.4) | `alienh_14` |
| Alien (Heighway 1.8) | `alienh_18` |

### Haggis Pinball

Haggis Pinball's Fathom Revisited runs on the Mission Pinball Framework (MPF), with FAST Pinball's Neuron controller and its
boards, which VPMU emulates. VPMU runs the game's own MPF configuration, as its maker ships it, from the set, on MPF 0.57.1
and its Python (fetched once, as below), and shows its segment displays and its two apron screens. Windows only for now. Its switches, coils, lamps
and displays: the notes at the top of [src/wpc/fast.c](src/wpc/fast.c).

| Machine | Set |
|---|---|
| Fathom Revisited (2024.05.29) | `fathomr_240529` |

### HEXA Pinball

HEXA Pinball's The 3 Musketeers and Space Hunt run on MPF too, with one I/O board that speaks LISY, which VPMU emulates: its
switches, its coils, the rules the game gives it for the flippers, slingshots and bumpers, and its LEDs. VPMU runs the game as
its maker's update has it, from the set, on MPF 0.55.1 and its Python (fetched once, as below), and shows its 1280x720 screen.
A game's first start can take a minute or two, with a black picture until then; later ones are quicker.
Windows only for now. We know of no VPX table for either game yet. The numbers of the switches, coils and lamps, for whoever
makes one: the notes at each game in [src/wpc/fast.c](src/wpc/fast.c).

The machine can go online (its maker's app and scores, updates from its service menu). Here it can not: VPMU gives it no
connection but to your own PC, starts none of the cabinet's Linux programs and shows it no USB stick, so those menu entries do
nothing.

| Machine | Set |
|---|---|
| Space Hunt (0.998) | `spacehunt_0998` |
| The 3 Musketeers (1.002) | `t3m_1002` |

## Making a ROM set

You need the game's software for your machine, which you obtain yourself. Open the VPMU app, click **Add a game**
and choose the software (a file, or a folder), or drop it on the app's window; on Windows, Linux and macOS alike. The
app recognises the machine and code version, writes `<set>.zip` into the `roms` folder VPMU uses and checks every ROM
against the set's CRCs; given a folder, it makes a set from each game's software in it and its subfolders. Without
the window: `VPMU --build <file or folder> [--out <folder>]` ([src/vpmu-app/README.md](src/vpmu-app/README.md)).
It also makes Stern SPIKE 1 sets, which PinMAME plays (Visual PinMAME, or VPX's own PinMAME plugin), not VPMU.
WWE WrestleMania LE's LCD videos need a key too (32 hex digits), which you obtain yourself: Add a game asks for it once the
set is made, and puts it in `wwe_135h.txt` beside the set.

**Custom versions.** Some SPIKE 2 games have versions made by other people, with other videos, sounds or rules. VPMU plays one
of a game it has, without waiting for a VPMU release: choose its card image in **Add a game** and give it a short name. Its set is
`<game>_<name>.zip`, beside the original, with its own settings and scores. In the list of games, **Open** beside it chooses which
version each table plays (the table itself is not changed), takes a newer file of it, and removes it. It must be for the same
machine: VPMU compares its switches, coils, motors and lamps with the original's and refuses one that has others. This works for
Stern SPIKE 2 games only, so far.

Spooky Pinball's, American Pinball's, Dutch Pinball's, Barrels of Fun's, Haggis Pinball's and HEXA Pinball's games, and Predator, need parts VPMU does not ship. Add a game says what it would fetch, from
where and how much, and asks first: Unity's player from Unity's own server, Godot's release build from Godot's own releases, and Python's parts from their makers, each
checked by its SHA-256. They go once in VPMU's plugin folder (`unity`, `python`, `python3.14`, `godot` and `mpf`), and in no set (on Linux a game's Python
goes in its set: a set of a Python game made on Windows does not run there, so make it on Linux);
Predator's, Linux libraries of Debian's, go in its set. Twelve of the updates are encrypted: Add a game asks for the key, which you obtain yourself.
It is 32 characters, or the same key as 64 hex digits (for Halloween, Ultraman and Barrels of Fun's games, a passphrase): paste it in the window that opens when Add a game reaches the update.
Dune and Winchester Mystery House are locked a second time: after the passphrase, Add a game asks for that key too (64 hex digits), which you also obtain yourself.
VPMU has none, uses the one you type for that build only and keeps it nowhere.

| Game | The update you give | Key | Fetched once, after you agree |
|---|---|---|---|
| Evil Dead | `2026.10.30.ed` | no | Unity 2022.3.6f1's player (18 MB, from Unity) |
| Scooby-Doo | `v2026.09.30.14.scooby` | no | Unity 2022.3.36f1's player (about 18 MB, from Unity) |
| Halloween | the v1.19 update (`.pkg`) | yes | Unity 2022.3.36f1's player (Scooby-Doo's: nothing if that set is made already) |
| Ultraman: Kaiju Rumble! | the v1.19 update (`.pkg`) | yes | Unity 2022.3.36f1's player (the same) |
| Alice Cooper's Nightmare Castle | `ac-gamecode.pkg` | yes | Unity 2019.3.0b10's player (11 MB), Python 2.7 and its packages (31 MB, from python.org, PyPI and libsdl-org) |
| Rick and Morty | `rm-gamecode-20230322.pkg` | yes | Python 2.7 and its packages (31 MB, the same as Alice Cooper's: nothing if that set is made already) |
| Houdini | `houdini-gamecode_21.10.25.pkg` | yes | Python 2.7 and its packages (32 MB) |
| Hot Wheels | `hotwheels-gamecode_21.10.24.pkg` | yes | Python 2.7 and its packages (32 MB, unless Houdini's set is made already) |
| Oktoberfest | `okto-gamecode_22.09.19.pkg` | yes | Python 2.7 and its packages (as Houdini's) |
| Legends of Valhalla | `lov-gamecode_25.08.27.pkg` | yes | Python 2.7 and its packages (as Houdini's) |
| Beetlejuice | `v2026.11.19.11.beetlejuice` | no | Unity 2022.3.36f1's player (Scooby-Doo's: nothing if that set is made already) |
| Texas Chainsaw Massacre | `tcm-1_21.pkg` | no | Unity 2019.3.0b10's player (Alice Cooper's: nothing if that set is made already) |
| Looney Tunes | the 2026.10.16 and 2026.11.24 updates | no | Godot 4.1.2's release build for Windows (26 MB of Godot's templates, from Godot's GitHub release) or for Linux (27 MB) |
| Galactic Tank Force | `tank-gamecode_26.07.27B.pkg` | yes | Python 3.14 (python.org's embeddable build) with PyYAML and oscpy (about 13 MB, from python.org and PyPI); on Linux VPMU's own build (about 7 MB, from this repository's releases) |
| The Big Lebowski | `TBL-v1.15.zip` and a zip of the machine's game folder (an update holds only the files that changed) | no | Python 2.7 and its packages, numpy too (43 MB; 12 MB if a set above is made already) |
| Bride of Pinbot 2.0 | `BOP2-v1.21.zip` | no | Python 2.7 and its packages, as The Big Lebowski's |
| Labyrinth | `lab.fun` (the 2026.01.30 update) | a passphrase | Godot 4.4.1's release build for Windows (33 MB of Godot's templates, from Godot's GitHub release) or for Linux (25 MB) |
| Dune | `dune.fun` (the 2026.11.17 update; unzip `BOF_DUNE_20261117.zip` first) | a passphrase, then a key | Godot 4.5.2's release build for Windows (34 MB of Godot's templates, from Godot's GitHub release) or for Linux (27 MB) |
| Winchester Mystery House | `winchester.fun` (the 2026.11.12 update; unzip `BOF_WMH_20261112.zip` first) | a passphrase, then a key | Godot 4.5.2's release build (Dune's: nothing if that set is made already) |
| Alien | the maker's 4.0 disc image (`.iso`); for 4.11 its update `pbap411.upd` too; for 4.14 both `pbap411.upd` and `pbap414.upd` | no | nothing |
| Alien (Heighway Pinball) | the image of the machine's disk (`hpa14.img.gz`); for 1.8 its update `hpa18.upd` too | no | nothing |
| Queen | the maker's 2.0 disc image (`clonezilla-live-queen20d.iso`); for 2.04 its update `pbq0204A.upd` too; for 2.10 both `pbq0204A.upd` and `pbq0210G.upd` | no | nothing |
| Predator | the whole 1.0 update and the 1.0.2 one together (`pbpp_predator_game_1_0.upd`, `pbpp_predator_game_1_0_2.upd`) | no | 77 packages of Debian 13 (27 MB, from snapshot.debian.org); on Linux one more |
| Fathom Revisited | the machine's update (`.iso`) | no | Python 3.10.11, MPF 0.57.1 and MPF-MC with the packages they import (258 MB, about 730 MB on the disk; from python.org and PyPI) |
| The 3 Musketeers | the 1.002 update for the machine, as it comes (`.zip`) | no | Python 3.8.10, MPF 0.55.1 and MPF-MC with the packages they import (216 MB, about 670 MB on the disk; from python.org and PyPI) |
| Space Hunt | the 0.998 update for the machine, as it comes (`.zip`) | no | the same (The 3 Musketeers': nothing if that set is made already) |

Fathom Revisited's parts are 36 files, each whole and unchanged, in the `mpf` folder. Some are under the GNU GPL (the FFmpeg in
ffpyplayer, three GStreamer plugins, and pkg-config): the question says so before anything is fetched, and
`mpf\0.57.1\licences.txt` lists every part with its licence.
The 3 Musketeers' and Space Hunt's are 35 files, in the same way and with GPL parts of the same kinds; their list is
`mpf\0.55.1\licences.txt`.

Predator's libraries (SDL, GStreamer and what they need) are free software under their makers' licences, some the GNU LGPL
or GPL; their source is in Debian's archive too. Packages that lie beside the update are used instead of fetching. For a newer
version of Alien or Queen, a set you already have of an older one will do in place of the image: give it with the updates since. On Linux the games need one
library more in their set than on Windows: make the set there, or, for the Aliens and Queen, with VPMU 1.4.7 or newer.

Add a game makes no set of a code version VPMU does not know; a SPIKE 2 game's can go in as a custom version (above). Never
share a set: it is the makers' software.

## Installing in Visual Pinball X

Start Visual Pinball X once and quit it first: VPX makes its settings folder on its first start. Then:

- Windows: run `VPMU-<version>-windows-x64-setup.exe`. It finds VPX (with more than one on the PC, it asks which), shows where
  each file goes and turns VPMU on.
  The plugin goes in VPX's settings folder (`%APPDATA%\VPinballX\10.9\plugins\vpmu`), or, if you choose that, in VPX's own
  folder (`plugins\vpmu`) or in any folder you pick, on any drive. What Add a game fetches for a game to run on goes in the
  plugin's folder too, which can grow past 1 GB: choose another folder if the drive with your settings folder is short of
  room. VPX looks for plugins in the first two only; for a folder of your own the setup puts a small file (`plugin.cfg`) in the
  settings folder's `plugins\vpmu` that tells VPX where the plugin is. A plugin that is there already is updated where it is;
  the setup can also move it, with everything in its folder. The two script stubs go in the settings folder's `scripts`. If
  your VPX keeps its `VPinballX.ini` beside its program and has none in the settings folder (a portable VPX), the plugin and
  the stubs go in VPX's own folder instead, and nothing goes in the settings folder. With a `VPinballX.ini` in both, VPX goes
  by the one in the settings folder, and so does the setup. The setup also asks where the VPMU
  app and its viewer go (it suggests a folder beside VPX). Updates keep these places. If the plugin is in VPX's own folder
  and you replace that with a new one, run the setup again, or Repair in the VPMU app. It is not signed,
  so Windows may say "Windows protected your PC": click "More info", then "Run anyway". To remove VPMU:
  Settings > Apps > VPMU (a VPMU you had copied in by hand comes back; the `unity`, `python`, `python3.14`, `godot` and
  `mpf` folders that Add a game made in the plugin folder stay, and you can delete them).
- Linux: unpack the package and run `sh install.sh` in its folder; `sh install.sh --uninstall` removes VPMU.
- macOS: unpack the package and double-click `Install VPMU.command` (or run `sh install.sh` in Terminal). If macOS
  says it cannot check the file, open System Settings > Privacy & Security and click "Open Anyway".

The installers also install the VPMU app ("VPMU" in the Start menu or the applications menu; `VPMU.app` in your
Applications folder on macOS). It shows the games VPMU runs and which of their ROM sets you have, makes a set from
your machine's software (Add a game) and watches one without VPX (Windows), installs what a game runs on when only its
set came along from another PC ("Install", beside a set that says what it needs), checks the install with a fix for each problem it finds (Repair
puts VPMU's files back as the installer left them), and checks for a newer release when asked. It changes nothing
until you click a fix.

The installers need no administrator rights (Windows: unless you choose VPX's own folder for the plugin and only an
administrator can change it, as in Program Files) and change only VPMU's own files and its two settings below
(`installer/README.md` has the details). To install by hand instead:

VPX loads plugins and scripts from its program folder and from your own VPX folder, which is named after the VPX version
(`10.9` for VPX 10.9). VPMU goes in your own folder: that needs no administrator rights, every VPX 10.9 on the PC loads it
from there, and a VPX update or reinstall leaves it alone. On Windows the plugin works in the program folder too, the one
that holds `VPinballX_BGFX64.exe`; for a portable VPX (its only `VPinballX.ini` is beside the program) that is the folder to use,
for the scripts as well. VPX's own PinMAME stays as VPX ships it.

| | Windows | Linux (VPX standalone, x64 or ARM64) | macOS (arm64 or x64) |
|---|---|---|---|
| your VPX folder | `%APPDATA%\VPinballX\10.9` | `~/.local/share/VPinballX/10.9` | `~/Library/Application Support/VPinballX/10.9` |
| its `plugins\vpmu` folder | the package's `plugins\vpmu` folder, all of it | `plugin.cfg`, `plugin-vpmu.so`, `libvpmu.so` (and, for the Spooky, American and Dutch Pinball games, `libspooky_host.so`, `proc_host.py`, `pinproc.so`, `libvpmu_video.so`) | the package's `plugins/vpmu` folder, all of it |
| its `scripts` folder | `spike2.vbs`, `cgc.vbs` (the stubs) | `spike2.vbs`, `cgc.vbs` (the stubs) | `spike2.vbs`, `cgc.vbs` (the stubs) |

1. Make the `plugins\vpmu` and `scripts` folders if they are not there, and copy the files in.
2. Windows: ANGLE comes in the package's `plugins\vpmu` (`libEGL.dll`, `libGLESv2.dll`), so it is copied with the
   rest; its shader compiler, `d3dcompiler_47.dll`, is part of Windows 10 and 11. Linux needs no ANGLE: the SPIKE 2
   games draw with the system's EGL and OpenGL ES (`libEGL.so.1`, `libGLESv2.so.2`: Mesa's, packages `libegl1` and
   `libgles2` on Debian, Ubuntu or Raspberry Pi OS). macOS has no OpenGL ES of its own: ANGLE comes in the package
   (`libEGL.dylib`, `libGLESv2.dylib`, on Metal). The libraries are signed ad hoc, not by an Apple developer ID, so
   macOS keeps a downloaded copy from loading: clear the download mark from the unpacked folder before copying,
   `xattr -dr com.apple.quarantine <folder>`.
3. Enable the plugin VPMU in VPX's plugin settings (`[Plugin.VPMU]` `Enable = 1` in `VPinballX.ini`).
4. VPMU has settings of its own. If VPX's PinMAME has a PinMAME folder set (`[Plugin.PinMAME]` `PinMAMEPath`), set
   the same folder as `[Plugin.VPMU]` `PinMAMEPath`.
5. Put ROM sets in PinMAME's `roms` folder: on Windows Visual PinMAME's (`VPinMAME\roms`), on Linux and macOS
   `~/.pinmame/roms`. A `pinmame/roms` folder beside the table is used first.

Good to know:

- Keep one copy of each file. VPX looks in its program folder first: a `plugins\vpmu` there is loaded and one in your own
  VPX folder is skipped, and a `spike2.vbs` or `cgc.vbs` beside the table or in VPX's own `Scripts` folder is used before
  one in your own.
- The system scripts, `spike2.vbs` and `cgc.vbs`, are in the plugin: when a table names its game, the plugin adds
  the one the game needs to the table's script (see "Making a table"). The package's `spike2.vbs` and `cgc.vbs` are
  small stubs for a table that loads the file itself (`LoadVPMALT "", "spike2.vbs", 3.61`, the older start of a
  table's script): a stub has the plugin run its own copy. Such a table runs as before for now, but support for it
  will eventually stop: VPX shows a notice each time it starts (VPX's plugin settings, VPMU, "Table Update Notice",
  turns it off). The installers put the stubs in place of the copy VPX finds first (one that was there before
  VPMU's first install is kept, and uninstalling puts it back).
- A `memmaps` folder in `plugins\vpmu` works as the one in `plugins\pinmame` does.
- The SPIKE 2 games' and Hot Wheels' video clips play through the system's own H.264 decoder; none is included. Windows has one
  (Media Foundation's; only an "N" edition lacks it: install Microsoft's Media Feature Pack). On Linux it is FFmpeg's
  libavcodec (`libavcodec.so.58` or newer): VPX standalone's own copy, so there is nothing to install; otherwise the
  system's. Debian, SteamOS and Batocera have it; Ubuntu 24.04: `sudo apt install libavcodec60`; Arch:
  `sudo pacman -S ffmpeg`; Fedora and openSUSE need the full FFmpeg (RPM Fusion's, Packman's). On macOS it is
  the FFmpeg (libavcodec) that comes with VPX, so there is nothing to install.
- On Linux, Rick and Morty's, Hot Wheels' and Galactic Tank Force's videos play through the system's FFmpeg 7, 8 or 9, loaded
  when the game starts: its libavformat, libavcodec, libavutil and libswscale (`libavformat.so.61`, `.62` or `.63`; Debian 13:
  `sudo apt install libavformat61 libswscale8`; Arch: `sudo pacman -S ffmpeg`; Ubuntu 24.04 has version 6, which
  will not do). Without it the games run, without their videos.
- Every game's sound comes from the table, in VPX: on the sound device VPX uses for the backglass, at its volume. (Up to 1.4.6 the
  Spooky, American Pinball, Dutch Pinball, Barrels of Fun and Haggis Pinball games played on Windows' default device
  themselves.) A volume you set for one of those games in Windows' volume mixer no longer does anything: use VPX's, or the
  game's own menu. A table that turns the ROM's sound off turns theirs off too. On Linux those games still play for themselves.
- On Linux, Labyrinth, Dune, Winchester, Spooky's games and Alice Cooper's Nightmare Castle's display draw without a
  window: nothing of theirs is on your desktop, whatever its window rules, and they need no X server or `DISPLAY`. There
  is nothing more to install, only the graphics card's own driver (Vulkan for Barrels of Fun's, OpenGL through EGL for the
  others, which takes another card before Intel's when there are two). Where that comes to nothing, or the driver draws
  on the CPU (llvmpipe, lavapipe), the game starts once more in a window parked out of sight; that window needs X11, or
  XWayland. Without either, a driver on the CPU draws without a window too, slowly. `VPMU_GODOT_SCREEN` in VPX's
  environment chooses, for all of them: `window` is always the parked window, `none` never one. The log says which was
  taken and why, and the graphics card is named in `engine_host.log` (Spooky's: `host.log`; Alice Cooper's:
  `display-host.log`) in the `vpmu` folder of the game's NVRAM folder.
- The games' online features are not emulated. The games VPMU emulates as a whole machine, such as Stern's SPIKE 2, have no
  network here. Where the maker's own programs run on your PC (Spooky Pinball's and Barrels of Fun's, for example), VPMU
  does not keep them off it.

## Watching a game without VPX

`vpmu_view.exe` (Windows) runs a game by itself: its displays in a window of their own, its sound, and VPX's keys for
the cabinet's buttons. The VPMU app's Watch button starts it for a game whose set is ready. By hand: in a command
prompt in VPMU's folder (where `VPMU.exe` and `vpmu_view.exe` are), give it a set's name:

```
vpmu_view venom_107h
```

It uses VPMU's library (the `vpmu64.dll` in `plugins\vpmu` below it in the unpacked package, else the plugin folder
VPMU's setup installed, else the one in your VPX folder) and finds the PinMAME folder as the plugin does in VPX
(`[Plugin.VPMU]` `PinMAMEPath` in `VPinballX.ini`, else Visual PinMAME's settings), so it runs the sets your tables
run and keeps their NVRAM in the same place: don't run it while VPX plays the same game. A `vpmu_view.ini` beside
it can name other folders instead (`library=`, `vpm=` for the PinMAME folder, `roms=` with several folders separated
by `;`, `nvram=`), and the same options work on the command line (`--library`, `--vpm`, `--roms`, `--nvram`).

For whoever makes a table: `vpmu_view <set> --devices <folder>` writes `<set>.csv`, a list of the game's switches, coils,
servos, motors and lamps with the numbers a table uses (SPIKE 2's with the manual's board addresses too). In VPX, on any
system, set the environment variable `PINMAME_DEVICES` to a folder before starting it: each game played leaves its list
(not Pedretti Gaming's).

Keys: 5 4 3 6 the coin slots, 1 START, left and right Shift the flippers, Space the action button, 7 8 9 0 the
service buttons, End opens and shuts the coin door, M mutes, F11 full screen. Esc quits, and the game saves its NVRAM.
[src/spike2/README.md](src/spike2/README.md) has the rest (every option, any switch by number).

## Making a table

What a table's script needs to run these machines on VPMU. The system scripts' headers
(`scripts/spike2/spike2.vbs`, `scripts/cgc/cgc.vbs`: the plugin has them built in) list each machine's switches,
coils, lamps and mechs, and
[src/spike2/README.md](src/spike2/README.md) and [src/cgc/README.md](src/cgc/README.md) have each title's details.

### Every table

- **`B2ScGameName`** names the backglass. A table that loads its system script itself loads it with **`LoadVPMALT`,
  not `LoadVPM`**: with `LoadVPM`, B2S.Server is the controller, and it starts VPX's own PinMAME, which cannot run
  these machines.
- **`cGameName`** is the set's name, as Add a game gives it.
- **A timer named `PinMAMETimer`**: core.vbs runs the emulation from it. Without it a SPIKE 2 game stops 10 ms in,
  with no picture.
- **A timer named `PulseTimer`**: vpmTimer runs from it. Without it every `vpmTimer.PulseSw` is lost, so targets,
  slingshots, pop bumpers and spinners never reach the game. `spike2.vbs` and `cgc.vbs` warn when it is missing.
- **Lamps and coils as levels**: `Const UseVPMModSol = 2`, or `Controller.SolMask(2) = 2` after `.Run`. Without it
  the lamps' fades are lost.
- **`ChangedLamps` can be Empty** when nothing changed: a table that reads it checks it with `IsArray` first.
- **Displays link to the plugin**: a flasher's `LINK`, or the table's display layout, names
  `ctrl://VPMU/display?id=0` (`id=1` for a second display). VPX reads a layout only from `<table>.nix` (a ScoreView
  `.scv`'s body under a top-level `- ScoreView` section, one tab deeper), never from a `.scv`.
- DOF and the backglass get their data as with VPX's own PinMAME.

### SPIKE 2

- Make VPMU's controller and name the game on one line, after loading `controller.vbs`:
  `Set Controller = CreateObject("VPMU.Controller") : Controller.GameName = cGameName`. Naming the game adds
  `spike2.vbs`, which the plugin holds, to the table's script, so the lines after it can use its names. A table
  that loads `spike2.vbs` itself (`LoadVPMALT "", "spike2.vbs", 3.61`) still runs, through the stub, for now;
  support for it will eventually stop, and VPX shows a notice that its script is out of date.
- Do not declare the cabinet switches (`swCoin1`, `swStartButton` and the rest): the titles number them differently,
  and `spike2.vbs` sets them from `cGameName`.
- Numbers are the factory manual's. Switches by Switch Reference; the CPU board's own inputs are 101-132 (the DIP
  switches, then the coin door's service buttons, which work only with the coin door open). Coils by Driver
  Reference, 1-32; a coil numbered otherwise is 51 and up. Lamps by Light Reference: an RGB LED is three lamps, and
  the GI strings and flashers are lamps too, so they come from `ChangedLamps`.
- The node boards fire the flippers, slingshots and pop bumpers themselves. A table closes the switches and moves
  its flippers from the flipper coils (the lower ones: `sLLFlipper` 48, `sLRFlipper` 46). GameOn is coil 33: a table
  that kicks its own slings and pops switches them with `SolCallback(GameOnSolenoid) = "vpmNudge.SolGameOn"`.
- Some titles have a second display, `id=1`: the screen in The Mandalorian's topper (1280x800), Venom's (800x480), Stranger
  Things LE's projector (848x480), Star Wars LE's playfield LCD (480x272) and Batman 66's Villain Vision.
- The flippers' end-of-stroke switches follow the flippers' angles. Motors and steppers are mechs
  (`Controller.GetMech`), title by title in [src/spike2/README.md](src/spike2/README.md).
- Set the switches the balls rest on (the trough) again once the machine runs.
- A cabinet with staged flipper buttons: `Spike2StagedFlippers = True`.
- From a blank NVRAM the game opens Stern's Guided Setup, as a new machine does.

### Chicago Gaming and Pedretti Gaming

- Pulp Fiction starts as a SPIKE 2 table does: naming the game adds `cgc.vbs`. Cactus Canyon, the WPC remakes,
  FunHouse 2.0 and Tales of the Arabian Nights keep the Williams game's numbers and load `WPC.VBS`; Whirlwind: Total
  Chaos keeps them too (`whirl_l3`'s) and loads `S11.VBS`.
- `WPC.VBS` and `S11.VBS` are VPX's own and leave the controller to controller.vbs, which makes VPX's own PinMAME's:
  the table makes VPMU's instead (below).
- Pulp Fiction's briefcase is mech 0. FunHouse 2.0 shows the kit's LCD panels as displays 0 (1280x390) and 1
  (480x800); a new machine starts at the kit's select screen (Rudy's Nightmare or the classic game). Its topper's
  LEDs' colours are lamps 91-363 ([src/cgc/FH2_LAMPS.md](src/cgc/FH2_LAMPS.md)), for a table that takes lamp levels.
- Cactus Canyon's Saloon kit (1.1.7, and 1.15 when its CODE adjustment picks the kit's rules): the door is
  solenoid 63 (on while it opens or stands open) and mech 11 (0 closed to 255 open), with its own switches 11
  (open) and 12 (closed); the spinner is switch 23; the kit board's lamps are 198-207.
- Whirlwind: Total Chaos shows its LCD panel as display 0 (1280x390) and starts at the kit's select screen: the
  flippers pick Total Chaos or the Original game, START plays. START held four seconds in the Original game goes back.
  In the kit's service menu the Up/Down key must be a press: `S11.VBS` makes it a toggle, so a table handles it itself.
- Tales of the Arabian Nights shows its LCD panel as display 0 (1920x445). Its LEDs' colours are lamps 91-764
  ([src/cgc/TOTAN_LAMPS.md](src/cgc/TOTAN_LAMPS.md)) and its shaker motor is solenoid 51. A new machine opens its service
  menu first: Escape (7) twice goes on to attract, once.

### Spooky Pinball, American Pinball, Dutch Pinball, Barrels of Fun, Pinball Brothers, Heighway Pinball, Haggis Pinball and HEXA Pinball

- These tables load no system script of VPMU's, and neither `LoadVPM` nor `LoadVPMALT`: they make the controller
  themselves (below) and read `ChangedLamps`, `ChangedSolenoids` and `GetMech` from a timer. A table that also loads
  `core.vbs` for its other parts sets `UseSolenoids = 0` and `UseLamps = 0`.
- Numbers are the game's own: the notes at the top of [src/wpc/spooky.c](src/wpc/spooky.c) (Evil Dead, Scooby-Doo) and
  [src/wpc/proc.c](src/wpc/proc.c) (the other P-ROC games), [src/wpc/fast.c](src/wpc/fast.c) (Barrels of Fun's games, Fathom Revisited, HEXA Pinball's games, Predator) and
  [src/wpc/pb.c](src/wpc/pb.c) (both Aliens and Queen) list switches, coils, lamps and servos, game by game. An RGB LED is
  three lamps. GAME ON is solenoid 33. The servos are mechs.
- Switches are logical: True is a ball there or a button pressed, optos too. After `Run`, set each trough switch a
  ball rests on once.
- The game's screen is display 0; Houdini's marquee and Scooby-Doo's bookcase topper (540x960) are display 1. Evil Dead shows its loading screen for about ten
  seconds (longer the first time from a slow disk), and START does nothing before it ends.

```vbscript
ExecuteGlobal GetTextFile("controller.vbs")
Set Controller = CreateObject("VPMU.Controller")
Controller.GameName = "evildead_261030"
Controller.HandleMechanics = 1    ' GetMech(n): the servos
Controller.SolMask(2) = 2         ' coils and lamps as levels: the RGB lights need them
Controller.Run
```

### The start of the script

A SPIKE 2 table (and Pulp Fiction):

```vbscript
Const cGameName = "jpark_116h"      ' the set
Const B2ScGameName = "jpark_116h"   ' the backglass's (and DOF's) name for the game
Const UseVPMModSol = 2              ' lamps and coils as levels

On Error Resume Next
ExecuteGlobal GetTextFile("controller.vbs")
If Err Then MsgBox "You need the controller.vbs in order to run this table, available in the vp10 package"
On Error Goto 0

Set Controller = CreateObject("VPMU.Controller") : Controller.GameName = cGameName   ' adds spike2.vbs (Pulp Fiction: cgc.vbs)
```

A Chicago Gaming or Pedretti Gaming table that loads `WPC.VBS` or `S11.VBS` puts these lines after loading `controller.vbs`, before `LoadVPMALT`. VPX
turns a `CreateObject("...")` written in the script into its plugin's object, but not one inside an `ExecuteGlobal`
string: so a function makes the controller, and controller.vbs's `LoadVPinMAME` is replaced by one that uses it.

```vbscript
Function VPMUController() : Set VPMUController = CreateObject("VPMU.Controller") : End Function
ExecuteGlobal "Sub LoadVPinMAME(VPMver, VBSfile, VBSver)" & vbNewLine & _
    "Err.Clear : Set Controller = VPMUController()" & vbNewLine & _
    "If Err Then MsgBox ""Can't load VPMU: is the VPMU plugin installed and enabled?"" & vbNewLine & Err.Description" & vbNewLine & _
    "End Sub"

LoadVPMALT "", "WPC.VBS", 3.60      ' Whirlwind: Total Chaos: "S11.VBS"
```

### Reading a game's memory

A script can read the memory of the game that runs, for something no lamp, coil or display tells. It can only read.
It works with the SPIKE 2 games, Chicago Gaming's games and Pedretti Gaming's Tales of the Arabian Nights.

```vbscript
v = Controller.ReadMemory32(address, otherwise)   ' a number of four bytes
v = Controller.ReadMemory8(address, otherwise)    ' one byte, 0 to 255
b = Controller.ReadMemory(address, size)          ' an array of 1 to 65536 bytes: b(0) is the first
```

The addresses belong to **one version of one game**: they change with every update, and an LE's are not a Pro's. Check
the game first, and do nothing for one you have no addresses for:

```vbscript
Dim AdrCredits : AdrCredits = 0
Select Case LCase(Controller.ROMName)
    Case "iron_118h" : AdrCredits = &H61CE1C&    ' Iron Maiden LE 1.18: the credits, one byte
End Select

Sub CreditsTimer_Timer
    If AdrCredits = 0 Then Exit Sub
    Dim v : v = Controller.ReadMemory8(AdrCredits, -1)
    If v = -1 Then Exit Sub                      ' not to be read now
    CreditsText.Text = v
End Sub
```

- **When a place can't be read** you get `otherwise` back (choose a number the game never has there), and `ReadMemory` gives
  an empty array (`UBound(b) = -1`). There is no script error. It happens when no game runs, while it is still starting, when
  the game has no such address, and always with the games not named above.
- **Write addresses with an `&` at the end**: `&H8000&`. Without it VBScript takes `&H8000` to `&HFFFF` for negative numbers.
- **A number of four bytes above `&H7FFFFFFF` comes out negative**, as VBScript has no larger whole number. For its plain
  value: `If v < 0 Then v = v + 4294967296`. Do this after any `And`, `Or` or `Hex`, which fail on so large a number.
- **Byte order**: `ReadMemory32` puts the bytes in the game's own order. `ReadMemory` gives them as they lie in memory.
- **Cost**: a read takes about one millionth of a second, up to twice as long as a simple command (measured on a fast
  PC). 200 reads in a 10 ms timer are no trouble. A block of 256 bytes costs as much as two or three reads, one of 4096 bytes
  0.02 ms, one of 65536 bytes 0.7 ms: don't read the largest in a fast timer.
- **The game goes on while you read.** Two reads in one timer can be from different moments. Values that belong together are
  better read as one block with `ReadMemory`, though even then the game may be half way through writing them.
- To find or watch an address, run the game in VPMU's own window: `vpmu_view <set> --read-memory <address>:<bytes>`.

## Building

Prerequisites (none of them are in this repository):

- [dynarmic](https://github.com/VPMUnleashed/dynarmic), VPMUnleashed's fork of azahar-emu's, at `9b0083fe71` (its
  branch `vpmunleashed`), cloned with its submodules: `git clone --recursive https://github.com/VPMUnleashed/dynarmic`.
  It needs no Boost and already has the two fixes in `src/spike2/dynarmic` (configuring the build checks for them,
  and stops on another dynarmic version).
- CMake 3.25+ and git. VPMU is a 64-bit build: Windows x64, Linux x64, Linux ARM64, or macOS (arm64 or x64).

### Windows

Visual Studio (tested with Visual Studio 2026):

```
cmake -S . -B build -G "Visual Studio 18 2026" -A x64 ^
      -DSPIKE2_DYNARMIC_DIR=<dynarmic> -DCGC_DYNARMIC_DIR=<dynarmic>
cmake --build build --config Release --target vpmu_plugin
```

The plugin folder's files land in `build\Release`, with one build tool, `proc_msi_files.exe` (the intermediate libraries go to `build\lib`). Configuring downloads
libpinproc, pypinproc and Python 2.7's installer (for its headers), each checked by its SHA-256, to build
`pinproc.pyd`; `-DPINMAME_PROC=OFF -DPINMAME_SPOOKY=OFF` builds without Spooky Pinball's, American Pinball's and Dutch Pinball's games, and `-DPINMAME_FAST=OFF` without the model of FAST Pinball's controller board (`src/fast`, for the machines that will run on it; no game uses it yet). At
run time the library loads ANGLE (`libEGL.dll`, `libGLESv2.dll`; not part of this repository) from beside itself.
The VPMU workflow's Windows package builds ANGLE from its sources (vcpkg's `angle` port, ANGLE chromium/7258; https://chromium.googlesource.com/angle/angle) and ships it with its licences in `ANGLE-NOTICES.txt`. `vpmu_view.exe` is built from `src/spike2/spike2_lptest.cpp` and `spike2_lpview.cpp` with `SPIKE2_LPTEST_VIEW`
defined, linked with gdi32, winmm and user32 (the workflow's "Viewer" step).

### Linux x64

GCC 13 or newer (tested with GCC 14.2 on Debian 13), CMake and Ninja. On Debian or Ubuntu:
`sudo apt install build-essential cmake ninja-build git`. No graphics development package is needed.

```
cmake -S . -B build -G Ninja -DPLATFORM=linux -DARCH=x64 -DCMAKE_BUILD_TYPE=Release \
      -DSPIKE2_DYNARMIC_DIR=<dynarmic> -DCGC_DYNARMIC_DIR=<dynarmic>
cmake --build build --target vpmu_plugin
```

The three files land in `build/Release`, and nothing else does. `libvpmu.so` is one file (no versioned name behind
links), and `plugin-vpmu.so` finds it beside itself. Built this way they need glibc 2.38 or newer and the libstdc++
of the GCC that built them or a newer one (GCC 14's for the released packages: Debian 13, Ubuntu 24.04 and later); on
an older system, build them there.

Barrels of Fun's games need `-DPINMAME_FAST=ON`, Alien, Queen and Predator `-DPINMAME_PROC=ON` with `-DPINMAME_PB=ON` and `-DPINMAME_FAST=ON`. Spooky Pinball's, American Pinball's and Dutch Pinball's games also need `pinproc.so`, built
against VPMU's own Python 2.7 for Linux, and Galactic Tank Force the same built against VPMU's own Python 3.14. Build those Pythons first (from python.org's sources,
inside bubblewrap when it is there, with no network once the sources are fetched):

```
scripts/proc/build-python27-linux.sh <work>
scripts/proc/build-python314-linux.sh <work314>
cmake -S . -B build -G Ninja -DPLATFORM=linux -DARCH=x64 -DCMAKE_BUILD_TYPE=Release \
      -DSPIKE2_DYNARMIC_DIR=<dynarmic> -DCGC_DYNARMIC_DIR=<dynarmic> \
      -DPINMAME_SPOOKY=ON -DPINMAME_PROC=ON -DPINMAME_FAST=ON -DPINMAME_PB=ON -DPINMAME_PROC_PYTHON27=<work>/python \
      -DPINMAME_PROC_PYTHON314=<work314>/python
cmake --build build --target vpmu_plugin
```

`build/Release` then holds `libspooky_host.so`, `proc_host.py`, `pinproc.so`, `pinproc.cpython-314-x86_64-linux-gnu.so`,
`libvpmu_video.so`, `libproc_native.so` and `vpmu_fast_gd.so` too, to copy beside the other three. `<work>/out/vpmu-python-2.7.18-linux-x86_64.zip` (and
3.14's in `<work314>/out`) is the Python a set holds: the script prints its
size and SHA-256, which must match `python27_linux_kit` (`python314_kit`) in
[src/vpmu-app/rombuild/sets_data.cpp](src/vpmu-app/rombuild/sets_data.cpp). Configuring fetches the sources of
FFmpeg 7.1.5, 8.0.1 and 9.1 (for their headers only, each checked by its SHA-256;
`-DPINMAME_PROC_FFMPEG_TARBALL="<file>;<file>;<file>"` to use those already here): the video decoder has a part compiled for
each. The library links no FFmpeg. The VPMU app makes these sets on Linux when built with
`-DVPMU_APP_SPOOKY_PROC=ON -DVPMU_APP_FAST=ON`.

### Linux ARM64

On an ARM64 machine (a Raspberry Pi 5 with Raspberry Pi OS based on Debian 13, for one), the same as Linux x64 with
`-DARCH=aarch64` in place of `-DARCH=x64`. dynarmic's ARM64 backend uses its `externals/oaknut` submodule
(`--recursive` brings it). The workflow cross-compiles on x64 instead: `sudo apt install g++-14-aarch64-linux-gnu`
and a CMake toolchain file naming it (`CMAKE_SYSTEM_NAME Linux`, `CMAKE_SYSTEM_PROCESSOR aarch64`,
`CMAKE_C_COMPILER aarch64-linux-gnu-gcc-14`, `CMAKE_CXX_COMPILER aarch64-linux-gnu-g++-14`), passed as
`-DCMAKE_TOOLCHAIN_FILE`.

### macOS

Xcode's command line tools (`xcode-select --install`), CMake and Ninja (`brew install cmake ninja`):

```
cmake -S . -B build -G Ninja -DPLATFORM=macos -DARCH=arm64 -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 -DSPIKE2_DYNARMIC_DIR=<dynarmic> -DCGC_DYNARMIC_DIR=<dynarmic>
cmake --build build --target vpmu_plugin
```

`-DARCH=x64` builds for Intel Macs (on Apple silicon too). The three files land in
`build/Release`: `plugin-vpmu.dylib` finds `libvpmu.dylib` beside itself (`@loader_path`), and the library loads
ANGLE (`libEGL.dylib`, `libGLESv2.dylib`; not part of this repository) from beside itself. The workflow builds
ANGLE with vcpkg's angle port and its `metal` feature.

### The app

The VPMU app (`src/vpmu-app`) is built on its own, with the same tools; it needs no dynarmic:

```
cmake -S src/vpmu-app -B build-app [-G Ninja -DCMAKE_BUILD_TYPE=Release]
cmake --build build-app --config Release
```

It lands in `build-app/Release`: `VPMU.exe`, `vpmu` or `VPMU.app`. Configuring downloads SDL3 and the app's font,
each checked by the SHA-512 its `CMakeLists.txt` pins; on Linux, SDL3 needs the X11, Wayland, EGL and OpenGL
development packages that file lists (the workflow's "App" step installs them).

## Credits

- The PinMAME development team and contributors, whose core this is built on (see `LICENSE`).
- The Visual Pinball X team, whose PinMAME plugin VPMU's plugin is (`src/vpx-plugin`).
- Everyone who tested it and contributed titles, fixes and the Linux build.
- [dynarmic](https://github.com/azahar-emu/dynarmic) runs the games' CPU ([our fork](https://github.com/VPMUnleashed/dynarmic)).
- Findings credited in the sources: [Pinball Asset Decryptor](https://github.com/davidvanderburgh/pinball-asset-decryptor)
  (David Vanderburgh) and the Spike-Pi project (no longer developed).

Thanks to the other projects that have helped push the hobby forward:

- Pinball Asset Decryptor: [David Vanderburgh](https://github.com/davidvanderburgh)
- Spike2-VPX: [Adam Bergh](https://github.com/ajbergh)
- UnSpike: MGGK, [Guillaume Arino](https://github.com/mGGk-fr)
- Kiki: [Christian Coleman](https://github.com/christiancoleman)

And thanks to all of the people who do not want credit.

## Licence

- The SPIKE 2 sources (`src/spike2`, `src/wpc/spike2.*`, `scripts/spike2`, `cmake/spike2.cmake`) and the Chicago
  Gaming sources, Pedretti Gaming's included (`src/cgc`, `src/wpc/cgc*`, `scripts/cgc`, `cmake/cgc.cmake`), and the
  Spooky Pinball and P-ROC sources (`src/spooky`, `src/proc`, `src/wpc/spooky.*`, `src/wpc/proc.*`) and the FAST
  sources (`src/fast`, `cmake/fast.cmake`), are BSD-3-Clause, under the BSD licence at the end of [LICENSE](LICENSE).
- PinMAME's core is under [LICENSE](LICENSE): files marked `license:BSD-3-Clause` are BSD; the others stay under the
  older MAME-style terms there (non-commercial, source freely available, and a derivative must use a name of its
  own).
- `src/vpx-plugin` (VPMU's VPX plugin) is GPLv3+: it is Visual Pinball X's PinMAME plugin under an id of its own.
- Third-party components compiled in, and what is used from the system at run time:
  [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

Stern, SPIKE, Chicago Gaming, Pedretti Gaming, PinSound, Spooky Pinball, American Pinball, Dutch Pinball, Barrels of Fun,
Pinball Brothers, Heighway Pinball, Haggis Pinball, HEXA Pinball, Multimorphic, P-ROC, FAST Pinball, Mission Pinball Framework, Unity, Godot
and the game titles are trademarks of their owners, used
here only to name the machines this software runs. This project is not affiliated with or endorsed by Stern
Pinball, Inc., Chicago Gaming Company, Pedretti Gaming, Spooky Pinball, American Pinball, Dutch Pinball, Barrels of Fun,
Pinball Brothers, Heighway Pinball, Haggis Pinball or HEXA Pinball.
