@echo off
rem Opens the ROM set builder. Drop the game's software for your machine on this file to fill it
rem in: Stern's Spike 1 .iso.zip or .iso, a card dump (.bin, .img, or a .7z, which needs 7-Zip) or
rem a .spk; Stern's Spike 2 .sdcard.raw.zip; FunHouse 2.0's files (sdcard10.zip and the two .code
rem packages) or Whirlwind: Total Chaos's (sdcard11.zip and its .code package): one of them will do
rem when the others are beside it; Pedretti's Tales of the Arabian Nights' card image, or its zip; or
rem the software of Chicago Gaming's Pulp Fiction, Cactus Canyon, Medieval Madness, Attack From Mars
rem or Monster Bash (a .7z needs 7-Zip), the card image in it, or a dump of the machine's eMMC.
rem Or drop a folder: a set is built from each game's software in it and its subfolders, one at a
rem time, and a set already in the output folder is kept.
powershell.exe -NoProfile -ExecutionPolicy Bypass -STA -File "%~dp0Build-RomSet.ps1" -Gui %*
