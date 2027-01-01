# Chicago Gaming subsystem

Runs ARM Linux pinball programs in PinMAME as they are: dynarmic recompiles the ARM code, and
Linux is emulated at the system-call level. Each game uses its own libraries from the ROM set.

- Chicago Gaming's Pulp Fiction (2020): Play Mechanix's `pin`, an ARMv7 program (glibc 2.15) on a
  BeagleBone Black. Driver `src/wpc/cgcpf.c`.
- Chicago Gaming's Cactus Canyon remake (2021): `pin`, CGC's own engine (Z5), an ARMv7 program
  (glibc 2.13) on a BeagleBone Black. Driver `src/wpc/cgccc.c`.
- Chicago Gaming's WPC remakes (Medieval Madness, Attack From Mars, Monster Bash): `emumm`, a WPC-95
  emulator that runs the stock Williams ROM, an ARMv7 program on the same BeagleBone. Driver
  `src/wpc/cgcwpc.c`.
- Pedretti's FunHouse 2.0 / Rudy's Nightmare (2022), a kit for Williams' FunHouse: `pinterface`, an
  ARMv8-A AArch32 position-independent program (glibc 2.35) on a Raspberry Pi 4, with a FAST
  board and a PinSound XL. Driver `src/wpc/cgcfh2.c`, in the Williams FunHouse's numbers.
- Pedretti's Whirlwind: Total Chaos (2023), the same kit for Williams' Whirlwind, a System 11B game.
  Driver `src/wpc/cgcww.c`, in the Williams Whirlwind's numbers.
- Pedretti's Tales of the Arabian Nights (2026), a remake of the Williams game on CGC's Z5 engine:
  `pp`, an AArch64 position-independent program (glibc 2.36) on a Raspberry Pi 4, with FAST's Neuron
  controller and LED boards. Driver `src/wpc/cgctotan.c`, in the Williams game's numbers.

| File | What it is |
| --- | --- |
| `cgc_memory` | the guest's 4 GB address space, with large read-only files mapped lazily |
| `cgc_cpu` | the CPU on dynarmic, ARMv7-A or ARMv8-A AArch32; the GPIO pages are memory-mapped I/O |
| `cgc_linux` | the process, its threads, signals, futexes, files and mmap, at the system-call level |
| `cgc_vfs` | the filesystem the game sees: the set's files, with a written layer above them |
| `cgc_set` | the ROM set, a folder or a stored zip, read on demand |
| `cgc_devices` | the BeagleBone's devices: the PRU and its mailbox to the controller board, the FRAM, GPIO, `/dev/dsp`, DRM, the RTC; a title's own devices plug in (`cgc_title_devices`) |
| `cgc_cc` | Cactus Canyon's cape as its program drives it through `/dev/mem`: McSPI0 to the controller board's PIC and the FRAM, the cabinet's GPIO bus |
| `cgc_fh2` | FunHouse 2.0's devices: the FAST board on `/dev/ttyACM0`, the emulation and expansion lines, the PinSound daemon on 127.0.0.1:2222; and Whirlwind's (`kit::WHIRLWIND`) |
| `cgc_hle` | functions the host provides: a small ARM library built at start whose stubs trap to host code (the pattern of Spike 2's HLE) |
| `cgc_wpc89`, `cgc_m6809` | FunHouse 2.0's classic game: the WPC-89 board and its CPU |
| `cgc_s11b`, `cgc_m6808` | Whirlwind's Original game: the System 11B board and its CPU |
| `cgc_s11cs` | its music board, silent: the game times its shows by what that board sends back |
| `cgc_fh2_video` | FunHouse 2.0's two LCD panels: its SDL2 renderer calls, through `cgc_hle`, composited on the host |
| `cgc_fh2_sound`, `cgc_fh2_ogg` | FunHouse 2.0's PinSound XL board: the cues the game names, from the set's sound pack (Ogg Vorbis through the tree's stb_vorbis), with the pack's gains and ducking; Whirlwind's from a folder of WAVs |
| `cgc_a64_memory`, `cgc_a64_cpu`, `cgc_a64_linux`, `cgc_a64_hle` | the same for AArch64 programs, beside the 32-bit ones: memory, the CPU (dynarmic's A64 front end), the process and Linux, and the host's functions |
| `cgc_a64_drm`, `cgc_a64_sdl` | what an AArch64 title's program gets from the host in place of libdrm's display calls and SDL2's audio |
| `cgc_totan` | Tales of the Arabian Nights' devices: the Neuron's driver and switch packets, the LED boards, the display and the sound |
| `cgc_pinmame`, `cgc_public.h` | the C contract with the drivers, PinMAME's half (`src/wpc/cgc.c` is the CPU interface they share) |
| `cgc_lptest` | a test tool: runs a set through libpinmame without VPX |
| `cgc_fh2_test` | a test of FunHouse 2.0's FAST board model on the game's own driver lines (builds on its own, see its header) |
| `cgc_ww_test` | the same for what Whirlwind's board and sounds have of their own |
| `PF_LAMPS.md` | Pulp Fiction's lamps: PinMAME's numbers against the manual's lamp IDs, and how fades reach a table |
| `PF_DISPLAYS.md` | Pulp Fiction's displays: what the game sends, its effects, and what PinMAME shows |
| `TOTAN_LAMPS.md` | Tales of the Arabian Nights' LEDs: which lamps carry the colour of which LED |
| `FH2_LAMPS.md` | FunHouse 2.0's topper: which lamps carry the colour of which of its LEDs |
| `CC_Z5.md` | Cactus Canyon: the Z5 engine's start-up, the cape's protocols, the switch map, the Saloon |

`src/wpc/cgcpf.c` is Pulp Fiction's driver: switches, solenoids, lamps, the displays, sound and the
FRAM as NVRAM. Its header comment lists PinMAME's numbering of switches, solenoids, lamps and the
briefcase mech. `src/wpc/cgccc.c` is Cactus Canyon's (`ccr_115`): switches, coils, flashers,
motors and lamps in the Williams game's numbers (its header comment lists them), the GI from its
RGB zones, its other outputs as extra lamps and mechs, the colour DMD, sound and the FRAM.
`src/wpc/cgcfh2.c` is FunHouse 2.0's: switches, solenoids, lamps and GI, the topper's LEDs' colours
as extra lamps, the two LCD panels as video displays, the PinSound board's sound, and the EEPROM
files as NVRAM; its header comment lists PinMAME's numbering. `src/wpc/cgcww.c` is Whirlwind:
Total Chaos's (`whirltc_070`): switches,
solenoids and lamps in `whirl_l3`'s numbers, the LCD panel, the PinSound board's sound and the EEPROM
files as NVRAM. Its Original game is the 1990 Whirlwind (L-3), which the kit plays on a System 11B
emulation board of its own: `cgc_s11b` is that board, its ROMs out of the board's firmware in the set
(`update/_fast/ww_e125_f215_test.hex`). `src/wpc/cgctotan.c` is Tales of the Arabian Nights' (`totanr_0992`):
switches, coils and lamps in `totan_14`'s numbers, the flashers from the LEDs the remake has in
their place, the LEDs' colours as extra lamps, the display, the sound and the two files it keeps its
settings in as NVRAM. `src/wpc/cgc.c` is the CPU interface they share.

## Building

The subsystem is off by default. It needs dynarmic, with its bundled externals (the top-level README.md says
which), and a 64-bit build:

    -DPINMAME_CGC=ON -DCGC_DYNARMIC_DIR=<dynarmic>

`cmake/cgc.cmake` does the rest, for both libpinmame and PinMAME.exe.

## The ROM set

`scripts/cgc/make_pf_romset.py` builds the set from an extracted copy of the machine's root
filesystem:

    make_pf_romset.py <rootfs> <roms folder> [--set pulpf_102|pulpf_104] [--block <file>] [--zip]

The set is the folder `pulpf_102/` or `pulpf_104/`, or the same name `.zip` with `--zip`. The zip
must be stored, not compressed, and PinMAME uses the folder if both are there. Each file sits under
`root/` at its path on the BeagleBone. The small files (the program, its PRU firmware, the
libraries) load as PinMAME ROMs. The sound banks are mapped from the set when the game reads them.

`pulpf_102` is the program 1.02. `pulpf_104` is 1.04, from CGC's 2026 update card, which added
Scorbit. Only the program and `/etc/ld.so.cache` differ: the sound banks, the PRU firmware and 1.02's
libraries are the same files. 1.04 also loads three more libraries: OpenSSL 1.0's libcrypto,
Scorbit's SDK and libjansson. The set leaves out the machine's own Scorbit keys
(`scorbit_key.txt`, `hardware-key.json`), which belong to one machine; the game runs without them.
The driver tells the programs apart by their CRC, and a program it does not know does not start:
`cgc_pf_program.h` has each one's addresses (its tables and the variables the driver reads).
OpenSSL, in 1.04, tries ARMv8 instructions to see what the CPU has. It catches the SIGILL each one
raises, and `cgc_linux` raises it as the kernel does.

Cactus Canyon's set is built the same way by `scripts/cgc/make_cc_romset.py` (the folder `ccr_115/`
or `ccr_115.zip`); `CC_Z5.md` has the details and a test run.

FunHouse 2.0's set, `fh2_11`, comes straight from Pedretti's public downloads, with nothing else:
`scripts/cgc/make_fh2_romset.py` reads the factory SD card image (its ext4 root filesystem) and
the 1.0 and 1.1 game packages:

    make_fh2_romset.py sdcard10.zip pinball-fh2-10.code pinball-fh2-1010_1.code <roms folder> [--zip]

The set (about 440 MB) holds the libraries the game loads, the game at `/opt` as the machine
installs it, and the sound pack at `/mnt`. The program and its dynamic linker are the ROMs; the
builder checks them against the driver's.

Whirlwind: Total Chaos's set, `whirltc_070` (about 770 MB), has the same layout: the libraries from the
kit's SD card image, the 0.70 package's program and pictures at `/opt`, and its `audio` folder at
`/mnt/audio`, the WAVs loose.

Tales of the Arabian Nights' set, `totanr_0992` (about 140 MB), is the program and its data folder
(`/home/pi/pp/pp`, `/home/pi/pp/andata`: the game's update package has the same files) and the six
libraries and the dynamic linker it loads, each under `root/` at its path on the Raspberry Pi. The ROM
list in `src/wpc/cgctotan.c` names the small ones; `andata/dtt.so` (pictures) and `andata/usb.so`
(sounds) are the two large ones, mapped from the set. Nothing else of the card is needed.

## Visual Pinball

A table loads `scripts/cgc/cgc.vbs`, from VPX's scripts folder, as its system script:

    Const cGameName = "pulpf_102"
    LoadVPMALT "", "cgc.vbs", 3.61

Cactus Canyon's `ccr_115` keeps the Williams game's numbers and `WPC.VBS`
(`LoadVPMALT "", "WPC.VBS", 3.60`); `CC_Z5.md` has what a `cc_13` table needs. `totanr_0992` does the
same for a `totan_14` table. A new machine opens its service menu first ("factory settings
restored"): Escape (7) twice goes on to attract, once.

The script's header lists the switches, solenoids, lamps and the briefcase mech; `PF_LAMPS.md` has
each lamp's manual ID, and `PF_DISPLAYS.md` what the game sends to the displays and what they show. Without `UseVPMModSol = 2` or `Controller.SolMask(2) = 2` the lamps' fades are
lost. VPX's PinMAME plugin loads `plugins/pinmame/pinmame64.dll`, which has to be a build with
`-DPINMAME_CGC=ON`. The set goes in the `roms` folder of the plugin's PinMAME path.

## The test tool

    cgc_lptest <pinmame64.dll> <vpm path> pulpf_102 --seconds 70 --coins 0
        --press 45:72:80 --press 45.6:72:80 --start 65 --start-at 50 --alpha

It is Windows-only and builds on its own:
`g++ -std=c++20 -O2 -static -I src/libpinmame src/cgc/cgc_lptest.cpp -o cgc_lptest.exe`. The run
above drops two coins and presses START. It prints the displays as they change and reports the
coils, lamps and sound. `--lamps` prints each lamp change, `--gi` each GI string's, `--wav <file>`
writes the sound as a 16-bit WAV file, and `CGC_LOG=1` sends the subsystem's whole log to stderr.

`CC_GAMELOG=<level>` does the same for Cactus Canyon's `/tmp/z5.log` (`z5: ` lines).

`PF_GAMELOG=<level>` puts the game's own logs on stderr as it writes them: `z4: ` lines from
`/tmp/z4.log`, `score: ` lines from `/tmp/score.log`. The level goes to the program as its first
argument, which the machine never passes; `PF_GAMELOG=default` leaves it out. At the machine's
level the log has a power-up audit dump, every audit by name with its count. Level 5 adds each
routine the program defines and starts, its playfield logic (ball serves, drop target resets, mode
changes) and every FRAM write, about 650 lines in the first minute. The score log has every score
with its type and mode.

To play a ball, close the trough's switches and let the trough's coil serve it:

    --press 0.5:2:9999999 --press 0.5:3:9999999 --press 0.5:4:9999999 --press 0.5:5:9999999
    --on 12:-5:150 --on 12:33:400 --on 12:-33:2500

`--on <coil>:<switch>:<ms>` sets a switch each time a coil turns on, ms later: closed, or opened if
the switch is negative. Here the trough's kick (coil 12) empties trough switch 5, fills the shooter
lane (33) and plunges after 2.5 s. `--press <s>:5:9999999` drains the ball, and `--on 12:5:20000`
drains each ball 20 s after it is served, which plays a whole game.

## The device list

With `PINMAME_DEVICES=<directory>` in the environment, the running set writes `<directory>/<set>.csv`
once it knows its devices: every switch, coil, servo, motor, lamp and GI string, with the number a
table uses for it and the game's own name. Without the variable nothing is written. Any program that
runs the set writes it, so no tool is needed: set the variable for the account (Windows: "Edit
environment variables for your account"; the folder must exist), start VPX and the table, and the list
is in the folder; take the variable away again after. The test tool sets it with `--devices
<directory>`:

    cgc_lptest <pinmame64.dll> <vpm path> ccr_115 --seconds 30 --devices <directory>

The file is UTF-8 with LF line endings and one header line, `kind,pinmame,number,address,name,details`:

- `kind`: `switch`, `coil`, `servo`, `motor`, `lamp` or `gi`. Flashers are coils, with `flasher` in
  their details.
- `pinmame`: `Controller.Switch(n)`, the solenoid (`SolCallback(n)`), the lamp, the GI string, or
  `mech <n>` for what `Controller.GetMech(n)` reports.
- `number`: the game's own number when it differs: Pulp Fiction's coil numbers and its lamps' manual
  IDs (`L00`, `TL17`...), Cactus Canyon's RGB channels.
- `address`: for games whose manual gives each device an address on its board; empty for these (where a
  device is, is in `details`).
- `name`: as the game's own tests name it, quoted when it has a comma or a quote.
- `details`: where it is (program index, connector, matrix position), `opto`, `closed at rest`,
  `flasher`, a mech's range and limit switches, and where the name came from when it is not the game.

Rows come in that kind order, each kind by number, mechs after the numbers.

Where the names come from:

- **Pulp Fiction** reads them from the program once it runs (`cgcpf.c`, `pf_devices`): its switch
  names, its coil test's 31 records and its lamp test's 197 (`PF_LAMPS.md`), at each program's addresses.
  The briefcase motor (63, 64, mech 0) and the commas (226-253) are named by the driver. The six lamp
  outputs that drive coils are listed as those coils (51, 52, 54-57), the other 22 the lamp test leaves
  out as lamps without a name.
- **Cactus Canyon, Medieval Madness, Attack From Mars, Monster Bash** take them from
  `src/wpc/cgc_devnames.h`, which `scripts/cgc/cgc_devices.py` writes from the sets: pin 1.15's
  switch, coil, flasher, flipper coil, lamp and GI tests, and its RGB channel table; the stock ROMs'
  switch, coil, flasher, flipper coil and lamp tests, each coil and flasher test with its own table of
  solenoid numbers. 1.1.7 drives the same devices as 1.15 and uses its names. Kinds, the few
  solenoids the tests leave out and the WPC remakes' GI strings come from VPX's machine definitions
  (pinmame-game-defs, MIT). To write the header again:

      cgc_devices.py <VPinMAME roms folder> <VPX plugins/pinmame/gamedefs/machines/author-ready>

  Cactus Canyon's remake-only devices (solenoids 51-63, lamps 91 and up, the topper's servos, the
  Saloon kit's door and switches) are named by the driver where the program has no name.

## The memory map

`scripts/cgc/pf_memmap.py` writes Pulp Fiction's memory map and its platform file, in the format of
pinmame-nvram-maps, which VPX's PinMAME plugin loads from its `memmaps` folder:

    pf_memmap.py -o pulpf_102.map.json --platform chicago-gaming-pulp-fiction.json
    pf_memmap.py --set pulpf_104 -o pulpf_104.map.json

The map has the game state (the program's own state: starting, attract, game, service menu, ball
search; game over, players, player up, ball, credits, the four scores), the high scores and mode
champions with their initials, every setting of the System, Game, HSTD and Coil Strength menus, and
the earnings, standard and feature audits. The settings come from the program's own adjustment
table (0x9DFA4: default, range, step, scale, display type and value list of each), so list-type
settings carry their value texts, scores their scale and times their units.

The game program runs in the subsystem's memory, not as PinMAME's CPU 0, so libpinmame reads it
through the driver (`core_readMemoryHook`, `pf_pinmame_read_memory`), from any thread. The program
has no symbol table: the addresses are those of `pin` 1.02, found by reading its memory while it
played. 1.04's (the script's `PROGRAMS`) were found from those by the code that uses each, then checked
the same way. The FRAM's layout and the settings table are the same in both. The ball, the player up and that player's score are in a block the program allocates for
each game, not at a fixed address, so the driver answers those at 0x1000-0x101f
(`src/cgc/cgc_pinmame.cpp` has the layout). Everything else is at the program's own addresses.

A table's script reads the same memory with `Controller.ReadMemory32`, `ReadMemory8` and `ReadMemory`
(what they give: the Memory maps part of `src/spike2/README.md`). Numbers are in the game's own byte
order. For the WPC remakes 0x0000-0xffff is the 6809's memory, high byte first, and from 0x10000 up
the ARM program's, low byte first (`core_readMemoryBigEndianEnd`, set in `cgcwpc.c`); the other games
are low byte first throughout. FunHouse 2.0 and Whirlwind have no `core_readMemoryHook`: nothing of
theirs can be read.

To check a map, the test tool is the plugin host:

    cgc_lptest <pinmame64.dll> <vpm path> pulpf_102 --seconds 270 --coins 0 ...
        --memmap chicago-gaming-pulp-fiction.json pulpf_102.map.json

It prints each state as it changes. `--read-memory <address>:<bytes>` prints bytes of the game's
memory as they change, and `--dump-memory <s>:<address>:<bytes>:<file>` writes a range to a file.
