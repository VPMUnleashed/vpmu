# Cactus Canyon (Chicago Gaming remake): the Z5 engine

Chicago Gaming's Cactus Canyon remake (2021) runs its own engine, Z5: `/home/debian/pin/pin`, an
ARMv7 Linux program (Debian 7.5, glibc 2.13, SDL 1.2) on a BeagleBone Black with CGC's cape. It is
not a Williams ROM under an emulator: the engine reimplements the 1998 Bally game (`ccc_*`) and the
DCS sound board (`dcs_*`) itself. Version 1.15 ("1.1.5 SALOON") is shipped unstripped, so every
name below is the program's own. The set is `ccr_115`, the driver `src/wpc/cgccc.c`, the cape
`src/cgc/cgc_cc.cpp`.

## Running it

    make_cc_romset.py <rootfs> <roms folder> [--block <file>] [--zip]
    cgc_lptest <pinmame64.dll> <vpm path> ccr_115 --seconds 40 --coins 0 --start 13 --start-at 15
        --frames <dir> --press 0.5:32:9999999 --press 0.5:33:9999999 --press 0.5:34:9999999
        --press 0.5:35:9999999

The rootfs is the eMMC image's first partition, extracted with
its symlinks. The set holds the program, its `ccdata/` folder, the dynamic linker,
`/etc/ld.so.cache`, ALSA's configuration and the program's whole library closure. Debian's SDL 1.2
pulls in X11, PulseAudio, DirectFB, caca and tslib, 80-odd libraries, all loaded at start. `ccdata`'s
big files (art, the encrypted `cgc.so`, `usb.so` with the DCS samples, the Williams ROMs in `rom/`)
are mapped from the set; the rest are ROMs in the driver.

`--press` 32-35 puts four balls in the trough. `CC_GAMELOG=<level>` puts the program's own log,
`/tmp/z5.log`, on stderr as `z5: ` lines; the level is the program's first argument (`z5_main`
passes it to `zerr_powerup`), `CC_GAMELOG=default` leaves it out. Level 5 adds the SPI and FRAM
set-up and the program's start messages. `CGC_LOG=1` gives the subsystem's log and, at the stop, the
board's counts (`cc: pic packets ...`).

On a blank FRAM the program restores its factory settings and stays in the service menu ("MAIN
MENU / FACTORY SETTINGS RESTORED") until Escape (switch 5). With the FRAM saved (PinMAME's NVRAM),
it boots through the Cactus Canyon logo into attract mode.

## Start-up

`service.sh` runs `gpio.sh` (exports and directions), `spi.sh` (the cape overlay BB-ChicagoGaming),
then `nice -n -20 ./pin` from `/home/debian/pin` with `LD_LIBRARY_PATH=./lib:`. `z5_powerup`:
SDL (audio only), `drm_init`, `z5_io_powerup` (GPIO, SPI, the PIC's command queue, switches, lamps,
flashers, coils, flippers, PWM, RGB), the UART, audio, the FRAM, adjustments and audits, then 255
I/O passes before the game's power-up. `z5_gameloop` then runs forever: an absolute
`clock_nanosleep` 930 us apart, an I/O pass (`z5_io_gameloop`), FRAM writes, an audio slice, and every
16th pass the menu's switches and the video flip.

The subsystem sets `SDL_AUDIODRIVER=dsp`: SDL then opens `/dev/dsp` (48 kHz, stereo, 16-bit) and
skips PulseAudio and ALSA.

## The cape

All of it is driven by the program itself through `/dev/mem`, the kernel's drivers only set up.

### McSPI0 (0x48030000)

`/dev/spidev1.0` is opened for its mode (0), word size (8) and clock (2.95 MHz, 12 MHz for the
FRAM), then the McSPI's registers are mapped (`z5_spi_mmap`, the table `z5_spi_reg`). A byte goes
out through channel 0 (`z5_spix`): wait for TXS in CH0STAT, write TX0, wait for RXS, read RX0. FORCE
in CH0CONF is the chip select (`z5_spi_cs_on/off`); `z5_spi_setup` enables the channel, `z5_spi_done`
disables it. GPIO 7 picks the device: low the PIC, high the FRAM (`z5_gpio_spi_cs`).

### The PIC (controller board)

`z5_spi_packet_xfer`, from `z5_io_gameloop` once an I/O pass: 24 bytes, each in its own chip select.
Out: 0x13, 22 bytes of outputs, a checksum (the sum of the 23 before it, plus 1). Bytes 15 and 16
are a command and its argument from the program's queue (`z5_io_command`); bit 2 of byte 3 is the
copy-protection flag below.

Out, by byte (`z5_lamp_stuff`, `z5_flash_stuff`, `z5_flipper_stuff`, `z5_pfpwm_stuff`,
`z5_sol_stuff`, `z5_io_command_stuff`, `z5_rgb_stuff`; a set bit drives the output):

| Bytes | What |
| --- | --- |
| 0 | 0x13 |
| 1-8 | the program's lamps 16-79: lamp 16 + 8 (byte - 1) + bit |
| 9-10 | its flashers 0-15 |
| 11 | bits 0-3 its flipper drivers 0-3 (LEFT FLIPPER, RIGHT FLIPPER, BART TOPPER, BART TOY); bits 4-7 the PIC's PWM outputs: TRAIN F, TRAIN R (swapped when adjustment 294 is not 0), BEER, MINE |
| 12-14 | its coils 0-23 |
| 15-16 | a command from its queue, and its argument (below) |
| 17-22 | up to two RGB commands of three bytes: the fade speed (never 0), the channel (0-111), its level (0-255); a channel is sent when it changes and once a second |
| 23 | the checksum |

Lamps 0-15 go out on the cabinet bus instead (below). The names are in the I/O block's entries
(`g_z5io`: the PWM outputs on the PIC's RC1, RC2, RD4, RC0; the RGB channels are the GI zones
GI1-GI3 and the toys' and topper's colours: BRT, MIN, DTR, TRR, TL, DTL...).

**Commands (bytes 15-16).** The program queues them (`z5_io_command`, `z5_io_command_force`); what
each does, by the callers' names (`io_commands`: every call site in 1.15):

| Command | Argument | Sent by |
| --- | --- | --- |
| 0x12 | a byte for the PIC's UART to send | the UART code |
| 0x21-0x24 | the duty (0-255) of the PWM outputs TRAIN F, TRAIN R, BEER, MINE | `z5_pwpfm_set_PWM`, `z5_pwpfm_adjust` |
| 0x2a | the flippers' strength | `z5_flipper_strength_set` |
| 0x30 | a query, 0xe1-0xe7 (below) | `z5_io_command_stuff` |
| 0x40-0x48 | the J118 RGB LED on the controller board: red the command's low nibble, green and blue the argument's high and low nibble, 0-8 each; 0x40 0 at power-up | |
| 0x51, 0x53 | the LED controller | `led_powerup`, `led_io_pre_output_stuff` |
| 0x52 | the topper's menu | `menu_topper_process` |
| 0x61-0x6a | the Bart topper: 0x61/0x62 the left/right arm's position (0 home), 0x63/0x64 draw the left/right gun (0x0a-0x5a), 0x65/0x66 fire it (0x1e-0x50), 0x67 (0) stop all, 0x68 (0) with 0x67 at its init and the "bionic kill", 0x69/0x6a in the "bionic kill" too | `ccc_topper_bart_*`, `bart_action_*`, `topper_burnin_proc` |
| 0xf1 | 0: the drop targets' menu, an adjustment changed, power-up | `menu_drops_process`, `z5_post_adj_change`, `z5_powerup` |

The model keeps each command's last argument (`cc_pinmame_command`); the driver turns the duties into
the motors' levels and hands the topper's and the flippers' strength out as mechs.

Back, found anywhere in the first ten bytes: 'C', 12 data bytes, their sum with the 'C', a status
byte. Data byte 0 bit 7 says byte 11 is a byte from the PIC's UART. Bytes 1-8 are the playfield's 64
switches, active low (`z5_sw_unstuff`: the program's switches 16-79). Bytes 9 and 10 answer a query:
the program sends command 0x30 with 0xe1-0xe7 until each is answered (`z5_io_command_stuff`,
`z5_pic_query_return`): e1 the firmware version (shown V<hi>.<lo>; `game_hardware_check` wants more
than 0x10), e2-e6 its build date and time (each shown %02d), e7 a build code. The model answers
0x14 (V1.4) and 15, 3, 17, 12, 0, 0: made up. The UART byte (`z5_uart_pf_rx`) carries six switches, bits 0-5 active high, and
which six in bits 6-7: 1 the program's 80-85, 2 86-91. The model sends the two groups in turn.

**Copy protection (`CCP_*`, `z5_cp_*`).** After each packet `CCP_SPI` feeds bytes 1-8 and the
checksum through a keyed hash (`z5_cp_prepare_byte`) and expects the result as the status byte of the
next reply (`CCP_PIC`). A miss costs "confidence" and toggles bit 2 of the next packet's byte 3
(`CCP_SPI_preprocess`). The key is in the program (0xd3ae8 in 1.15, 0x500 bytes): four 256-byte
tables, picked by how many of bytes 1-8 are zero (0-3, more counts as 3), then a 256-byte S-box. The
model reads the key from the program's memory, checks the S-box is a permutation, and answers each
packet as the PIC would (`cgc_cc::ccp_answer`): in a run the program counts every answer a hit, its
confidence stays at 1000 and the bit stays put. Nothing in 1.15 reads the confidence.

### The FRAM

8 KB on the same bus (FM25-style): 06 WREN, 04 WRDI, 05 RDSR, 03 READ and 02 WRITE with a two-byte
address, one command a chip select. `z5_fram_powerup` reads it all into RAM (0x783d80 in 1.15);
`z5_fram_gameloop` writes changed bytes one WRITE each. Adjustments are 16-bit words at FRAM
0xC00 + 2n, their CRC32 at 0x1500 (CRC-32 over 0x180 bytes, initial value ~0, no final XOR: zlib's
crc32 XOR 0xffffffff), audits 32-bit words at 0xF00 + 4n (the count in the low 24 bits, a check
byte above). The FRAM is PinMAME's NVRAM.

### The memory map

`scripts/cgc/cc_memmap.py` writes `ccr_115.map.json` and its platform file
(`chicago-gaming-cactus-canyon.json`) for VPX's PinMAME plugin, in the pinmame-nvram-maps format. The
driver answers a map's reads from the program's memory (`core_readMemoryHook`), so every address is a
variable of `pin` 1.15: the FRAM's working copy (`z5_fram`, 0x783D80: scores, players, credits,
volume, high scores and mode champions, every adjustment and audit) and the `sys` block (0x8185BC:
tilt, game over, player up, ball, extra balls). The script's docstring says where each part comes
from: the program's three adjustment tables (game 0-88, Williams system 128-217, engine 256-313:
default, min, max, step, value list, display routine), its service menus (A.1-A.4, audio, the remake
menus, the development menu) for grouping and numbering, its message tables for the value texts, and
its power-up audit list for the audit names. Checked with `cgc_lptest --memmap` on a game: high scores
and champions read as their backup adjustments say, the game state follows the game.

### The GPIO banks: the cabinet bus

`z5_gpio_powerup` maps all four banks and sets their directions. `z5_gpio_xfer`, once an I/O pass,
exchanges two bytes with the cabinet board over an 8-bit bus:
- out: the byte on GPIO 60, 50, 48, 51, 112, 115, 49, 20 (bit 0 first), latched by a rising GPIO 66
  (byte 0) and 67 (byte 1): the program's lamps 0-15 (`z5_lamp_stuff`). Only lamp 1 has a WPC
  number, 88 (the Start button).
- in: GPIO 22, 23, 26, 27, 44, 45, 46, 47 (bit 0 first), the cabinet's byte 0 while GPIO 69 is low,
  byte 1 while GPIO 68 is low. The 16 bits are the program's switches 0-15, active low
  (`z5_sw_system_unstuff`).

The pins come from the program's pin table (0x1d5ec0 in 1.15: {bank, mask} by entry). GPIO 65, 30,
31 and 61 are the AUX J8 outputs (`z5_gpio_set_aux_J8`): 65, 30 and 31 an RGB LED's red, green and
blue, which the program dims by switching them itself every pass (software PWM).

### The display

`/dev/dri/card0`, one 1280x768 output, three 16-bit dumb buffers flipped with SetCrtc
(`drm_init`, `drm_flip`). The colour DMD is drawn in a band of it, 1280x320 from row 150
(`z5_video_init`; row 32 on a screen not 1280 wide): 128x32 dots, each a disc 10 pixels apart. The
service menu uses the same band. PinMAME shows that band (CORE_VIDEO).

## Switches

The engine maps the Williams game's switch numbers to its own (`z5_io_map_sw_wms_to_cgc`; the map is
built at start from the game's input tables, `z5_io_map_set_input_tables`). PinMAME's numbers are the
Williams game's, as PinMAME's `cc_13` has them: coin door 1-8, matrix 11-88, flipper switches 111-118.
The program's own numbers, from the map it built (1.15):

| Program | WPC | | Program | WPC | | Program | WPC |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 0 | 13 Start | | 32-36 | 31-35 trough jam, trough 1-4 | | 60, 61 | 77, 78 |
| 2 | 14 Tilt | | 38 | 37 | | 62, 63 | 41, 42 |
| 3 | 22 Coin Door | | 40 | 67 | | 65 | 72 |
| 4, 5 | 114, 112 L, R flipper buttons | | 42 | 28 | | 66 | 88 |
| 6, 7 | 118, 116 UL, UR buttons | | 43 | 44 | | 68, 70, 71 | 75, 73, 82 |
| 8-10 | 1-3 coins | | 48, 49 | 47, 46 | | 72 | 113 L flipper EOS |
| 11 | 21 Slam Tilt | | 50-52 | 53-55 | | 73-75 | 16, 26, 51 |
| 12-15 | 5-8 Escape, Down, Up, Enter | | 53 | 36 | | 77-79 | 86, 87, 71 |
| 24 | 84 | | 54-59 | 57, 58, 61-64 | | 80-86 | 48, 83, 85, 56, 66, 65, 68 |
| 26-30 | 17, 18, 111 R flipper EOS, 52, 27 | | | | | 87-90 | 15, 11, 12, 23 |

Program switches 1, 16-23, 25, 31, 37, 39, 41, 44-47, 64, 67, 69, 76 and 91 have no WPC number.

Optos: the engine flags 31-37 and 71 (and 88) as optos (switch flag 0x20) and 41, 42, 77, 78 as
inverted optos (0x30). PinMAME's Williams game inverts 31-37, 41, 42, 71, 77 and 78 (`cc_13`'s
`invSw`), so a table closes those while a ball blocks the beam. The board must then read 31-37 and 71
closed while the beam is clear; 41, 42, 77, 78 the engine inverts itself. With every switch open the
game says "OPTO TROUGH BAD - CHECK CONNECTORS, WIRES, AND 12V SUPPLY": every trough opto blocked at
once, as when their 12 V supply fails. With the trough optos the wrong way round it thinks the trough
is empty and balls stuck at 31, 36 and 37, and refuses START.

## Outputs

The engine maps its outputs to the Williams game's numbers too (`z5_lp_`, `z5_sol_`, `z5_flash_`,
`z5_flip_cgc_to_wms_map`, read from memory as 1.15 builds them). PinMAME reports them as the Williams
game's (`cc_13`'s, which a Cactus Canyon table already uses):

| Program | WMS | PinMAME | |
| --- | --- | --- | --- |
| coils 0-15 | 1-16 | 1-16 | 1 Autoplunger, 2-5 drop targets, 6 Mine Popper, 7 Knocker, 8 Saloon Popper, 9 Ball Release, 10-13 and 16 slings and jets, 14-15 gunfight posts |
| coils 16, 17 | 30, 32 | 46, 48 | right and left flipper hold |
| coil 21 | 36 | 36 | the Bart toy's hat |
| coils 18-20, 22, 23 | - | 53-57 | |
| flashers 0-11 | 23, 18, 20, -, 21, 22, 24, 19, 25-28 | the same | 21, 22 the loop gates; flasher 3 is PinMAME's 58 |
| flashers 12-15 | - | 59-62 | |
| flipper drivers 0, 1 | 31, 29 | 47, 45 | left and right flipper power |
| flipper driver 2 | - | 51 | Bart topper |
| flipper driver 3 | 33 | 33 | the Bart toy |
| PWM TRAIN F, TRAIN R | | 38, 37 | the train (the Williams game's 38 forward, 37 reverse) |
| PWM BEER | | 52 | |
| PWM MINE | | 17 | the mine motor |
| lamps 16-79, lamp 1 | 11-88 | 11-88 | WMS 85-87 have no output |

WMS 29-32 (the lower flippers' power and hold) are PinMAME's 45-48. PinMAME's core reports 33-44
only for the Williams systems, so `core.c` hands 33-44 to the driver for `GEN_CGC` (`core_getSol`,
`core_getAllSol`, `core_getAllPhysicSols`; Pulp Fiction's driver has nothing there). Each output's
level is its on-time over the last 8 packets (coils) or 32 (lamps), so PWM holds and the program's
dimmed and fading lamps reach a table that takes levels.

**GI.** The remake's GI is three RGB LED zones, RGB channels 0-8: GI3 green, GI3 red, GI2 blue, GI2
green, GI2 red, GI1 blue, GI1 green, GI1 red, GI3 blue (`g_z5io`'s names). PinMAME's GI strings 0-2
are the Williams game's (left, right, top: GI1, GI2, GI3), each the zone's brightest colour, 0-8 and
as a level. The program sets the zones once it has powered up: all three warm white (red 255, green
112, blue 56), so the strings come up at full.

**Outputs with no Williams number** go out as PinMAME lamps after the Williams game's, by lamp index
i (lamp number = column x 10 + row, i = 8 (column - 1) + row - 1, as for the Williams lamps): i 64-79
the cabinet bus's lamps 0-15 (lamps 91-98, 101-108), i 80-191 the RGB channels 0-111 at their level
(lamps 111-248: the GI zones', the toys' and the topper's colours), i 192-194 the J8 LED, i 195-197
J118. Mechs 0-9 are the topper commands' (0x61-0x6a) last arguments, mech 10 the flippers' strength.

Seen with `cgc_lptest`: at power-up the train runs reverse then forward and the mine motor runs (both
looking for home, which is not modelled); START fires the Ball Release (9, 62 ms); the left
slingshot's switch (51) fires its coil (10); the flipper buttons give power then hold (114: 47 for
44 ms, then 48 until released); every lamp but 85-87 moves in attract.

Program switches 88-95 are also the Saloon kit's: every input cycle the program overwrites them with
the USB Saloon's switch byte (`saloon_kit_io_pre_input_process`; 88 the door open, 89 the door
closed, 90 the spinner: WPC 11, 12, 23), whatever the PIC's UART said.

## Sound

The engine plays the original game's DCS sound itself: the DCS board's code, recompiled into the
program (`dcs_*_XXXX`, the ADSP addresses in the names), mixes its six channels (each sample x the
channel's volume, >> 16) and `dcs_frame_pre_wait_0049` writes the mix x a left and a right gain >> 9
into a ring buffer, which SDL's callback (`audio_callback`, `dcs_buffer_callback`) copies out
unchanged, 48 kHz 16-bit stereo, to `/dev/dsp`. The two gains are Chicago Gaming's fader
(`audio_fader`, from adjustment 261): 256 each at its centre, one side less when it moves, never
more. So the program writes half the DCS code's own level; the machine's amplifier makes that up.
PinMAME's DCS games play the DCS level itself, so the driver doubles the program's samples
(`CC_OUTPUT_GAIN`, clamped).

The level is the game's own volume, the Williams one: 0-31 in the game's area of the FRAM, byte 0x16C
(factory 12; at least 8 while adjustment 156 MIN. VOL. OVERRIDE is on: `get_volume`), sent to the DCS
code as 0x55 0xAA v ~v with v = 8 n + 7 (`sys_sound_volume`). The coin door's buttons change it only
while the door is open ("OPEN COIN DOOR TO USE BUTTONS."), as on the Williams game. A game's start with
`cgc_lptest --wav` on the same timeline, as the program writes it: volume 12 peaks at -33 to -38 dBFS
with the music at about -44; volume 31 is 14 dB louder (peaks about -23 dBFS); the driver's doubling
adds 6 dB to both. The start-up tone is the engine's own (`dcs_bong_slice`, a square wave), not DCS's
bong, so it does not compare with PinMAME's `cc_13`, which in `cgc_lptest` answers no switch at all.
The engine's adjustment 260 VOLUME (0-100, 50) is not read by any constant index in 1.15, and the
sound test's TEST VOLUME "does not affect gameplay volume".

## The Saloon

1.15 and 1.1.7 are "SALOON" builds: CGC's update kit (the Lyman Sheats code with a new Saloon mech
and a spinner) talks to the program over USB HID (`cc_usb_*`, "USB SALOON"). At start the program
tries `/dev/hidraw0`-17 (`z5_usbhid_populate_list`), keeps the device that reports VID 0x4313 PID
0x0224 and never looks again; with none it logs "NO USB SALOON FOUND". The door's motor, the board's
ten lamps (BART 1-5, SALOON GI, FLASH, copies of LOCK 1 and 2), the door's two switches and the
spinner travel only in that board's reports: nothing else in the program drives or reads them.

The model is that board, as `/dev/hidraw0` (`cgc_cc.h` describes its protocol): it answers the
program's 8 ms feature reports, scrambled by usbcp with the program's own tables, follows the door
commands (the door takes 350 ms either way, a guess) and the lamps, and answers with the door's status
and the switch byte. The driver hands the door out as solenoid 63 (on while it opens or stands open)
and mech 11 (its position), the lamps as i 198-207, and takes the spinner from WPC 23.

The spinner (`swd_saloon_kit_spinner`) scores only on a valid playfield (`sys_check_valid`: the game
state + 0x127, set by a switch flagged 0x4000 or 0x8000 in `hook_switch_table`, 17 for one), and on
both edges (flags 0xf8), so one pass counts twice. In a `cgc_lptest` game its audit (0x121 SPINNER)
did not reach the FRAM: `aud_chalk` sends it down its other branch (0x7f21c in 1.1.7), not followed.

Without the board the game still runs: it reaches attract mode and starts a game either way. What it does
depends on adjustment 26, **CODE** (FRAM 0xC34; 0-2, factory 2). Its value texts are message 0x165-0x167:
ORIGINAL, EXTENDED and UPDATE KIT (`name_codetype` through the program's message lookup,
`cgc_get_message`). With CODE 2 and no USB Saloon (`usbcp_check` fails), `game_gameloop` lays
"HARDWARE ERROR / SALOON MECH NOT FOUND / PLEASE CHECK CONNECTIONS" over the DMD every few seconds,
in attract and in play. With CODE 0 the message is gone. `is_saloon_broken` is 1 whenever the kit is
absent; only `hook_user_report` reads it. The game's play without the mech is not checked yet.
The rules follow the running copy of CODE (0x40fed8 + 0x1c in 1.15: `advance_rank` takes the Lyman
ranks above 0): without a working USB Saloon, `ccc_is_update_v2_valid` and `ccc_is_skill_2023` set
that copy to 1, so CODE 2 without the kit plays EXTENDED, with the banner. CODE 1 plays the same
without it; CODE 0 is the 1998 rules.

## PAD's rig, compared

David Vanderburgh's `pinball-asset-decryptor` (`tools/cgc_emu`, MIT, read at bcfe2c7c) runs the same
engine (1.13) under qemu-arm with an LD_PRELOAD shim. It replaces `z5_spi_packet_xfer`,
`z5_gpio_xfer` and `z5_spix` by name and reads the outputs from the engine's own state
(`z5_sol_get_logical`, `z5_flash_get`, lamp entries' +0x2e) rather than from the packet. Facts
checked against ours:
- Rest: the trough 32-35 a ball each, 31 clear (all five alike is OPTO TROUGH BAD), the poppers 41
  and 42 empty, 22 and 24 closed. `pin` has no input for 24 (`z5_sw_wms_to_cgc_map[20]` is -1), so
  nothing to set; the rest agree with this driver's opto rule for every switch.
- A ball in the Mine popper (41) or the Saloon popper (42) is kicked by coil 6 or 8.
- `bcd_clear` stores scores with STRD at 2-aligned addresses at every ball start; ARMv7 faults there
  and the BeagleBone's kernel fixes it up. dynarmic does the access as it is, so nothing is needed
  here (games score).
- No USB Saloon kit: SALOON MECH NOT FOUND, and play goes on (as here).
- Its rig left out the colour, sound, a window and the outputs' wire format; it also took the lamp
  state from an entry field, where this driver reads the packet the board would get.

## Visual Pinball

A Cactus Canyon table written for `cc_13` runs `ccr_115` with its own numbers. The VPW Cactus Canyon
v1.15 needs four changes:
- `cGameName = "ccr_115"`, and `B2ScGameName = "cc_13"` for the backglass;
- `LoadVPMALT "", "WPC.VBS", 3.60` instead of `LoadVPM`: `ccr_115` is only in VPX's PinMAME plugin
  library, and B2S.Server would start the stock VPinMAME, so PinMAME is the controller and B2S runs
  beside it;
- no bulb models for `ccr_115` (its `SolMask(1018..1028)` and `SolMask(1201..1205)`): the driver hands
  out the LED flashers' and the RGB GI's levels itself, and a bulb model would hold them at 0;
- `Table1_exit` stops B2S whenever it ran beside the controller (`B2SOnALT`).

Every switch it sets has a number in the remake but 24 (always closed), which the remake has no input
for. On a first start the game restores its factory settings and waits in its service menu until
Escape; with factory settings CODE is 2 (above): CODE 1 plays the same rules without the banner.

Beside the table, a `.nix` (Nixie) layout names the picture: it is a 1280x320 video display
(`ctrl://PinMAME/display?id=0`), which the stock 128x32 DMD layout does not take.

What the first games in VPX turned up, and how the driver answers it:
- `core.vbs` calls a `SolCallback` on only from half up. The program holds coils with sparse patterns
  (the Williams duty cycles gated by each coil's PWM), so coils are on while they had an on-time in
  the last 32 packets (8 for the flippers); the loop gates (flashers 4 and 5) are coils too. The
  motors are on while driven, whatever their duty.
- The drop targets latch: a ramped pulse on coils 2-5 raises one, flashers 12-15 knock it down
  (`duty_cycle_off`). Coils 2-5 read on from a raise to its knock-down, as the Williams game holds them.
- Adjustment 294 (factory 1) swaps the train's two PWM outputs (`z5_pfpwm_stuff`): the driver reads
  it from the FRAM (`cc_pinmame_adjustment`) and numbers the motors by the program's own entries.
- VPX's PinMAME plugin reads coils from libpinmame's plugin bus, which listed 33-44 only for the
  Williams and Stern systems: libpinmame now lists them for `GEN_CGC` (the Bart toy 33, hat 36, train
  37/38), through `hw.getSol`.
- Each cabinet flipper button closes two switches: 116 and 118 follow 112 and 114, or the test report
  asks to check F6 and F8.
- The program draws its next picture into the buffer on screen (`dmd_draw_16th`, `drm_flip`'s
  rotation), so the device copies a picture as it goes up (SETCRTC) and PinMAME shows the copy.

`cgc_lptest --mech` runs a table's mechs as `core.vbs` hands them over: the VPW table's train is
`2:0x22:38:37:570:613:72,0,0,0/71,-14,3,0`, its mine `1:0x04:17:0:100:49:77,0,1,0/78,-8,2,0`. With
them the train runs end to end at power-up, and three completed centre ramps (82, then 84: C RAMP
MAKE) start Polly Peril. The game's switch alarm counters (the FRAM's game area + 0x4f, by the
Williams switch's internal number; flippers + 0x98) show which switches it has seen: 0 is never.

## Not done yet

- A whole game in the test tool: the counting trough serves and the slingshot answers, but the
  ball stays in its skill-shot phase after the plunge (a skill-shot switch, not modelled). The
  mechs (train, mine, Bart toy) have no position switches modelled.
- WMS lamps 85-87 have no output on the remake.
- The PIC's query answers (firmware V1.4, its build date) are made up; the bytes the program sends
  out of the PIC's UART (command 0x12) go nowhere; the topper, J8, J118 and the LED controller (0x51,
  0x53) are handed out, not modelled.
- The converted table has not run in VPX: VPX's library needs a build with this driver.
- 1.01 (stripped).

## 1.1.7

Lyman Sheats' Complete Upgrade, "1.1.7 SALOON" (`ccr_117`), runs on CGC OS 2026.08.31 (Buildroot,
glibc 2.39) with the game at `/opt/pin`, stripped and loaded at its link addresses. Same Z5 engine
and devices as 1.15; the adjustments (FRAM 0xC00 + 2n), audits and I/O maps are unchanged, and the
copy-protection key and the usbcp tables are the same bytes (here at 0x10aad8, and at 0x1090c0 and
0x109250). It needs what 1.15
did not: `statx` and the 64-bit time calls, `libgcc_s.so.1` in the set (glibc's `pthread_exit` loads
it), and DRM page flips with their flip events. CODE defaults to 2 (UPDATE KIT), so without the
Saloon board it shows SALOON MECH NOT FOUND; with the model it does not.
