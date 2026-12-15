# VPMUnleashed ROM Builder

One tool that makes a PinMAME ROM set for VPMUnleashed from the game's software for your machine, which you
obtain yourself. Nothing in the software is changed. Windows 10 or 11 (it runs on Windows PowerShell,
part of Windows). It is also published on its own as
[VPMU ROM Builder](https://github.com/VPMUnleashed/vpmu-rom-builder).

## Use

Double-click `Build ROM set.cmd`, then choose the game's software or drop it on the window (or drop
it on `Build ROM set.cmd` itself). The builder:

1. recognises the machine and the code version, and names the set;
2. reads what the set needs straight out of the file (no temporary copy of a whole card);
3. writes `<set>.zip`, stored rather than compressed, so PinMAME maps its files in place (a ZIP64 zip
   when it is over 4 GB);
4. checks every ROM in it against the set's CRCs.

Put the zip in PinMAME's `roms` folder (for Visual Pinball X: `VPinMAME\roms`). By default the
builder writes there itself when it finds VPX's PinMAME plugin; you can choose another folder, or
drop one on "Save the set in".

### A folder of software

Choose a folder ("Folder...", or drop it on the window) to make a set from each game's software in
it and its subfolders, one at a time. A set already in the output folder is kept, a code version
with no set yet is passed over, and the end lists what each file gave.

Pause holds a build where it is until Resume; Stop ends it. A folder's build that was stopped, or
whose window was closed or whose machine went off, goes on where it left off: build the same folder
into the same output folder again and answer Yes. Until the build ends, the builder keeps a small
record of the files it has finished in `%LOCALAPPDATA%\PinMAME ROM set builder\runs`.

### From a command line

```
powershell -NoProfile -ExecutionPolicy Bypass -File "Build-RomSet.ps1" -Image <file or folder> -OutDir <folder> [-Continue]
```

`-Continue` goes on with a folder's build that did not finish. A `.7z` file needs
[7-Zip](https://www.7-zip.org) installed.

## What it makes

| Machines | What to give it |
|---|---|
| Stern SPIKE 2: the sets in VPMUnleashed's README | the game's SD card image (`.sdcard.raw.zip`, or the `.sdcard.raw` in it) |
| Chicago Gaming: Pulp Fiction (`pulpf_102`), Cactus Canyon (`ccr_115`; 1.1.7 `ccr_117`), Medieval Madness (`mmr_300`), Attack From Mars (`afmr_100`), Monster Bash (`mbr_103`) | the game's software for the machine (a `.7z`; Cactus Canyon 1.1.7's is a `.zip`, read through 7-Zip), the card image in it, or a dump of the machine's eMMC |
| FunHouse 2.0 / Rudy's Nightmare (`fh2_11`) | the kit's SD card image (`sdcard10.zip`) and its two game packages (`pinball-fh2-10.code`, `pinball-fh2-1010_1.code`): any one, the others are found beside it |
| Whirlwind: Total Chaos (`whirltc_070`) | the kit's SD card image (`sdcard11.zip`) and its game package (`pinball-ww-070.code`): either one, the other is found beside it |
| Tales of the Arabian Nights, Pedretti Gaming's remake (`totanr_0992`) | the machine's SD card image, or the zip it comes in: code 0.9.92 |
| Stern SPIKE 1: the sets PinMAME supports | the SD card image (`.iso.zip`, `.iso`), a card dump (`.bin`, `.img`, `.7z`), or the update package (`.spk`) |

A single SPIKE 2 card of a code version VPMUnleashed has no set for still gives a zip, named after its game
folder, but VPMUnleashed will not run it.

`Make-Spike1RomDef.ps1` is for developers: it writes a SPIKE 1 set's PinMAME definition from a built set.

Never share a set: it is the makers' software.
