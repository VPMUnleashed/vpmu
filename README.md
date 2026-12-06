# VPMU

**VPMU runs Stern SPIKE 2, Chicago Gaming's machines and Pedretti Gaming's FunHouse 2.0 in Visual Pinball X,
as a plugin of its own beside VPX's PinMAME.** It is built on [PinMAME](https://github.com/vpinball/pinmame)'s
core (the emulator framework and libpinmame) with only these machines: no other PinMAME game, CPU or sound
chip. VPX's own PinMAME keeps running every other machine. VPMU is part of VPMUnleashed, an unofficial derivative
of PinMAME; it is not affiliated with the PinMAME team, and not made, approved or supported by them, nor by
any pinball manufacturer.

It builds for 64-bit Windows and for Linux x64. A build gives three files, a VPX plugin folder:

| | Windows | Linux x64 |
|---|---|---|
| the emulator (PinMAME's core and the machines below) | `vpmu64.dll` | `libvpmu.so` |
| the VPX plugin that loads it (id `VPMU`) | `plugin-vpmu64.dll` | `plugin-vpmu.so` |
| the plugin's description for VPX | `plugin.cfg` | `plugin.cfg` |

Tested in VPX 10.8.1 on Windows and in VPX 10.9 (standalone) on Linux.

Ready-made builds: each [release](https://github.com/VPMUnleashed/vpmu/releases) has a Windows x64 `.zip` and a
Linux x64 `.tar.gz`, built by this repository's workflow (`.github/workflows/vpmu.yml`) from the release's own
source, with `SHA256SUMS.txt`. Each holds the plugin folder (`plugins/vpmu`), the scripts (`scripts`), the ROM
Builder, the plugin's source (`source/vpx-plugin`), this README, `LICENSE` and `THIRD_PARTY_NOTICES.md`; ANGLE is
not included (see "Visual Pinball X" below). Install them as that section says.

## Stern SPIKE 2

The game runs as Stern's own ARMv7 Linux program; VPMU emulates Linux at the system-call level and the
boards around it: the node boards of the playfield, the LCD, the video clips (H.264), sound, EEPROM and
NVRAM. How it works, title by title: [src/spike2/README.md](src/spike2/README.md).

**No ROMs are included, and none will be.** You make a set yourself from the game's software for your
machine (see "Making a ROM set" below).

### Supported SPIKE 2 titles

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
| Foo Fighters (Pro 1.04.0) | `ff_104` |
| Foo Fighters (Pro 1.05.0) | `ff_105` |
| Godzilla (Limited Edition 1.14.0) | `godzilla_114h` |
| Godzilla (Limited Edition 1.15.0) | `godzilla_115h` |
| Godzilla (Limited Edition 1.16.0) | `godzilla_116h` |
| Godzilla (Pro 1.16.0) | `godzilla_116` |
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
| Jurassic Park (Limited Edition 1.16.0) | `jpark_116h` |
| Jurassic Park (Pro 1.16.0) | `jpark_116` |
| King Kong: Myth of Terror Island (Limited Edition 0.97.0) | `kkong_097h` |
| King Kong: Myth of Terror Island (Limited Edition 1.00.0) | `kkong_100h` |
| King Kong: Myth of Terror Island (Limited Edition 1.01.0) | `kkong_101h` |
| King Kong: Myth of Terror Island (Pro 1.01.0) | `kkong_101` |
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
| The Uncanny X-Men (Pro 0.98.0) | `uxm_098` |
| Venom (Limited Edition 1.07.0) | `venom_107h` |
| Venom (Pro 1.07.0) | `venom_107` |

A set is one code version of one model, exactly as Stern released it: another version needs its own
entry (the ROM Builder names the set it recognises).

## Chicago Gaming

Chicago Gaming's machines run an ARMv7 Linux program on a BeagleBone Black, and VPMU runs it the way it
runs SPIKE 2's: the program as it is, Linux at the system-call level, the boards around it emulated. Pulp
Fiction runs Play Mechanix's program; the Cactus Canyon remake runs Chicago Gaming's own engine; the Medieval
Madness, Attack From Mars and Monster Bash remakes run Chicago Gaming's WPC-95 emulator with the original
Williams ROM. How it works: [src/cgc/README.md](src/cgc/README.md).

### Supported Chicago Gaming titles

| Machine | Set |
|---|---|
| Attack From Mars (Chicago Gaming remake, 1.0) | `afmr_100` |
| Cactus Canyon (Chicago Gaming remake, 1.15 Saloon) | `ccr_115` |
| Medieval Madness (Chicago Gaming remake, 3.0.0) | `mmr_300` |
| Monster Bash (Chicago Gaming remake, 1.0.3 B6) | `mbr_103` |
| Pulp Fiction (1.02) | `pulpf_102` |

## FunHouse 2.0

Pedretti Gaming's FunHouse 2.0 / Rudy's Nightmare, a kit for Williams' FunHouse, runs on the same
subsystem: its program (ARMv8-A AArch32, on the kit's Raspberry Pi 4) as it is, the kit's FAST board,
its two LCD panels, its PinSound sound board and, for the kit's classic mode, the original FunHouse L-9 on
the kit's WPC board. A table keeps the Williams FunHouse's numbers. How it works:
[src/cgc/README.md](src/cgc/README.md).

### Supported FunHouse 2.0 titles

| Machine | Set |
|---|---|
| FunHouse 2.0: Rudy's Nightmare (1.1) | `fh2_11` |

## Making a ROM set

You need the game's software for your machine, which you obtain yourself. On Windows, drop it on
`rom-builder/Build ROM set.cmd`: the ROM Builder recognises the machine and code version, writes `<set>.zip`
and checks every ROM against the set's CRCs ([rom-builder/README.md](rom-builder/README.md) has the details).
Put the zip in PinMAME's `roms` folder ("Visual Pinball X" below says where VPMU looks for it).

A code version VPMU has no set for still gives a zip, named after the game's folder, but VPMU will not run
it. Never share a set: it is the makers' software.

## Building

Prerequisites (none of them are in this repository):

- [dynarmic](https://github.com/azahar-emu/dynarmic) at `a46601580d`, a git clone with its submodules (its bundled
  externals). Configuring the build applies the two patches in `src/spike2/dynarmic` to it (one already there is
  left alone; another dynarmic version stops the configure),
- [Boost](https://www.boost.org) headers (1.86.0),
- CMake 3.25+ and git. VPMU is a 64-bit build: Windows x64 or Linux x64.

### Windows

Visual Studio (tested with Visual Studio 2026):

```
cmake -S . -B build -G "Visual Studio 18 2026" -A x64 ^
      -DSPIKE2_DYNARMIC_DIR=<dynarmic> -DCGC_DYNARMIC_DIR=<dynarmic> -DBoost_INCLUDE_DIR=<boost>
cmake --build build --config Release --target vpmu_plugin
```

The three files land in `build\Release`, and nothing else does (the build's intermediate libraries go to
`build\lib`). At run time the library loads ANGLE (`libEGL.dll`, `libGLESv2.dll`; not part of this repository)
from beside itself. ANGLE can be built from its sources, https://chromium.googlesource.com/angle/angle.

No H.264 decoder is compiled in: the SPIKE 2 games' video clips play through Windows' own (Media Foundation's),
so there is nothing to install. Only an "N" edition of Windows lacks it: install Microsoft's Media Feature Pack.

### Linux x64

GCC 13 or newer (tested with GCC 14.2 on Debian 13), CMake and Ninja; on Debian or Ubuntu:
`sudo apt install build-essential cmake ninja-build git`. No graphics development package is needed to build.

```
cmake -S . -B build -G Ninja -DPLATFORM=linux -DARCH=x64 -DCMAKE_BUILD_TYPE=Release \
      -DSPIKE2_DYNARMIC_DIR=<dynarmic> -DCGC_DYNARMIC_DIR=<dynarmic> -DBoost_INCLUDE_DIR=<boost>
cmake --build build --target vpmu_plugin
```

The three files land in `build/Release`, and nothing else does: `libvpmu.so` is one file (no versioned name
behind links), and `plugin-vpmu.so` finds it beside itself. Built this way, they need glibc 2.38 or newer and
the libstdc++ of GCC 13 or newer (Debian 13, Ubuntu 24.04 and later); on an older system, build them there.
At run time the SPIKE 2 games draw their LCD with the system's EGL and OpenGL ES (`libEGL.so.1`,
`libGLESv2.so.2`: Mesa's, packages `libegl1` and `libgles2` on Debian or Ubuntu); no ANGLE is needed. Chicago
Gaming's machines and FunHouse 2.0 need no graphics library.

No H.264 decoder is compiled in: the SPIKE 2 games' video clips play through FFmpeg's libavcodec, opened at run
time (`libavcodec.so.58` or newer). In VPX standalone that is VPX's own copy, so there is nothing to install;
otherwise the system's: Debian, SteamOS and Batocera have it; Ubuntu 24.04 `sudo apt install libavcodec60`;
Arch `sudo pacman -S ffmpeg`; Fedora and openSUSE need the full FFmpeg (RPM Fusion's, Packman's).

## Visual Pinball X

VPMU installs in your own VPX folder, not in VPX's program folder: VPX loads plugins and table scripts from
both. That way no administrator rights are needed, VPX's own folder (and its PinMAME) stays as VPX ships it,
and a VPX update or reinstall leaves VPMU alone. Your VPX folder, one per VPX version (`10.8` for VPX 10.8.x,
`10.9` for 10.9.x):

| | Windows | Linux (VPX standalone) |
|---|---|---|
| your VPX folder | `%APPDATA%\VPinballX\10.8` | `~/.local/share/VPinballX/10.8` |
| the plugin, in `plugins\vpmu` there | `plugin.cfg`, `plugin-vpmu64.dll`, `vpmu64.dll`, ANGLE | `plugin.cfg`, `plugin-vpmu.so`, `libvpmu.so` |
| the scripts, in `scripts` there | `spike2.vbs`, `cgc.vbs` | `spike2.vbs`, `cgc.vbs` |

- Make the `plugins` and `scripts` folders if they are not there. The scripts are `scripts/spike2/spike2.vbs`
  and `scripts/cgc/cgc.vbs` of this repository.
- Windows: ANGLE is `libEGL.dll`, `libGLESv2.dll` and `d3dcompiler_47.dll`, from VPX's `plugins\pinmame` folder.
  Linux: Mesa's EGL/GLES instead (see "Linux x64" above).
- Enable the plugin VPMU in VPX's plugin settings (`[Plugin.VPMU]` `Enable = 1` in `VPinballX.ini`).
- Keep one copy of each: VPX looks in its program folder first. A `plugins\vpmu` there is loaded and the one in
  your folder skipped; a `spike2.vbs` or `cgc.vbs` beside the table or in VPX's own `Scripts` folder is used
  before yours. (VPX's program folder works too, if you prefer it.)
- A `memmaps` folder in `plugins\vpmu` works as the one in `plugins\pinmame` does.
- ROM sets go in PinMAME's `roms` folder: on Windows Visual PinMAME's (`VPinMAME\roms`), on Linux
  `~/.pinmame/roms`; a `pinmame/roms` folder beside the table is used first. VPMU has settings of its own: a
  PinMAME folder set for VPX's PinMAME (`[Plugin.PinMAME]` `PinMAMEPath`) is not VPMU's, so set the same folder
  as `[Plugin.VPMU]` `PinMAMEPath`.
- A table loads B2S beside the controller (`LoadVPMALT`, with `B2ScGameName` naming the backglass): with `LoadVPM`,
  B2S.Server would start VPX's own PinMAME. A SPIKE 2 table needs no other script edit: `spike2.vbs` makes the
  controller, VPX's own PinMAME's when it has the set and VPMU's when it has not (a table chooses with
  `Const Spike2UseVPMU = True` or `False`). Other tables create it with `CreateObject("VPMU.Controller")` instead of
  `VPinMAME.Controller` (`controller.vbs`'s `LoadVPinMAME` creates the latter: replace it in the table script after
  `controller.vbs` is loaded; VPX makes the plugin's object of a `CreateObject("...")` written in the script, not of
  one inside an `ExecuteGlobal` string). Display links name the plugin: `ctrl://VPMU/display?id=0`. DOF and the
  backglass get their data as with VPX's own PinMAME.
- A SPIKE 2 table needs what "What a table needs" in [src/spike2/README.md](src/spike2/README.md) lists. From a
  blank NVRAM a SPIKE 2 title starts with Stern's Guided Setup, as a new machine does.
- Chicago Gaming: a table loads `scripts/cgc/cgc.vbs`; Cactus Canyon and the WPC remakes keep the Williams
  game's numbers and `WPC.VBS` ([src/cgc/README.md](src/cgc/README.md) has the details).
- FunHouse 2.0: a table keeps the Williams FunHouse's numbers and `WPC.VBS`, and shows the kit's LCD panels as
  the displays 0 (1280x390) and 1 (480x800). A new machine starts at the kit's select screen (Rudy's Nightmare
  or the classic game).
- The games have no network here: their online features are not emulated.

## Credits

- The PinMAME development team and contributors, whose core this is built on (see `LICENSE`).
- The Visual Pinball X team, whose PinMAME plugin VPMU's plugin is (`src/vpx-plugin`).
- Everyone who tested it and contributed titles, fixes and the Linux build.
- [dynarmic](https://github.com/azahar-emu/dynarmic) runs the games' CPU.
- Findings credited in the sources: [Pinball Asset Decryptor](https://github.com/davidvanderburgh/pinball-asset-decryptor)
  (David Vanderburgh) and the Spike-Pi project (no longer developed).

## Licence

- The SPIKE 2 sources (`src/spike2`, `src/wpc/spike2.*`, `scripts/spike2`, `cmake/spike2.cmake`) and the
  Chicago Gaming sources, FunHouse 2.0's included (`src/cgc`, `src/wpc/cgc*`, `scripts/cgc`, `cmake/cgc.cmake`),
  are BSD-3-Clause, under the BSD licence at the end of [LICENSE](LICENSE).
- PinMAME's core is under [LICENSE](LICENSE): files marked `license:BSD-3-Clause` are BSD; the others stay under
  the older MAME-style terms there (non-commercial, source freely available, and a derivative must use a name
  of its own).
- `src/vpx-plugin` (VPMU's VPX plugin) is GPLv3+: it is Visual Pinball X's PinMAME plugin under an id of its own.
- Third-party components compiled in, and what is used from the system at run time:
  [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

Stern, SPIKE, Chicago Gaming, Pedretti Gaming, PinSound and the game titles are trademarks of their owners,
used here only to name the machines this software runs. This project is not affiliated with or endorsed by
Stern Pinball, Inc., Chicago Gaming Company or Pedretti Gaming.
