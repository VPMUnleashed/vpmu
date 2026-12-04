# VPMUnleashed ROM Builder

One tool that makes a PinMAME ROM set for VPMUnleashed from the game's software for your machine, which you
obtain yourself. Nothing in the software is changed. Windows 10 or 11 (it runs on Windows PowerShell,
part of Windows).

## Use

Drop the game's software on `Build ROM set.cmd`, or double-click it and choose the file. The builder:

1. recognises the machine and the code version, and names the set;
2. reads what the set needs straight out of the file (no temporary copy of a whole card);
3. writes `<set>.zip`, stored rather than compressed, so PinMAME maps its files in place (a ZIP64 zip
   when it is over 4 GB);
4. checks every ROM in it against the set's CRCs.

Put the zip in PinMAME's `roms` folder (for Visual Pinball X: `VPinMAME\roms`). By default the
builder writes there itself when it finds VPX's PinMAME plugin; you can choose another folder.

From a command line:

```
powershell -NoProfile -ExecutionPolicy Bypass -File "Build-RomSet.ps1" -Image <file> -OutDir <folder>
```

A `.7z` file needs [7-Zip](https://www.7-zip.org) installed.

## What it makes

| Machines | What to give it |
|---|---|
| Stern SPIKE 2: the sets in VPMUnleashed's README | the game's SD card image (`.sdcard.raw.zip`, or the `.sdcard.raw` in it) |
| Chicago Gaming: Pulp Fiction (`pulpf_102`), Cactus Canyon (`ccr_115`), Medieval Madness (`mmr_300`), Attack From Mars (`afmr_100`), Monster Bash (`mbr_103`) | the game's software for the machine (a `.7z`), the card image in it, or a dump of the machine's eMMC |
| FunHouse 2.0 / Rudy's Nightmare (`fh2_11`) | the kit's SD card image (`sdcard10.zip`) and its two game packages (`pinball-fh2-10.code`, `pinball-fh2-1010_1.code`): any one, the others are found beside it |
| Stern SPIKE 1: the sets PinMAME supports | the SD card image (`.iso.zip`, `.iso`), a card dump (`.bin`, `.img`, `.7z`), or the update package (`.spk`) |

A SPIKE 2 card of a code version VPMUnleashed has no set for still gives a zip, named after its game folder,
but VPMUnleashed will not run it.

`Make-Spike1RomDef.ps1` is for developers: it writes a SPIKE 1 set's PinMAME definition from a built set.

Never share a set: it is the makers' software.
