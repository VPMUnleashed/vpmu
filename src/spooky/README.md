# Spooky Pinball: Evil Dead

Evil Dead (2025) is a Unity 2022.3.6f1 program, all of it managed code, on a PC with Spooky's Warden board on a
serial line. VPMU runs the program as it is and models the board.

    game (vpmu_unity.exe)  <- the board's serial line ->  spooky_warden  <->  src/wpc/spooky.c  <->  PinMAME, the table

- `spooky_warden` - the board: switches, coils, the 129 LEDs, servos, the hand's stepper, and what it does on its own
  (flippers, slings, pops). A C++ port of Pinball Asset Decryptor's `spkwarden.py` (MIT, THIRD_PARTY_NOTICES.md),
  without three of its habits: it answers opcode 183, keeps a button pressed again within 120 ms, and follows a
  flipper's end of stroke in 15 ms.
- `spooky_machine` - starts the game in a process of its own, on a desktop nobody sees, and carries the board's line,
  the picture and the sound. `spooky_machine_win.cpp` is Windows; there is no other yet.
- `spooky_player` (`vpmu_unity.exe`) - the game's process. It loads the set's `UnityPlayer.dll`, gives the game its
  folders and its board (`COM5`, which the game opens on Windows), and takes the picture as it is shown and the sound
  as it is played. The game never reaches the PC's own serial ports, window or sound device.
- `spooky_pinmame` - the C contract with the driver.

## The set

`roms/evildead_261030/`, a folder: `uptest/` (the game under the Windows player of its Unity version, with that
player's base libraries) and `assets/` (films, sounds, light shows). Settings, audits and scores are the game's own
files, in `nvram/evildead_261030/`. The game takes about 70 s to load.

## Numbers

All the game's own; `src/wpc/spooky.c` and `scripts/spooky/spooky.vbs` list them. The GROOVY drops, 45-50, are the one
thing turned round: their switches are made while a target stands, and PinMAME has them closed while it is down.

## Checking it

- `spooky_warden_test` compares the board with `spkwarden.py` over random traffic (300 of 300 seeds agree).
- `spooky_lptest` runs the game without PinMAME; `cgc_lptest` runs it through the library, as a table does.
- The game's service menu (Menu 91 twice) has a switch test that names each switch and shows it on the playfield:
  every switch pressed through the library shows under its number there. Its light, coil and servo tests do the same
  for the outputs.

Not measured on a machine: how fast the LEDs blink, and how long a coil pulse is held for the table (80 ms).
