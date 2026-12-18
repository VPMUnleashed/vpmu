<#
.SYNOPSIS
  Builds a PinMAME ROM set from the game's software for your machine: Stern Spike 1, Stern Spike 2,
  FunHouse 2.0, Whirlwind: Total Chaos or Tales of the Arabian Nights (Pedretti), or Chicago
  Gaming's Pulp Fiction, Cactus Canyon, Medieval Madness, Attack From Mars or Monster Bash. You
  obtain the software yourself; nothing in it is changed.

.DESCRIPTION
  Each Spike 1 code version comes as an SD-card image, <title>-<version>.iso.zip, or for some
  titles (Heavy Metal) only as an update package, <title>-<version>.spk. The image holds
  an MBR with an extended partition; one of its ext3 partitions carries the game folder (the
  program, image.bin, lcdinsert.bin when the title has an LCD insert, and the node board
  firmware). The package holds the same folder as one of its groups (WWE's, an older one, behind
  its installer). PinMAME's ROM set is that
  folder as a zip, named after the set. The two titles on Stern's earlier ELG framework
  (Transformers The Pin, Avengers The Pin) keep theirs in the root file system instead,
  /usr/local/games/<name>-elg: the programs and their sounds folder, which the set holds as the
  program the machine runs and the sounds' WAV files.

  This script reads the image straight out of the .iso.zip - no 3.7 GB temporary copy - in a few
  forward passes, or the files straight out of the .spk, writes <set>.zip (stored, not
  compressed, so PinMAME maps image.bin quickly) and checks every file against the set's CRCs. A
  card dump in a .7z (Avengers The Pin's) it reads through 7-Zip, which has to be installed.

  Each Spike 2 code version comes as an SD-card image too,
  <title>-<version>.Release.<n>G.sdcard.raw.zip: an 8, 16 or 32 GB card. Its boot partition (FAT)
  holds the kernel, zImage; its root partition (ext3) Stern's Linux; its games partition (ext4)
  the game folder - the program, conagent, the node board firmware, image.bin and the assets the
  game shows and plays. PinMAME's set is that folder with its subfolders, the root partition's
  files the program loads (under root/...) and the kernel as boot/zImage, which the game checks
  while it stands idle, in one zip named after the set. The card is read straight out of the
  .sdcard.raw.zip as well - no 8 to 32 GB temporary copy: its file systems whole up front (every
  inode in use, then every directory), so that the folder's deep tree costs no pass per level, then
  one pass to copy. The zip is stored like the others, a ZIP64 zip when it is over 4 GB, and its
  ROMs (the folder's small top-level files and the root partition's) are checked against the set's
  CRCs. A code version PinMAME has no set for yet still gives a zip, named after its folder.

  FunHouse 2.0 / Rudy's Nightmare (Pedretti's kit; set fh2_11) is built from three files: the
  kit's factory SD card image, sdcard10.zip, and the 1.0 and 1.1 game packages,
  pinball-fh2-10.code and pinball-fh2-1010_1.code. Name one of them and the others are looked for
  beside it under those names; or name all three. The set is the machine's files, each under root/
  at its path there: from the card's root file system (ext4) the dynamic linker, the libraries the
  game loads and /opt/os.txt, their links followed; from the packages, the full one first and the
  update over it, update/pinball/* at /opt (the program /opt/pinterface and its assets), the two
  sound packs at /mnt and the WPC emulation board's firmware, which holds the 1990 game's ROM. The
  program and the dynamic linker are checked against the set's CRCs, and the firmware for that
  ROM. The card image and the packages are read as they are: no temporary copy.

  Whirlwind: Total Chaos (Pedretti's second kit; set whirltc_070) is built the same way from two
  files: the kit's factory SD card image, sdcard11.zip, and the 0.70 game package,
  pinball-ww-070.code. Name one of them and the other is looked for beside it under that name. From
  the card come the same libraries; from the package update/pinball/* at /opt, the kit's sounds, a
  folder of WAV files, at /mnt/audio, the 1990 game's sound pack at /mnt, and the emulation board's
  firmware. The set plays Total Chaos; the 1990 game is PinMAME's whirl_l3.

  Pulp Fiction (Chicago Gaming; set pulpf_102) is built from the game's software for the machine,
  code 1.02: an SD card image (often in a .7z) that holds the machine's eMMC image as a file,
  emmc.img, with the game's root file system (ext4) in it. The set is the program, its PRU
  firmware, the dynamic linker, the libraries and the ALSA configuration it reads, and every sound
  bank, each under root/ at its path on the machine, links followed. The image in the file in the
  card is read where it lies, through 7-Zip for a .7z (installed, as for a .7z card dump),
  straight from the card image, or from a dump of the machine's eMMC. No temporary copy. The ROMs
  are checked against the set's CRCs. Each pass through a .7z unpacks it again, so a build from
  one takes several minutes.

  Cactus Canyon (Chicago Gaming's remake; set ccr_115) is built the same way from the game's
  software for the machine, code 1.15 ("1.1.5 SALOON"), the card image in it, or a dump of the
  machine's eMMC. Its eMMC image's root file system (the first partition) holds the game in
  /home/debian/pin: the set is the program, the dynamic linker, /etc/ld.so.cache, every library
  the program loads and the ALSA configuration, each under root/ at its path, and every file in
  the game's data folder, ccdata (art, fonts, the encrypted libraries and sound samples, the
  Williams ROMs). The ROMs are checked against the set's CRCs. Code 1.01's software is read but
  has no set yet: its program does not match.

  Cactus Canyon 1.1.7 ("1.1.7 SALOON", Lyman Sheats' Complete Upgrade; set ccr_117) is built the
  same way from the game's software for the machine (a .zip, compressed with Deflate64, which
  this script reads through 7-Zip, as a .7z), the card image in it, or a dump of the machine's
  eMMC. Its card keeps the eMMC image in its own root file system, /opt/pinstall/emmc.img; the
  eMMC image's root file system holds the game in /opt/pin. The set is
  the program, the dynamic linker, libgcc_s, the libraries the program loads and the ALSA
  configuration, each under root/ at its path, and every file in ccdata. Code 1.1.6's software is
  read but has no set: its program does not match.

  Chicago Gaming's WPC remakes - Medieval Madness (set mmr_300, code 3.0.0), Attack From Mars
  (afmr_100, 1.0) and Monster Bash (mbr_103, 1.0.3 B6) - are built the same way from the game's
  software for the machine, the card image in it, or a dump of the machine's eMMC. The game is
  /home/debian/emumm in the eMMC image's root file system: the set is the program, the dynamic
  linker, /etc/ld.so.cache, every library the program loads, the ALSA configuration, its settings
  files and the Williams ROM as ROMs, and every file in the game folder (art, sounds, logos) and in
  /home/data, but the start-up scripts and notes.

  Tales of the Arabian Nights (Pedretti's remake of the 1996 game; set totanr_0992, the game's
  version 0.9.92) is built from the machine's SD card image (a Raspberry Pi's), or the zip it comes
  in. The set is the files the game loads, each under root/ at its path on the machine, from the
  card's root file system (ext4): the program and its data in /home/pi/pp, the dynamic linker and
  the libraries, their links followed. Nothing else of the card is read. Every file is checked
  against the set's sizes and CRCs. The image is read where it lies: no temporary copy.

  Which machine a file is for, its name says first: FunHouse 2.0's and Whirlwind: Total Chaos's by
  their names, a Spike 2 card is a .sdcard.raw.zip (or the .sdcard.raw inside it), a Chicago
  Gaming game by the game's name, on the file or on the card image inside a .7z; anything else is
  taken for Spike 1's. A Spike 2 card under another name is known by its game folder, and an image
  that holds no Spike 1 game (an eMMC dump, Chicago Gaming's software under another name, or Tales
  of the Arabian Nights' card) is looked through for Pulp Fiction's, then Cactus Canyon's (1.15's,
  then 1.1.7's), then the WPC remakes', then Tales of the Arabian Nights'.

  Without -Image it opens a window. Start it with "Build ROM set.cmd", or drop the game's software
  (the .iso.zip, card dump, .spk, .sdcard.raw.zip, .7z or card image - or a Pedretti kit's files)
  onto that file or onto the window. The window can pause a build (Pause, Resume) and stop it.

  Given a folder instead, it builds a set from each game's software in the folder and its
  subfolders, one at a time: the .iso.zip, .sdcard.raw.zip and .spk files; the .iso, .img, .bin
  and .raw files that are whole card or eMMC images (they start with a partition table, which a
  partition image or a game's own image.bin does not); each .7z whose largest file is such an
  image, and each .zip whose largest file is a .img, .iso or .raw card image (Cactus Canyon
  1.1.7's software, Tales of the Arabian Nights' card; not a set's zip); and FunHouse 2.0's and
  Whirlwind: Total Chaos's files, each game's once for a folder. A set already in the output folder
  is kept, so the same game found twice is built once and a stopped run can be started again; a
  code version PinMAME has no set for yet is passed over. The end lists what each file gave. Until
  it ends, it keeps a record of the files it has finished (in %LOCALAPPDATA%\PinMAME ROM set
  builder\runs), so that a stopped build can go on where it left off: -Continue, or Yes when the
  window asks.

.PARAMETER Image
  Stern's .iso.zip, the .iso inside it, a raw dump of a card (.bin or .img, as Spider-Man's, or a
  .7z holding one, as Avengers The Pin's), or Stern's .spk. For Spike 2, Stern's .sdcard.raw.zip
  or the .sdcard.raw inside it. For FunHouse 2.0, any of its three files, or all of them separated
  by ';'; for Whirlwind: Total Chaos, either of its two. For Tales of the Arabian Nights, the
  machine's SD card image, or the zip it comes in. For Pulp Fiction, Cactus Canyon and the WPC
  remakes, the game's software for the machine (a .7z, which needs 7-Zip), the card image in it,
  or a dump of the machine's eMMC.
  Or a folder: the sets of all the game's software in it and its subfolders (see above).

.PARAMETER OutDir
  Where <set>.zip goes. Default: the roms folder of VPX's PinMAME plugin (PinMAMEPath in the
  VPinballX.ini of VPX 10.9 or newer), else the folder of the image (or the folder given).

.PARAMETER Continue
  With a folder: go on where the earlier build of the same folder into the same output folder left
  off, if it did not finish (Ctrl+C, the window's Stop, the machine off); the files it finished are
  not read again. Without it, a folder's build starts over (a set already in the output folder is
  still kept).
#>
param(
  [string]$Image,
  [string]$OutDir,
  [switch]$Gui,
  [switch]$Continue
)

$ErrorActionPreference = 'Stop'

# Every download named: -Image, which may hold several separated by ';', and the further files
# dropped on "Build ROM set.cmd", which arrive as the arguments after it
$inputs = @()
if ($Image) { $inputs += $Image }
if ($OutDir -and (Test-Path -LiteralPath $OutDir -PathType Leaf)) { $inputs += $OutDir; $OutDir = '' }
foreach ($more in $args) { if ($more -and (Test-Path -LiteralPath $more -PathType Leaf)) { $inputs += $more } }
$Image = $inputs -join ';'

# The C# below targets Windows PowerShell's .NET Framework (part of every Windows 10 and 11);
# PowerShell 7 hands over to it
if ($PSVersionTable.PSEdition -eq 'Core') {
  $relay = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-STA', '-File', $PSCommandPath)
  if ($Image) { $relay += @('-Image', $Image) }
  if ($OutDir) { $relay += @('-OutDir', $OutDir) }
  if ($Gui) { $relay += '-Gui' }
  if ($Continue) { $relay += '-Continue' }
  & "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" @relay
  exit $LASTEXITCODE
}

$source = @'
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.IO.Compression;
using System.Text;
using System.Threading;
using System.Windows.Forms;

namespace PinmameRomSet
{
	// The sets PinMAME knows: the game folder each comes from, and its files
	public class KnownFile { public string Name; public long Size; public uint Crc; public KnownFile(string n, long s, uint c) { Name = n; Size = s; Crc = c; } }
	public class KnownSet
	{
		public string Set, Folder, Title;
		public KnownFile[] Files;
		// The set's LCD clips are encrypted, and the key is not in the set: the user adds <set>.txt
		public bool VideoKey;
		public static readonly KnownSet[] All = new KnownSet[] {
			new KnownSet { Set = "gbust_117h", Folder = "ghostbusters_le", Title = "Ghostbusters LE 1.17.0", Files = new KnownFile[] {
				new KnownFile("game", 0x006c311a, 0x0b6958ba),
				new KnownFile("image.bin", 0x462dcb94, 0x26796bf5),
				new KnownFile("accbridgenode-LPC1313-0_52_0.hex", 0x0000527e, 0xc4a99441),
				new KnownFile("coil4node-LPC1112_101-0_52_0.hex", 0x00008543, 0x98264c96),
				new KnownFile("coil4node-LPC1112_201-0_52_0.hex", 0x00008543, 0x41a33f10),
				new KnownFile("coil4node-LPC1313-0_52_0.hex", 0x0000df1e, 0x42b641b3),
				new KnownFile("lcdinsert.bin", 0x0122a020, 0xe77842db),
				new KnownFile("lcdnode-LPC1113_302-0_52_0.hex", 0x0000b6fa, 0x118be40f),
				new KnownFile("netbridge-LPC1313-0_52_0.hex", 0x0000f53c, 0x29323686),
				new KnownFile("node4-LPC1124_303-0_52_0.hex", 0x000065d4, 0x13217fb3),
				new KnownFile("nodebusanalyzer-LPC1313-0_52_0.hex", 0x0000546d, 0x69c0666c),
				new KnownFile("pinnode-LPC1112_101-0_52_0.hex", 0x00007fc8, 0x9f0f6f3f),
				new KnownFile("pinnode-LPC1112_201-0_52_0.hex", 0x00008005, 0xa2bc8685),
				new KnownFile("pinnode-LPC1313-0_52_0.hex", 0x0000ea4e, 0xac00f191),
				new KnownFile("ws2812node-LPC1313-0_52_0.hex", 0x00008676, 0xd0008f92) } },
			new KnownSet { Set = "gbust_117", Folder = "ghostbusters_pro", Title = "Ghostbusters Pro 1.17.0", Files = new KnownFile[] {
				new KnownFile("game", 0x006bb00f, 0x19aec4a4),
				new KnownFile("image.bin", 0x462dcb94, 0x26796bf5),
				new KnownFile("accbridgenode-LPC1313-0_52_0.hex", 0x0000527e, 0xc4a99441),
				new KnownFile("coil4node-LPC1112_101-0_52_0.hex", 0x00008543, 0x98264c96),
				new KnownFile("coil4node-LPC1112_201-0_52_0.hex", 0x00008543, 0x41a33f10),
				new KnownFile("coil4node-LPC1313-0_52_0.hex", 0x0000df1e, 0x42b641b3),
				new KnownFile("lcdnode-LPC1113_302-0_52_0.hex", 0x0000b6fa, 0x118be40f),
				new KnownFile("netbridge-LPC1313-0_52_0.hex", 0x0000f53c, 0x29323686),
				new KnownFile("node4-LPC1124_303-0_52_0.hex", 0x000065d4, 0x13217fb3),
				new KnownFile("nodebusanalyzer-LPC1313-0_52_0.hex", 0x0000546d, 0x69c0666c),
				new KnownFile("pinnode-LPC1112_101-0_52_0.hex", 0x00007fc8, 0x9f0f6f3f),
				new KnownFile("pinnode-LPC1112_201-0_52_0.hex", 0x00008005, 0xa2bc8685),
				new KnownFile("pinnode-LPC1313-0_52_0.hex", 0x0000ea4e, 0xac00f191),
				new KnownFile("ws2812node-LPC1313-0_52_0.hex", 0x00008676, 0xd0008f92) } },
			new KnownSet { Set = "wnbjm_155", Folder = "WN", Title = "Whoa Nellie! Big Juicy Melons 1.55.0", Files = new KnownFile[] {
				new KnownFile("game", 0x004115ac, 0x67df0775),
				new KnownFile("image.bin", 0x10756444, 0x9c10415b),
				new KnownFile("coil4node-LPC1112_101-0_28_0.hex", 0x00008487, 0x29d48577),
				new KnownFile("coil4node-LPC1112_201-0_28_0.hex", 0x00008487, 0x19aac926),
				new KnownFile("coil4node-LPC1313-0_28_0.hex", 0x0000c23a, 0xe019995b),
				new KnownFile("lcdnode-LPC1113_302-0_28_0.hex", 0x0000b484, 0xd139cac7),
				new KnownFile("pinnode-LPC1112_101-0_28_0.hex", 0x00007f1c, 0x83ca12dc),
				new KnownFile("pinnode-LPC1112_201-0_28_0.hex", 0x00007f66, 0xcee92fdc),
				new KnownFile("pinnode-LPC1313-0_28_0.hex", 0x0000c859, 0x18c17d1d),
				new KnownFile("ws2812node-LPC1313-0_28_0.hex", 0x00005590, 0x921dc0f7) } },
			new KnownSet { Set = "primus_104", Folder = "primus", Title = "Primus 1.04.0", Files = new KnownFile[] {
				new KnownFile("game", 0x0031d639, 0x1b2c923f),
				new KnownFile("image.bin", 0x51f04419, 0x9624fe73),
				new KnownFile("coil4node-LPC1112_101-0_65_0.hex", 0x00008784, 0x5cf26603),
				new KnownFile("coil4node-LPC1112_201-0_65_0.hex", 0x00008784, 0x01df5e4e),
				new KnownFile("coil4node-LPC1313-0_65_0.hex", 0x0000ecf5, 0xb3cdd9dd),
				new KnownFile("lcdnode-LPC1113_302-0_65_0.hex", 0x0000b494, 0x942bfb68),
				new KnownFile("node4-LPC1124_303-0_65_0.hex", 0x00009e0c, 0xc2b65552),
				new KnownFile("pinnode-LPC1112_101-0_65_0.hex", 0x00008784, 0x7a6e95cb),
				new KnownFile("pinnode-LPC1112_201-0_65_0.hex", 0x00008784, 0x2750e06e),
				new KnownFile("pinnode-LPC1313-0_65_0.hex", 0x0000f839, 0xe2a0e340),
				new KnownFile("ws2812node-LPC1313-0_65_0.hex", 0x00007c40, 0xbd35e05d) } },
			new KnownSet { Set = "primus_103", Folder = "primus", Title = "Primus 1.03.0", Files = new KnownFile[] {
				new KnownFile("game", 0x0041372a, 0x017178e5),
				new KnownFile("image.bin", 0x2a06f114, 0xcb499566),
				new KnownFile("coil4node-LPC1112_101-0_28_0.hex", 0x00008487, 0x29d48577),
				new KnownFile("coil4node-LPC1112_201-0_28_0.hex", 0x00008487, 0x19aac926),
				new KnownFile("coil4node-LPC1313-0_28_0.hex", 0x0000c23a, 0xe019995b),
				new KnownFile("lcdnode-LPC1113_302-0_28_0.hex", 0x0000b484, 0xd139cac7),
				new KnownFile("pinnode-LPC1112_101-0_28_0.hex", 0x00007f1c, 0x83ca12dc),
				new KnownFile("pinnode-LPC1112_201-0_28_0.hex", 0x00007f66, 0xcee92fdc),
				new KnownFile("pinnode-LPC1313-0_28_0.hex", 0x0000c859, 0x18c17d1d),
				new KnownFile("ws2812node-LPC1313-0_28_0.hex", 0x00005590, 0x921dc0f7) } },
			new KnownSet { Set = "pabst_102", Folder = "can_crusher", Title = "Pabst Can Crusher 1.02.0", Files = new KnownFile[] {
				new KnownFile("game", 0x0031cf21, 0x585a5aa6),
				new KnownFile("image.bin", 0x5e0b7a80, 0x8f789f02),
				new KnownFile("coil4node-LPC1112_101-0_65_0.hex", 0x00008784, 0x9c383348),
				new KnownFile("coil4node-LPC1112_201-0_65_0.hex", 0x00008784, 0x7163c0ca),
				new KnownFile("coil4node-LPC1313-0_65_0.hex", 0x0000ecf5, 0x1272e04c),
				new KnownFile("lcdnode-LPC1113_302-0_65_0.hex", 0x0000b494, 0xcd35475a),
				new KnownFile("node4-LPC1124_303-0_65_0.hex", 0x00009e0c, 0x21eeaef9),
				new KnownFile("pinnode-LPC1112_101-0_65_0.hex", 0x00008784, 0x26ebd38b),
				new KnownFile("pinnode-LPC1112_201-0_65_0.hex", 0x00008784, 0xd4480ab6),
				new KnownFile("pinnode-LPC1313-0_65_0.hex", 0x0000f839, 0x8a61f24d),
				new KnownFile("ws2812node-LPC1313-0_65_0.hex", 0x00007c40, 0x766afd83) } },
			new KnownSet { Set = "pabst_101", Folder = "can_crusher", Title = "Pabst Can Crusher 1.01.0", Files = new KnownFile[] {
				new KnownFile("game", 0x004122e1, 0x0a114c42),
				new KnownFile("image.bin", 0x398fd2c4, 0x424bb457),
				new KnownFile("coil4node-LPC1112_101-0_28_0.hex", 0x00008487, 0x29d48577),
				new KnownFile("coil4node-LPC1112_201-0_28_0.hex", 0x00008487, 0x19aac926),
				new KnownFile("coil4node-LPC1313-0_28_0.hex", 0x0000c23a, 0xe019995b),
				new KnownFile("lcdnode-LPC1113_302-0_28_0.hex", 0x0000b484, 0xd139cac7),
				new KnownFile("pinnode-LPC1112_101-0_28_0.hex", 0x00007f1c, 0x83ca12dc),
				new KnownFile("pinnode-LPC1112_201-0_28_0.hex", 0x00007f66, 0xcee92fdc),
				new KnownFile("pinnode-LPC1313-0_28_0.hex", 0x0000c859, 0x18c17d1d),
				new KnownFile("ws2812node-LPC1313-0_28_0.hex", 0x00005590, 0x921dc0f7) } },
			new KnownSet { Set = "got_137h", Folder = "GOT_LE", Title = "Game of Thrones LE 1.37.0", Files = new KnownFile[] {
				new KnownFile("game", 0x005fa263, 0xbd9d74e9),
				new KnownFile("image.bin", 0x2ec129dc, 0x8dbe0aa4),
				new KnownFile("accbridgenode-LPC1313-0_49_0.hex", 0x0000529b, 0x5f3ae3d6),
				new KnownFile("coil4node-LPC1112_101-0_49_0.hex", 0x00008595, 0x6f4a25ae),
				new KnownFile("coil4node-LPC1112_201-0_49_0.hex", 0x00008595, 0x43f9bc24),
				new KnownFile("coil4node-LPC1313-0_49_0.hex", 0x0000d28b, 0x551c8bb3),
				new KnownFile("lcdnode-LPC1113_302-0_49_0.hex", 0x0000b70a, 0x762a4010),
				new KnownFile("netbridge-LPC1313-0_49_0.hex", 0x0000e89c, 0x0179e13b),
				new KnownFile("nodebusanalyzer-LPC1313-0_49_0.hex", 0x0000548a, 0x7925a13c),
				new KnownFile("pinnode-LPC1112_101-0_49_0.hex", 0x0000801a, 0x66b91e74),
				new KnownFile("pinnode-LPC1112_201-0_49_0.hex", 0x00008057, 0x42ca3b82),
				new KnownFile("pinnode-LPC1313-0_49_0.hex", 0x0000ddae, 0xa31b7afa),
				new KnownFile("ws2812node-LPC1313-0_49_0.hex", 0x0000777d, 0x00f38c82) } },
			new KnownSet { Set = "got_137", Folder = "GOT", Title = "Game of Thrones Pro 1.37.0", Files = new KnownFile[] {
				new KnownFile("game", 0x005e6954, 0x8e5d0f49),
				new KnownFile("image.bin", 0x2ec129dc, 0x8dbe0aa4),
				new KnownFile("accbridgenode-LPC1313-0_49_0.hex", 0x0000529b, 0x5f3ae3d6),
				new KnownFile("coil4node-LPC1112_101-0_49_0.hex", 0x00008595, 0x6f4a25ae),
				new KnownFile("coil4node-LPC1112_201-0_49_0.hex", 0x00008595, 0x43f9bc24),
				new KnownFile("coil4node-LPC1313-0_49_0.hex", 0x0000d28b, 0x551c8bb3),
				new KnownFile("lcdnode-LPC1113_302-0_49_0.hex", 0x0000b70a, 0x762a4010),
				new KnownFile("netbridge-LPC1313-0_49_0.hex", 0x0000e89c, 0x0179e13b),
				new KnownFile("nodebusanalyzer-LPC1313-0_49_0.hex", 0x0000548a, 0x7925a13c),
				new KnownFile("pinnode-LPC1112_101-0_49_0.hex", 0x0000801a, 0x66b91e74),
				new KnownFile("pinnode-LPC1112_201-0_49_0.hex", 0x00008057, 0x42ca3b82),
				new KnownFile("pinnode-LPC1313-0_49_0.hex", 0x0000ddae, 0xa31b7afa),
				new KnownFile("ws2812node-LPC1313-0_49_0.hex", 0x0000777d, 0x00f38c82) } },
			new KnownSet { Set = "kiss15_141h", Folder = "KISS_LE", Title = "KISS LE 1.41.0", Files = new KnownFile[] {
				new KnownFile("game", 0x004ee9ca, 0x1c55a059),
				new KnownFile("image.bin", 0x3e8f02ec, 0xd96ccf4c),
				new KnownFile("coil4node-LPC1112_101-0_28_0.hex", 0x00008487, 0x29d48577),
				new KnownFile("coil4node-LPC1112_201-0_28_0.hex", 0x00008487, 0x19aac926),
				new KnownFile("coil4node-LPC1313-0_28_0.hex", 0x0000c23a, 0xe019995b),
				new KnownFile("lcdnode-LPC1113_302-0_28_0.hex", 0x0000b484, 0xd139cac7),
				new KnownFile("pinnode-LPC1112_101-0_28_0.hex", 0x00007f1c, 0x83ca12dc),
				new KnownFile("pinnode-LPC1112_201-0_28_0.hex", 0x00007f66, 0xcee92fdc),
				new KnownFile("pinnode-LPC1313-0_28_0.hex", 0x0000c859, 0x18c17d1d),
				new KnownFile("ws2812node-LPC1313-0_28_0.hex", 0x00005590, 0x921dc0f7) } },
			new KnownSet { Set = "kiss15_141", Folder = "KISS", Title = "KISS Pro 1.41.0", Files = new KnownFile[] {
				new KnownFile("game", 0x004e5532, 0x194d244f),
				new KnownFile("image.bin", 0x3e8f02ec, 0xd96ccf4c),
				new KnownFile("coil4node-LPC1112_101-0_28_0.hex", 0x00008487, 0x29d48577),
				new KnownFile("coil4node-LPC1112_201-0_28_0.hex", 0x00008487, 0x19aac926),
				new KnownFile("coil4node-LPC1313-0_28_0.hex", 0x0000c23a, 0xe019995b),
				new KnownFile("lcdnode-LPC1113_302-0_28_0.hex", 0x0000b484, 0xd139cac7),
				new KnownFile("pinnode-LPC1112_101-0_28_0.hex", 0x00007f1c, 0x83ca12dc),
				new KnownFile("pinnode-LPC1112_201-0_28_0.hex", 0x00007f66, 0xcee92fdc),
				new KnownFile("pinnode-LPC1313-0_28_0.hex", 0x0000c859, 0x18c17d1d),
				new KnownFile("ws2812node-LPC1313-0_28_0.hex", 0x00005590, 0x921dc0f7) } },
			new KnownSet { Set = "wwe_135h", Folder = "WWE_LE", Title = "WWE WrestleMania LE 1.35.0", VideoKey = true, Files = new KnownFile[] {
				new KnownFile("game", 0x005685c2, 0xedc2c801),
				new KnownFile("image.bin", 0x547598dc, 0xaa528057),
				new KnownFile("AJ.spv", 0x008ca1fc, 0x6fe0fc26),
				new KnownFile("BELLA_TWINS.spv", 0x008ca1fc, 0x5ca08b63),
				new KnownFile("BLANK_FRAME.spv", 0x00025824, 0x19340b39),
				new KnownFile("CENA_BG_FPS20.spv", 0x01588cb4, 0xc516caca),
				new KnownFile("CENA_INTRO_FPS20.spv", 0x059a733c, 0xfefaf73d),
				new KnownFile("coil4node-LPC1112_101-0_18_4.hex", 0x000086b3, 0x0db5fef9),
				new KnownFile("coil4node-LPC1112_201-0_18_4.hex", 0x000086b3, 0x0d97d36b),
				new KnownFile("coil4node-LPC1313-0_18_4.hex", 0x00009910, 0xeda97e7a),
				new KnownFile("DB_BG_FPS20.spv", 0x01588cb4, 0xdadcc332),
				new KnownFile("DB_INTRO_FPS20.spv", 0x0a95843c, 0x1c0764df),
				new KnownFile("FIREWORKS_FPS20.spv", 0x008ca1fc, 0x4a85e806),
				new KnownFile("HBK_BG_FPS20.spv", 0x01588cb4, 0x32e76255),
				new KnownFile("HBK_INTRO_FPS20.spv", 0x0b9c07bc, 0xcf51844f),
				new KnownFile("HHH_BG_FPS20.spv", 0x01588cb4, 0xa535703f),
				new KnownFile("HHH_INTRO_FPS20.spv", 0x064c959c, 0x2ba4c0e4),
				new KnownFile("HOGAN_BG_FPS20.spv", 0x01588cb4, 0x7fd2b05f),
				new KnownFile("HOGAN_INTRO_FPS20.spv", 0x099d10ec, 0xbfffb34e),
				new KnownFile("KANE.spv", 0x005dc15c, 0xd0d04329),
				new KnownFile("lcdnode-LPC1113_302-0_18_4.hex", 0x00009783, 0xb9e6387e),
				new KnownFile("LEGENDS_FPS20.spv", 0x0070819c, 0xd45c415f),
				new KnownFile("LEGION_OF_DOOM.spv", 0x008ca1fc, 0x3031bab7),
				new KnownFile("MAIN_EVENT.spv", 0x008ca1fc, 0x9386f7d6),
				new KnownFile("pinnode-LPC1112_101-0_18_4.hex", 0x00008005, 0x72dd8621),
				new KnownFile("pinnode-LPC1112_201-0_18_4.hex", 0x0000802a, 0x8a0e089c),
				new KnownFile("pinnode-LPC1313-0_18_4.hex", 0x0000a082, 0x0e9790a7),
				new KnownFile("RAW.spv", 0x008ca1fc, 0x7c19cd49),
				new KnownFile("ROCK_BG_FPS20.spv", 0x01588cb4, 0x8ed98eb7),
				new KnownFile("ROCK_INTRO_FPS20.spv", 0x06c6773c, 0x3a667503),
				new KnownFile("ROYAL_RUMBLE.spv", 0x00a4124c, 0xd549883a),
				new KnownFile("SCSA_BG_FPS20.spv", 0x01588cb4, 0x9230922c),
				new KnownFile("SCSA_INTRO_FPS20.spv", 0x0668b5fc, 0x42a33cce),
				new KnownFile("TAG_TEAM.spv", 0x005dc15c, 0xf90ff90f),
				new KnownFile("UNDERTAKER_BG_FPS20.spv", 0x01588cb4, 0x69dd7575),
				new KnownFile("UNDERTAKER_INTRO_FPS20.spv", 0x070f2034, 0xf513bc4f),
				new KnownFile("US_CHAMPIONS.spv", 0x011943dc, 0x7a004855),
				new KnownFile("WORLD_HEAVYWEIGHT.spv", 0x011943dc, 0x4fd67f81),
				new KnownFile("WORLD_INTERCONTINENTAL.spv", 0x0148247c, 0x72ea6cc2),
				new KnownFile("WRESTLEMANIALOGO.spv", 0x00d2f2ec, 0xe387938a),
				new KnownFile("WWE_SHATTERLOGO_FPS20.spv", 0x015f94cc, 0x8be9e928),
				new KnownFile("WWELOGO_FPS20.spv", 0x008efa04, 0x0b72c2aa) } },
			new KnownSet { Set = "wwe_135", Folder = "WWE", Title = "WWE WrestleMania Pro 1.35.0", Files = new KnownFile[] {
				new KnownFile("game", 0x0055ed21, 0x8f107d29),
				new KnownFile("image.bin", 0x547598dc, 0xaa528057),
				new KnownFile("coil4node-LPC1112_101-0_18_4.hex", 0x000086b3, 0x0db5fef9),
				new KnownFile("coil4node-LPC1112_201-0_18_4.hex", 0x000086b3, 0x0d97d36b),
				new KnownFile("coil4node-LPC1313-0_18_4.hex", 0x00009910, 0xeda97e7a),
				new KnownFile("lcdnode-LPC1113_302-0_18_4.hex", 0x00009783, 0xb9e6387e),
				new KnownFile("pinnode-LPC1112_101-0_18_4.hex", 0x00008005, 0x72dd8621),
				new KnownFile("pinnode-LPC1112_201-0_18_4.hex", 0x0000802a, 0x8a0e089c),
				new KnownFile("pinnode-LPC1313-0_18_4.hex", 0x0000a082, 0x0e9790a7) } },
			new KnownSet { Set = "heavym20_102", Folder = "heavy_metal", Title = "Heavy Metal 1.02.0", Files = new KnownFile[] {
				new KnownFile("game", 0x00364e7c, 0x89dcf06c),
				new KnownFile("image.bin", 0x71c08cbc, 0x378ea9e2),
				new KnownFile("coil4node-LPC1112_101-0_67_0.hex", 0x00008784, 0x3694f8a6),
				new KnownFile("coil4node-LPC1112_201-0_67_0.hex", 0x00008784, 0x9760b3eb),
				new KnownFile("coil4node-LPC1313-0_67_0.hex", 0x0000ecf5, 0x0795b75b),
				new KnownFile("lcdnode-LPC1113_302-0_67_0.hex", 0x0000b494, 0x5486eb88),
				new KnownFile("node4-LPC1124_303-0_67_0.hex", 0x00009e0c, 0x219e0f03),
				new KnownFile("pinnode-LPC1112_101-0_67_0.hex", 0x00008784, 0x6c0eadc3),
				new KnownFile("pinnode-LPC1112_201-0_67_0.hex", 0x00008784, 0x7b8accae),
				new KnownFile("pinnode-LPC1313-0_67_0.hex", 0x0000f839, 0x0ee1afa2),
				new KnownFile("tmc2590node-LPC1313-0_67_0.hex", 0x0000bfe5, 0xa48f352c),
				new KnownFile("ws2812node-LPC1313-0_67_0.hex", 0x00007c40, 0x514046cf) } },
			new KnownSet { Set = "supreme_101", Folder = "supreme", Title = "Supreme 1.01.0", Files = new KnownFile[] {
				new KnownFile("game", 0x00462e0b, 0x681a3c00),
				new KnownFile("image.bin", 0x06fa11ec, 0x3eb2c19d),
				new KnownFile("coil4node-LPC1112_101-0_22_0.hex", 0x000082cd, 0x22c8518e),
				new KnownFile("coil4node-LPC1112_201-0_22_0.hex", 0x000082cd, 0x01d69520),
				new KnownFile("coil4node-LPC1313-0_22_0.hex", 0x0000bcec, 0x290c5e17),
				new KnownFile("lcdnode-LPC1113_302-0_22_0.hex", 0x0000b484, 0x0e222d2c),
				new KnownFile("pinnode-LPC1112_101-0_22_0.hex", 0x000080fb, 0x0be8403d),
				new KnownFile("pinnode-LPC1112_201-0_22_0.hex", 0x00008138, 0xb3646ae2),
				new KnownFile("pinnode-LPC1313-0_22_0.hex", 0x0000c313, 0xf6416a86),
				new KnownFile("ws2812node-LPC1313-0_22_0.hex", 0x00005590, 0x9a090388) } },
			new KnownSet { Set = "smancp_101", Folder = "spiderman_cp", Title = "Spider-Man CP 1.01", Files = new KnownFile[] {
				new KnownFile("game", 0x00504aef, 0x11a8c4e4),
				new KnownFile("image.bin", 0x105bafbc, 0x10f7f532),
				new KnownFile("coil4node-LPC1112_101-0_19_1.hex", 0x00008705, 0x4f7ee588),
				new KnownFile("coil4node-LPC1112_201-0_19_1.hex", 0x00008705, 0x5dd30f62),
				new KnownFile("coil4node-LPC1313-0_19_1.hex", 0x00009a09, 0x0b2c7089),
				new KnownFile("lcdnode-LPC1113_302-0_19_1.hex", 0x00009be8, 0x8efe9b44),
				new KnownFile("pinnode-LPC1112_101-0_19_1.hex", 0x00008057, 0x221c95fd),
				new KnownFile("pinnode-LPC1112_201-0_19_1.hex", 0x0000807c, 0x2769520c),
				new KnownFile("pinnode-LPC1313-0_19_1.hex", 0x0000a188, 0xfeb117d1) } },
			new KnownSet { Set = "tfcp_1018", Folder = "tf-elg", Title = "Transformers The Pin 1.0.18", Files = new KnownFile[] {
				new KnownFile("gamer", 0x00104148, 0x14587823),
				new KnownFile("Award_02_A.wav", 0x0002f37e, 0x6041b02e),
				new KnownFile("Award_02_A_short.wav", 0x00004f5a, 0xc56c4639),
				new KnownFile("BG_AutoBotBonus_Intro.wav", 0x0005296e, 0x24b9d750),
				new KnownFile("BG_AutoBotBonus_loop.wav", 0x0001f25e, 0xaf67a81f),
				new KnownFile("BG_AutoBotMainPlay_loop.wav", 0x00103978, 0x4149659f),
				new KnownFile("BG_AutoBotMainPlay_Opening.wav", 0x00103b48, 0xf34d0ffe),
				new KnownFile("BG_AutobotSelect_intro.wav", 0x0000aefc, 0x9fcf9ead),
				new KnownFile("BG_AutobotSelect_loop.wav", 0x000567ec, 0xd437e830),
				new KnownFile("BG_Blackout_Loop.wav", 0x00103a82, 0x3c1375d0),
				new KnownFile("BG_BumbleBee_Intro.wav", 0x0000535c, 0x2b7284e1),
				new KnownFile("BG_BumbleBee_Loop.wav", 0x000d96f0, 0xa5db75cc),
				new KnownFile("BG_DecepticonBonus_loop.wav", 0x00016306, 0x0abda797),
				new KnownFile("BG_DecepticonBonus_Start.wav", 0x0003f98e, 0x7ec3a726),
				new KnownFile("BG_DecepticonMainPlay.wav", 0x001780a2, 0x997fbc2a),
				new KnownFile("BG_DecepticonSelect_Intro.wav", 0x0001785e, 0x556b0589),
				new KnownFile("BG_DecepticonSelect_Loop.wav", 0x0005dbb4, 0x5a96c5eb),
				new KnownFile("BG_Devastator_Intro.wav", 0x0006d174, 0xd023a7bf),
				new KnownFile("BG_Devastator_loop.wav", 0x00110312, 0x84048cb0),
				new KnownFile("BG_FastScoring_loop.wav", 0x000f11c4, 0x683c97b2),
				new KnownFile("BG_Ironhide2a Intro.wav", 0x0003ea0e, 0x77f8474d),
				new KnownFile("BG_Ironhide2a loop.wav", 0x000cb29c, 0x1308eb92),
				new KnownFile("BG_MandS_Twins_intro.wav", 0x00029f2a, 0x4df7dadd),
				new KnownFile("BG_MandS_Twins_loop.wav", 0x0014d1b0, 0x4cbaafcd),
				new KnownFile("BG_Megatron_Multiballintro.wav", 0x0005b8ba, 0x92278335),
				new KnownFile("BG_Megatron_Multiballloop.wav", 0x00157586, 0x9c8162ab),
				new KnownFile("BG_MiniWizard_Intro.wav", 0x00025a82, 0x6ac24c7c),
				new KnownFile("BG_MiniWizard_loop.wav", 0x000e1826, 0xfd36f10d),
				new KnownFile("BG_OptimusMultiball3_intro.wav", 0x0006bf2c, 0xac11c6c4),
				new KnownFile("BG_OptimusMultiball3_loop.wav", 0x00103efe, 0x0f530c57),
				new KnownFile("BG_PillarMultiball_Intro.wav", 0x000280d6, 0xba846720),
				new KnownFile("BG_PillarMultiball_loop.wav", 0x00169d28, 0x555490cc),
				new KnownFile("BG_Sam.wav", 0x0016aa48, 0xb491cdae),
				new KnownFile("BG_Shockwave_Intro.wav", 0x00029f1c, 0x115cfdbe),
				new KnownFile("BG_Shockwave_loop.wav", 0x000d204e, 0xdaa94981),
				new KnownFile("BG_Starscream_Intro.wav", 0x0005ccb8, 0xb0679b3f),
				new KnownFile("BG_Starscream_loop.wav", 0x000fce2e, 0xf08fa138),
				new KnownFile("BG_TCT_Heavy_intro.wav", 0x00013164, 0x956184a6),
				new KnownFile("BG_TCT_Heavy_loop.wav", 0x0015a72c, 0x6632f5ee),
				new KnownFile("FX_AllsparkLites.wav", 0x0002f108, 0xd66be657),
				new KnownFile("FX_AllSparkMysteryAward.wav", 0x00030c12, 0x9f433359),
				new KnownFile("FX_AllSparkMysteryAward2_Locked.wav", 0x00022926, 0x01fc45ab),
				new KnownFile("FX_AllSparkMysteryAward2_Rise.wav", 0x0001a29c, 0xe53b0e7f),
				new KnownFile("FX_AutoBotFires_01.wav", 0x0001b308, 0x9cbd2e9f),
				new KnownFile("FX_AutoBotLitLane.wav", 0x0000fa26, 0x48c7ddc7),
				new KnownFile("FX_AutoTalk_01.wav", 0x00017704, 0x928fda25),
				new KnownFile("FX_AutoTalk_02.wav", 0x0000b586, 0x9d3571e2),
				new KnownFile("FX_AutoTalk_03_FX001.wav", 0x000063e0, 0xb460234e),
				new KnownFile("FX_AutoTalk_03_FX002.wav", 0x000076ca, 0xc779b540),
				new KnownFile("FX_Bang01.wav", 0x00018108, 0x1bc4b26a),
				new KnownFile("FX_BeamWeapon_01.wav", 0x0001346c, 0xe3ec2d78),
				new KnownFile("FX_Bung_01.wav", 0x0001307e, 0x49fce7c5),
				new KnownFile("FX_CarRevs_FX001.wav", 0x0000d228, 0xdffb4b49),
				new KnownFile("FX_CarRevs_FX002.wav", 0x0000cb08, 0xbf37df1b),
				new KnownFile("FX_CarRevs_FX003.wav", 0x0001e8c6, 0x803d5924),
				new KnownFile("FX_CarSkidsFX001.wav", 0x00022e0c, 0x7629f7dd),
				new KnownFile("FX_CarSkidsFX002.wav", 0x000134e0, 0x33f07b30),
				new KnownFile("FX_CarSkidsFX003.wav", 0x00039c66, 0x13caa210),
				new KnownFile("FX_CarSkidsFX004.wav", 0x0002f004, 0x07fd25ac),
				new KnownFile("FX_CleanHit_FX001.wav", 0x00009aec, 0xe797a04c),
				new KnownFile("FX_CleanHit_FX002.wav", 0x00009966, 0x09779ad8),
				new KnownFile("FX_CleanHit_FX003.wav", 0x00009966, 0x59f483cd),
				new KnownFile("FX_CleanHit_FX004.wav", 0x00009966, 0x8a5ef724),
				new KnownFile("FX_DecepPops_02.wav", 0x00015d3a, 0x96c45979),
				new KnownFile("FX_DecepPops_03.wav", 0x00016b0a, 0x3dd3a9b5),
				new KnownFile("FX_DecepThing.wav", 0x00017154, 0xddfa434d),
				new KnownFile("FX_Diesel01.wav", 0x0002b490, 0xbbf46d01),
				new KnownFile("FX_Energon_FX001.wav", 0x0000e766, 0x5194210f),
				new KnownFile("FX_Energon_FX002.wav", 0x0000d4ae, 0xae45b77c),
				new KnownFile("FX_EnergyBeam_01.wav", 0x00019d44, 0xb61b9006),
				new KnownFile("FX_EnergyBeam_02.wav", 0x00018814, 0x15427c47),
				new KnownFile("FX_EnergyBeam_03.wav", 0x0001901a, 0xc26352a2),
				new KnownFile("FX_EnergyShot_01.wav", 0x0001ed70, 0x3bc671d1),
				new KnownFile("FX_EnergyShot_02.wav", 0x0001960a, 0x03f1f707),
				new KnownFile("FX_EnergyShot_03.wav", 0x0001f58a, 0xaadce90e),
				new KnownFile("FX_FragmentedRiseFlanged2_SweptDown.wav", 0x00023754, 0x1d04ee64),
				new KnownFile("FX_GoodAward_01_FX001.wav", 0x000104c8, 0x9b73ff1c),
				new KnownFile("FX_GoodAward_01_FX002.wav", 0x000104c8, 0x8f1d4dde),
				new KnownFile("FX_GoodThing_02_FX001.wav", 0x00010ad4, 0x7ad03e17),
				new KnownFile("FX_GoodThing_02_FX003.wav", 0x00010842, 0x87d5295b),
				new KnownFile("FX_HitDecepThing_FX001.wav", 0x0000bf0c, 0xc9dd2c91),
				new KnownFile("FX_HitDecepThing_FX002.wav", 0x0000d376, 0x38a29278),
				new KnownFile("FX_HitDecepThing_FX003.wav", 0x0000b916, 0x9f11a7b8),
				new KnownFile("FX_HitLow_FX001.wav", 0x00011e42, 0x1da41783),
				new KnownFile("FX_HitLow_FX002.wav", 0x000105fc, 0x794954bc),
				new KnownFile("FX_HitLow_FX003.wav", 0x0000f432, 0x6a54b178),
				new KnownFile("FX_HitLow_FX004.wav", 0x0001247c, 0x1c7d2dc5),
				new KnownFile("FX_HitSomethingGood_01.wav", 0x0000f638, 0x05df45c4),
				new KnownFile("FX_ImpactMetal_FX001.wav", 0x0000e936, 0xa549a333),
				new KnownFile("FX_ImpactMetal_FX002.wav", 0x0000e506, 0xa1ba1b08),
				new KnownFile("FX_ImpactMetal_FX003.wav", 0x0000e50e, 0xb5881c61),
				new KnownFile("FX_ImpactMetal_FX004.wav", 0x0000e50e, 0x69a86da0),
				new KnownFile("FX_LeftEjectWindUp_01.wav", 0x00022efc, 0x83972a28),
				new KnownFile("FX_LookingForTheAllSpark.wav", 0x00015c78, 0x24a29ee6),
				new KnownFile("FX_MagicFlyIn_01.wav", 0x000253d8, 0xdbfe8225),
				new KnownFile("FX_MegaAward_01.wav", 0x00023eee, 0x10df610a),
				new KnownFile("FX_MegatronFires_01_FX001.wav", 0x00022724, 0xa68e7b4f),
				new KnownFile("FX_MegatronFires_01_FX002.wav", 0x00022724, 0x07bbf92b),
				new KnownFile("FX_MegatronFires_01_FX003.wav", 0x00022724, 0x8e3fc9df),
				new KnownFile("FX_MegatronLock_FX001.wav", 0x000166e6, 0xfe2346c8),
				new KnownFile("FX_MegatronLock_FX002.wav", 0x00017ef2, 0x11397ede),
				new KnownFile("FX_MegatronLock_FX003.wav", 0x0001f49c, 0x1e90de5c),
				new KnownFile("FX_ModeStartDevastator_01a.wav", 0x000279ce, 0x160426e3),
				new KnownFile("FX_ModeStartDevastator_01b.wav", 0x00022a90, 0x78598d65),
				new KnownFile("FX_ModeStartDevastator_01c.wav", 0x0001d9ee, 0xc8d8b155),
				new KnownFile("FX_ModeStartDevastator_01d.wav", 0x0002ef48, 0x08065027),
				new KnownFile("FX_ModeStartDevastator_01e.wav", 0x0002eee0, 0xe1e3d3d4),
				new KnownFile("FX_ModeStartMandS.wav", 0x0002bf5a, 0x4ea65a46),
				new KnownFile("FX_ModeStartRatchet_01.wav", 0x0003299a, 0xfcd67b69),
				new KnownFile("FX_ModeStartRatchet_02.wav", 0x0002919a, 0x77af4ea1),
				new KnownFile("FX_Modifier_01.wav", 0x0000fa5e, 0x4a7a1f57),
				new KnownFile("FX_Modifier_02.wav", 0x0000f8ea, 0x72dce911),
				new KnownFile("FX_MoreThanMeetsTheEye.wav", 0x000289c6, 0x8007f4cf),
				new KnownFile("FX_Null_02.wav", 0x000129fc, 0x42d581ef),
				new KnownFile("FX_OptimusOrbit.wav", 0x00033b9a, 0x5886349b),
				new KnownFile("FX_OrbitScore_FX002.wav", 0x00018662, 0x56610077),
				new KnownFile("FX_Plunge_01.wav", 0x000271da, 0x479354ea),
				new KnownFile("FX_Plunge_02.wav", 0x000252d6, 0x200a896e),
				new KnownFile("FX_RampEntry_01_FX001.wav", 0x00014c28, 0x49681a5a),
				new KnownFile("FX_RampEntry_01_FX002.wav", 0x000156a4, 0xcfe239f1),
				new KnownFile("FX_Spinner_01_FX001.wav", 0x00014b24, 0xe8455417),
				new KnownFile("FX_Spinner_01_FX004.wav", 0x000133ee, 0x8f420a3e),
				new KnownFile("FX_StingerAutoAward02.wav", 0x000234be, 0xf61cb6a6),
				new KnownFile("FX_StingerDecepticon_01_FX001.wav", 0x00030856, 0x4beb5dc1),
				new KnownFile("FX_StingerDecepticon_01_FX002.wav", 0x00030856, 0x2d0964a8),
				new KnownFile("FX_StingerDecepticon_01_FX003.wav", 0x0002f11c, 0x5c6f8301),
				new KnownFile("FX_StingerScore_01.wav", 0x0001c66e, 0x0fd296ab),
				new KnownFile("FX_StingerScore_a_01.wav", 0x0001ab0c, 0x7866be28),
				new KnownFile("FX_StingerScore_B_01.wav", 0x0002b774, 0x7958681e),
				new KnownFile("FX_StingerScore_Bb_01.wav", 0x0001aa4e, 0x431795c1),
				new KnownFile("FX_StingerScore_C_01.wav", 0x0002b980, 0x15fc30a9),
				new KnownFile("FX_StingerScore_Db_01.wav", 0x0002b96a, 0x0da31496),
				new KnownFile("FX_SuperSkillShot.wav", 0x0001dd96, 0x48909b97),
				new KnownFile("FX_SynthFlyBy.wav", 0x0002d4d0, 0x1b2ccfeb),
				new KnownFile("FX_T1_AutobotEMIPulse.wav", 0x00013a48, 0xc7e7e9d4),
				new KnownFile("FX_T1_BlackOutLands.wav", 0x0002741c, 0xb93dc17c),
				new KnownFile("FX_T1_DecepticonHelicopterFlyover.wav", 0x0003f050, 0xd317a338),
				new KnownFile("FX_T1_DecepticonLanesComplete.wav", 0x0000f29a, 0x467c4a6e),
				new KnownFile("FX_T1_Explo.wav", 0x0000df8e, 0x09d2a519),
				new KnownFile("FX_T1_ExplosionGunsClose.wav", 0x00015094, 0x9333251f),
				new KnownFile("FX_T1_ExplosionGunsClose_02.wav", 0x0000ea5c, 0x44271f64),
				new KnownFile("FX_T1_ExplosionGunsClose_04.wav", 0x000175ee, 0xdbd5e64e),
				new KnownFile("FX_T1_MegatronShouts_01.wav", 0x0000e368, 0xf349b51b),
				new KnownFile("FX_T1_MisslesHitMegatron.wav", 0x00016b8c, 0x7247744f),
				new KnownFile("FX_T1_OptimusDeploysEnergonSword.wav", 0x0000c4e8, 0xdde57461),
				new KnownFile("FX_T1_OptimusHitsBuilding.wav", 0x000290c4, 0xada7be0b),
				new KnownFile("FX_T1_OptimusSheathssEnergonSword.wav", 0x00009df2, 0x70a5e475),
				new KnownFile("FX_T1_OptimusTransforms_FX001.wav", 0x00021d54, 0x0273d4f3),
				new KnownFile("FX_T1_OptimusTransforms_FX002.wav", 0x0001b6e4, 0xec1ee8ae),
				new KnownFile("FX_T1_OptimusTransforms_FX003.wav", 0x0001b69e, 0xc6a5dd46),
				new KnownFile("FX_T1_OptimusTransforms_FX008.wav", 0x000122c8, 0x07026eff),
				new KnownFile("FX_T1_OptimusTransforms_FX010.wav", 0x00018f3e, 0xcc314442),
				new KnownFile("FX_T1_OptimusTransforms_FX011.wav", 0x0001f83e, 0x5ae47165),
				new KnownFile("FX_T1_OptimusTransforms_FX012.wav", 0x0001c318, 0x10cb2d5a),
				new KnownFile("FX_T1_StarscreamFlyBy_01.wav", 0x0001a26c, 0xee66db34),
				new KnownFile("FX_T1_StarscreamFlyBy_02.wav", 0x00029252, 0x46e6be76),
				new KnownFile("FX_T1_StarscreamFlyOver.wav", 0x00015d24, 0x3a3a2dfc),
				new KnownFile("FX_T1_StarscreamFlyOver_02.wav", 0x00024f5a, 0xe969a189),
				new KnownFile("FX_T1_StarscreamFlyOver_03.wav", 0x0002523e, 0xdadbc4a2),
				new KnownFile("FX_T1_WindingUpCubePower.wav", 0x0001bef4, 0x70c68eef),
				new KnownFile("FX_T2_OptimusLandsPunch_02.wav", 0x00014cfa, 0x4bc001bd),
				new KnownFile("FX_T2_OptimusLandsPunch_07.wav", 0x00013530, 0x22af841d),
				new KnownFile("FX_T2_OptimusLandsSloMoPunch_01.wav", 0x000131fe, 0xd41a1bc6),
				new KnownFile("FX_T2_OptimusWacksGrindor_01.wav", 0x00017c3e, 0x7d909730),
				new KnownFile("FX_TCT_CommercialBumper_01.wav", 0x00028fb8, 0x4897c740),
				new KnownFile("FX_TiltWarning_01.wav", 0x000157b8, 0xc3187c2e),
				new KnownFile("FX_UnlitDecepticonLane_01.wav", 0x0000bc60, 0x13507fad),
				new KnownFile("FX_UnlitDecepticonLane_02.wav", 0x0000f4a0, 0xf83bbfb5),
				new KnownFile("FX_UnlitDecepticonLane_03.wav", 0x00010c92, 0x0fdea2c5),
				new KnownFile("FX_Warning_04b.wav", 0x00009cfc, 0xd1864ca2),
				new KnownFile("FXT1SomeThingEnabled.wav", 0x00023806, 0x9a657fc9),
				new KnownFile("VO_IH_001a_It_s_gonna_take_more_than_you_rust_buckets_to_stop_me.wav", 0x00012d32, 0x4af9444a),
				new KnownFile("VO_IH_002a_Your_days_are_numbered_now_decepi_creeps.wav", 0x00010ab2, 0x640165f4),
				new KnownFile("VO_IH_007a_Lets_blast_their_tail_rudders_out_of_there.wav", 0x0000f82e, 0xd24eb5c8),
				new KnownFile("VO_IH_012a_Say_your_prayers_Decepti_crumbs.wav", 0x0000e332, 0xc32e7329),
				new KnownFile("VO_IH_014a_You_Decepti_jerks_fell_lucky.wav", 0x0000f4b2, 0xea8dbc3e),
				new KnownFile("VO_IH_016a_Decepticon_punk.wav", 0x00009364, 0xadbaa25b),
				new KnownFile("VO_IH_Let_s_bust_Decepti_chops_1_add_on.wav", 0x0000c368, 0xb6adf630),
				new KnownFile("VO_IH_Your_Days_Are_Numbered_1_add_on.wav", 0x000107b2, 0x93a63cc9),
				new KnownFile("VO_M_015c_Feel_my_power.wav", 0x0000c50c, 0xeca58d29),
				new KnownFile("VO_M_037a_You_cannot_stop_me_no_one_stops_Megatron.wav", 0x00022132, 0x38dfab2e),
				new KnownFile("VO_M_056a_Optimus.wav", 0x0000cb32, 0x8b837f52),
				new KnownFile("VO_M_076a_You_re_runnin_out_of_time.wav", 0x00011332, 0xeb13870c),
				new KnownFile("VO_Mfx_001a_Wait_I_still_function.wav", 0x00015340, 0x7c1c9510),
				new KnownFile("VO_Mfx_003a_Devastator.wav", 0x0000824a, 0xd5fe14a3),
				new KnownFile("VO_Mfx_004a_Shockwave.wav", 0x00008284, 0xe6e752fd),
				new KnownFile("VO_Mfx_005a_Megatron.wav", 0x00009f26, 0x95fb455d),
				new KnownFile("VO_Mfx_008a_Blackout.wav", 0x00007ba0, 0x171f7760),
				new KnownFile("VO_Mfx_009a_Starscream.wav", 0x0000aa80, 0xea916830),
				new KnownFile("VO_Mfx_013b_This_is_my_planet.wav", 0x0000ec20, 0xda65d252),
				new KnownFile("VO_Mfx_015c_Feel_my_power.wav", 0x0000bd40, 0x863cc746),
				new KnownFile("VO_Mfx_016b_Worthless.wav", 0x00005f80, 0xe9ef7c87),
				new KnownFile("VO_Mfx_017b_Pathetic.wav", 0x00005f80, 0x97d1367b),
				new KnownFile("VO_Mfx_018b_Pitiful.wav", 0x00005620, 0x134f3bbe),
				new KnownFile("VO_Mfx_019a_you_re_so_weak.wav", 0x0000d960, 0x3354af6c),
				new KnownFile("VO_Mfx_032a_Decepticons_Scramble.wav", 0x0000ec20, 0x3bd5a1ed),
				new KnownFile("VO_Mfx_033b_None_shall_stand_in_my_way.wav", 0x00012dc0, 0xd9b2fff4),
				new KnownFile("VO_Mfx_041a_We_are_indestructible.wav", 0x0000fee0, 0x46d77b30),
				new KnownFile("VO_Mfx_045a_I_bring_chaos.wav", 0x0000ec20, 0xe1f0da2e),
				new KnownFile("VO_Mfx_054a_I_ll_crush_you_with_my_bare_hands.wav", 0x00016f60, 0x32bb66f3),
				new KnownFile("VO_Mfx_085_Collected.wav", 0x000056cc, 0x673bf561),
				new KnownFile("VO_Mfx_085c_Collected.wav", 0x00005f00, 0x1085e86e),
				new KnownFile("VO_Mfx_Imbecile_added_line.wav", 0x00007ba0, 0x6a19d1a5),
				new KnownFile("VO_Mfx_Time_is_Running_Out_Prime_3_added_line.wav", 0x000111a0, 0xf1119c8b),
				new KnownFile("VO_OP_001a_Bumblebee.wav", 0x000065f4, 0x5220ad71),
				new KnownFile("VO_OP_001b_Bumblebee.wav", 0x00006a32, 0xaf362403),
				new KnownFile("VO_OP_001c_Bumblebee.wav", 0x0000795a, 0x9ffc87ae),
				new KnownFile("VO_OP_001d_Bumblebee.wav", 0x00007532, 0x3e3cecfa),
				new KnownFile("VO_OP_003a_collected.wav", 0x00007932, 0x16fbf082),
				new KnownFile("VO_OP_004a_Optimus_Prime.wav", 0x00009df2, 0xc6f9b8e3),
				new KnownFile("VO_OP_005a_Ironhide.wav", 0x000070d6, 0x027be7b6),
				new KnownFile("VO_OP_006a_Mudflap_and_Skids.wav", 0x0000c5b2, 0x669165bc),
				new KnownFile("VO_OP_007a_Ratchet.wav", 0x0000562c, 0x85e58fc5),
				new KnownFile("VO_OP_042a_Multiball.wav", 0x00008e8a, 0x15fb3bd1),
				new KnownFile("VO_OP_042b_Multiball.wav", 0x000080f0, 0x825c02b6),
				new KnownFile("VO_OP_042c_Multiball.wav", 0x00007ec0, 0x120b4fcf),
				new KnownFile("VO_OP_048b_Field_is_hot_Move_move.wav", 0x0000eaf4, 0xf013bdd2),
				new KnownFile("VO_OP_050a_It_is_time_for_battle.wav", 0x0000c668, 0x8a0013c5),
				new KnownFile("VO_OP_056a_Keep_it_steady.wav", 0x00006b92, 0x02e00194),
				new KnownFile("VO_OP_088a_Super_Jackpot.wav", 0x00008154, 0xea88f3ac),
				new KnownFile("VO_OP_Optimus_Prime_Multiball_added_line.wav", 0x0000f410, 0xa220921d),
				new KnownFile("VO_SS_001a_AHHHH_you_flesh_creatures_will_pay_for_that.wav", 0x00019a32, 0x20b87e6d),
				new KnownFile("VO_SS_002a_Pathetic_fools_there_s_no_escape.wav", 0x0001b632, 0x97c382e5),
				new KnownFile("VO_SS_Decepticons_Attack_added_line.wav", 0x0000c672, 0x08a0b751),
				new KnownFile("VO_SS_You_re_No_Match_for_Lord_Megatron_added_line.wav", 0x00015d32, 0x854fc2bb),
				new KnownFile("VO_T1_00054_OP_Before_time_began_there_was_the_Cube.wav", 0x00019632, 0xe40c6909),
				new KnownFile("VO_T1_00059_OP_001_WeKnowNotWhereItComesFrom.wav", 0x0000b84a, 0xe9c62e67),
				new KnownFile("VO_T1_00059_OP_002_OnlyThatItHoldsThePowerToCreateWorlds.wav", 0x0001595c, 0xd4dca73a),
				new KnownFile("VO_T1_00059_OP_003_AndFillThem.wav", 0x00007e12, 0x3f2f105a),
				new KnownFile("VO_T1_00059_OP_004_WithLife.wav", 0x00004b28, 0x9fae996e),
				new KnownFile("VO_T1_00111_OP_001_ForATimeWeLivedInHarmony.wav", 0x0000c9ca, 0x4de832a4),
				new KnownFile("VO_T1_00111_OP_002_ButLikeAllGreatPower.wav", 0x0000b12e, 0xfe663028),
				new KnownFile("VO_T1_00111_OP_003_SomeWantedItForGood.wav", 0x0000bef0, 0xb0188d8d),
				new KnownFile("VO_T1_00111_OP_004_OthersForEvil.wav", 0x0000913c, 0x275f3ceb),
				new KnownFile("VO_T1_00121_OP_And_so_began_001_AndSoBeganTheWar.wav", 0x0000ebe8, 0x6437d156),
				new KnownFile("VO_T1_00121_OP_And_so_began_002_AWarThatRavagedOurPlanet.wav", 0x0001d0e8, 0xf0cc42f6),
				new KnownFile("VO_T1_00121_OP_And_so_began_003_AndTheCube.wav", 0x00007534, 0x4c77cec8),
				new KnownFile("VO_T1_00121_OP_And_so_began_004_WasLostToTheFarReachesOfSpace.wav", 0x0000fb7c, 0xf575f4fd),
				new KnownFile("VO_T1_00134_OP_001_weScatteredAcrossTheGalaxy.wav", 0x0000d54c, 0x499f8e1b),
				new KnownFile("VO_T1_00134_OP_002_HopingToFindIt.wav", 0x000080ca, 0x1e7dd828),
				new KnownFile("VO_T1_00134_OP_003_AndRebuildOurHome.wav", 0x00009658, 0xff5eb538),
				new KnownFile("VO_T1_00134_OP_004_SearchingEveryStar.wav", 0x0000b18a, 0xa75aa223),
				new KnownFile("VO_T1_00134_OP_005_EveryWorld.wav", 0x00006f84, 0x83ac252f),
				new KnownFile("VO_T1_00146_OP_001_andJustWhenAllHopeSeemedLost.wav", 0x0000fb08, 0x7e0a475d),
				new KnownFile("VO_T1_00146_OP_002_MessageOfANewDiscovery.wav", 0x0000b02a, 0xd115b0a0),
				new KnownFile("VO_T1_00146_OP_003_DrewUsToAnUnknownPlanetCalled.wav", 0x00010eb0, 0x8eee0da6),
				new KnownFile("VO_T1_00146_OP_004_Earth.wav", 0x0000433a, 0x81b0a5f6),
				new KnownFile("VO_T1_00203_OP_But_we_were_already_too_late.wav", 0x0000d248, 0xf5b94b39),
				new KnownFile("VO_T1_10643_MEG_I_am_Megatron.wav", 0x0001295a, 0x11af8828),
				new KnownFile("VO_T1_12651_MEG_Oh_so_unwise.wav", 0x000109ca, 0xc422c9d3),
				new KnownFile("VO_T2_00631_MUD_This_is_combat_man.wav", 0x00006056, 0x687e2eda),
				new KnownFile("VO_T2_06352_MEG_Its_time_for_the_world_to_know_of_our_presence.wav", 0x0000fba4, 0x9d56ab05),
				new KnownFile("VO_T2_06356_MEG_No_more_disguises_No_mercy.wav", 0x0001295c, 0xea4fc443),
				new KnownFile("VO_T2_10227_MUD_Now_thats_rude.wav", 0x00004d7c, 0x365d7234),
				new KnownFile("VO_T2_11754_MUD_You_aint_getting_me.wav", 0x0000bf3c, 0x9ebe32bc),
				new KnownFile("VO_T2_11844_MUD_Nobody_messes_with_the_twins.wav", 0x0000872e, 0x0a3580e7),
				new KnownFile("VO_T3_opt_get_down_here_sentinel.wav", 0x0000c5ea, 0xd06285ee),
				new KnownFile("VOfx_d_LookingForTheAllSpark.wav", 0x000137de, 0x83f4e78b),
				new KnownFile("VOfx_E_LookingForTheAllSpark.wav", 0x000138f6, 0xf138b24b),
				new KnownFile("VOfx_OP_010a_Extra_ball.wav", 0x00008e06, 0xa2778def),
				new KnownFile("VOfx_OP_013a_Autobots_roll_out.wav", 0x0000c4aa, 0xb285b106),
				new KnownFile("VOfx_OP_017a_Player_2.wav", 0x000074d6, 0x7b831323),
				new KnownFile("VOfx_OP_020a_Megatron_you_re_a_bucket_of_rust.wav", 0x00011cea, 0x01c9eb2e),
				new KnownFile("VOfx_OP_024a_Stick_it_in_neutral_Megatron.wav", 0x0000f314, 0x68dfe30e),
				new KnownFile("VOfx_OP_026b_Megatron_must_be_stopped_no_matter_the_cost.wav", 0x0000b59a, 0xb24f8bc7),
				new KnownFile("VOfx_OP_037a_We_are_one_step_closer_to_stopping_the_Decepticons.wav", 0x00019030, 0x518cc3d3),
				new KnownFile("VOfx_OP_045a_Protect_the_humans.wav", 0x0000b118, 0x5548f8e4),
				new KnownFile("VOfx_OP_046c_Scan_your_perimeter.wav", 0x0000985c, 0xe23f6e59),
				new KnownFile("VOfx_OP_049a_Always_believe_that_good_will_triumph.wav", 0x000121be, 0x9626a295),
				new KnownFile("VOfx_OP_050a_It_is_time_for_battle.wav", 0x0000c7e8, 0x8f071633),
				new KnownFile("VOfx_OP_051f_Autobots_transform_and_roll_out.wav", 0x00010cce, 0xa30bf3d1),
				new KnownFile("VOfx_OP_053a_Trust_your_instincts.wav", 0x00008a44, 0x9e9c6dea),
				new KnownFile("VOfx_OP_056a_Keep_it_steady.wav", 0x00006d08, 0x62a60a34),
				new KnownFile("VOfx_OP_057a_Autobots_This_is_going_to_be_a_very_dangerous_mission.wav", 0x000186a2, 0xe972efd3),
				new KnownFile("VOfx_OP_058b_We_re_counting_on_you_don_t_drop_the_ball.wav", 0x0000fdfc, 0x2ca1b0ed),
				new KnownFile("VOfx_OP_080a_Megatron_it_s_over.wav", 0x0000c91c, 0xe99f0746),
				new KnownFile("VOfx_OP_084b_Shoot_Again.wav", 0x00007a1a, 0xffae0810),
				new KnownFile("VOfx_OP_088d_Super_Jackpot.wav", 0x000092c6, 0x32217901),
				new KnownFile("VOfx_OP_090a_Three.wav", 0x00005d7e, 0x4a899303),
				new KnownFile("VOfx_OP_091a_Two.wav", 0x000055a6, 0xe76eda5b),
				new KnownFile("VOfx_OP_092a_Four.wav", 0x00006534, 0x7732b177),
				new KnownFile("VOfx_OP_102b_Battle_for_Cybertron_is_ready.wav", 0x0000feac, 0x8ecd68f4),
				new KnownFile("VOfx_OP_Face_Me_Megatron_2_added_line.wav", 0x0000be98, 0xfbde0ae1),
				new KnownFile("VOfx_OP_jack_pot_1_added_line.wav", 0x00005f16, 0xbd024f18),
				new KnownFile("VOfx_OP_jack_pot_2_added_line.wav", 0x00005dae, 0x5c8d05da),
				new KnownFile("VOfx_OP_One_added_line.wav", 0x000057c2, 0xb8896ac1),
				new KnownFile("VOfx_OP_Optimus_Prime_Multiball_added_line.wav", 0x0000ec6e, 0x36af267a),
				new KnownFile("VOfx_OP_robot_JackPOT_.wav", 0x00004ef4, 0x4599896b),
				new KnownFile("windDown02.wav", 0x00032c74, 0x3c706081) } },
			new KnownSet { Set = "avscp_103", Folder = "avengers-elg", Title = "Avengers The Pin 1.0.3", Files = new KnownFile[] {
				new KnownFile("game", 0x0010c319, 0x78eecb7e),
				new KnownFile("BG_BattleForEarth.wav", 0x001c202e, 0xd6b9dd97),
				new KnownFile("BG_BlackWidowLoop.wav", 0x00493770, 0x4d8586ff),
				new KnownFile("BG_BlackWidowShooterGroove.wav", 0x000bb82e, 0x0116a36b),
				new KnownFile("BG_BonusStart.wav", 0x00010e2e, 0x540f8393),
				new KnownFile("BG_BonusTotal.wav", 0x00026628, 0x51e87953),
				new KnownFile("BG_CaptainAmericaLoop.wav", 0x002d9f90, 0x94a4c43c),
				new KnownFile("BG_CaptainAmericaShooterGroove.wav", 0x000abc44, 0x86f4259a),
				new KnownFile("BG_HawkeyeLoop.wav", 0x00282de4, 0x014425aa),
				new KnownFile("BG_HawkeyeShooterGroove.wav", 0x000a0b9a, 0x7d2707ca),
				new KnownFile("BG_HulkLoop.wav", 0x0017702e, 0x77835be7),
				new KnownFile("BG_HulkShooterGroove.wav", 0x0009602e, 0x33389b03),
				new KnownFile("BG_IronManLoop.wav", 0x00218f14, 0xbf1c49ae),
				new KnownFile("BG_IronManShooterGroove.wav", 0x0006648a, 0x541db5e1),
				new KnownFile("BG_LokiLoop.wav", 0x0026162e, 0x82474d0f),
				new KnownFile("BG_MainLoop.wav", 0x002b4518, 0x6ccf9865),
				new KnownFile("BG_MainShooterGrooveLoop.wav", 0x000ad168, 0xbbe82027),
				new KnownFile("BG_Tesseract_01.wav", 0x0011942e, 0xdf559de4),
				new KnownFile("BG_Tesseract_Terminate.wav", 0x000639ee, 0x8a8e3004),
				new KnownFile("BG_ThorLoop.wav", 0x0027602c, 0x5bac4b69),
				new KnownFile("BG_ThorShooterGroove.wav", 0x000b402e, 0x156fbac2),
				new KnownFile("FX_Add_A_Player.wav", 0x00020a32, 0x1cb1f8b7),
				new KnownFile("FX_Advance_CAmerica_001.wav", 0x000262ae, 0xf10948d5),
				new KnownFile("FX_Advance_Hawkeye_1.wav", 0x0001413a, 0x4ffd7a75),
				new KnownFile("FX_Advance_Hawkeye_2_3.wav", 0x0002176e, 0xe480145d),
				new KnownFile("FX_Advance_IronMan_1.wav", 0x0002f7f2, 0x2bb92cfc),
				new KnownFile("FX_Advance_IronMan_2_4.wav", 0x0002f434, 0x5766151b),
				new KnownFile("FX_Advance_Thor_001.wav", 0x000271ae, 0xcdadb2e9),
				new KnownFile("FX_Advance_Thor_2_4.wav", 0x00014ff2, 0xe8e54a3f),
				new KnownFile("FX_AutoPlunge.wav", 0x00022c96, 0x59a0ec77),
				new KnownFile("FX_Ball_Save.wav", 0x000098ca, 0xe28f9ac3),
				new KnownFile("FX_Bang01.wav", 0x00018108, 0x1bc4b26a),
				new KnownFile("FX_BonusSeqMult.wav", 0x00011a4c, 0xe6fa7523),
				new KnownFile("FX_Bottom_Lane_Lit.wav", 0x00015314, 0x56df9790),
				new KnownFile("FX_Bottom_Lanes_Complete.wav", 0x00024f72, 0xcd0a8f93),
				new KnownFile("FX_BottomLane_Unlit.wav", 0x0002686c, 0x02b2a928),
				new KnownFile("FX_Bung_01.wav", 0x0001307e, 0x49fce7c5),
				new KnownFile("FX_BWidow_Advance_001.wav", 0x0001c788, 0x80e075f3),
				new KnownFile("FX_BWidow_Advance_002_4.wav", 0x000233b8, 0xa6235ee2),
				new KnownFile("FX_BWidow_Mode_Start.wav", 0x0002b71a, 0x69dfc830),
				new KnownFile("FX_BWidow_Scores_Letter.wav", 0x00022d76, 0xd17ff301),
				new KnownFile("FX_CA_PopBumperHits_001.wav", 0x0000fe76, 0xaa70c195),
				new KnownFile("FX_CA_PopBumperHits_002.wav", 0x0000e176, 0xe76345e9),
				new KnownFile("FX_CA_PopBumperHits_003.wav", 0x0001b136, 0xbda896c6),
				new KnownFile("FX_CA_PopBumperHits_004.wav", 0x0000cc66, 0x4fa8740a),
				new KnownFile("FX_CAFights_001.wav", 0x00008e1e, 0xbc14702e),
				new KnownFile("FX_CAmerica_Mode_Start.wav", 0x00025448, 0xfa7c81f7),
				new KnownFile("FX_Captain_Bonus.wav", 0x0002b140, 0xf1c349fd),
				new KnownFile("FX_Captain_Bonus_2.wav", 0x0002cc40, 0xb69dd80f),
				new KnownFile("FX_DE_BW_FacePunch.wav", 0x0001b506, 0xd59956dc),
				new KnownFile("FX_DE_BW_Guns.wav", 0x0001724c, 0x4914678d),
				new KnownFile("FX_DE_IM_ChestWeapon.wav", 0x00017e90, 0x946c0dd0),
				new KnownFile("FX_DE_IronManFlyBy.wav", 0x00010a72, 0xbff2cb79),
				new KnownFile("FX_DE_SlideBang_01.wav", 0x0000c3cc, 0x078c9ab0),
				new KnownFile("FX_dink.wav", 0x00001598, 0x56fbd13f),
				new KnownFile("FX_Electricity_003.wav", 0x000118dc, 0x4d747d33),
				new KnownFile("FX_Electricity_004.wav", 0x000150ec, 0x4f3a9101),
				new KnownFile("FX_Enter_Initials_completed.wav", 0x0002b9d6, 0xd3542d37),
				new KnownFile("FX_Extra_Ball_Get.wav", 0x0002d4b6, 0x8f23dc8c),
				new KnownFile("FX_Extra_Ball_Lit.wav", 0x0001e606, 0x846700ac),
				new KnownFile("FX_Hawkeye_Bonus_2.wav", 0x000114ec, 0x2926d14d),
				new KnownFile("FX_Hawkeye_Mode_Start.wav", 0x0002cbf8, 0x4099b82e),
				new KnownFile("FX_Hawkeye_Scores_Letter.wav", 0x0001e6ec, 0x022a39c5),
				new KnownFile("FX_Heli_Score.wav", 0x0001dc5c, 0xadb64e0f),
				new KnownFile("FX_Hulk_Bonus_2.wav", 0x0001e9d8, 0xbd299d73),
				new KnownFile("FX_Hulk_Multiball.wav", 0x00049324, 0x98b05a10),
				new KnownFile("FX_Hulk_Not_Avail_001.wav", 0x0001566e, 0xea97de96),
				new KnownFile("FX_Hulk_Not_Avail_002.wav", 0x00015622, 0x08058099),
				new KnownFile("FX_Hulk_Not_Avail_003.wav", 0x00012656, 0x9b0dfd97),
				new KnownFile("FX_Hulk_Scores_Letters_H.wav", 0x0001442a, 0xb526f78c),
				new KnownFile("FX_Hulk_Scores_Letters_L.wav", 0x00014b3a, 0xb3d2156e),
				new KnownFile("FX_Hulk_Scores_Letters_U.wav", 0x00014b3a, 0xefbc230b),
				new KnownFile("FX_Hulk_Smash_001.wav", 0x00013198, 0x320a60fa),
				new KnownFile("FX_Hulk_Smash_002.wav", 0x0001508c, 0x7df7b19c),
				new KnownFile("FX_Hulk_Smash_003.wav", 0x000166ae, 0xa3c179b1),
				new KnownFile("FX_IronMan_Bonus_2.wav", 0x000114ec, 0xc1f69cbe),
				new KnownFile("FX_IronMan_Mode_Start.wav", 0x0001848c, 0xee7b5ffc),
				new KnownFile("FX_IronManDot.wav", 0x0002a862, 0x922d93ac),
				new KnownFile("FX_Loki_Lock_001.wav", 0x000265a8, 0x63b0debd),
				new KnownFile("FX_Loki_Lock_002.wav", 0x0002f8bc, 0x18710cac),
				new KnownFile("FX_Loki_Multiball_Start.wav", 0x0004d3b6, 0xc5e6c58a),
				new KnownFile("FX_Mystery_.wav", 0x000369d8, 0x38544e46),
				new KnownFile("FX_Plunger_Ball_Launch.wav", 0x0003527a, 0x37a80d4d),
				new KnownFile("FX_SHIELD_Completed.wav", 0x0001882a, 0x47f37ed5),
				new KnownFile("FX_SHIELD_null.wav", 0x0000af88, 0xe3737ccf),
				new KnownFile("FX_SHIELD_unlit.wav", 0x0001dfd2, 0x99a97c40),
				new KnownFile("FX_ShootAgain.wav", 0x0002ba6e, 0x8c7c2412),
				new KnownFile("FX_SILENCE_0400_MS.wav", 0x000089fc, 0x1f069d20),
				new KnownFile("FX_Skill_Shot_Award.wav", 0x000248e4, 0x28021d5f),
				new KnownFile("FX_Slingshots_001.wav", 0x00023322, 0xd54b275e),
				new KnownFile("FX_Slingshots_002.wav", 0x00023322, 0x4d7ea891),
				new KnownFile("FX_Slingshots_003.wav", 0x00023322, 0x58d835ae),
				new KnownFile("FX_Tess_Seg_000.wav", 0x0001ce7e, 0xc8f00370),
				new KnownFile("FX_Tess_Seg_001.wav", 0x0001d83e, 0x578b9a86),
				new KnownFile("FX_Thor_Bonus_2.wav", 0x00029cb4, 0x8389edf5),
				new KnownFile("FX_Thor_Hammer_Returns.wav", 0x0000b44e, 0x4842503a),
				new KnownFile("FX_Thor_Hit_Null_001.wav", 0x0000a300, 0x7a5ee36a),
				new KnownFile("FX_Thor_Hit_Null_002.wav", 0x0000a300, 0xdaa186d7),
				new KnownFile("FX_Thor_Mode_Start.wav", 0x00026b9a, 0xe443f5e7),
				new KnownFile("FX_Thor_Score_001.wav", 0x00022252, 0xe6b13f14),
				new KnownFile("FX_Thor_Thunder_001.wav", 0x0003f4fa, 0x8475f5fd),
				new KnownFile("FX_Thor_Thunder_002.wav", 0x00013bf0, 0x41ec94b4),
				new KnownFile("FX_Thor_Thunder_003.wav", 0x00025b9c, 0x9ee0b809),
				new KnownFile("FX_Thor_Thunder_004.wav", 0x0000a666, 0x33eac99e),
				new KnownFile("FX_Tilt_Tilt.wav", 0x00034776, 0xbff9386d),
				new KnownFile("FX_Tilt_Warning.wav", 0x0001668c, 0xeef13fd4),
				new KnownFile("FX_Top_Lanes_Lit.wav", 0x00015cc2, 0x34a8b99c),
				new KnownFile("FX_Top_Lanes_Unlit.wav", 0x00016bd2, 0x02c4fd0e),
				new KnownFile("VO_001_AN_BLACK_WIDOW.wav", 0x00007dea, 0x543fa6d7),
				new KnownFile("VO_002_AN_CAPTAIN_AMERICA.wav", 0x00006e58, 0xc61cae1d),
				new KnownFile("VO_004_AN_HAWKEYE.wav", 0x000046da, 0xd108f6cb),
				new KnownFile("VO_005_AN_HULK.wav", 0x0000458e, 0x5f47d8e1),
				new KnownFile("VO_006_AN_IRONMAN.wav", 0x00005f06, 0xff877b4e),
				new KnownFile("VO_007_AN_THOR.wav", 0x00005488, 0xa1e52eb6),
				new KnownFile("VO_020_AN_BLACK_WIDOW_COLLECTED.wav", 0x00009dd6, 0x2346c7d6),
				new KnownFile("VO_020_AN_BLACK_WIDOW_COMPLETED.wav", 0x0000b1b4, 0xfe68485e),
				new KnownFile("VO_021_AN_CAPTAIN_AMERICA_COLLECTED.wav", 0x0000d6c6, 0x80907aa2),
				new KnownFile("VO_021_AN_CAPTAIN_AMERICA_COMPLETED.wav", 0x0000ca18, 0xbc1d3f8d),
				new KnownFile("VO_022_AN_HAWKEYE_COMPLETED.wav", 0x0000b178, 0xba990573),
				new KnownFile("VO_022_AN_HAWKEYE_COMPLETED_A.wav", 0x0000b39e, 0x90090ea9),
				new KnownFile("VO_023_AN_JACKPOT_1.wav", 0x00004f58, 0x77d5f877),
				new KnownFile("VO_023_AN_JACKPOT_2.wav", 0x000054ea, 0xd28647ca),
				new KnownFile("VO_023_AN_JACKPOT_3.wav", 0x00007540, 0x6df32a2b),
				new KnownFile("VO_023_AN_JACKPOT_4.wav", 0x0000747a, 0x177b1e46),
				new KnownFile("VO_023_AN_JACKPOT_5.wav", 0x00005a48, 0x6fd81945),
				new KnownFile("VO_024_AN_IRONMAN_COLLECTED.wav", 0x0000abfa, 0xe32c8ba3),
				new KnownFile("VO_024_AN_IRONMAN_COMPLETED.wav", 0x00008fa2, 0xd2b73f1f),
				new KnownFile("VO_025_AN_THOR_COLLECTED.wav", 0x0000b17c, 0x8ed1d7fd),
				new KnownFile("VO_025_AN_THOR_COMPLETED.wav", 0x000096ae, 0xdd670932),
				new KnownFile("VO_026_AN_HULK_COLLECTED.wav", 0x00009dda, 0x6a3d2c3d),
				new KnownFile("VO_026_AN_HULK_COMPLETED.wav", 0x0000c6ce, 0x70c933d9),
				new KnownFile("VO_035_BW_NEVER_UNDERESTIMATE_ME.wav", 0x0000a4ac, 0x33dea6e3),
				new KnownFile("VO_036_BW_MY_MAIN_WEAPON_IS_MY_CHARM.wav", 0x0000c8b2, 0x14e525e3),
				new KnownFile("VO_037_BW_MY_NAME_IS_NATASHA_BUT_YOU_CAN_CALL_ME_THE_BLA.wav", 0x00017550, 0xf904fd81),
				new KnownFile("VO_038_BW_CROSS_ME_AND_YOULL_FIND_OUT_HOW_I_GOT_MY_NAMES.wav", 0x000171a2, 0x4cce96c5),
				new KnownFile("VO_039_BW_DID_I_MENTION_IM_AN_EXPERT_GYMNAST.wav", 0x0000e966, 0x7bb13ed8),
				new KnownFile("VO_040_BW_IVE_DONE_THINGS_IM_NOT_PROUD_OF_ID_LIKE_TO_ATO.wav", 0x00014e96, 0xa494ee40),
				new KnownFile("VO_041_BW_AGENT_BARTON_WAS_SENT_TO_KILL_ME_HE_MADE_A_DIF.wav", 0x00013d1c, 0x24827f2e),
				new KnownFile("VO_042_BW_AVENGERS_ASSEMBLE.wav", 0x0000973c, 0xcdfc7dce),
				new KnownFile("VO_043_BW_REGIMES_FALL_EVERYDAY_I_TEND_NOT_TO_WEEP_OVER_.wav", 0x00012ce2, 0x437e1369),
				new KnownFile("VO_080_CA_THEY_CALL_ME_THE_FIRST_AVENGER_NOW_ILL.wav", 0x00014942, 0xb7770311),
				new KnownFile("VO_081_CA_WE_AVENGERS_WILL_ALWAYS_FIGHT_THE_GOOD.wav", 0x0000d8e8, 0xe8d44788),
				new KnownFile("VO_083_CA_AVENGERS_ASSEMBLE_1.wav", 0x0000965e, 0xe2879a36),
				new KnownFile("VO_085_CA_I_DONT_LIKE_BULLIES_NO_MATTER_WHERE_TH.wav", 0x0001227c, 0xe7d8c3bf),
				new KnownFile("VO_086_CA_IM_JUST_A_KID_FROM_BROOKLYN.wav", 0x00008844, 0x602cdafb),
				new KnownFile("VO_087_CA_IF_YOU_CHOOSE_TO_STAND_IN_THE_WAY_OF_F.wav", 0x0002501a, 0x06c66d69),
				new KnownFile("VO_088_CA_WE_HAVE_A_MISSION_TO_CARRY_OUT_PEOPLE_.wav", 0x0001250e, 0xf18f5553),
				new KnownFile("VO_089_CA_YOU_HAVE_YOUR_DEFINITION_OF_A_HERO_AND.wav", 0x0001e4d2, 0x0b2a6797),
				new KnownFile("VO_090_CA_THIS_SOLDIER_FIGHTS_FOR_FREEDOM_AND_JU.wav", 0x0000de52, 0xb8866ec0),
				new KnownFile("VO_091_CA_I_FIGHT_FOR_THE_FLAG.wav", 0x0000854e, 0x11a6342b),
				new KnownFile("VO_092_CA_MISTER_YOU_JUST_MADE_THE_GREATEST_MIST.wav", 0x0000ffa0, 0xdc03e33e),
				new KnownFile("VO_093_CA_YOU_THINK_YOURE_TOUGH_WELL_LETS_SEE_YO.wav", 0x0001249c, 0x5398b53a),
				new KnownFile("VO_095_CA_WE_HAVE_NO_CHOICE_SO_WE_FIGHT_AND_WE_W.wav", 0x0001fd12, 0x744d4b3c),
				new KnownFile("VO_096_CA_NO_ONE_DIES_ON_MY_WATCH.wav", 0x0000a58e, 0x4ad44f3d),
				new KnownFile("VO_098_CA_THE_BATTLE_IS_NEVER_ENDED_THERE_WILL_B.wav", 0x000161c2, 0x9f7db054),
				new KnownFile("VO_099_CA_FORGET_WHAT_SETS_US_APART_AND_REMEMBER.wav", 0x000126ca, 0x977517c1),
				new KnownFile("VO_100_CA_I_WILL_ALWAYS_PROTECT_THOSE_WHO_CANNOT.wav", 0x0001246a, 0x38f16ba7),
				new KnownFile("VO_102_CA_FREEDOM_WILL_PREVAIL.wav", 0x0000a242, 0x5f984848),
				new KnownFile("VO_137_CA_SON_OF_A_GUN.wav", 0x00004fda, 0xefd09e1f),
				new KnownFile("VO_140_CA_GET_BACK_IN_THERE_SOLDIER.wav", 0x00006f18, 0xfd1a4808),
				new KnownFile("VO_141_CA_NEVER_GIVE_UP_FREEDOM_WILL_PREVAIL.wav", 0x0000e648, 0x7c0d6b2d),
				new KnownFile("VO_142_CA_GOOD_WORK_SOLDIER.wav", 0x000076ca, 0xddd220d0),
				new KnownFile("VO_156_HE_PIECE_OF_CAKE.wav", 0x00008470, 0x6806c102),
				new KnownFile("VO_158_HE_AVENGERS_ASSEMBLE.wav", 0x000080dc, 0x2040fa9b),
				new KnownFile("VO_162_HE_I_SEE_BETTER_FROM_A_DISTANCE.wav", 0x0000a3b6, 0x2e827140),
				new KnownFile("VO_163_HE_ITS_NOT_BOASTING_IF_YOU_CAN_BACK_IT_UP.wav", 0x0000cab8, 0x02644939),
				new KnownFile("VO_164_HE_BULLSEYE.wav", 0x00004870, 0x7abafdc1),
				new KnownFile("VO_166_HE_ALWAYS_ON_THE_MARK.wav", 0x000099be, 0x2b697749),
				new KnownFile("VO_167_HE_THIS_TAKES_REAL_SKILL_YA_KNOW.wav", 0x0000a66a, 0xcf63c4ce),
				new KnownFile("VO_169_HE_WORLDS_GREATEST_MARKSMAN_AT_YOUR_SERVICE.wav", 0x0000d516, 0xe8aeef8d),
				new KnownFile("VO_170_HE_THIS_IS_HOW_ITS_DONE.wav", 0x00009164, 0x3f0cc150),
				new KnownFile("VO_171_HE_I_MAKE_ANY_TEAM_LOOK_GOOD.wav", 0x0000a468, 0xb682a615),
				new KnownFile("VO_172_HE_I_GOT_THIS.wav", 0x00007642, 0x37874fa5),
				new KnownFile("VO_173_HE_I_NEVER_MISS.wav", 0x000075b8, 0xdea10b7c),
				new KnownFile("VO_193_HL_WHY_EVERYBODY_ALWAYS_PICK_ON_HULK.wav", 0x0000f736, 0x2db9b92b),
				new KnownFile("VO_195_HL_LEAVE_HULK_ALONE.wav", 0x0000af7c, 0x459750d7),
				new KnownFile("VO_196_HL_WHEN_IT_HULKS_TURN_TO_PLAY.wav", 0x0000c90c, 0xb4e5f6bc),
				new KnownFile("VO_197_HL_DONT_MAKE_HULK_COME_OVER_THERE.wav", 0x0000d4fe, 0x2e9c320d),
				new KnownFile("VO_199_HL_LAST_TIME_HULK_IN_NEW_YORK_HULK_BREAK_HARLEM.wav", 0x0001701c, 0x408a168e),
				new KnownFile("VO_200_HL_WHY_EVERYONE_ALWAYS_LAUGH_WHEN_HULK_TALK.wav", 0x00014852, 0xb1cbe402),
				new KnownFile("VO_208_HL_LEAVE_HULK_ALONE.wav", 0x00012e58, 0xe5cc0a94),
				new KnownFile("VO_223_HL_YOU_WANT_BALL_HULK_GIVE_YOU_BALL.wav", 0x00013d88, 0x73e9889c),
				new KnownFile("VO_227_HL_METAL_BALL_STAND_STILL_SO_HULK_CAN_SMASH.wav", 0x00019182, 0x59f0d05d),
				new KnownFile("VO_230_HL_CRUSH.wav", 0x00006564, 0x414c88a5),
				new KnownFile("VO_239_HL_HULK.wav", 0x000066a0, 0xdbc8a0dc),
				new KnownFile("VO_242_HL_BASH.wav", 0x0000d788, 0xa56c3df7),
				new KnownFile("VO_253_HL_ANGRY.wav", 0x0000b006, 0xde80f7f8),
				new KnownFile("VO_256_HL_SMASH.wav", 0x00009e7a, 0x5fae5883),
				new KnownFile("VO_259_HL_GIVE_HULK_BALL.wav", 0x00015fc2, 0x221708e4),
				new KnownFile("VO_266_HL_DONT_GET_HULK_ANGRY_YOU_NOT_LIKE_WHEN_HULK_ANGRY.wav", 0x0001ce82, 0x2132394a),
				new KnownFile("VO_267_HL_YOU_MAKE_HULK_ANGRY.wav", 0x0000c244, 0xf9024bbb),
				new KnownFile("VO_293_HL_WHAT_NUMBERS_FOR_NUMBERS_MAKE_HULK_DIZZY.wav", 0x00015a60, 0x301189eb),
				new KnownFile("VO_302_HL_HULK_STRONGEST_ONE_THERE_IS.wav", 0x0000e604, 0x5379d50c),
				new KnownFile("VO_303_HL_HULK_SAY_GET_BACK_HERE.wav", 0x0000a2d2, 0x322b348b),
				new KnownFile("VO_323_HL_HULK_SMASH_PUNY_PLAYER.wav", 0x0000e24c, 0xbf04cb6f),
				new KnownFile("VO_325_HL_WHAT_DOES_PUNY_PLAYER_WANT.wav", 0x0000ca8a, 0x49bb4375),
				new KnownFile("VO_341_IM_JARVIS_TRANSFER_40_MORE_POWER_TO_THE_THRUSTERS.wav", 0x0000f17a, 0x590af916),
				new KnownFile("VO_342_IM_OFFICIAL_CONSULTING_HOURS_ARE_BETWEEN_8_AND_5_EVERY_OT.wav", 0x00014c0c, 0xd737568c),
				new KnownFile("VO_343_IM_YOU_HAVE_REACHED_THE_LIFE_MODEL_DECOY_OF_TONY_STARK_PL.wav", 0x00017b90, 0x0279755b),
				new KnownFile("VO_344_IM_GENIUS_TAKES_TIME_UNLESS_YOURE_ME.wav", 0x0000b718, 0x70b554cf),
				new KnownFile("VO_345_IM_HOW_DOES_IT_FEEL_TO_BE_A_GENIUS_ONLY_I_KNOW_THE_ANSWER.wav", 0x00019d58, 0xe1253263),
				new KnownFile("VO_347_IM_JARVIS_FULL_POWER_TO_THE_REPULSERS.wav", 0x0000ba48, 0xfa09b89e),
				new KnownFile("VO_348_IM_AVENGERS_ASSEMBLE.wav", 0x00009740, 0x2e2de3c7),
				new KnownFile("VO_349_IM_IM_MORE_OF_A_LONE_WOLF.wav", 0x00008498, 0x713bf51b),
				new KnownFile("VO_350_IM_SUPERIOR_TECH_SUPERIOR_INTELLIGENCE_WHAT_CHANCE_DOES_A.wav", 0x00019f22, 0xd34d854c),
				new KnownFile("VO_351_IM_WEAPONS_CHARGING.wav", 0x00006532, 0xd4be9e69),
				new KnownFile("VO_352_IM_I_MAKE_ANY_SUIT_LOOK_GOOD_ESPECIALLY_THIS_ONE.wav", 0x00011ed2, 0x81358c90),
				new KnownFile("VO_353_IM_YEAH_APPARENTLY_IM_VOLATILE_SELF_OBSESSED_DONT_PLAY_WE.wav", 0x00019de6, 0x6ee22924),
				new KnownFile("VO_354_IM_JARVIS_CANCEL_MY_AFTERNOON_MEETINGS_THIS_IS_TOO_MUCH_F.wav", 0x00011786, 0x8594279c),
				new KnownFile("VO_356_IM_JARVIS_ACTIVATE_THE_UNIBEAM.wav", 0x00008fb4, 0xc9bb9365),
				new KnownFile("VO_357_IM_I_TOLD_YOU_I_DONT_WANT_TO_JOIN_YOUR_SUPER_SECRET_BOY_B.wav", 0x0000d21c, 0x41c60809),
				new KnownFile("VO_358_IM_THERES_NOTHING_LIKE_FLYING_AT_THE_SPEED_OF_SOUND_EY_JA.wav", 0x0000d3f4, 0x6ffd8975),
				new KnownFile("VO_359_IM_JARVIS_ARC_REACTOR_FULL_POWER.wav", 0x0000c224, 0x3416effd),
				new KnownFile("VO_360_IM_OK_IM_HERE_THE_PARTY_HAS_NOW_OFFICIALLY_STARTED.wav", 0x00010688, 0x39baba0e),
				new KnownFile("VO_417_IM_GENIUS_BILLIONAIRE_PLAYBOY_PHILANTHROPIST.wav", 0x0000dad4, 0x8e65612f),
				new KnownFile("VO_418_LO_YOU_ARE_BUT_AN_INSECT_TO_ME_BEGONE.wav", 0x0000feaa, 0x102a0d0d),
				new KnownFile("VO_426_LO_YOU_WERE_MADE_TO_BE_RULED.wav", 0x000127f6, 0xd903a058),
				new KnownFile("VO_428_LO_I_AM_LOKI_OF_ASGARD_AND_I_AM_BURDENED_WITH_GLORIOUS_PURPOSE.wav", 0x0001b9f4, 0x776cd006),
				new KnownFile("VO_430_LO_AN_ANT_HAS_NO_QUARREL_WITH_A_BOOT.wav", 0x0000eb98, 0xe18cc93a),
				new KnownFile("VO_434_LO_HOW_WILL_YOU_CONTINUE_TO_PLAY_YOUR_SILLY_GAME_WITHOUT_THIS.wav", 0x0001782a, 0xddbcdbac),
				new KnownFile("VO_435_LO_YOU_ARE_BUT_A_HUMAN_WHAT_HOPE_DO_YOU_HAVE_AGAINST_ME.wav", 0x000144b2, 0x33544dbc),
				new KnownFile("VO_437_LO_DO_YOU_POSSES_THE_TESSERACT_IF_NOT_THEN_GET_OUT_OF_MY_S.wav", 0x0001db76, 0xf38c68ae),
				new KnownFile("VO_438_LO_WHY_DONT_YOU_GO_BOTHER_MY_BROTHER_INSTEAD.wav", 0x000137b2, 0xc94b57c4),
				new KnownFile("VO_441_LO_I_WAS_A_KING_THE_RIGHTFUL_KING_OF_ASGARD_BETRAYED.wav", 0x00018da0, 0xda7ee96d),
				new KnownFile("VO_442_LO_IT_IS_I_LOKI_YOUR_NEXT_RULER.wav", 0x00015408, 0x3398c313),
				new KnownFile("VO_446_LO_KNEEL_BEFORE_ME.wav", 0x000079b0, 0x4be08f89),
				new KnownFile("VO_447_LO_IT_IS_MY_WILL_NOT_YOURS_THAT_THIS_PINBALL_MACHINE_OBEYS.wav", 0x000174c8, 0xcaaa38e2),
				new KnownFile("VO_448_LO_YET_ANOTHER_OF_EARTHS_ARTIFACTS_IN_MY_POSITION.wav", 0x00017906, 0x8b4167bc),
				new KnownFile("VO_449_LO_WHAT_MANNER_OF_THING_IS_THIS_IT_IS_NOT_FROM_ASGARD.wav", 0x000155fa, 0xa9cb6c91),
				new KnownFile("VO_450_LO_ANYTHING_I_CAN_TAKE_AWAY_FROM_YOU_BRINGS_A_SMILE_TO_MY_.wav", 0x0001bace, 0x3b6c6e02),
				new KnownFile("VO_451_LO_ILL_TAKE_THAT.wav", 0x00008320, 0x2e8c837d),
				new KnownFile("VO_452_LO_OH_WAS_THAT_YOUR_BALL_MY_APOLOGIES.wav", 0x00017da4, 0xd6c9d501),
				new KnownFile("VO_456_LO_I_GROW_TIRED_OF_YOUR_DRIBBLE_ITS_TIME_TO_END_THIS.wav", 0x00016f10, 0xe97063a2),
				new KnownFile("VO_457_LO_YOU_REALLY_HAVE_NO_IDEA_WITH_WHOM_YOU_SPEAK_DO_YOU_MORTAL.wav", 0x0001732e, 0xa017b341),
				new KnownFile("VO_458_LO_YOU_THINK_TO_THREATEN_ME.wav", 0x000090b6, 0x4171dbd3),
				new KnownFile("VO_466_LO_IM_IMPRESSED_I_DIDNT_THINK_YOU_HUMANS_HAD_THE_MENTAL_CA.wav", 0x00023370, 0xfe6b628d),
				new KnownFile("VO_471_LO_NO_IT_IS_I_WHO_SHOULD_BE_PINBALL_KING.wav", 0x00019958, 0x3517845c),
				new KnownFile("VO_480_LO_YOU_LACK_THE_SKILL_AND_FINESSE_TO_WIN.wav", 0x0000d9c4, 0x493d48d4),
				new KnownFile("VO_481_LO_YOURE_MOST_ASSUREDLY_NO_AVENGER.wav", 0x00012218, 0xb1ca0997),
				new KnownFile("VO_482_LAUGH_7.wav", 0x000058de, 0xafb894b3),
				new KnownFile("VO_483_LO_I_AM_A_GOD_AND_YOU_ARE_BUT_A_HUMAN_WHAT_COULD_YOU_POSSIBLY_HOPE_T.wav", 0x0001b02c, 0x5df9edf3),
				new KnownFile("VO_486_LO_OOPS_I_AM_SORRY_WAS_THAT_IN_YOUR_WAY.wav", 0x0001194a, 0x904af4eb),
				new KnownFile("VO_489_LO_HOW_CAN_YOU_HOPE_TO_DEFEAT_ME.wav", 0x0000d442, 0xbbd17a9d),
				new KnownFile("VO_491_LO_YOU_HAVE_WORN_OUT_YOUR_WELCOME.wav", 0x0000abd4, 0xe70e7528),
				new KnownFile("VO_497_LO_THIS_IS_LAUGHABLE.wav", 0x0000a0fc, 0x05611137),
				new KnownFile("VO_501_LO_I_SAID_KNEEEEEEEEEEELLLLLLLLLLLLLLLLL.wav", 0x0000e8e2, 0x66b704fa),
				new KnownFile("VO_506_LO_NOOOOOOOOOOO.wav", 0x00006fb8, 0xa52c44f1),
				new KnownFile("VO_512_LO_ARE_YOU_EVER_NOT_GOING_TO_FALL_FOR_THAT.wav", 0x0000c8ea, 0x31a33de2),
				new KnownFile("VO_513_LO_OH_TOO_BAD_HOW_AWFUL_IT_MUST_BE_TO_BE_HUMAN.wav", 0x00019e06, 0x5d255d1f),
				new KnownFile("VO_514_LO_THIS_PLEASES_ME.wav", 0x0000c4d8, 0x64e118ec),
				new KnownFile("VO_529_NF_INTELLIGENCE.wav", 0x0000966c, 0x787f7f61),
				new KnownFile("VO_530_NF_PHYSICAL_PROWESS.wav", 0x00009b14, 0xa03d6707),
				new KnownFile("VO_531_NF_POWER_SOURCE.wav", 0x00008114, 0xe7b6706e),
				new KnownFile("VO_532_NF_WEAPONS.wav", 0x00006906, 0x61b1da01),
				new KnownFile("VO_534_NF_EXPERTISE.wav", 0x0000891c, 0xa4c4458a),
				new KnownFile("VO_535_NF_NATASHA_ROMANOFF_CODENAME_BLACK_WIDOW.wav", 0x000123fe, 0x3ba23920),
				new KnownFile("VO_536_NF_SAVATE.wav", 0x00004480, 0x14d0aedf),
				new KnownFile("VO_537_NF_JUDO.wav", 0x000048fe, 0x855240c4),
				new KnownFile("VO_538_NF_NINJUTSU.wav", 0x000068a8, 0x36bd1233),
				new KnownFile("VO_539_NF_AIKIDO.wav", 0x000067de, 0x7555d9cd),
				new KnownFile("VO_540_NF_ESPIONAGE.wav", 0x00008a06, 0x36bf4fd8),
				new KnownFile("VO_541_NF_KARATE.wav", 0x0000719e, 0x80838312),
				new KnownFile("VO_542_NF_BOXING.wav", 0x00004eae, 0x3c25015a),
				new KnownFile("VO_543_NF_KUNG_FU.wav", 0x00006008, 0x33be7c54),
				new KnownFile("VO_544_NF_WIDOWS_LINE.wav", 0x000065de, 0xb7710b21),
				new KnownFile("VO_545_NF_WIDOWS_KISS.wav", 0x00007902, 0x153f5a1c),
				new KnownFile("VO_546_NF_HIGH.wav", 0x0000355c, 0x03cff140),
				new KnownFile("VO_547_NF_ATHLETIC.wav", 0x00006c06, 0x85f3d338),
				new KnownFile("VO_548_NF_WIDOWS_BITE.wav", 0x0000786e, 0x19e8afcf),
				new KnownFile("VO_549_NF_A_TROUBLED_AGENT_WITH_DIVIDED_LOYALTIES.wav", 0x00013e74, 0xafdde698),
				new KnownFile("VO_550_NF_RUSSIAN_SPY_TURNED_SHIELD_AGENT.wav", 0x0000ef86, 0x5f7c5e4f),
				new KnownFile("VO_551_NF_BLACK_WIDOW.wav", 0x000056c6, 0xbcc16eeb),
				new KnownFile("VO_552_NF_THE_BEAUTIFUL_DEADLY_ASSASSIN.wav", 0x0000fc7a, 0x2b6e985c),
				new KnownFile("VO_553_NF_PEAK_HUMAN_STRENGTH.wav", 0x00009234, 0x9c528e77),
				new KnownFile("VO_554_NF_STEVE_ROGERS_CODENAME_CAPTAIN_AMERICA.wav", 0x00015af4, 0x51416f48),
				new KnownFile("VO_556_NF_VAST_MILITARY_KNOWLEDGE.wav", 0x0000c84a, 0x789d53b9),
				new KnownFile("VO_557_NF_COVERT_OPS.wav", 0x000092be, 0x67e657e2),
				new KnownFile("VO_558_NF_SUPERIOR_ENDURANCE.wav", 0x0000c840, 0x863be5b6),
				new KnownFile("VO_559_NF_CUSTOM_MOTORCYCLE.wav", 0x0000a248, 0x5d3ef4bd),
				new KnownFile("VO_561_NF_ABOVE_AVERAGE.wav", 0x0000b008, 0x7d775e82),
				new KnownFile("VO_562_NF_INCREDIBLE_AGILITY.wav", 0x00009f88, 0xf203d582),
				new KnownFile("VO_563_NF_CUSTOM_BATTLE_VAN.wav", 0x0000bc78, 0x1b5c12b9),
				new KnownFile("VO_564_NF_VIBRANIUM_SHIELD.wav", 0x0000a6f0, 0x8026a56f),
				new KnownFile("VO_565_NF_CAPTAIN_AMERICA.wav", 0x00009d6a, 0x01d8d217),
				new KnownFile("VO_566_NF_WORLD_WAR_2_HERO_DISPLACED_IN_TIME.wav", 0x00012e2c, 0xe6d200bd),
				new KnownFile("VO_567_NF_A_BRILLIANT_BATTLEFIELD_TACTICIAN.wav", 0x0000efd4, 0x899b0c48),
				new KnownFile("VO_568_NF_THE_LIVING_LEGEND.wav", 0x00009060, 0x88c5aadc),
				new KnownFile("VO_569_NF_THE_SUPER_SOLDIER.wav", 0x00007f92, 0xa9036c6d),
				new KnownFile("VO_571_NF_CLINT_BARTON_CODENAME_HAWKEYE.wav", 0x00010f1c, 0xb41c2b82),
				new KnownFile("VO_572_NF_NUMEROUS_TRICK_ARROWS.wav", 0x0000c38e, 0x19ae696b),
				new KnownFile("VO_573_NF_GRANDMASTER_MARKSMAN.wav", 0x0000893e, 0x849f82c0),
				new KnownFile("VO_574_NF_DRAW_WEIGHT_BOW.wav", 0x0000788e, 0x3edf6cdf),
				new KnownFile("VO_575_NF_COVERT_OPS.wav", 0x00008a92, 0x28cf7bf8),
				new KnownFile("VO_577_NF_AVERAGE.wav", 0x00006b78, 0x2d6ae9b1),
				new KnownFile("VO_578_NF_NEVER_MISSES.wav", 0x00007eae, 0x3505d7c9),
				new KnownFile("VO_579_NF_A_SOLITARY_AGENT_WHO_HAS_TROUBLE_FOLLOWING_ORDERS.wav", 0x000152c2, 0xda3aca9d),
				new KnownFile("VO_580_NF_THE_EVER_VIGILANT_MARKSMAN.wav", 0x0000ac7e, 0xcd541fbb),
				new KnownFile("VO_581_NF_HAWKEYE.wav", 0x000056a4, 0x01043d73),
				new KnownFile("VO_582_NF_A_SPECIALIST_IN_MARKSMANSHIP_AND_MARTIAL_ARTS.wav", 0x00010bfc, 0xe801b8dc),
				new KnownFile("VO_583_NF_GENIUS_BILLIONAIRE_PLAYBOY_PHILANTHROPIST.wav", 0x00013e14, 0x9f6b0be1),
				new KnownFile("VO_585_NF_TONY_STARK_CODENAME_IRONMAN.wav", 0x00011a90, 0x03e55cff),
				new KnownFile("VO_586_NF_ADVANCED_WEAPONRY.wav", 0x00009950, 0x5253188c),
				new KnownFile("VO_587_NF_ROBOTICS.wav", 0x00006ac8, 0x6cfccbd8),
				new KnownFile("VO_588_NF_ARTIFICIAL_INTELLIGENCE.wav", 0x0000b97a, 0xd825ce1d),
				new KnownFile("VO_589_NF_CHEMISTRY.wav", 0x000053fa, 0x8384dd7d),
				new KnownFile("VO_590_NF_PHYSICS.wav", 0x00005cb0, 0x4119cb68),
				new KnownFile("VO_591_NF_ENGINEERING.wav", 0x00005a5c, 0xec8a341f),
				new KnownFile("VO_592_NF_GENIUS_LEVEL.wav", 0x0000687a, 0x9c235757),
				new KnownFile("VO_593_NF_UNI_BEAM.wav", 0x00007e42, 0x6ef099d1),
				new KnownFile("VO_594_NF_ARC_REACTOR_POWERED.wav", 0x0000ad14, 0xf7487c4b),
				new KnownFile("VO_596_NF_REPULSER_BLASTS.wav", 0x0000852c, 0x4e700bab),
				new KnownFile("VO_597_NF_HE_DOESNT_PLAY_WELL_WITH_OTHERS.wav", 0x0000bbaa, 0x9144201b),
				new KnownFile("VO_598_NF_A_VOLATILE_SELF_ABSORBED_RICH_BOY_WITH_THE_MOST_P.wav", 0x00020bcc, 0x8efdbd0a),
				new KnownFile("VO_599_NF_A_LEADER_IN_THE_FIELD_OF_ARTIFICIAL_ROBOTICS.wav", 0x00012548, 0x392de204),
				new KnownFile("VO_600_NF_A_VISIONARY_IN_WEAPONS.wav", 0x0000a464, 0xcf4ad2a3),
				new KnownFile("VO_601_NF_A_VISIONARY_IN_ENGINEERING.wav", 0x0000b44c, 0x3895bce4),
				new KnownFile("VO_602_NF_A_LEADER_IN_THE_FIELD_OF_ARTIFICIAL_INTELLIGENCE.wav", 0x0000fd64, 0x0d0c1b55),
				new KnownFile("VO_603_NF_TONY_STARK.wav", 0x00006644, 0x7a63f7a7),
				new KnownFile("VO_624_NF_UNARMED_COMBAT.wav", 0x00009344, 0x72315fe5),
				new KnownFile("VO_625_NF_MYSTICAL_ARTS.wav", 0x00009504, 0x86323b19),
				new KnownFile("VO_626_NF_MELEE_WEAPONS.wav", 0x0000819c, 0x369a88c1),
				new KnownFile("VO_626_NF_MYSTICAL_WEAPONS.wav", 0x00009fde, 0x57c12aaa),
				new KnownFile("VO_627_NF_WIND.wav", 0x00004228, 0x728b9014),
				new KnownFile("VO_630_NF_STORMS.wav", 0x000075f2, 0x2e3a8a54),
				new KnownFile("VO_631_NF_LIGHTNING.wav", 0x00007112, 0x032c69ac),
				new KnownFile("VO_632_NF_ENORMOUS_STRENGTH.wav", 0x00009496, 0x99d31948),
				new KnownFile("VO_634_NF_THOR.wav", 0x00003d0a, 0x27a3aee9),
				new KnownFile("VO_636_NF_AN_ASGARDIAN_WITH_UNPARALLELED_STRENGTH.wav", 0x00011298, 0x1796cacb),
				new KnownFile("VO_650_NF_SUPER_JACKPOT.wav", 0x000097b6, 0x69aa3841),
				new KnownFile("VO_667_NF_AVENGERS_ASSEMBLE.wav", 0x00007d5e, 0x6cb99862),
				new KnownFile("VO_687_NF_SKILL_SHOT.wav", 0x00006b32, 0x459d5116),
				new KnownFile("VO_718_TO_THE_CHITAURI_GROW_RESTLESS.wav", 0x00010dde, 0xc941b787),
				new KnownFile("VO_745_TR_THE_TESSERACT_BELONGS_ON_ASGARD.wav", 0x0000b22c, 0x4e11b836),
				new KnownFile("VO_747_TR_YOU_SPEAK_OF_CONTROL_YET_YOU_COURT_CHAOS.wav", 0x000108c4, 0x908a932c),
				new KnownFile("VO_748_TR_I_THOUGHT_HUMANS_WERE_MORE_EVOLVED_THEN_THIS.wav", 0x0000fb04, 0x7132d163),
				new KnownFile("VO_751_TR_FOR_ASGARD_1.wav", 0x00006eda, 0xe4fcdba7),
				new KnownFile("VO_752_TR_AVENGERS_ASSEMBLE.wav", 0x0000d104, 0xbd3fb320),
				new KnownFile("VO_779_TR_WHAT_MANNER_OF_TRICKERY_OR_SORCERY_IS_THIS.wav", 0x000125c8, 0xbaca1eb6),
				new KnownFile("VO_781_TR_BY_ODINS_BEARD_WHAT_IS_THAT_FLYING_CONTRAPTION.wav", 0x00016bf8, 0x733362af),
				new KnownFile("VO_786_TR_I_WILL_DEAL_WITH_THESE_VILLAINS.wav", 0x0000a7c4, 0xb46c3d91),
				new KnownFile("VO_787_TR_I_HAVE_UNFINISHED_BUSINESS_WITH_LOKI.wav", 0x0000d50c, 0xbc3c7ec0),
				new KnownFile("VO_790_TR_MIGHTY_BONUS.wav", 0x000080ca, 0x7f3ab6fc),
				new KnownFile("VO_791_TR_TO_ME_MY_BONUS.wav", 0x000096b4, 0x1ea7c1a6),
				new KnownFile("VO_BW_FX_03.wav", 0x00003b84, 0x56ad352d),
				new KnownFile("VO_HL_FX__05.wav", 0x0000486a, 0x7adb2fee),
				new KnownFile("VO_HL_FX__06.wav", 0x000043f6, 0x8fdfb843),
				new KnownFile("VO_HL_FX__13.wav", 0x00003ffe, 0x2d231500),
				new KnownFile("VO_TO_COSMIC_1.wav", 0x000078bc, 0x0de4296a),
				new KnownFile("VO_TO_COSMIC_CUBE_2.wav", 0x0000a938, 0xec103116),
				new KnownFile("VO_TO_IT_AWAKENS_BUT_HOW.wav", 0x00014ae0, 0x3f46ba96),
				new KnownFile("VO_TO_NOOOOOOO.wav", 0x000079f6, 0xa2720699),
				new KnownFile("VO_TO_PATIENCE_CHITAURI_YOUR_TIME_WILL_COME.wav", 0x0001b874, 0xc7e604e6),
				new KnownFile("VO_TO_SOON_THE_TESSERACTS_POWER_WILL_BE_OURS.wav", 0x0001e06e, 0x75624f35),
				new KnownFile("VO_TO_THAT_WAS_ALL_LUCK_HUMAN.wav", 0x0001602a, 0x5df61b63),
				new KnownFile("VO_TO_THATS_IMPOSSIBLE_NO_HUMAN_CAN_CONTROL_THE_TES.wav", 0x00020cd0, 0xe6ccd122),
				new KnownFile("VO_TO_THE_HUMANS_HAVE_ACTIVATED_THE_TESSERACT.wav", 0x00011d5a, 0x5b16926c),
				new KnownFile("VO_TO_THE_HUMANS_WILL_NEVER_CONTROL_THE_TESSERACTS_.wav", 0x0001a65e, 0xa9a546b9),
				new KnownFile("VO_TO_THE_INVASION_WILL_PROCEED_MY_LORD.wav", 0x00018fb6, 0xe2059dbf),
				new KnownFile("VO_TO_THE_TESSERACT_2.wav", 0x0000a2ec, 0x7a866b20),
				new KnownFile("VO_TO_THE_TESSERACT_IS_ACTIVE.wav", 0x0000ee38, 0xf72b8459),
				new KnownFile("VO_TO_THIS_DOES_NOT_BODE_WELL.wav", 0x00011a24, 0x894d62aa),
				new KnownFile("VO_TO_WE_MUST_STRIKE_NOW_BEFORE_THE_HUMANS_HARNESS_.wav", 0x0001ef06, 0x79778c36),
				new KnownFile("VO_TO_WE_WILL_NOT_ALLOW_YOU_TO_CONTROL_ITS_POWER.wav", 0x00019eb0, 0x0b04c774),
				new KnownFile("VO_TO_WHAT_HOW_DID_YOU_ACTIVATE_IT.wav", 0x0001c44a, 0x135a5019),
				new KnownFile("VO_TO_YOU_ARE_NOT_THE_WEAKLING_WE_EXPECTED.wav", 0x0001f2e6, 0x3628a2c3),
				new KnownFile("VO_TO_YOU_KNOW_NOTHING_OF_THE_TESSERACTS_TRUE_POWER.wav", 0x00018068, 0x3b90c007) } },
		};
	}

	// Pedretti's 2.0 kits for two 1990 machines, FunHouse 2.0 (Rudy's Nightmare) and Whirlwind: Total
	// Chaos: one program on the same Raspberry Pi 4, so their sets are put together alike, from the
	// kit's factory SD card image and the game's packages (.code)
	public class PedrettiKit
	{
		public string Name, Set, Title, Code; // Code: the code version the set is, and its packages
		// The kit's files, by their names: the card image, and the packages, the full one first
		public string Card;
		public string[] Packages;
		public string PackageStart;           // how a package of this game starts; null: any other
		// In the full package: the sounds, each a pack or a folder ('/' at its end), the kit's own
		// first, and the emulation board's firmware, an Intel HEX text that holds the 1990 game's ROMs
		public string[] Sounds;
		public string Firmware;
		// That game's ROM, where the set plays it: where it is in the image the firmware loads, its
		// size and its CRC
		public int ClassicAt, ClassicSize;
		public uint ClassicCrc;
		// What the end says of the 1990 game: when the set plays it, and when it does not
		public string Classic, NoClassic;
		// The driver's ROMs: the program and the dynamic linker
		public KnownFile[] Roms;

		// The root file system's files the games read, by their own trace: boot, attract and a game
		public static readonly string[] RootFiles = {
			"/lib/ld-linux-armhf.so.3",
			"/lib/libatomic.so.1", "/lib/libc.so.6", "/lib/libgcc_s.so.1", "/lib/libm.so.6",
			"/usr/lib/libSDL2-2.0.so.0", "/usr/lib/libSDL2_gfx-1.0.so.0", "/usr/lib/libSDL2_image-2.0.so.0",
			"/usr/lib/libSDL2_mixer-2.0.so.0", "/usr/lib/libSDL2_ttf-2.0.so.0",
			"/usr/lib/libavcodec.so.58", "/usr/lib/libavformat.so.58", "/usr/lib/libavutil.so.56",
			"/usr/lib/libswresample.so.3", "/usr/lib/libswscale.so.5",
			"/usr/lib/libboost_atomic.so.1.79.0", "/usr/lib/libboost_chrono.so.1.79.0", "/usr/lib/libboost_filesystem.so.1.79.0",
			"/usr/lib/libboost_system.so.1.79.0", "/usr/lib/libboost_thread.so.1.79.0",
			"/usr/lib/libbcm_host.so", "/usr/lib/libmmal_core.so", "/usr/lib/libmmal_util.so", "/usr/lib/libmmal_vc_client.so",
			"/usr/lib/libvchiq_arm.so", "/usr/lib/libvchostif.so", "/usr/lib/libvcos.so", "/usr/lib/libvcsm.so",
			"/usr/lib/libbz2.so.1.0", "/usr/lib/libcrypto.so.1.1", "/usr/lib/libssl.so.1.1", "/usr/lib/libdrm.so.2",
			"/usr/lib/libfreetype.so.6", "/usr/lib/libftdi1.so.2", "/usr/lib/libusb-1.0.so.0", "/usr/lib/libogg.so.0",
			"/usr/lib/libpng16.so.16", "/usr/lib/libstdc++.so.6", "/usr/lib/libtheoradec.so.1", "/usr/lib/libtheoraenc.so.1",
			"/usr/lib/libvorbis.so.0", "/usr/lib/libvorbisenc.so.2", "/usr/lib/libz.so.1",
			"/opt/os.txt",
		};

		// src/wpc/cgcfh2.c. The 1990 game's ROM is PinMAME's funh_l9.rom
		public static readonly PedrettiKit FunHouse = new PedrettiKit {
			Name = "FunHouse 2.0", Set = "fh2_11", Title = "FunHouse 2.0: Rudy's Nightmare 1.1",
			Code = "code 1.1: pinball-fh2-10.code with pinball-fh2-1010_1.code over it",
			Card = "sdcard10.zip", Packages = new[] { "pinball-fh2-10.code", "pinball-fh2-1010_1.code" },
			Sounds = new[] { "update/Funhouse_20.pspack", "update/Funhouse_Original.pspack" },
			Firmware = "update/fast/fh_e112_f201.hex", ClassicAt = 0x2f2c8, ClassicSize = 0x40000, ClassicCrc = 0xc8f90ff8,
			Classic = "The 1990 game's ROM (FunHouse L-9) is in the WPC emulation board's firmware: both games will play.",
			NoClassic = "The packages hold no WPC emulation board firmware with the 1990 game's ROM in it: the set will play Rudy's Nightmare only.",
			Roms = new[] { new KnownFile("/opt/pinterface", 0x003309d0, 0x76d204cf), new KnownFile("/lib/ld-linux-armhf.so.3", 0x0002c83c, 0x5886e281) } };

		// src/wpc/cgcww.c. Its sounds are a folder of WAV files. The 1990 game's ROMs are PinMAME's
		// whir_u26.l3 (twice: its socket takes 32 KB) and whir_u27.l3, one after the other
		public static readonly PedrettiKit Whirlwind = new PedrettiKit {
			Name = "Whirlwind: Total Chaos", Set = "whirltc_070", Title = "Whirlwind: Total Chaos 0.70",
			Code = "code 0.70: pinball-ww-070.code",
			Card = "sdcard11.zip", Packages = new[] { "pinball-ww-070.code" }, PackageStart = "pinball-ww",
			Sounds = new[] { "update/audio/Whirlwind_20/", "update/Whirlwind_Original.pspack" },
			Firmware = "update/_fast/ww_e125_f215_test.hex", ClassicAt = 0x5910c, ClassicSize = 0x10000, ClassicCrc = 0xbbda0865,
			Classic = "The 1990 game's ROMs (Whirlwind L-3) are in the System 11B emulation board's firmware: both games will play.",
			NoClassic = "The package holds no System 11B emulation board firmware with the 1990 game's ROMs in it: the set will play Total Chaos only.",
			Roms = new[] { new KnownFile("/opt/pinterface", 0x002f672c, 0xd8ee6f53), new KnownFile("/lib/ld-linux-armhf.so.3", 0x0002c83c, 0x5886e281) } };

		public static readonly PedrettiKit[] All = { Whirlwind, FunHouse };

		static bool IsPackage(string name) { return name.EndsWith(".code", StringComparison.OrdinalIgnoreCase); }

		// The kit these files are of, null for none: a package says so by its name, or the card image
		// by its own
		public static PedrettiKit Of(List<string> files)
		{
			PedrettiKit kit = null;
			string by = null;
			foreach (var file in files)
			{
				string name = Path.GetFileName(file);
				if (!IsPackage(name)) continue;
				PedrettiKit its = Array.Find(All, delegate(PedrettiKit k) { return k.PackageStart == null || name.StartsWith(k.PackageStart, StringComparison.OrdinalIgnoreCase); });
				if (kit != null && its != kit) throw new Exception(by + " and " + name + " are two games' packages, " + kit.Name + "'s and " + its.Name + "'s: choose one game's files.");
				kit = its; by = name;
			}
			foreach (var file in files)
				if (kit == null) kit = Array.Find(All, delegate(PedrettiKit k) { return string.Equals(Path.GetFileName(file), k.Card, StringComparison.OrdinalIgnoreCase); });
			return kit;
		}

		// The kit that has a file of exactly this name, null for none
		public static PedrettiKit With(string name)
		{
			return Array.Find(All, delegate(PedrettiKit k) {
				return string.Equals(name, k.Card, StringComparison.OrdinalIgnoreCase) || Array.Exists(k.Packages, delegate(string x) { return string.Equals(x, name, StringComparison.OrdinalIgnoreCase); });
			});
		}

		public static bool IsIn(string sound, string member) { return sound.EndsWith("/") ? member.StartsWith(sound, StringComparison.Ordinal) : member == sound; }

		// Where a package's file is on the machine, null when the set has no use for it: the program
		// and its assets at /opt as the machine's run.sh installs them, the sounds at /mnt, where the
		// machine keeps them (its USB stick), and the firmware at its package path
		public string GuestOf(string member)
		{
			if (member.StartsWith("update/pinball/", StringComparison.Ordinal)) return "/opt/" + member.Substring(15);
			if (Array.Exists(Sounds, delegate(string x) { return IsIn(x, member); })) return "/mnt/" + member.Substring(7);
			return member == Firmware ? "/" + member : null;
		}
	}

	// Tales of the Arabian Nights, Pedretti's remake of the 1996 game (a Raspberry Pi in the
	// machine): its set is the files the game loads, out of the root file system of the machine's
	// SD card image
	public static class TotanRemake
	{
		public const string Set = "totanr_0992", Title = "Tales of the Arabian Nights (Pedretti remake, 0.9.92)";
		public const string Version = "0.9.92";   // the game's version the set plays
		// The set's files by their paths on the machine, as the game's version has them:
		// src/wpc/cgctotan.c's ROMs (the program, its data, the dynamic linker and the libraries) and
		// the two sound data files the driver maps from the set
		public static readonly KnownFile[] Files = {
			new KnownFile("/home/pi/pp/pp", 0x007bde48, 0xd0ea058e),
			new KnownFile("/lib/ld-linux-aarch64.so.1", 0x000318a0, 0x4d65c50f),
			new KnownFile("/home/pi/pp/andata/attract.bmp", 0x0000c036, 0xa1a1c9a4),
			new KnownFile("/home/pi/pp/andata/i2c.so", 0x000075c3, 0x5e981c59),
			new KnownFile("/lib/aarch64-linux-gnu/libc.so.6", 0x001932d0, 0xe2a45c07),
			new KnownFile("/lib/aarch64-linux-gnu/libm.so.6", 0x00090858, 0xd53166be),
			new KnownFile("/lib/aarch64-linux-gnu/libdrm.so.2", 0x00020b08, 0x2c3a3270),
			new KnownFile("/lib/aarch64-linux-gnu/libqrencode.so.4", 0x0000caa8, 0x6913015f),
			new KnownFile("/lib/aarch64-linux-gnu/libpthread.so.0", 0x000107c8, 0xbb2d92db),
			new KnownFile("/lib/aarch64-linux-gnu/libgcc_s.so.1", 0x00020948, 0x013ec263),
			new KnownFile("/home/pi/pp/andata/dtt.so", 0x03ad2d06, 0x96b5c2af),
			new KnownFile("/home/pi/pp/andata/usb.so", 0x043c1d70, 0x29c1c127) };
	}

	// Stern Spike 2: the sets PinMAME knows. A set is the card's game folder with its subfolders,
	// the root partition's files the program loads (under root/) and the kernel (boot/zImage). Its
	// ROMs - the ROM block in src/wpc/spike2.c - are the folder's top-level files but its images,
	// and the root partition's files; the kernel the set was made with is no ROM
	public class Spike2Set
	{
		public string Set, Folder, Title;
		public KnownFile[] Roms;
		public KnownFile Kernel;

		// The root partition's ROMs: the same on every card so far
		static readonly KnownFile[] Root = new KnownFile[] {
			new KnownFile("root/lib/ld-linux.so.3", 0x00020cf8, 0xeefb6171),
			new KnownFile("root/lib/libc.so.6", 0x0012b650, 0x65b9748b),
			new KnownFile("root/lib/libcrypto.so.1.0.0", 0x00166778, 0x6726d24c),
			new KnownFile("root/lib/libdl.so.2", 0x000025f4, 0x220642d5),
			new KnownFile("root/lib/libgcc_s.so.1", 0x0001c424, 0xed1c5232),
			new KnownFile("root/lib/libm.so.6", 0x0006a5ec, 0x50fb4f73),
			new KnownFile("root/lib/libpthread.so.0", 0x000159ec, 0x2e4e29a2),
			new KnownFile("root/lib/librt.so.1", 0x000067b8, 0xc7134f97),
			new KnownFile("root/lib/libtinfo.so.5", 0x0001ca7c, 0x24888a30),
			new KnownFile("root/lib/libusb-1.0.so.0", 0x00012cfc, 0x8d94f559),
			new KnownFile("root/lib/libuuid.so.1", 0x00003088, 0xe64da102),
			new KnownFile("root/lib/libz.so.1", 0x00012300, 0x01731f1e),
			new KnownFile("root/usr/lib/libcurl.so.4", 0x0004be4c, 0x20ef0bff),
			new KnownFile("root/usr/lib/libfreetype.so.6", 0x000788b0, 0x32c27fd1),
			new KnownFile("root/usr/lib/libgmp.so.10", 0x0005ddf4, 0xfb1b4a1e),
			new KnownFile("root/usr/lib/libgnutls.so.28", 0x000f255c, 0x206a0e0f),
			new KnownFile("root/usr/lib/libhogweed.so.2", 0x00027b74, 0xbb4c89e1),
			new KnownFile("root/usr/lib/libnettle.so.4", 0x00030048, 0x66c8263f),
			new KnownFile("root/usr/lib/libnl-3.so.200", 0x0001727c, 0x72a5dba9),
			new KnownFile("root/usr/lib/libnl-genl-3.so.200", 0x00004088, 0x287fce82),
			new KnownFile("root/usr/lib/libreadline.so.6", 0x00037280, 0x70c67cab),
			new KnownFile("root/usr/lib/libstdc++.so.6", 0x000c59bc, 0x9990486b),
			new KnownFile("root/etc/fstab", 0x00000785, 0xe4c4be6b),
			new KnownFile("root/etc/ld.so.cache", 0x00003cc9, 0xf1959a7a),
			new KnownFile("root/usr/local/spike/VERSION.txt", 0x0000000d, 0xf9241edf) };
		static readonly KnownFile Kernel2021 = new KnownFile("boot/zImage", 0x005c2ea8, 0xeec4346e);

		static KnownFile[] WithRoot(KnownFile[] own) { var all = new KnownFile[own.Length + Root.Length]; own.CopyTo(all, 0); Root.CopyTo(all, own.Length); return all; }

		public static readonly Spike2Set[] All = new Spike2Set[] {
			new Spike2Set { Set = "aero_115h", Folder = "aerosmith_le", Title = "Aerosmith LE 1.15.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4node-LPC1112_101-1_19_0.hex", 0x00008784, 0x39f0d8f2),
				new KnownFile("coil4node-LPC1112_201-1_19_0.hex", 0x00008784, 0xd29cfbef),
				new KnownFile("coil4node-LPC1313-1_19_0.hex", 0x0000f839, 0x2ed6dade),
				new KnownFile("conagent", 0x0003ccac, 0x5cc1bfe6),
				new KnownFile("game", 0x005ced84, 0xf646228c),
				new KnownFile("hdmi_ws2812node-LPC1313-1_19_0.hex", 0x00009e0c, 0x22e7fad7),
				new KnownFile("hdminode-LPC1313-1_19_0.hex", 0x0000b494, 0x1bcf282e),
				new KnownFile("lcdnode-LPC1113_302-1_19_0.hex", 0x0000bfe5, 0xf040bb5a),
				new KnownFile("magsensornode-LPC812-1_19_0.hex", 0x00008784, 0x24ef1be4),
				new KnownFile("node4-LPC1124_303-1_19_0.hex", 0x00009e0c, 0x6629fcb8),
				new KnownFile("node4-LPC812-1_19_0.hex", 0x00008784, 0xc7c43677),
				new KnownFile("pinnode-LPC1112_101-1_19_0.hex", 0x00008784, 0x2cecea20),
				new KnownFile("pinnode-LPC1112_201-1_19_0.hex", 0x00008784, 0x779371e7),
				new KnownFile("pinnode-LPC1313-1_19_0.hex", 0x0001037d, 0xee4cfe70),
				new KnownFile("tmc2590node-LPC1313-1_19_0.hex", 0x00008784, 0xc48a4469),
				new KnownFile("tmc5041node-LPC1313-1_19_0.hex", 0x00009e0c, 0x8aba366c),
				new KnownFile("ws2812node-LPC1313-1_19_0.hex", 0x00009e0c, 0x60053846) }) },
			new Spike2Set { Set = "aero_116h", Folder = "aerosmith_le", Title = "Aerosmith LE 1.16.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xc644a4ad),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xdd8b423b),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x04417b21),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x84212b5e),
				new KnownFile("conagent", 0x0003cd88, 0x0c34491c),
				new KnownFile("game", 0x00606268, 0x7f3c87bd),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xd6a982c5),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x7b53810e),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xaa659964),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xa3cdebd0),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x1e9c3ae4),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xd22fcf37),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0xdd7479a0),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xc15a4137),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x9b01bc54),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0xe256e7ac),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x65929a1e),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xfc2f2399),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xae34a111) }) },
			new Spike2Set { Set = "aero_115", Folder = "aerosmith", Title = "Aerosmith Pro 1.15.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4node-LPC1112_101-1_19_0.hex", 0x00008784, 0x39f0d8f2),
				new KnownFile("coil4node-LPC1112_201-1_19_0.hex", 0x00008784, 0xd29cfbef),
				new KnownFile("coil4node-LPC1313-1_19_0.hex", 0x0000f839, 0x2ed6dade),
				new KnownFile("conagent", 0x0003ccac, 0x3c1ed9d6),
				new KnownFile("game", 0x005c890c, 0x4d5a634e),
				new KnownFile("hdmi_ws2812node-LPC1313-1_19_0.hex", 0x00009e0c, 0x22e7fad7),
				new KnownFile("hdminode-LPC1313-1_19_0.hex", 0x0000b494, 0x1bcf282e),
				new KnownFile("lcdnode-LPC1113_302-1_19_0.hex", 0x0000bfe5, 0xf040bb5a),
				new KnownFile("magsensornode-LPC812-1_19_0.hex", 0x00008784, 0x24ef1be4),
				new KnownFile("node4-LPC1124_303-1_19_0.hex", 0x00009e0c, 0x6629fcb8),
				new KnownFile("node4-LPC812-1_19_0.hex", 0x00008784, 0xc7c43677),
				new KnownFile("pinnode-LPC1112_101-1_19_0.hex", 0x00008784, 0x2cecea20),
				new KnownFile("pinnode-LPC1112_201-1_19_0.hex", 0x00008784, 0x779371e7),
				new KnownFile("pinnode-LPC1313-1_19_0.hex", 0x0001037d, 0xee4cfe70),
				new KnownFile("tmc2590node-LPC1313-1_19_0.hex", 0x00008784, 0xc48a4469),
				new KnownFile("tmc5041node-LPC1313-1_19_0.hex", 0x00009e0c, 0x8aba366c),
				new KnownFile("ws2812node-LPC1313-1_19_0.hex", 0x00009e0c, 0x60053846) }) },
			new Spike2Set { Set = "aero_116", Folder = "aerosmith", Title = "Aerosmith Pro 1.16.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xc644a4ad),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xdd8b423b),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x04417b21),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x84212b5e),
				new KnownFile("conagent", 0x0003cd88, 0xe41da088),
				new KnownFile("game", 0x005fdaa8, 0xd871e467),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xd6a982c5),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x7b53810e),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xaa659964),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xa3cdebd0),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x1e9c3ae4),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xd22fcf37),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0xdd7479a0),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xc15a4137),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x9b01bc54),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0xe256e7ac),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x65929a1e),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xfc2f2399),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xae34a111) }) },
			new Spike2Set { Set = "dpool_116h", Folder = "deadpool_le", Title = "Deadpool LE 1.16.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xe81ad7f9),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xe2d08d8a),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0xf5346e19),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xb3a28662),
				new KnownFile("conagent", 0x0003cd88, 0x8857634f),
				new KnownFile("game", 0x00690894, 0x86650aad),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x82557634),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x73a5bec5),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x8a9c8d19),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x64760daa),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x0abac934),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x8802bfba),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0xe419c037),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xcc4a68a5),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x7d5c132b),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0xb1dd14e8),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x3c41e84c),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x136d9ac9),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x33755760) }) },
			new Spike2Set { Set = "dpool_116", Folder = "deadpool_pro", Title = "Deadpool Pro 1.16.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xe81ad7f9),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xe2d08d8a),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0xf5346e19),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xb3a28662),
				new KnownFile("conagent", 0x0003cd88, 0x71f40fa7),
				new KnownFile("game", 0x0068e34c, 0x91b0c713),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x82557634),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x73a5bec5),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x8a9c8d19),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x64760daa),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x0abac934),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x8802bfba),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0xe419c037),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xcc4a68a5),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x7d5c132b),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0xb1dd14e8),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x3c41e84c),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x136d9ac9),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x33755760) }) },
			new Spike2Set { Set = "dnd_101h", Folder = "dungeons_and_dragons_le", Title = "Dungeons & Dragons LE 1.01.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x426869b2),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x21bf91b8),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x22bb1700),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x7179ac76),
				new KnownFile("conagent", 0x0003cd88, 0x500b2d13),
				new KnownFile("game", 0x0076eb98, 0xdbeeaac1),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x25332b93),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0xf44ab65e),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x17c87a7b),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x24a043c0),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x974fc2c2),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x127709ca),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0xcf3b50f4),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xd55272ff),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0xa09c70a9),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0xf033d706),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x82e1d213),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x9eab922f),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x81d5dd7d) }) },
			new Spike2Set { Set = "dnd_110h", Folder = "dungeons_and_dragons_le", Title = "Dungeons & Dragons LE 1.10.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_37_0.hex", 0x00010ec1, 0x1a524d7d),
				new KnownFile("coil4node-LPC1112_101-1_37_0.hex", 0x00008784, 0xaa33280d),
				new KnownFile("coil4node-LPC1112_201-1_37_0.hex", 0x00008784, 0x6a559a15),
				new KnownFile("coil4node-LPC1313-1_37_0.hex", 0x00010ec1, 0x136892a2),
				new KnownFile("conagent", 0x0003cd88, 0x5afd4e60),
				new KnownFile("game", 0x00771f90, 0x8b88ff14),
				new KnownFile("hdmi_ws2812node-LPC1313-1_37_0.hex", 0x00009e0c, 0xc0b0f15e),
				new KnownFile("hdminode-LPC1313-1_37_0.hex", 0x000092c8, 0xbef4fbdc),
				new KnownFile("lcdnode-LPC1113_302-1_37_0.hex", 0x0000bfe5, 0xc25acbec),
				new KnownFile("magsensornode-LPC812-1_37_0.hex", 0x00008784, 0x28d33ed7),
				new KnownFile("node4-LPC1124_303-1_37_0.hex", 0x00009e0c, 0x6e33cd8c),
				new KnownFile("node4-LPC812-1_37_0.hex", 0x00008784, 0xf6fc4fc8),
				new KnownFile("pinnode-LPC1112_101-1_37_0.hex", 0x00008784, 0x0aa57f0c),
				new KnownFile("pinnode-LPC1112_201-1_37_0.hex", 0x00008784, 0x2717498a),
				new KnownFile("pinnode-LPC1313-1_37_0.hex", 0x00012556, 0x1097862e),
				new KnownFile("tmc2590node-LPC1313-1_37_0.hex", 0x000092c8, 0xac640d60),
				new KnownFile("tmc5041node-LPC1313-1_37_0.hex", 0x0000a950, 0x72a586a5),
				new KnownFile("ws2812node-LPC1313-1_37_0.hex", 0x00009e0c, 0x9a77eba1),
				new KnownFile("ws2812pinnode-LPC1313-1_37_0.hex", 0x0000bfe5, 0xf1b909a8) }) },
			new Spike2Set { Set = "dnd_111h", Folder = "dungeons_and_dragons_le", Title = "Dungeons & Dragons LE 1.11.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_41_0.hex", 0x00011a12, 0x1b67a120),
				new KnownFile("coil4node-LPC1112_101-1_41_0.hex", 0x00008784, 0x205290a4),
				new KnownFile("coil4node-LPC1112_201-1_41_0.hex", 0x00008784, 0xa5d2d4f2),
				new KnownFile("coil4node-LPC1313-1_41_0.hex", 0x00011a12, 0xcf596974),
				new KnownFile("conagent", 0x0003cd88, 0xc651691b),
				new KnownFile("game", 0x007739d0, 0x31d3d50d),
				new KnownFile("hdmi_ws2812node-LPC1313-1_41_0.hex", 0x00009e0c, 0xd69281ff),
				new KnownFile("hdminode-LPC1313-1_41_0.hex", 0x000092c8, 0x24b64e6f),
				new KnownFile("lcdnode-LPC1113_302-1_41_0.hex", 0x0000bfe5, 0xa50e082a),
				new KnownFile("magsensornode-LPC812-1_41_0.hex", 0x00008784, 0xe6dfdb32),
				new KnownFile("node4-LPC1124_303-1_41_0.hex", 0x00009e0c, 0x6940abe1),
				new KnownFile("node4-LPC812-1_41_0.hex", 0x00008784, 0x85936c7b),
				new KnownFile("pinnode-LPC1112_101-1_41_0.hex", 0x00008784, 0xab688c41),
				new KnownFile("pinnode-LPC1112_201-1_41_0.hex", 0x00008784, 0xbaefc77f),
				new KnownFile("pinnode-LPC1313-1_41_0.hex", 0x00012556, 0x50467581),
				new KnownFile("tmc2590node-LPC1313-1_41_0.hex", 0x000092c8, 0x689fc1f2),
				new KnownFile("tmc5041node-LPC1313-1_41_0.hex", 0x0000a950, 0xd9ba06e4),
				new KnownFile("ws2812node-LPC1313-1_41_0.hex", 0x00009e0c, 0xc8b8c237),
				new KnownFile("ws2812pinnode-LPC1313-1_41_0.hex", 0x0000cb29, 0xfafb68b5) }) },
			new Spike2Set { Set = "dnd_111", Folder = "dungeons_and_dragons_pro", Title = "Dungeons & Dragons Pro 1.11.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_41_0.hex", 0x00011a12, 0x1b67a120),
				new KnownFile("coil4node-LPC1112_101-1_41_0.hex", 0x00008784, 0x205290a4),
				new KnownFile("coil4node-LPC1112_201-1_41_0.hex", 0x00008784, 0xa5d2d4f2),
				new KnownFile("coil4node-LPC1313-1_41_0.hex", 0x00011a12, 0xcf596974),
				new KnownFile("conagent", 0x0003cd88, 0x05d07d0b),
				new KnownFile("game", 0x00763ba0, 0xf8dae0f7),
				new KnownFile("hdmi_ws2812node-LPC1313-1_41_0.hex", 0x00009e0c, 0xd69281ff),
				new KnownFile("hdminode-LPC1313-1_41_0.hex", 0x000092c8, 0x24b64e6f),
				new KnownFile("lcdnode-LPC1113_302-1_41_0.hex", 0x0000bfe5, 0xa50e082a),
				new KnownFile("magsensornode-LPC812-1_41_0.hex", 0x00008784, 0xe6dfdb32),
				new KnownFile("node4-LPC1124_303-1_41_0.hex", 0x00009e0c, 0x6940abe1),
				new KnownFile("node4-LPC812-1_41_0.hex", 0x00008784, 0x85936c7b),
				new KnownFile("pinnode-LPC1112_101-1_41_0.hex", 0x00008784, 0xab688c41),
				new KnownFile("pinnode-LPC1112_201-1_41_0.hex", 0x00008784, 0xbaefc77f),
				new KnownFile("pinnode-LPC1313-1_41_0.hex", 0x00012556, 0x50467581),
				new KnownFile("tmc2590node-LPC1313-1_41_0.hex", 0x000092c8, 0x689fc1f2),
				new KnownFile("tmc5041node-LPC1313-1_41_0.hex", 0x0000a950, 0xd9ba06e4),
				new KnownFile("ws2812node-LPC1313-1_41_0.hex", 0x00009e0c, 0xc8b8c237),
				new KnownFile("ws2812pinnode-LPC1313-1_41_0.hex", 0x0000cb29, 0xfafb68b5) }) },
			new Spike2Set { Set = "jb60_111h", Folder = "james_bond_60th_le", Title = "James Bond 007 60th Anniversary LE 1.11.0", Kernel = new KnownFile("boot/zImage", 0x005c2e70, 0xd1f37fd2), Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xb884978e),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x01bdca81),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x4cf6fda8),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x6133f5ce),
				new KnownFile("conagent", 0x0003cd88, 0x0b352f64),
				new KnownFile("game", 0x005e3938, 0xb6b8eaea),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x2a738477),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x10a4bca5),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xf49c3f29),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x70c81c0c),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x70a15131),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xf639be6d),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x24259469),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xafb87ee9),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0xe578f36f),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x7af4a6f7),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xb4f0a0b6),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x500495c4),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x42da9594) }) },
			new Spike2Set { Set = "jb007_106h", Folder = "james_bond_le", Title = "James Bond 007 LE 1.06.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xea75d68e),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xde55853b),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0xd0dc6a7e),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x598b66f0),
				new KnownFile("conagent", 0x0003cd88, 0xfa24c456),
				new KnownFile("game", 0x0080bc60, 0xa3d8cd9c),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x6a677ffb),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x057deec0),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x4dc4abe1),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xc67562f6),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x385534fc),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xaacd95e6),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0xfe4e5650),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xe62c297c),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x0a81644d),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x777a8771),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xa251f560),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xa068a551),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xc2dc8b5f) }) },
			new Spike2Set { Set = "jb007_106", Folder = "james_bond_pro", Title = "James Bond 007 Pro 1.06.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xea75d68e),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xde55853b),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0xd0dc6a7e),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x598b66f0),
				new KnownFile("conagent", 0x0003cd88, 0x19e0760b),
				new KnownFile("game", 0x008054d0, 0x6821fb67),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x6a677ffb),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x057deec0),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x4dc4abe1),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xc67562f6),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x385534fc),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xaacd95e6),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0xfe4e5650),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xe62c297c),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x0a81644d),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x777a8771),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xa251f560),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xa068a551),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xc2dc8b5f) }) },
			new Spike2Set { Set = "kkong_097h", Folder = "king_kong_le", Title = "King Kong: Myth of Terror Island LE 0.97.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x1104cf68),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x4c041f59),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x14a77419),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x7b04be8c),
				new KnownFile("conagent", 0x0003cd88, 0x1642325b),
				new KnownFile("game", 0x0088711c, 0x87b9bc1c),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xe2a28d1a),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x554ea166),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x89d101bc),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x3dae106e),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x0884780e),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x516ec2f7),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x46abadd9),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x4634fc0d),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x81d23c58),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0xd601b4b9),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xd661b4f3),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xb935e435),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xf7f97797) }) },
			new Spike2Set { Set = "kkong_100h", Folder = "king_kong_le", Title = "King Kong: Myth of Terror Island LE 1.00.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_42_0.hex", 0x00010ec1, 0x1292e5eb),
				new KnownFile("coil4node-LPC1112_101-1_42_0.hex", 0x00008784, 0x079eb893),
				new KnownFile("coil4node-LPC1112_201-1_42_0.hex", 0x00008784, 0x247d47ed),
				new KnownFile("coil4node-LPC1313-1_42_0.hex", 0x00010ec1, 0xdfffbd24),
				new KnownFile("conagent", 0x0003cd88, 0xb4cad678),
				new KnownFile("game", 0x00885e0c, 0x7de32cc9),
				new KnownFile("hdmi_ws2812node-LPC1313-1_42_0.hex", 0x00009e0c, 0x1c97f8ee),
				new KnownFile("hdminode-LPC1313-1_42_0.hex", 0x000092c8, 0x56c4aba9),
				new KnownFile("lcdnode-LPC1113_302-1_42_0.hex", 0x0000bfe5, 0xb7e1212c),
				new KnownFile("magsensornode-LPC812-1_42_0.hex", 0x00008784, 0x310da08f),
				new KnownFile("node4-LPC1124_303-1_42_0.hex", 0x00009e0c, 0x32fda302),
				new KnownFile("node4-LPC812-1_42_0.hex", 0x00008784, 0x0691885a),
				new KnownFile("pinnode-LPC1112_101-1_42_0.hex", 0x00008784, 0x41a3daa2),
				new KnownFile("pinnode-LPC1112_201-1_42_0.hex", 0x00008784, 0x8c192093),
				new KnownFile("pinnode-LPC1313-1_42_0.hex", 0x00011a12, 0x34589f49),
				new KnownFile("tmc2590node-LPC1313-1_42_0.hex", 0x000092c8, 0xb1a2e04f),
				new KnownFile("tmc5041node-LPC1313-1_42_0.hex", 0x0000a950, 0x555962fa),
				new KnownFile("ws2812node-LPC1313-1_42_0.hex", 0x00009e0c, 0xe1a1adc3),
				new KnownFile("ws2812pinnode-LPC1313-1_42_0.hex", 0x0000cb29, 0x43e30fb6) }) },
			new Spike2Set { Set = "kkong_101h", Folder = "king_kong_le", Title = "King Kong: Myth of Terror Island LE 1.01.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_42_0.hex", 0x00010ec1, 0x96efa0e6),
				new KnownFile("coil4node-LPC1112_101-1_42_0.hex", 0x00008784, 0xccfc6387),
				new KnownFile("coil4node-LPC1112_201-1_42_0.hex", 0x00008784, 0xd4fbabee),
				new KnownFile("coil4node-LPC1313-1_42_0.hex", 0x00010ec1, 0xc6202ef5),
				new KnownFile("conagent", 0x0003cd88, 0x5b46dd71),
				new KnownFile("game", 0x0088a8bc, 0xc0504c5d),
				new KnownFile("hdmi_ws2812node-LPC1313-1_42_0.hex", 0x00009e0c, 0x980c5f4e),
				new KnownFile("hdminode-LPC1313-1_42_0.hex", 0x000092c8, 0xc40ba883),
				new KnownFile("lcdnode-LPC1113_302-1_42_0.hex", 0x0000bfe5, 0x7869e209),
				new KnownFile("magsensornode-LPC812-1_42_0.hex", 0x00008784, 0x9060d055),
				new KnownFile("node4-LPC1124_303-1_42_0.hex", 0x00009e0c, 0x5eb1dd07),
				new KnownFile("node4-LPC812-1_42_0.hex", 0x00008784, 0x5a15abd1),
				new KnownFile("pinnode-LPC1112_101-1_42_0.hex", 0x00008784, 0x77fbf1b3),
				new KnownFile("pinnode-LPC1112_201-1_42_0.hex", 0x00008784, 0x4355b4cd),
				new KnownFile("pinnode-LPC1313-1_42_0.hex", 0x00011a12, 0x525810e2),
				new KnownFile("tmc2590node-LPC1313-1_42_0.hex", 0x000092c8, 0x8b506885),
				new KnownFile("tmc5041node-LPC1313-1_42_0.hex", 0x0000a950, 0xf0c1fe7c),
				new KnownFile("ws2812node-LPC1313-1_42_0.hex", 0x00009e0c, 0xf396b9e0),
				new KnownFile("ws2812pinnode-LPC1313-1_42_0.hex", 0x0000cb29, 0x1ced37c7) }) },
			new Spike2Set { Set = "kkong_101", Folder = "king_kong_pro", Title = "King Kong: Myth of Terror Island Pro 1.01.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_42_0.hex", 0x00010ec1, 0x96efa0e6),
				new KnownFile("coil4node-LPC1112_101-1_42_0.hex", 0x00008784, 0xccfc6387),
				new KnownFile("coil4node-LPC1112_201-1_42_0.hex", 0x00008784, 0xd4fbabee),
				new KnownFile("coil4node-LPC1313-1_42_0.hex", 0x00010ec1, 0xc6202ef5),
				new KnownFile("conagent", 0x0003cd88, 0x785266b4),
				new KnownFile("game", 0x0087a3d0, 0x05ab512c),
				new KnownFile("hdmi_ws2812node-LPC1313-1_42_0.hex", 0x00009e0c, 0x980c5f4e),
				new KnownFile("hdminode-LPC1313-1_42_0.hex", 0x000092c8, 0xc40ba883),
				new KnownFile("lcdnode-LPC1113_302-1_42_0.hex", 0x0000bfe5, 0x7869e209),
				new KnownFile("magsensornode-LPC812-1_42_0.hex", 0x00008784, 0x9060d055),
				new KnownFile("node4-LPC1124_303-1_42_0.hex", 0x00009e0c, 0x5eb1dd07),
				new KnownFile("node4-LPC812-1_42_0.hex", 0x00008784, 0x5a15abd1),
				new KnownFile("pinnode-LPC1112_101-1_42_0.hex", 0x00008784, 0x77fbf1b3),
				new KnownFile("pinnode-LPC1112_201-1_42_0.hex", 0x00008784, 0x4355b4cd),
				new KnownFile("pinnode-LPC1313-1_42_0.hex", 0x00011a12, 0x525810e2),
				new KnownFile("tmc2590node-LPC1313-1_42_0.hex", 0x000092c8, 0x8b506885),
				new KnownFile("tmc5041node-LPC1313-1_42_0.hex", 0x0000a950, 0xf0c1fe7c),
				new KnownFile("ws2812node-LPC1313-1_42_0.hex", 0x00009e0c, 0xf396b9e0),
				new KnownFile("ws2812pinnode-LPC1313-1_42_0.hex", 0x0000cb29, 0x1ced37c7) }) },
			new Spike2Set { Set = "jpark_116h", Folder = "jurassic_park_le", Title = "Jurassic Park LE 1.16.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xd1e65858),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xcaf83e91),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x0548c3bc),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xc234f622),
				new KnownFile("conagent", 0x0003cd88, 0x957b63a9),
				new KnownFile("game", 0x0071d3dc, 0xfd83b289),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xd8ef8a70),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0xfa44c9a0),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x2922cb42),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xdc72333e),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x70257557),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x6c1b3567),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x6fc68d09),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x7d0bfbe9),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x49c8d4b6),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0xbf8017d2),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x05770c1f),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xd503a4dd),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xdf7f811b) }) },
			new Spike2Set { Set = "jpark_116", Folder = "jurassic_park_pro", Title = "Jurassic Park Pro 1.16.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xd1e65858),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xcaf83e91),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x0548c3bc),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xc234f622),
				new KnownFile("conagent", 0x0003cd88, 0x96309411),
				new KnownFile("game", 0x0070d8d8, 0xf61b56f0),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xd8ef8a70),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0xfa44c9a0),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x2922cb42),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xdc72333e),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x70257557),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x6c1b3567),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x6fc68d09),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x7d0bfbe9),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x49c8d4b6),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0xbf8017d2),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x05770c1f),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xd503a4dd),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xdf7f811b) }) },
			new Spike2Set { Set = "jpark_105e", Folder = "jurassic_park_the_pin", Title = "Jurassic Park Home Edition 1.05.0", Kernel = new KnownFile("boot/zImage", 0x005c2e70, 0xd1f37fd2), Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x97e1049e),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xfa203809),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x8ff938cc),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x1c0ab6c9),
				new KnownFile("conagent", 0x0003cd88, 0xbe35a84f),
				new KnownFile("game", 0x00580870, 0x5dd3a052),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xc07bd63e),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0xb0ede337),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xfd999c2a),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x4843c169),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x75e4feda),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x45cb864c),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x073dfcd8),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x3f9cd8a7),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x42e72e62),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x4de1ec48),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x4af70d59),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x7e599aa0),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xf6fb62eb) }) },
			new Spike2Set { Set = "swars_131h", Folder = "star_wars_le", Title = "Star Wars LE 1.31.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xb59e7f76),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x17a6cbff),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0xd58d2d08),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xbd83253d),
				new KnownFile("conagent", 0x0003cd88, 0x4d35c38a),
				new KnownFile("game", 0x006633fc, 0x6a3b24fa),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x06bbd2e8),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0xc1f3a17c),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x6521a900),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x56b89630),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xaca0174f),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x08f7a8a6),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0xd94958c7),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xe2bf142f),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0xbd76a9af),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x7b2999df),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xa2f3e930),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x32cdf183),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x1bfb93f1) }) },
			new Spike2Set { Set = "swars_131", Folder = "star_wars_pro", Title = "Star Wars Pro 1.31.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xb59e7f76),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x17a6cbff),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0xd58d2d08),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xbd83253d),
				new KnownFile("conagent", 0x0003cd88, 0xd0c20d63),
				new KnownFile("game", 0x0065a35c, 0x1d647a6b),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x06bbd2e8),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0xc1f3a17c),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x6521a900),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x56b89630),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xaca0174f),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x08f7a8a6),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0xd94958c7),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xe2bf142f),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0xbd76a9af),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x7b2999df),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xa2f3e930),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x32cdf183),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x1bfb93f1) }) },
			new Spike2Set { Set = "swars_110e", Folder = "star_wars_elg", Title = "Star Wars Home Edition 1.10.0", Kernel = new KnownFile("boot/zImage", 0x005c2e70, 0xd1f37fd2), Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xc4c5ec14),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xdeb1526f),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0xafc5c2c0),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xaedd1b95),
				new KnownFile("conagent", 0x0003cd88, 0x1243239b),
				new KnownFile("game", 0x00572250, 0xb160af18),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x2a836a9e),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0xb5ac558a),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xb23d8392),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x69efa0d5),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x6d7aee07),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xa8739048),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x6465cd0c),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x5fea9313),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x1853ce69),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0xcc97cfe9),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x498423c6),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xaee17f98),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x0d1b78f4) }) },
			new Spike2Set { Set = "beatles_128h", Folder = "beatles", Title = "The Beatles 1.28.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x71f7ab0d),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x2256fff3),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x89d5bd1b),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x555d2813),
				new KnownFile("conagent", 0x0003cd88, 0x09a1b916),
				new KnownFile("game", 0x0056a6c4, 0x7a67560c),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x9c95fb91),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x7dd14b32),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x082357d7),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xcc8bc503),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x5f4c791a),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x73b142cf),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x30033832),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xa43de12e),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x998746c4),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x34961c18),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x994cc931),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xb050a614),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xefdb9785) }) },
			new Spike2Set { Set = "beatles_129h", Folder = "beatles", Title = "The Beatles 1.29.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xc436a1b8),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xa36a659c),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0xa98509ae),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x48be6ee8),
				new KnownFile("conagent", 0x0003cd88, 0xa9c88b12),
				new KnownFile("game", 0x0056f3bc, 0xd58d8666),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x6cec5902),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0xc781636e),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xf1ed0620),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x23f1918d),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xe13d39fd),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xaa815d25),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x0d6a124e),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x7b9b6678),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0xc4f60c1d),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x73857d68),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xc6311c79),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xe8a53191),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xe3a33541) }) },
			new Spike2Set { Set = "rush_119h", Folder = "rush_le", Title = "Rush LE 1.19.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xed96305f),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xc27404eb),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x4972c125),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x52828ea5),
				new KnownFile("conagent", 0x0003cd88, 0x6a7c58a5),
				new KnownFile("game", 0x0b63569c, 0x7ea6d12f),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xeef4ceb7),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x89326f07),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x006d46d5),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x9f965f59),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xb571c86a),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x1e4c7de0),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x8ecbbbeb),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xc89ff7be),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0xcaf53797),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x9ffa195f),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x127e1eec),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xa74b2041),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x2aef0e40) }) },
			new Spike2Set { Set = "rush_119", Folder = "rush_pro", Title = "Rush Pro 1.19.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xed96305f),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xc27404eb),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x4972c125),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x52828ea5),
				new KnownFile("conagent", 0x0003cd88, 0xc327f34c),
				new KnownFile("game", 0x0b62a56c, 0x76b7b636),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xeef4ceb7),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x89326f07),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x006d46d5),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x9f965f59),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xb571c86a),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x1e4c7de0),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x8ecbbbeb),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xc89ff7be),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0xcaf53797),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x9ffa195f),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x127e1eec),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xa74b2041),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x2aef0e40) }) },
			new Spike2Set { Set = "munsters_128h", Folder = "munsters_le", Title = "The Munsters LE 1.28.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xcf117f1e),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xd5eb7528),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x9d673357),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xc277c6d3),
				new KnownFile("conagent", 0x0003cd88, 0x61494d71),
				new KnownFile("game", 0x0058a4d0, 0x9515f1b1),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xb5d2f473),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x84ffad6c),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x9601ce9d),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x100cc09c),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x939ef45a),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x8d4d6a5d),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x843bf43e),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x5abfe144),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0xfb27656d),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x4dacaa9d),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xb9ab2411),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xaf4a12c3),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xf189082c) }) },
			new Spike2Set { Set = "munsters_128", Folder = "munsters_pro", Title = "The Munsters Pro 1.28.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xcf117f1e),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xd5eb7528),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x9d673357),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xc277c6d3),
				new KnownFile("conagent", 0x0003cd88, 0x0a89bd71),
				new KnownFile("game", 0x005893d0, 0x6a277327),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xb5d2f473),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x84ffad6c),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x9601ce9d),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x100cc09c),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x939ef45a),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x8d4d6a5d),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x843bf43e),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x5abfe144),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0xfb27656d),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x4dacaa9d),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xb9ab2411),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xaf4a12c3),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xf189082c) }) },
			new Spike2Set { Set = "iron_117h", Folder = "iron_maiden_le", Title = "Iron Maiden: Legacy of the Beast LE 1.17.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xa3ebf40b),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x9e86716f),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x7c10c900),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xfb33f3f1),
				new KnownFile("conagent", 0x0003cd88, 0x2fca310a),
				new KnownFile("game", 0x0060f268, 0x2631ee47),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xf1688011),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x602ddea1),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x1a29f11f),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xc7ea62c4),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xaba78d39),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x641ef7f7),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x66d5caa1),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xba08c6b9),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x1a3a6c1f),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x461bd527),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xa2014188),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xd253aa06),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x6673131b) }) },
			new Spike2Set { Set = "iron_118h", Folder = "iron_maiden_le", Title = "Iron Maiden: Legacy of the Beast LE 1.18.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xae4522e3),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x726ace86),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x55bdbe30),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x3344d91c),
				new KnownFile("conagent", 0x0003cd88, 0x86d5729a),
				new KnownFile("game", 0x0060e358, 0x96be1990),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xe4ffedbe),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x5816beda),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x25d7f95c),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xa7c35c45),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x271fb7c2),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xa20f20cd),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x1591bae1),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x5d8c62dd),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x5a556456),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x03152de5),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x66a15c27),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x607f758f),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xfaee7b78) }) },
			new Spike2Set { Set = "iron_118", Folder = "iron_maiden_pro", Title = "Iron Maiden: Legacy of the Beast Pro 1.18.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xae4522e3),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x726ace86),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x55bdbe30),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x3344d91c),
				new KnownFile("conagent", 0x0003cd88, 0x061c588e),
				new KnownFile("game", 0x005f7860, 0xb2ac6baf),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xe4ffedbe),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x5816beda),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x25d7f95c),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xa7c35c45),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x271fb7c2),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xa20f20cd),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x1591bae1),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x5d8c62dd),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x5a556456),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x03152de5),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x66a15c27),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x607f758f),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xfaee7b78) }) },
			new Spike2Set { Set = "gotg_115h", Folder = "guardians_le", Title = "Guardians of the Galaxy LE 1.15.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xbcb8bca8),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xfc5f3667),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x596cce86),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x21205c17),
				new KnownFile("conagent", 0x0003cd88, 0x1534f2b3),
				new KnownFile("game", 0x005dd750, 0x46f768eb),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x73304d1e),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x368831c4),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x26cd47ed),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x59347fb9),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xc589e1a2),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xef6b36bb),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0xd5a0f9e2),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xa849e9ce),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0xfd4ecde2),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0xe507b801),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xdc45aa26),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x1c1c8cb9),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xdc7ff588) }) },
			new Spike2Set { Set = "gotg_115", Folder = "guardians", Title = "Guardians of the Galaxy Pro 1.15.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xbcb8bca8),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xfc5f3667),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x596cce86),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x21205c17),
				new KnownFile("conagent", 0x0003cd88, 0xcae7f42c),
				new KnownFile("game", 0x005db7c0, 0x08a9c1aa),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x73304d1e),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x368831c4),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x26cd47ed),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x59347fb9),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xc589e1a2),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xef6b36bb),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0xd5a0f9e2),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xa849e9ce),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0xfd4ecde2),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0xe507b801),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xdc45aa26),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x1c1c8cb9),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xdc7ff588) }) },
			new Spike2Set { Set = "stle_112h", Folder = "stranger_things_le", Title = "Stranger Things LE 1.12.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4node-LPC1112_101-1_19_0.hex", 0x00008784, 0x537d4bf4),
				new KnownFile("coil4node-LPC1112_201-1_19_0.hex", 0x00008784, 0x751bcfea),
				new KnownFile("coil4node-LPC1313-1_19_0.hex", 0x0000f839, 0x4434f90f),
				new KnownFile("conagent", 0x0003ccac, 0x693ddaf3),
				new KnownFile("game", 0x0075b7cc, 0xf889664d),
				new KnownFile("hdmi_ws2812node-LPC1313-1_19_0.hex", 0x00009e0c, 0x3459b249),
				new KnownFile("hdminode-LPC1313-1_19_0.hex", 0x0000b494, 0xb403c054),
				new KnownFile("lcdnode-LPC1113_302-1_19_0.hex", 0x0000bfe5, 0x9e10fde1),
				new KnownFile("magsensornode-LPC812-1_19_0.hex", 0x00008784, 0x317f95fe),
				new KnownFile("node4-LPC1124_303-1_19_0.hex", 0x00009e0c, 0x4c5b6f10),
				new KnownFile("node4-LPC812-1_19_0.hex", 0x00008784, 0x7d3d919d),
				new KnownFile("pinnode-LPC1112_101-1_19_0.hex", 0x00008784, 0xe57576b0),
				new KnownFile("pinnode-LPC1112_201-1_19_0.hex", 0x00008784, 0xd5161c14),
				new KnownFile("pinnode-LPC1313-1_19_0.hex", 0x0001037d, 0x27e1c458),
				new KnownFile("tmc2590node-LPC1313-1_19_0.hex", 0x00008784, 0x5398a267),
				new KnownFile("tmc5041node-LPC1313-1_19_0.hex", 0x00009e0c, 0x045bc43f),
				new KnownFile("ws2812node-LPC1313-1_19_0.hex", 0x00009e0c, 0x01f58b9c) }) },
			new Spike2Set { Set = "stle_113h", Folder = "stranger_things_le", Title = "Stranger Things LE 1.13.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x75ef6cf3),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x16ce889e),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x45f93637),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xd7fb7753),
				new KnownFile("conagent", 0x0003cd88, 0x1b569c72),
				new KnownFile("game", 0x00803b04, 0x46f40fd7),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xa893ea19),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0xcbf8e055),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xd8cd7602),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x15ff52e8),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x1efff977),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x0418301c),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0xd2041f5c),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xa6174281),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0xed3997ff),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x2cb7a14d),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xa01d9b51),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x8f0870fe),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x13fbde7d) }) },
			new Spike2Set { Set = "stp_113", Folder = "stranger_things", Title = "Stranger Things Pro 1.13.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x75ef6cf3),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x16ce889e),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x45f93637),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xd7fb7753),
				new KnownFile("conagent", 0x0003cd88, 0xccecf9bc),
				new KnownFile("game", 0x0078d140, 0x06a29d55),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xa893ea19),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0xcbf8e055),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xd8cd7602),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x15ff52e8),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x1efff977),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x0418301c),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0xd2041f5c),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xa6174281),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0xed3997ff),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x2cb7a14d),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xa01d9b51),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x8f0870fe),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x13fbde7d) }) },
			new Spike2Set { Set = "ff_104h", Folder = "foo_fighters_le", Title = "Foo Fighters LE 1.04.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x40ed1565),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x44dfe889),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x5d4456d5),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x3374d39b),
				new KnownFile("conagent", 0x0003cd88, 0x761fb8b0),
				new KnownFile("game", 0x03b93a74, 0x6ffb846d),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x5fe9510f),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x179f9d7d),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xcfe214fe),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xf467eb5f),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xa22e1a94),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xc96066bb),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x3a59728e),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x039e7554),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x8ee887f5),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x52e3a940),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x919df044),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x625b9cd9),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x68523946) }) },
			new Spike2Set { Set = "ff_104", Folder = "foo_fighters_pro", Title = "Foo Fighters Pro 1.04.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x40ed1565),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x44dfe889),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x5d4456d5),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x3374d39b),
				new KnownFile("conagent", 0x0003cd88, 0x07f9fe72),
				new KnownFile("game", 0x03b85b64, 0x3d0239fc),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x5fe9510f),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x179f9d7d),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xcfe214fe),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xf467eb5f),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xa22e1a94),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xc96066bb),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x3a59728e),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x039e7554),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x8ee887f5),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x52e3a940),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x919df044),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x625b9cd9),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x68523946) }) },
			new Spike2Set { Set = "ff_105h", Folder = "foo_fighters_le", Title = "Foo Fighters LE 1.05.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_42_0.hex", 0x00010ec1, 0xf52ddd2c),
				new KnownFile("coil4node-LPC1112_101-1_42_0.hex", 0x00008784, 0x111e8382),
				new KnownFile("coil4node-LPC1112_201-1_42_0.hex", 0x00008784, 0xf92ae024),
				new KnownFile("coil4node-LPC1313-1_42_0.hex", 0x00010ec1, 0xbcc8a2c7),
				new KnownFile("conagent", 0x0003cd88, 0x4fe63167),
				new KnownFile("game", 0x03bf4b04, 0x6a5b510f),
				new KnownFile("hdmi_ws2812node-LPC1313-1_42_0.hex", 0x00009e0c, 0xe3754cf1),
				new KnownFile("hdminode-LPC1313-1_42_0.hex", 0x000092c8, 0x0c69fbe4),
				new KnownFile("lcdnode-LPC1113_302-1_42_0.hex", 0x0000bfe5, 0xd3a4a648),
				new KnownFile("magsensornode-LPC812-1_42_0.hex", 0x00008784, 0x3ad883c5),
				new KnownFile("node4-LPC1124_303-1_42_0.hex", 0x00009e0c, 0x36056377),
				new KnownFile("node4-LPC812-1_42_0.hex", 0x00008784, 0x691b82f3),
				new KnownFile("pinnode-LPC1112_101-1_42_0.hex", 0x00008784, 0x28b78a64),
				new KnownFile("pinnode-LPC1112_201-1_42_0.hex", 0x00008784, 0xd3917732),
				new KnownFile("pinnode-LPC1313-1_42_0.hex", 0x00011a12, 0xaa181f92),
				new KnownFile("tmc2590node-LPC1313-1_42_0.hex", 0x000092c8, 0x5bbdeda1),
				new KnownFile("tmc5041node-LPC1313-1_42_0.hex", 0x0000a950, 0x1a4db022),
				new KnownFile("ws2812node-LPC1313-1_42_0.hex", 0x00009e0c, 0xaf6404e5),
				new KnownFile("ws2812pinnode-LPC1313-1_42_0.hex", 0x0000cb29, 0x7de6ddde) }) },
			new Spike2Set { Set = "ff_105", Folder = "foo_fighters_pro", Title = "Foo Fighters Pro 1.05.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_42_0.hex", 0x00010ec1, 0xf52ddd2c),
				new KnownFile("coil4node-LPC1112_101-1_42_0.hex", 0x00008784, 0x111e8382),
				new KnownFile("coil4node-LPC1112_201-1_42_0.hex", 0x00008784, 0xf92ae024),
				new KnownFile("coil4node-LPC1313-1_42_0.hex", 0x00010ec1, 0xbcc8a2c7),
				new KnownFile("conagent", 0x0003cd88, 0x079bcb7d),
				new KnownFile("game", 0x03bdf36c, 0x1f56b0ca),
				new KnownFile("hdmi_ws2812node-LPC1313-1_42_0.hex", 0x00009e0c, 0xe3754cf1),
				new KnownFile("hdminode-LPC1313-1_42_0.hex", 0x000092c8, 0x0c69fbe4),
				new KnownFile("lcdnode-LPC1113_302-1_42_0.hex", 0x0000bfe5, 0xd3a4a648),
				new KnownFile("magsensornode-LPC812-1_42_0.hex", 0x00008784, 0x3ad883c5),
				new KnownFile("node4-LPC1124_303-1_42_0.hex", 0x00009e0c, 0x36056377),
				new KnownFile("node4-LPC812-1_42_0.hex", 0x00008784, 0x691b82f3),
				new KnownFile("pinnode-LPC1112_101-1_42_0.hex", 0x00008784, 0x28b78a64),
				new KnownFile("pinnode-LPC1112_201-1_42_0.hex", 0x00008784, 0xd3917732),
				new KnownFile("pinnode-LPC1313-1_42_0.hex", 0x00011a12, 0xaa181f92),
				new KnownFile("tmc2590node-LPC1313-1_42_0.hex", 0x000092c8, 0x5bbdeda1),
				new KnownFile("tmc5041node-LPC1313-1_42_0.hex", 0x0000a950, 0x1a4db022),
				new KnownFile("ws2812node-LPC1313-1_42_0.hex", 0x00009e0c, 0xaf6404e5),
				new KnownFile("ws2812pinnode-LPC1313-1_42_0.hex", 0x0000cb29, 0x7de6ddde) }) },
			new Spike2Set { Set = "tmnt_159h", Folder = "turtles_le", Title = "Teenage Mutant Ninja Turtles LE 1.59.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x86b6ab61),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x8ab551bd),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x5f205f44),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xd7b67622),
				new KnownFile("conagent", 0x0003cd88, 0xf9ba0476),
				new KnownFile("game", 0x0062b874, 0xb6b2cd85),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x42272e45),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x76de835c),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x46e71b90),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xce3dab72),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xd78d81fb),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x66b6deda),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x13c5d1d3),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xf0e3fda1),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x64dbbc8d),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x265a8cf8),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x0d7ddc46),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xbce3d068),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xcddfad94) }) },
			new Spike2Set { Set = "tmnt_159", Folder = "turtles_pro", Title = "Teenage Mutant Ninja Turtles Pro 1.59.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x86b6ab61),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x8ab551bd),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x5f205f44),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xd7b67622),
				new KnownFile("conagent", 0x0003cd88, 0xec7c7eae),
				new KnownFile("game", 0x006288d0, 0x1d9cc988),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x42272e45),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x76de835c),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x46e71b90),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xce3dab72),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xd78d81fb),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x66b6deda),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x13c5d1d3),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xf0e3fda1),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x64dbbc8d),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x265a8cf8),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x0d7ddc46),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xbce3d068),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xcddfad94) }) },
			new Spike2Set { Set = "godzilla_114h", Folder = "godzilla_le", Title = "Godzilla LE 1.14.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x1229b454),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xd9f1ec7d),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0xbe8e2a7f),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x2fbeaf57),
				new KnownFile("conagent", 0x0003cd88, 0x6866d590),
				new KnownFile("game", 0x00790834, 0x3f0128d8),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x7ee83a90),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x890a757a),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xc3986feb),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x944d310e),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x4f4ce860),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x08bdd73d),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0xc948e692),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xfbd73806),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x0f4d550d),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x0f3b3ebb),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x954ea5fb),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xb7318a8e),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x2568c222) }) },
			new Spike2Set { Set = "godzilla_115h", Folder = "godzilla_le", Title = "Godzilla LE 1.15.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_35_0.hex", 0x00011a12, 0x4f9c497d),
				new KnownFile("coil4node-LPC1112_101-1_35_0.hex", 0x00008784, 0x975098b9),
				new KnownFile("coil4node-LPC1112_201-1_35_0.hex", 0x00008784, 0x69347992),
				new KnownFile("coil4node-LPC1313-1_35_0.hex", 0x00011a12, 0xa05d3b0a),
				new KnownFile("conagent", 0x0003cd88, 0x576ae9d6),
				new KnownFile("game", 0x007903cc, 0x4d3aeb58),
				new KnownFile("hdmi_ws2812node-LPC1313-1_35_0.hex", 0x00009e0c, 0x628a0af8),
				new KnownFile("hdminode-LPC1313-1_35_0.hex", 0x000092c8, 0x86b42cdd),
				new KnownFile("lcdnode-LPC1113_302-1_35_0.hex", 0x0000bfe5, 0x0baeaad2),
				new KnownFile("magsensornode-LPC812-1_35_0.hex", 0x00008784, 0x461563a2),
				new KnownFile("node4-LPC1124_303-1_35_0.hex", 0x00009e0c, 0x030c7c0e),
				new KnownFile("node4-LPC812-1_35_0.hex", 0x00008784, 0x5192f002),
				new KnownFile("pinnode-LPC1112_101-1_35_0.hex", 0x00008784, 0x29781f92),
				new KnownFile("pinnode-LPC1112_201-1_35_0.hex", 0x00008784, 0x724d9fce),
				new KnownFile("pinnode-LPC1313-1_35_0.hex", 0x00012556, 0x160a92e8),
				new KnownFile("tmc2590node-LPC1313-1_35_0.hex", 0x000092c8, 0x6837a5d0),
				new KnownFile("tmc5041node-LPC1313-1_35_0.hex", 0x0000a950, 0x0bf2c8f0),
				new KnownFile("ws2812node-LPC1313-1_35_0.hex", 0x00009e0c, 0x9a77216d),
				new KnownFile("ws2812pinnode-LPC1313-1_35_0.hex", 0x0000cb29, 0xb414885c) }) },
			new Spike2Set { Set = "godzilla_116h", Folder = "godzilla_le", Title = "Godzilla LE 1.16.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_36_0.hex", 0x00011a12, 0x61e9f9a5),
				new KnownFile("coil4node-LPC1112_101-1_36_0.hex", 0x00008784, 0x342bcc3c),
				new KnownFile("coil4node-LPC1112_201-1_36_0.hex", 0x00008784, 0x71c0b0c7),
				new KnownFile("coil4node-LPC1313-1_36_0.hex", 0x00011a12, 0x4906f5d7),
				new KnownFile("conagent", 0x0003cd88, 0x8be0d25b),
				new KnownFile("game", 0x0079812c, 0xd03e8d98),
				new KnownFile("hdmi_ws2812node-LPC1313-1_36_0.hex", 0x00009e0c, 0x61164756),
				new KnownFile("hdminode-LPC1313-1_36_0.hex", 0x000092c8, 0xece910af),
				new KnownFile("lcdnode-LPC1113_302-1_36_0.hex", 0x0000bfe5, 0xe55e01a0),
				new KnownFile("magsensornode-LPC812-1_36_0.hex", 0x00008784, 0xebe63c67),
				new KnownFile("node4-LPC1124_303-1_36_0.hex", 0x00009e0c, 0xb31b3dae),
				new KnownFile("node4-LPC812-1_36_0.hex", 0x00008784, 0x01741683),
				new KnownFile("pinnode-LPC1112_101-1_36_0.hex", 0x00008784, 0xe15b24ba),
				new KnownFile("pinnode-LPC1112_201-1_36_0.hex", 0x00008784, 0x36b5bf3b),
				new KnownFile("pinnode-LPC1313-1_36_0.hex", 0x00012556, 0x23be0d42),
				new KnownFile("tmc2590node-LPC1313-1_36_0.hex", 0x000092c8, 0xda790912),
				new KnownFile("tmc5041node-LPC1313-1_36_0.hex", 0x0000a950, 0x8ced37db),
				new KnownFile("ws2812node-LPC1313-1_36_0.hex", 0x00009e0c, 0xc7141a46),
				new KnownFile("ws2812pinnode-LPC1313-1_36_0.hex", 0x0000bfe5, 0xaa95a7f3) }) },
			new Spike2Set { Set = "godzilla_116", Folder = "godzilla_pro", Title = "Godzilla Pro 1.16.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_36_0.hex", 0x00011a12, 0x61e9f9a5),
				new KnownFile("coil4node-LPC1112_101-1_36_0.hex", 0x00008784, 0x342bcc3c),
				new KnownFile("coil4node-LPC1112_201-1_36_0.hex", 0x00008784, 0x71c0b0c7),
				new KnownFile("coil4node-LPC1313-1_36_0.hex", 0x00011a12, 0x4906f5d7),
				new KnownFile("conagent", 0x0003cd88, 0xb0d6091e),
				new KnownFile("game", 0x0078baf4, 0x91f32c16),
				new KnownFile("hdmi_ws2812node-LPC1313-1_36_0.hex", 0x00009e0c, 0x61164756),
				new KnownFile("hdminode-LPC1313-1_36_0.hex", 0x000092c8, 0xece910af),
				new KnownFile("lcdnode-LPC1113_302-1_36_0.hex", 0x0000bfe5, 0xe55e01a0),
				new KnownFile("magsensornode-LPC812-1_36_0.hex", 0x00008784, 0xebe63c67),
				new KnownFile("node4-LPC1124_303-1_36_0.hex", 0x00009e0c, 0xb31b3dae),
				new KnownFile("node4-LPC812-1_36_0.hex", 0x00008784, 0x01741683),
				new KnownFile("pinnode-LPC1112_101-1_36_0.hex", 0x00008784, 0xe15b24ba),
				new KnownFile("pinnode-LPC1112_201-1_36_0.hex", 0x00008784, 0x36b5bf3b),
				new KnownFile("pinnode-LPC1313-1_36_0.hex", 0x00012556, 0x23be0d42),
				new KnownFile("tmc2590node-LPC1313-1_36_0.hex", 0x000092c8, 0xda790912),
				new KnownFile("tmc5041node-LPC1313-1_36_0.hex", 0x0000a950, 0x8ced37db),
				new KnownFile("ws2812node-LPC1313-1_36_0.hex", 0x00009e0c, 0xc7141a46),
				new KnownFile("ws2812pinnode-LPC1313-1_36_0.hex", 0x0000bfe5, 0xaa95a7f3) }) },
			new Spike2Set { Set = "godzilla_117h", Folder = "godzilla_le", Title = "Godzilla LE 1.17.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_44_0.hex", 0x00010ec1, 0xf84da621),
				new KnownFile("coil4node-LPC1112_101-1_44_0.hex", 0x00008784, 0x14f6cfd0),
				new KnownFile("coil4node-LPC1112_201-1_44_0.hex", 0x00008784, 0xdd6b6564),
				new KnownFile("coil4node-LPC1313-1_44_0.hex", 0x00010ec1, 0xff0074c2),
				new KnownFile("conagent", 0x0003e9cc, 0x3bfa7bde),
				new KnownFile("game", 0x0076b1ec, 0xcd056cb4),
				new KnownFile("hdmi_ws2812node-LPC1313-1_44_0.hex", 0x00009e0c, 0x4c3c19e0),
				new KnownFile("hdminode-LPC1313-1_44_0.hex", 0x000092c8, 0x8fe22aa4),
				new KnownFile("lcdnode-LPC1113_302-1_44_0.hex", 0x0000bfe5, 0x43f71bbf),
				new KnownFile("magsensornode-LPC812-1_44_0.hex", 0x00008784, 0x039a756c),
				new KnownFile("node4-LPC1124_303-1_44_0.hex", 0x00009e0c, 0xea88cf03),
				new KnownFile("node4-LPC812-1_44_0.hex", 0x00008784, 0xb931dd3f),
				new KnownFile("pinnode-LPC1112_101-1_44_0.hex", 0x00008784, 0xeac45b1c),
				new KnownFile("pinnode-LPC1112_201-1_44_0.hex", 0x00008784, 0xc3707810),
				new KnownFile("pinnode-LPC1313-1_44_0.hex", 0x00011a12, 0x5b6f756a),
				new KnownFile("tmc2590node-LPC1313-1_44_0.hex", 0x000092c8, 0x180b88e9),
				new KnownFile("tmc5041node-LPC1313-1_44_0.hex", 0x0000a950, 0x917b90ef),
				new KnownFile("ws2812node-LPC1313-1_44_0.hex", 0x00009e0c, 0x75694b0c),
				new KnownFile("ws2812pinnode-LPC1313-1_44_0.hex", 0x0000cb29, 0xbeef2c0a) }) },
			new Spike2Set { Set = "godzilla_117", Folder = "godzilla_pro", Title = "Godzilla Pro 1.17.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_44_0.hex", 0x00010ec1, 0xf84da621),
				new KnownFile("coil4node-LPC1112_101-1_44_0.hex", 0x00008784, 0x14f6cfd0),
				new KnownFile("coil4node-LPC1112_201-1_44_0.hex", 0x00008784, 0xdd6b6564),
				new KnownFile("coil4node-LPC1313-1_44_0.hex", 0x00010ec1, 0xff0074c2),
				new KnownFile("conagent", 0x0003e9cc, 0xa1efb373),
				new KnownFile("game", 0x00767f2c, 0x7a812428),
				new KnownFile("hdmi_ws2812node-LPC1313-1_44_0.hex", 0x00009e0c, 0x4c3c19e0),
				new KnownFile("hdminode-LPC1313-1_44_0.hex", 0x000092c8, 0x8fe22aa4),
				new KnownFile("lcdnode-LPC1113_302-1_44_0.hex", 0x0000bfe5, 0x43f71bbf),
				new KnownFile("magsensornode-LPC812-1_44_0.hex", 0x00008784, 0x039a756c),
				new KnownFile("node4-LPC1124_303-1_44_0.hex", 0x00009e0c, 0xea88cf03),
				new KnownFile("node4-LPC812-1_44_0.hex", 0x00008784, 0xb931dd3f),
				new KnownFile("pinnode-LPC1112_101-1_44_0.hex", 0x00008784, 0xeac45b1c),
				new KnownFile("pinnode-LPC1112_201-1_44_0.hex", 0x00008784, 0xc3707810),
				new KnownFile("pinnode-LPC1313-1_44_0.hex", 0x00011a12, 0x5b6f756a),
				new KnownFile("tmc2590node-LPC1313-1_44_0.hex", 0x000092c8, 0x180b88e9),
				new KnownFile("tmc5041node-LPC1313-1_44_0.hex", 0x0000a950, 0x917b90ef),
				new KnownFile("ws2812node-LPC1313-1_44_0.hex", 0x00009e0c, 0x75694b0c),
				new KnownFile("ws2812pinnode-LPC1313-1_44_0.hex", 0x0000cb29, 0xbeef2c0a) }) },
			new Spike2Set { Set = "mtlr_104h", Folder = "metallica_spike", Title = "Metallica Remastered LE 1.04.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x6359e26b),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xe2637960),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x9cf8ef2e),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x6a9355ad),
				new KnownFile("conagent", 0x0003cd88, 0xfb015044),
				new KnownFile("game", 0x06fae1ac, 0x1097db0b),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x81949cc3),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x178ad15c),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x8a10e09c),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x531f72e2),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x6d113c10),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x2a5984b9),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x065e6eae),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x8e816500),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0xfa185aa7),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0xe8091207),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x737272c6),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xe5f3c9fd),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xf5d2561c) }) },
			new Spike2Set { Set = "mtlr_105h", Folder = "metallica_spike", Title = "Metallica Remastered LE 1.05.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_42_0.hex", 0x00010ec1, 0xd8d4e2b0),
				new KnownFile("coil4node-LPC1112_101-1_42_0.hex", 0x00008784, 0xc129b1c0),
				new KnownFile("coil4node-LPC1112_201-1_42_0.hex", 0x00008784, 0x3718940c),
				new KnownFile("coil4node-LPC1313-1_42_0.hex", 0x00010ec1, 0xa10bc346),
				new KnownFile("conagent", 0x0003cd88, 0x75cf9935),
				new KnownFile("game", 0x06fb1b84, 0xa02109fc),
				new KnownFile("hdmi_ws2812node-LPC1313-1_42_0.hex", 0x00009e0c, 0xf493ae54),
				new KnownFile("hdminode-LPC1313-1_42_0.hex", 0x000092c8, 0x7f32e835),
				new KnownFile("lcdnode-LPC1113_302-1_42_0.hex", 0x0000bfe5, 0xb2b0c363),
				new KnownFile("magsensornode-LPC812-1_42_0.hex", 0x00008784, 0x4391410e),
				new KnownFile("node4-LPC1124_303-1_42_0.hex", 0x00009e0c, 0xf8ef0edd),
				new KnownFile("node4-LPC812-1_42_0.hex", 0x00008784, 0x0dfabb15),
				new KnownFile("pinnode-LPC1112_101-1_42_0.hex", 0x00008784, 0xab4924ad),
				new KnownFile("pinnode-LPC1112_201-1_42_0.hex", 0x00008784, 0x7faec96f),
				new KnownFile("pinnode-LPC1313-1_42_0.hex", 0x00011a12, 0x28a3d6d9),
				new KnownFile("tmc2590node-LPC1313-1_42_0.hex", 0x000092c8, 0x37db6a46),
				new KnownFile("tmc5041node-LPC1313-1_42_0.hex", 0x0000a950, 0x3e816fe6),
				new KnownFile("ws2812node-LPC1313-1_42_0.hex", 0x00009e0c, 0xfd4391e0),
				new KnownFile("ws2812pinnode-LPC1313-1_42_0.hex", 0x0000cb29, 0xb02e745b) }) },
			new Spike2Set { Set = "bm66_113h", Folder = "batman", Title = "Batman 66 LE 1.13.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4node-LPC1112_101-1_19_0.hex", 0x00008784, 0xc90d12c7),
				new KnownFile("coil4node-LPC1112_201-1_19_0.hex", 0x00008784, 0xdbb1e1d6),
				new KnownFile("coil4node-LPC1313-1_19_0.hex", 0x0000f839, 0x3bf70527),
				new KnownFile("conagent", 0x0003ccac, 0x94187ea9),
				new KnownFile("game", 0x007242bc, 0xe39920aa),
				new KnownFile("hdmi_ws2812node-LPC1313-1_19_0.hex", 0x00009e0c, 0xed35870c),
				new KnownFile("hdminode-LPC1313-1_19_0.hex", 0x0000b494, 0x0e8734dc),
				new KnownFile("lcdnode-LPC1113_302-1_19_0.hex", 0x0000bfe5, 0x40378a35),
				new KnownFile("magsensornode-LPC812-1_19_0.hex", 0x00008784, 0x166d1039),
				new KnownFile("node4-LPC1124_303-1_19_0.hex", 0x00009e0c, 0xbfbc31a0),
				new KnownFile("node4-LPC812-1_19_0.hex", 0x00008784, 0x28564b94),
				new KnownFile("pinnode-LPC1112_101-1_19_0.hex", 0x00008784, 0x9a2a83f3),
				new KnownFile("pinnode-LPC1112_201-1_19_0.hex", 0x00008784, 0x0c3462f7),
				new KnownFile("pinnode-LPC1313-1_19_0.hex", 0x0001037d, 0x2d36df1d),
				new KnownFile("tmc2590node-LPC1313-1_19_0.hex", 0x00008784, 0xddff7259),
				new KnownFile("tmc5041node-LPC1313-1_19_0.hex", 0x00009e0c, 0xbc08283f),
				new KnownFile("ws2812node-LPC1313-1_19_0.hex", 0x00009e0c, 0xe504838b) }) },
			new Spike2Set { Set = "bm66_114h", Folder = "batman", Title = "Batman 66 LE 1.14.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xddd76add),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x72a1754b),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0xd7627a55),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x168cbf70),
				new KnownFile("conagent", 0x0003cd88, 0x09d2e511),
				new KnownFile("game", 0x007cfbd4, 0xa964b260),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x148c6553),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x35c67c33),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xc7c78f55),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x5abd0f30),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xf78a586c),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x2b87e256),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x770a0185),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x883ed77b),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x2c06cfe4),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0xf3ec5160),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xb4dd8a3c),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x6ee2af30),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x11efe8c6) }) },
			new Spike2Set { Set = "aiq_110h", Folder = "avengers_infinity_le", Title = "Avengers: Infinity Quest LE 1.10.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xa215fefc),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x6597909a),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x7762cde7),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xc4ca98ee),
				new KnownFile("conagent", 0x0003cd88, 0xeff21893),
				new KnownFile("game", 0x00709128, 0xdf4d9bad),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x6aa1a00b),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x0231a3ce),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x7b77fb68),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xec105ed4),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xb3470755),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xb397b46f),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x5c823f3e),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xdd2fa2fb),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0xf98b3955),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0xc84afb4c),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xc825e14c),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xcceb1076),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xfb61471c) }) },
			new Spike2Set { Set = "aiq_112h", Folder = "avengers_infinity_le", Title = "Avengers: Infinity Quest LE 1.12.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_42_0.hex", 0x00010ec1, 0x57c919bc),
				new KnownFile("coil4node-LPC1112_101-1_42_0.hex", 0x00008784, 0xa4768209),
				new KnownFile("coil4node-LPC1112_201-1_42_0.hex", 0x00008784, 0x28bd361c),
				new KnownFile("coil4node-LPC1313-1_42_0.hex", 0x00010ec1, 0x27484aa6),
				new KnownFile("conagent", 0x0003cd88, 0x448fde76),
				new KnownFile("game", 0x006d6a08, 0x18257afd),
				new KnownFile("hdmi_ws2812node-LPC1313-1_42_0.hex", 0x00009e0c, 0xcbfa9b7d),
				new KnownFile("hdminode-LPC1313-1_42_0.hex", 0x000092c8, 0x2d2c8128),
				new KnownFile("lcdnode-LPC1113_302-1_42_0.hex", 0x0000bfe5, 0x9ec17927),
				new KnownFile("magsensornode-LPC812-1_42_0.hex", 0x00008784, 0xe099689a),
				new KnownFile("node4-LPC1124_303-1_42_0.hex", 0x00009e0c, 0x64228600),
				new KnownFile("node4-LPC812-1_42_0.hex", 0x00008784, 0xd7326dbc),
				new KnownFile("pinnode-LPC1112_101-1_42_0.hex", 0x00008784, 0x07fbad3a),
				new KnownFile("pinnode-LPC1112_201-1_42_0.hex", 0x00008784, 0xe0b3d627),
				new KnownFile("pinnode-LPC1313-1_42_0.hex", 0x00011a12, 0x4abb4342),
				new KnownFile("tmc2590node-LPC1313-1_42_0.hex", 0x000092c8, 0x05d346cd),
				new KnownFile("tmc5041node-LPC1313-1_42_0.hex", 0x0000a950, 0x95cdd605),
				new KnownFile("ws2812node-LPC1313-1_42_0.hex", 0x00009e0c, 0x38186036),
				new KnownFile("ws2812pinnode-LPC1313-1_42_0.hex", 0x0000cb29, 0x1d062a1d) }) },
			new Spike2Set { Set = "aiq_112", Folder = "avengers_infinity_pro", Title = "Avengers: Infinity Quest Pro 1.12.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_42_0.hex", 0x00010ec1, 0x57c919bc),
				new KnownFile("coil4node-LPC1112_101-1_42_0.hex", 0x00008784, 0xa4768209),
				new KnownFile("coil4node-LPC1112_201-1_42_0.hex", 0x00008784, 0x28bd361c),
				new KnownFile("coil4node-LPC1313-1_42_0.hex", 0x00010ec1, 0x27484aa6),
				new KnownFile("conagent", 0x0003cd88, 0x45b21992),
				new KnownFile("game", 0x006c72b8, 0x567c53d9),
				new KnownFile("hdmi_ws2812node-LPC1313-1_42_0.hex", 0x00009e0c, 0xcbfa9b7d),
				new KnownFile("hdminode-LPC1313-1_42_0.hex", 0x000092c8, 0x2d2c8128),
				new KnownFile("lcdnode-LPC1113_302-1_42_0.hex", 0x0000bfe5, 0x9ec17927),
				new KnownFile("magsensornode-LPC812-1_42_0.hex", 0x00008784, 0xe099689a),
				new KnownFile("node4-LPC1124_303-1_42_0.hex", 0x00009e0c, 0x64228600),
				new KnownFile("node4-LPC812-1_42_0.hex", 0x00008784, 0xd7326dbc),
				new KnownFile("pinnode-LPC1112_101-1_42_0.hex", 0x00008784, 0x07fbad3a),
				new KnownFile("pinnode-LPC1112_201-1_42_0.hex", 0x00008784, 0xe0b3d627),
				new KnownFile("pinnode-LPC1313-1_42_0.hex", 0x00011a12, 0x4abb4342),
				new KnownFile("tmc2590node-LPC1313-1_42_0.hex", 0x000092c8, 0x05d346cd),
				new KnownFile("tmc5041node-LPC1313-1_42_0.hex", 0x0000a950, 0x95cdd605),
				new KnownFile("ws2812node-LPC1313-1_42_0.hex", 0x00009e0c, 0x38186036),
				new KnownFile("ws2812pinnode-LPC1313-1_42_0.hex", 0x0000cb29, 0x1d062a1d) }) },
			new Spike2Set { Set = "jw_102h", Folder = "john_wick_le", Title = "John Wick LE 1.02.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x92c348e3),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x1375845a),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0xdcff5354),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xba13b484),
				new KnownFile("conagent", 0x0003cd88, 0x9fb7c359),
				new KnownFile("game", 0x0067f60c, 0x72c2ac12),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x53852b04),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x33e62439),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x8e3d7fd3),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x709fbab2),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x8c567552),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x3f183a1e),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x381834cf),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x37a44380),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x5b4345cf),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x0ed4b481),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x26ae75ca),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xe61d2b57),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x13e1e9ad) }) },
			new Spike2Set { Set = "jw_102", Folder = "john_wick_pro", Title = "John Wick Pro 1.02.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x92c348e3),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x1375845a),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0xdcff5354),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xba13b484),
				new KnownFile("conagent", 0x0003cd88, 0x0f017668),
				new KnownFile("game", 0x0066b780, 0xb525c1c7),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x53852b04),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x33e62439),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x8e3d7fd3),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x709fbab2),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x8c567552),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x3f183a1e),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x381834cf),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x37a44380),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x5b4345cf),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x0ed4b481),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x26ae75ca),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xe61d2b57),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x13e1e9ad) }) },
			new Spike2Set { Set = "bksor_119h", Folder = "sword_of_rage_le", Title = "Black Knight: Sword of Rage LE 1.19.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x75296570),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x6f476951),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x457e0c5b),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xfdfbfee3),
				new KnownFile("conagent", 0x0003cd88, 0x9c6ecd02),
				new KnownFile("game", 0x0061579c, 0x7e29df31),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xdfe9e9f9),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0xd031e7c6),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xf3162e41),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xb1bbfb0a),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x18ed9532),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xea892628),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x2f9b0f7a),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xb5d21130),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x047a18ba),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x70b7d9dc),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x1e889c46),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xc052ec7d),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x9e7d37e0) }) },
			new Spike2Set { Set = "bksor_119", Folder = "sword_of_rage_pro", Title = "Black Knight: Sword of Rage Pro 1.19.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x75296570),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x6f476951),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x457e0c5b),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xfdfbfee3),
				new KnownFile("conagent", 0x0003cd88, 0xab304415),
				new KnownFile("game", 0x00610388, 0x6f41aa58),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xdfe9e9f9),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0xd031e7c6),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xf3162e41),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xb1bbfb0a),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x18ed9532),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xea892628),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x2f9b0f7a),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xb5d21130),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x047a18ba),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x70b7d9dc),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x1e889c46),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xc052ec7d),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x9e7d37e0) }) },
			new Spike2Set { Set = "ehoh_113h", Folder = "elvira3", Title = "Elvira's House of Horrors LE 1.13.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x9864d6c9),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x602a4db4),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0xc93b65c7),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xa5df0efa),
				new KnownFile("conagent", 0x0003cd88, 0xa0a9ebbc),
				new KnownFile("game", 0x0085d380, 0x53704475),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x1c7c9062),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x04a4a598),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xc7726943),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x82f2ccd7),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x9b01982c),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xe4c8a021),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x808d233c),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x817467bf),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0xd83cbf1f),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0xa84d65d4),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xe69e86ff),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x5e907815),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x6c2cb630) }) },
			new Spike2Set { Set = "jaws_102h", Folder = "jaws_le", Title = "JAWS LE 1.02.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x24be261d),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x29e98961),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x91f0752d),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xacafa1a3),
				new KnownFile("conagent", 0x0003cd88, 0x4dd38767),
				new KnownFile("game", 0x0084b558, 0x1dd076d1),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xfcc05c83),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x48027f08),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xe7978887),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xc4d564b6),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xfa1b38b3),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x131439d4),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x4b1f5ce5),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x4d22fc00),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0xbf1dfa8a),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x8bc004c8),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x2dcee208),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xa5d0479f),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xac11e0ef) }) },
			new Spike2Set { Set = "jaws_102", Folder = "jaws_pro", Title = "JAWS Pro 1.02.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x24be261d),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x29e98961),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x91f0752d),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xacafa1a3),
				new KnownFile("conagent", 0x0003cd88, 0x471a7f27),
				new KnownFile("game", 0x00840858, 0x6ef46320),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xfcc05c83),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x48027f08),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xe7978887),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xc4d564b6),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xfa1b38b3),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x131439d4),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x4b1f5ce5),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x4d22fc00),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0xbf1dfa8a),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x8bc004c8),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x2dcee208),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xa5d0479f),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xac11e0ef) }) },
			new Spike2Set { Set = "lz_122h", Folder = "led_zeppelin_le", Title = "Led Zeppelin LE 1.22.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x9812969d),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xbb9a1f92),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0xe4b112e4),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x92d91c64),
				new KnownFile("conagent", 0x0003cd88, 0x81cca2e8),
				new KnownFile("game", 0x0424160c, 0x74776f62),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x900cacdd),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x38df4024),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xf9c29c54),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x71eefb15),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xd7859c5f),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xed09389b),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0xd05e3157),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x3cf2191e),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x335831f4),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x0db45731),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x1b232643),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x3efaa8de),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xcd465967) }) },
			new Spike2Set { Set = "lz_122", Folder = "led_zeppelin_pro", Title = "Led Zeppelin Pro 1.22.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x9812969d),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xbb9a1f92),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0xe4b112e4),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x92d91c64),
				new KnownFile("conagent", 0x0003cd88, 0x96a107b8),
				new KnownFile("game", 0x04232b28, 0xabd71c06),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x900cacdd),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x38df4024),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xf9c29c54),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x71eefb15),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xd7859c5f),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xed09389b),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0xd05e3157),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x3cf2191e),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x335831f4),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x0db45731),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x1b232643),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x3efaa8de),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xcd465967) }) },
			new Spike2Set { Set = "mando_145h", Folder = "mando_le", Title = "The Mandalorian LE 1.45.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x3c5efd4d),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x1cf547bc),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x2d727dde),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x1508bae3),
				new KnownFile("conagent", 0x0003cd88, 0xc25a5103),
				new KnownFile("game", 0x006c9ab0, 0xc4dfbe55),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xacc35e9f),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0xdd7e60a4),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x53c95a5d),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x8558aa17),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xaa811c98),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xe42fe7d0),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0xf5dfa949),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xb6345a04),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x0d047525),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x7467ecf1),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xc8c94cbf),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x904f9167),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xeaab83d2) }) },
			new Spike2Set { Set = "mando_145", Folder = "mando_pro", Title = "The Mandalorian Pro 1.45.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0x3c5efd4d),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x1cf547bc),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x2d727dde),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0x1508bae3),
				new KnownFile("conagent", 0x0003cd88, 0xae777219),
				new KnownFile("game", 0x006c7ab0, 0xe062d591),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xacc35e9f),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0xdd7e60a4),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0x53c95a5d),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0x8558aa17),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xaa811c98),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xe42fe7d0),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0xf5dfa949),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0xb6345a04),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x0d047525),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x7467ecf1),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xc8c94cbf),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x904f9167),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0xeaab83d2) }) },
			new Spike2Set { Set = "uxm_098h", Folder = "uncanny_xmen_le", Title = "The Uncanny X-Men LE 0.98.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xd74bdcbe),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x9ccc104f),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0xb2ebe373),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xf35efe32),
				new KnownFile("conagent", 0x0003cd88, 0xac6ffa64),
				new KnownFile("game", 0x00631598, 0x31262ae3),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x8dd0e97e),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x0830f5c5),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xed76d549),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xc7644cae),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x9f465d7a),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xa6bc8ac1),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x13bcb6c7),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x9181b57a),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x3969be4d),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x1ae48f24),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xdfb8c9d6),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xfc5ede5d),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x08f0f41a) }) },
			new Spike2Set { Set = "uxm_098ch", Folder = "uncanny_xmen_le", Title = "The Uncanny X-Men LE 0.98.0, Animated Series MOD", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xd74bdcbe),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x9ccc104f),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0xb2ebe373),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xf35efe32),
				new KnownFile("conagent", 0x0003cd88, 0xac6ffa64),
				new KnownFile("game", 0x0069e000, 0x6e2e1981),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x8dd0e97e),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x0830f5c5),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xed76d549),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xc7644cae),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x9f465d7a),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xa6bc8ac1),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x13bcb6c7),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x9181b57a),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x3969be4d),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x1ae48f24),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xdfb8c9d6),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xfc5ede5d),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x08f0f41a) }) },
			new Spike2Set { Set = "uxm_098", Folder = "uncanny_xmen_pro", Title = "The Uncanny X-Men Pro 0.98.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xd74bdcbe),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x9ccc104f),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0xb2ebe373),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xf35efe32),
				new KnownFile("conagent", 0x0003cd88, 0x7ba18f33),
				new KnownFile("game", 0x00626a88, 0x92686a47),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x8dd0e97e),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x0830f5c5),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xed76d549),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xc7644cae),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x9f465d7a),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xa6bc8ac1),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x13bcb6c7),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x9181b57a),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x3969be4d),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x1ae48f24),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xdfb8c9d6),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xfc5ede5d),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x08f0f41a) }) },
			new Spike2Set { Set = "uxm_098c", Folder = "uncanny_xmen_pro", Title = "The Uncanny X-Men Pro 0.98.0, Animated Series MOD", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xd74bdcbe),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0x9ccc104f),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0xb2ebe373),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xf35efe32),
				new KnownFile("conagent", 0x0003cd88, 0x7ba18f33),
				new KnownFile("game", 0x006a2000, 0xdcf664b6),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x8dd0e97e),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0x0830f5c5),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xed76d549),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xc7644cae),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0x9f465d7a),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0xa6bc8ac1),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0x13bcb6c7),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x9181b57a),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x3969be4d),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x1ae48f24),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0xdfb8c9d6),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xfc5ede5d),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x08f0f41a) }) },
			new Spike2Set { Set = "venom_107h", Folder = "venom_le", Title = "Venom LE 1.07.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xd445be6b),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xbeb41026),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x9d3a88d0),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xbb88f81d),
				new KnownFile("conagent", 0x0003cd88, 0x213a311f),
				new KnownFile("game", 0x006dcb9c, 0x262ed09c),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x3b8605b9),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0xf04a3f5f),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xa93fa794),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xe96eea21),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xd1f06fc0),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x85fc28d0),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0xdef66c5e),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x62966ca9),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x7d9c0929),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x8ada91a5),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x94a55e1b),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xd74d58df),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x9f2f703a) }) },
			new Spike2Set { Set = "venom_107", Folder = "venom_pro", Title = "Venom Pro 1.07.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xd445be6b),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xbeb41026),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x9d3a88d0),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xbb88f81d),
				new KnownFile("conagent", 0x0003cd88, 0x60794863),
				new KnownFile("game", 0x006d19f4, 0x05056d86),
				new KnownFile("hdmi_ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0x3b8605b9),
				new KnownFile("hdminode-LPC1313-1_33_0.hex", 0x000092c8, 0xf04a3f5f),
				new KnownFile("lcdnode-LPC1113_302-1_33_0.hex", 0x0000bfe5, 0xa93fa794),
				new KnownFile("magsensornode-LPC812-1_33_0.hex", 0x00008784, 0xe96eea21),
				new KnownFile("node4-LPC1124_303-1_33_0.hex", 0x00009e0c, 0xd1f06fc0),
				new KnownFile("node4-LPC812-1_33_0.hex", 0x00008784, 0x85fc28d0),
				new KnownFile("pinnode-LPC1112_101-1_33_0.hex", 0x00008784, 0xdef66c5e),
				new KnownFile("pinnode-LPC1112_201-1_33_0.hex", 0x00008784, 0x62966ca9),
				new KnownFile("pinnode-LPC1313-1_33_0.hex", 0x00011a12, 0x7d9c0929),
				new KnownFile("tmc2590node-LPC1313-1_33_0.hex", 0x000092c8, 0x8ada91a5),
				new KnownFile("tmc5041node-LPC1313-1_33_0.hex", 0x0000a950, 0x94a55e1b),
				new KnownFile("ws2812node-LPC1313-1_33_0.hex", 0x00009e0c, 0xd74d58df),
				new KnownFile("ws2812pinnode-LPC1313-1_33_0.hex", 0x0000cb29, 0x9f2f703a) }) },
		};

		// The root partition's files a set takes, for a code version PinMAME has no set for yet: those
		// of the known sets
		public static List<string> AllRootFiles()
		{
			var names = new List<string>();
			foreach (var k in All) foreach (var f in k.Roms) if (f.Name.StartsWith("root/") && !names.Contains(f.Name)) names.Add(f.Name);
			return names;
		}

		// Stern's download, <title>-<version>.Release.<n>G.sdcard.raw.zip, or the card image inside it
		public static bool IsDownload(string path)
		{
			return path.EndsWith(".sdcard.raw.zip", StringComparison.OrdinalIgnoreCase) || path.EndsWith(".sdcard.raw", StringComparison.OrdinalIgnoreCase);
		}
	}

	// A Chicago Gaming machine's set: the files of the machine's root file system, each under root/
	// at its path there, out of the eMMC image the game's card writes to the BeagleBone (Pulp
	// Fiction, Cactus Canyon, the WPC remakes). Beside the ROMs, the data the subsystem maps from the
	// set: the regular files in DataDir and the MoreData folders - and below them, when Recursive -
	// whose names end in DataSuffix (any name when it is null), but those named in Skip or ending in
	// one of SkipSuffix
	public class CgcGame
	{
		public string Name, Set, Title, Code, Emmc, Program, DataDir, DataSuffix, DataWhat;
		public bool Recursive;
		public string[] Skip = new string[0];
		// names left out by their end (the WPC remakes' start-up scripts and notes), and more data
		// folders, read as DataDir is (the WPC remakes' /home/data, the operator's logo)
		public string[] SkipSuffix = new string[0], MoreData = new string[0];
		public KnownFile[] Roms;
	}

	// Pulp Fiction (Chicago Gaming, 2020): its set is the machine's files, each under root/ at its
	// path on the BeagleBone, out of the eMMC image the game's card (code 1.02) writes to it
	public static class PulpFiction
	{
		public const string Set = "pulpf_102", Title = "Pulp Fiction 1.02";
		// The eMMC image, a file on the card
		public const string Emmc = "emmc.img";
		// The program, whose file system is the machine's, and the folder of the sound banks: every
		// .bnk there is in the set (the speech bank in use follows a setting), mapped, not a ROM
		public const string Program = "/home/ubuntu/pin/pin", Banks = "/home/ubuntu/pin/data";
		// src/wpc/cgcpf.c's ROMs, by the game's own trace: the program, its PRU firmware, the dynamic
		// linker and the libraries it loads, the ALSA configuration SDL reads
		public static readonly KnownFile[] Roms = {
			new KnownFile("/home/ubuntu/pin/pin", 0x000ddbd2, 0xe7471b43),
			new KnownFile("/home/ubuntu/pin/pru_spi.bin", 0x00000264, 0x911c0f2e),
			new KnownFile("/lib/ld-linux-armhf.so.3", 0x00017d28, 0x202cad9e),
			new KnownFile("/etc/ld.so.cache", 0x000090a1, 0xef81a9fa),
			new KnownFile("/lib/arm-linux-gnueabihf/libc.so.6", 0x000d9514, 0x68d48bdd),
			new KnownFile("/lib/arm-linux-gnueabihf/libdl.so.2", 0x00002658, 0xc9ed76e2),
			new KnownFile("/lib/arm-linux-gnueabihf/libgcc_s.so.1", 0x000196b8, 0xd63fa165),
			new KnownFile("/lib/arm-linux-gnueabihf/libm.so.6", 0x00061650, 0x638ebb19),
			new KnownFile("/lib/arm-linux-gnueabihf/libpthread.so.0", 0x00018915, 0x873e8465),
			new KnownFile("/lib/arm-linux-gnueabihf/librt.so.1", 0x00005810, 0x57da9db9),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libFLAC.so.8", 0x00035c38, 0xef5a2d39),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libSDL_mixer-1.2.so.0", 0x0001f1ac, 0x7390d524),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libasound.so.2", 0x0008e948, 0x461889b2),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libdrm.so.2", 0x0000760c, 0xaaaf24af),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libmad.so.0", 0x000135c0, 0xe80ddfec),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libmikmod.so.2", 0x000340e8, 0xe59a373c),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libogg.so.0", 0x000045d4, 0xf5ce7271),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libvorbis.so.0", 0x00021650, 0xf554b480),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libvorbisfile.so.3", 0x00005664, 0x0aa139de),
			new KnownFile("/usr/local/lib/libSDL-1.2.so.0", 0x0010b6b7, 0xceb757d3),
			new KnownFile("/usr/local/lib/libz.so.1", 0x000140cc, 0xe60c1bc1),
			new KnownFile("/usr/share/alsa/alsa.conf", 0x000023de, 0x24c105f6),
			new KnownFile("/usr/share/alsa/cards/aliases.conf", 0x0000057d, 0xc4ee9c1a),
			new KnownFile("/usr/share/alsa/pcm/default.conf", 0x000002fa, 0x65007604),
			new KnownFile("/usr/share/alsa/pcm/dmix.conf", 0x000005ed, 0xd7b5271f),
			new KnownFile("/usr/share/alsa/pcm/dsnoop.conf", 0x000005fc, 0xb5b5c090) };
		public static readonly CgcGame Game = new CgcGame { Name = "Pulp Fiction", Set = Set, Title = Title, Code = "code 1.02", Emmc = Emmc,
			Program = Program, DataDir = Banks, DataSuffix = ".bnk", DataWhat = "sound banks", Roms = Roms };

		// The game's software for the machine, by the game's name: the file's, or the card image's
		// inside a .7z (Builder.Build looks there too)
		public static bool IsDownload(string path)
		{
			return Path.GetFileName(path).StartsWith("PulpFiction", StringComparison.OrdinalIgnoreCase);
		}
	}

	// Cactus Canyon (Chicago Gaming's remake, 2021; CGC's own engine, Z5): its set is the machine's
	// files the same way, out of the eMMC image of the game's card for code 1.15
	public static class CactusCanyon
	{
		public const string Set = "ccr_115", Title = "Cactus Canyon 1.15 (Saloon)";
		// The eMMC image, a file on the card
		public const string Emmc = "emmc.img";
		// The program, whose file system is the machine's, and its data folder: every file in it and
		// below it is in the set (the big ones mapped, not ROMs), but Windows' desktop.ini
		public const string Program = "/home/debian/pin/pin", Data = "/home/debian/pin/ccdata";
		// src/wpc/cgccc.c's ROMs (scripts/cgc/make_cc_romset.py): the program, the dynamic linker,
		// ld.so.cache, the libraries the program loads (its whole DT_NEEDED closure), the ALSA
		// configuration, and ccdata's small files
		public static readonly KnownFile[] Roms = {
			new KnownFile("/home/debian/pin/pin", 0x002963a9, 0xde9f97db),
			new KnownFile("/lib/ld-linux-armhf.so.3", 0x00016d20, 0xcfccd610),
			new KnownFile("/etc/ld.so.cache", 0x0000f2c6, 0x91ebb690),
			new KnownFile("/usr/share/alsa/alsa.conf", 0x000023e0, 0xbca67d1e),
			new KnownFile("/usr/share/alsa/cards/aliases.conf", 0x0000057d, 0xc4ee9c1a),
			new KnownFile("/usr/share/alsa/pcm/default.conf", 0x000002fa, 0x65007604),
			new KnownFile("/usr/share/alsa/pcm/dmix.conf", 0x000005ed, 0xd7b5271f),
			new KnownFile("/usr/share/alsa/pcm/dsnoop.conf", 0x000005fc, 0xb5b5c090),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libSDL-1.2.so.0", 0x00049fec, 0x38836984),
			new KnownFile("/lib/arm-linux-gnueabihf/libpthread.so.0", 0x0001885f, 0x2ba08096),
			new KnownFile("/lib/arm-linux-gnueabihf/librt.so.1", 0x0000580c, 0x0e1e9d02),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libdrm.so.2", 0x0000768c, 0xbbcd850d),
			new KnownFile("/lib/arm-linux-gnueabihf/libgcc_s.so.1", 0x0001b848, 0x2898b461),
			new KnownFile("/lib/arm-linux-gnueabihf/libc.so.6", 0x000da074, 0x4de13e42),
			new KnownFile("/lib/arm-linux-gnueabihf/ld-linux-armhf.so.3", 0x00016d20, 0xcfccd610),
			new KnownFile("/lib/arm-linux-gnueabihf/libm.so.6", 0x00062670, 0x281ef4f8),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libasound.so.2", 0x00096268, 0xdd43a253),
			new KnownFile("/lib/arm-linux-gnueabihf/libdl.so.2", 0x00002658, 0xbf5a7848),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libpulse-simple.so.0", 0x0000264c, 0x2e2e6f9e),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libpulse.so.0", 0x00033b84, 0x17f7ba18),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libX11.so.6", 0x000e0c4c, 0x1b0e2776),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libXext.so.6", 0x000099fc, 0xc5dbf74b),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libdirectfb-1.2.so.9", 0x00050e6c, 0x8d4fb60d),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libfusion-1.2.so.9", 0x00006258, 0x1ae3438d),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libdirect-1.2.so.9", 0x00010b10, 0x4841ce32),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libcaca.so.0", 0x000bad80, 0x2fa56c07),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libts-0.0.so.0", 0x000018d4, 0xc9cb3980),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/pulseaudio/libpulsecommon-2.0.so", 0x00045020, 0x6b2d950e),
			new KnownFile("/lib/arm-linux-gnueabihf/libcap.so.2", 0x00002b14, 0x67e9cf55),
			new KnownFile("/lib/arm-linux-gnueabihf/libjson.so.0", 0x00006758, 0x52e068a1),
			new KnownFile("/lib/arm-linux-gnueabihf/libdbus-1.so.3", 0x000299f0, 0xbe74b876),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libxcb.so.1", 0x00012748, 0xfcd41f3f),
			new KnownFile("/lib/arm-linux-gnueabihf/libslang.so.2", 0x000cebf0, 0x9c590625),
			new KnownFile("/lib/arm-linux-gnueabihf/libncursesw.so.5", 0x0001c9c8, 0x2969bfad),
			new KnownFile("/lib/arm-linux-gnueabihf/libtinfo.so.5", 0x00018a70, 0x6f3cbe26),
			new KnownFile("/lib/arm-linux-gnueabihf/libz.so.1", 0x000106f4, 0x03f9873c),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libX11-xcb.so.1", 0x00000b18, 0x046c5dd3),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libICE.so.6", 0x0000e3fc, 0xe919c3fa),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libSM.so.6", 0x00004c78, 0xd9232c59),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libXtst.so.6", 0x000031e0, 0x03852d0a),
			new KnownFile("/lib/arm-linux-gnueabihf/libwrap.so.0", 0x00006928, 0xb9ac7fe5),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libsndfile.so.1", 0x00046aa8, 0x5180dcb1),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libasyncns.so.0", 0x000034ec, 0xfca8bbf5),
			new KnownFile("/lib/arm-linux-gnueabihf/libattr.so.1", 0x000035f4, 0xfe663e50),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libXau.so.6", 0x000018f0, 0x79b93a0c),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libXdmcp.so.6", 0x0000351c, 0x109074ee),
			new KnownFile("/lib/arm-linux-gnueabihf/libuuid.so.1", 0x000036b4, 0xf76d9d1d),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libXi.so.6", 0x000088c8, 0xe4d435c5),
			new KnownFile("/lib/arm-linux-gnueabihf/libnsl.so.1", 0x0000d7cc, 0x36082b7e),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libFLAC.so.8", 0x00033ec4, 0x104ada84),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libvorbisenc.so.2", 0x0016c5f4, 0x75d47364),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libvorbis.so.0", 0x00021758, 0x5e24e34b),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libogg.so.0", 0x000039e0, 0x545b4bcd),
			new KnownFile("/lib/arm-linux-gnueabihf/libresolv.so.2", 0x0000d76c, 0x04c4e6d4),
			new KnownFile("/lib/arm-linux-gnueabihf/ld-linux.so.3", 0x00016d20, 0xcfccd610),
			new KnownFile("/home/debian/pin/ccdata/bally.raw", 0x000c8000, 0x15b85c4e),
			new KnownFile("/home/debian/pin/ccdata/bootlogo.raw", 0x000c8000, 0xae91ef42),
			new KnownFile("/home/debian/pin/ccdata/dcsrom.c", 0x000728b1, 0x2e13c21f),
			new KnownFile("/home/debian/pin/ccdata/i2c.so", 0x0000a499, 0x006300f3),
			new KnownFile("/home/debian/pin/ccdata/logo.bmp", 0x00012c36, 0x15a9325a),
			new KnownFile("/home/debian/pin/ccdata/art/gels.bin", 0x0008c000, 0x47313859),
			new KnownFile("/home/debian/pin/ccdata/font/extra_letters.bmp", 0x00000066, 0xb77c6b62),
			new KnownFile("/home/debian/pin/ccdata/font/font45_table.bmp", 0x000013ce, 0xacc24943),
			new KnownFile("/home/debian/pin/ccdata/font/font57_table.bmp", 0x00003636, 0xe517b58d),
			new KnownFile("/home/debian/pin/ccdata/font/font_0506_table.bmp", 0x00002736, 0xf202a45e),
			new KnownFile("/home/debian/pin/ccdata/font/font_12hi_table.bmp", 0x000090f6, 0x8edb98cf),
			new KnownFile("/home/debian/pin/ccdata/font/font_15hi_table.bmp", 0x0000c28e, 0x70f850ef),
			new KnownFile("/home/debian/pin/ccdata/font/font_20hi_table.bmp", 0x00016176, 0xb16ac286),
			new KnownFile("/home/debian/pin/ccdata/font/font_5w_table.bmp", 0x00001146, 0x75c7b93b),
			new KnownFile("/home/debian/pin/ccdata/font/font_7hi_table.bmp", 0x00003612, 0x256fd134),
			new KnownFile("/home/debian/pin/ccdata/font/font_9hi_table.bmp", 0x000045a6, 0x42a7cc4d),
			new KnownFile("/home/debian/pin/ccdata/font/font_playbill20.bmp", 0x000493b6, 0xb12f5014),
			new KnownFile("/home/debian/pin/ccdata/font/font_skill_icons_table.bmp", 0x0000ebb6, 0x346a369f),
			new KnownFile("/home/debian/pin/ccdata/font/font_skill_icons_tableBA.bmp", 0x00007fb6, 0x147e9fea),
			new KnownFile("/home/debian/pin/ccdata/font/font_switch_box_table.bmp", 0x000000ea, 0x88f7ab9c),
			new KnownFile("/home/debian/pin/ccdata/font/font_switch_test_table.bmp", 0x000033d2, 0xef6404d2),
			new KnownFile("/home/debian/pin/ccdata/font/font_test_table.bmp", 0x00003eca, 0x4b7fea6d),
			new KnownFile("/home/debian/pin/ccdata/font/score_font_l1_table.bmp", 0x00000cae, 0xef8f8b77),
			new KnownFile("/home/debian/pin/ccdata/font/score_font_l2_table.bmp", 0x00000e36, 0x80e5f248),
			new KnownFile("/home/debian/pin/ccdata/font/score_font_l3_table.bmp", 0x00000ff6, 0xbc7c1c90),
			new KnownFile("/home/debian/pin/ccdata/font/score_font_l4_table.bmp", 0x0000117e, 0xdc091553),
			new KnownFile("/home/debian/pin/ccdata/font/score_font_l5_table.bmp", 0x00001f62, 0x3f312e35),
			new KnownFile("/home/debian/pin/ccdata/font/score_font_s1_table.bmp", 0x00000476, 0x23806c51),
			new KnownFile("/home/debian/pin/ccdata/font/score_font_s2_table.bmp", 0x00000576, 0xf4e0c0a7),
			new KnownFile("/home/debian/pin/ccdata/font/score_font_s3_table.bmp", 0x00000656, 0x7139903c),
			new KnownFile("/home/debian/pin/ccdata/font/score_font_s4_table.bmp", 0x00000756, 0x6e30fb27) };
		public static readonly CgcGame Game = new CgcGame { Name = "Cactus Canyon", Set = Set, Title = Title, Code = "code 1.15", Emmc = Emmc,
			Program = Program, DataDir = Data, Recursive = true, DataWhat = "data files", Skip = new string[] { "desktop.ini" }, Roms = Roms };

		// The game's software for the machine, by the game's name: the file's, or the card image's
		// inside a .7z (code 1.15's, and code 1.01's, which has no set)
		public static bool IsDownload(string path)
		{
			string name = Path.GetFileName(path);
			return name.StartsWith("cactus_canyon", StringComparison.OrdinalIgnoreCase) || name.StartsWith("CactusCanyon", StringComparison.OrdinalIgnoreCase);
		}
	}

	// Cactus Canyon 1.1.7 ("1.1.7 SALOON", Lyman Sheats' Complete Upgrade, 2026; the same engine on
	// Chicago Gaming's newer Linux): its set is the machine's files the same way, out of the eMMC
	// image the game's card carries in its own root file system, not in a partition's root
	public static class CactusCanyon117
	{
		public const string Set = "ccr_117", Title = "Cactus Canyon 1.1.7 (Saloon)";
		// The eMMC image, a file in the card's root file system
		public const string Emmc = "/opt/pinstall/emmc.img";
		// The program and its data folder, every file in it in the set as for 1.15
		public const string Program = "/opt/pin/pin", Data = "/opt/pin/ccdata";
		// src/wpc/cgccc.c's ROMs (scripts/cgc/make_cc_romset.py): the program, the dynamic linker,
		// libgcc_s (the C library loads it to end a thread), the ALSA configuration, the libraries the
		// program loads (its whole DT_NEEDED closure), and ccdata's small files
		public static readonly KnownFile[] Roms = {
			new KnownFile("/opt/pin/pin", 0x0027f750, 0x4bc85968),
			new KnownFile("/lib/ld-linux-armhf.so.3", 0x0002d3ec, 0xda97dde9),
			new KnownFile("/lib/libgcc_s.so.1", 0x0001d5ec, 0x8552e448),
			new KnownFile("/etc/asound.conf", 0x00000292, 0x2941c27f),
			new KnownFile("/usr/share/alsa/alsa.conf", 0x00002787, 0xf8f09609),
			new KnownFile("/usr/share/alsa/cards/aliases.conf", 0x000005e7, 0x605f1e51),
			new KnownFile("/usr/share/alsa/pcm/default.conf", 0x000002f8, 0x15ca11c9),
			new KnownFile("/usr/share/alsa/pcm/dmix.conf", 0x000006ac, 0x11120114),
			new KnownFile("/usr/share/alsa/pcm/dsnoop.conf", 0x00000636, 0xcee9495c),
			new KnownFile("/lib/libm.so.6", 0x00046534, 0xa4d74a4f),
			new KnownFile("/usr/lib/libSDL-1.2.so.0", 0x0003e614, 0x54cff95b),
			new KnownFile("/usr/lib/libdrm.so.2", 0x000134f0, 0x3310e8a4),
			new KnownFile("/usr/lib/libasound.so.2", 0x000e264c, 0xc6c948f8),
			new KnownFile("/lib/libc.so.6", 0x00163074, 0x5c7c234b),
			new KnownFile("/opt/pin/ccdata/bally.raw", 0x000c8000, 0x15b85c4e),
			new KnownFile("/opt/pin/ccdata/bootlogo.raw", 0x000c8000, 0xae91ef42),
			new KnownFile("/opt/pin/ccdata/i2c.so", 0x0000a499, 0x006300f3),
			new KnownFile("/opt/pin/ccdata/logo.bmp", 0x00012c36, 0x870b9a45),
			new KnownFile("/opt/pin/ccdata/logo_original.png", 0x000041dd, 0x03f8c744) };
		public static readonly CgcGame Game = new CgcGame { Name = "Cactus Canyon", Set = Set, Title = Title, Code = "code 1.1.7", Emmc = Emmc,
			Program = Program, DataDir = Data, Recursive = true, DataWhat = "data files", Skip = new string[] { "desktop.ini" }, Roms = Roms };
	}

	// Chicago Gaming's remakes of Williams WPC-95 games: Medieval Madness (code 3.0.0), Attack From
	// Mars (1.0), Monster Bash (1.0.3 B6). Each runs emumm, Steve Ellenoff's WPC-95 emulator, in which
	// a 6809 runs the stock Williams ROM, with Chicago Gaming's colour DMD, menus and sound on top. Its
	// set is the machine's files the same way, out of the eMMC image of the game's card (the card's
	// second partition holds emmc.img; the game is in its first)
	public static class WpcRemakes
	{
		public const string Program = "/home/debian/emumm/emumm", Data = "/home/debian/emumm", Emmc = "emmc.img";
		// the game folder and /home/data (the operator's logo): every file, but the start-up scripts,
		// the notes the image was made with, MB's unused copies of the Monster Bash 1.0 ROM and a
		// stray FRAM dump in MM's folder (the machine keeps its FRAM on the cape)
		static readonly string[] Skip = { "desktop.ini", "xMB_G11.rom", "xxMB_G11.rom", "sam_fram.bin" };
		static readonly string[] SkipSuffix = { ".sh", ".txt", ".rom~" };
		static readonly string[] MoreData = { "/home/data" };
		// src/wpc/cgcwpc_roms.h's ROMs (scripts/cgc/make_wpc_romset.py): the program, the dynamic
		// linker, ld.so.cache, the ALSA configuration, the libraries the program loads (its whole
		// DT_NEEDED closure), its settings files and the Williams ROM it runs
		public static readonly KnownFile[] MedievalMadnessRoms = {
			new KnownFile("/home/debian/emumm/emumm", 0x0005a9cd, 0x90a6bcda),
			new KnownFile("/lib/ld-linux-armhf.so.3", 0x00016d20, 0xcfccd610),
			new KnownFile("/etc/ld.so.cache", 0x0000f2c6, 0x91ebb690),
			new KnownFile("/usr/share/alsa/alsa.conf", 0x000023e0, 0xbca67d1e),
			new KnownFile("/usr/share/alsa/cards/aliases.conf", 0x0000057d, 0xc4ee9c1a),
			new KnownFile("/usr/share/alsa/pcm/default.conf", 0x000002fa, 0x65007604),
			new KnownFile("/usr/share/alsa/pcm/dmix.conf", 0x000005ed, 0xd7b5271f),
			new KnownFile("/usr/share/alsa/pcm/dsnoop.conf", 0x000005fc, 0xb5b5c090),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libSDL-1.2.so.0", 0x00049fec, 0x38836984),
			new KnownFile("/lib/arm-linux-gnueabihf/libpthread.so.0", 0x0001885f, 0x2ba08096),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libdrm.so.2", 0x0000768c, 0xbbcd850d),
			new KnownFile("/lib/arm-linux-gnueabihf/libc.so.6", 0x000da074, 0x4de13e42),
			new KnownFile("/lib/arm-linux-gnueabihf/ld-linux-armhf.so.3", 0x00016d20, 0xcfccd610),
			new KnownFile("/lib/arm-linux-gnueabihf/libm.so.6", 0x00062670, 0x281ef4f8),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libasound.so.2", 0x00096268, 0xdd43a253),
			new KnownFile("/lib/arm-linux-gnueabihf/libdl.so.2", 0x00002658, 0xbf5a7848),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libpulse-simple.so.0", 0x0000264c, 0x2e2e6f9e),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libpulse.so.0", 0x00033b84, 0x17f7ba18),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libX11.so.6", 0x000e0c4c, 0x1b0e2776),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libXext.so.6", 0x000099fc, 0xc5dbf74b),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libdirectfb-1.2.so.9", 0x00050e6c, 0x8d4fb60d),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libfusion-1.2.so.9", 0x00006258, 0x1ae3438d),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libdirect-1.2.so.9", 0x00010b10, 0x4841ce32),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libcaca.so.0", 0x000bad80, 0x2fa56c07),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libts-0.0.so.0", 0x000018d4, 0xc9cb3980),
			new KnownFile("/lib/arm-linux-gnueabihf/libgcc_s.so.1", 0x0001b848, 0x2898b461),
			new KnownFile("/lib/arm-linux-gnueabihf/librt.so.1", 0x0000580c, 0x0e1e9d02),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/pulseaudio/libpulsecommon-2.0.so", 0x00045020, 0x6b2d950e),
			new KnownFile("/lib/arm-linux-gnueabihf/libcap.so.2", 0x00002b14, 0x67e9cf55),
			new KnownFile("/lib/arm-linux-gnueabihf/libjson.so.0", 0x00006758, 0x52e068a1),
			new KnownFile("/lib/arm-linux-gnueabihf/libdbus-1.so.3", 0x000299f0, 0xbe74b876),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libxcb.so.1", 0x00012748, 0xfcd41f3f),
			new KnownFile("/lib/arm-linux-gnueabihf/libslang.so.2", 0x000cebf0, 0x9c590625),
			new KnownFile("/lib/arm-linux-gnueabihf/libncursesw.so.5", 0x0001c9c8, 0x2969bfad),
			new KnownFile("/lib/arm-linux-gnueabihf/libtinfo.so.5", 0x00018a70, 0x6f3cbe26),
			new KnownFile("/lib/arm-linux-gnueabihf/libz.so.1", 0x000106f4, 0x03f9873c),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libX11-xcb.so.1", 0x00000b18, 0x046c5dd3),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libICE.so.6", 0x0000e3fc, 0xe919c3fa),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libSM.so.6", 0x00004c78, 0xd9232c59),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libXtst.so.6", 0x000031e0, 0x03852d0a),
			new KnownFile("/lib/arm-linux-gnueabihf/libwrap.so.0", 0x00006928, 0xb9ac7fe5),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libsndfile.so.1", 0x00046aa8, 0x5180dcb1),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libasyncns.so.0", 0x000034ec, 0xfca8bbf5),
			new KnownFile("/lib/arm-linux-gnueabihf/libattr.so.1", 0x000035f4, 0xfe663e50),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libXau.so.6", 0x000018f0, 0x79b93a0c),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libXdmcp.so.6", 0x0000351c, 0x109074ee),
			new KnownFile("/lib/arm-linux-gnueabihf/libuuid.so.1", 0x000036b4, 0xf76d9d1d),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libXi.so.6", 0x000088c8, 0xe4d435c5),
			new KnownFile("/lib/arm-linux-gnueabihf/libnsl.so.1", 0x0000d7cc, 0x36082b7e),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libFLAC.so.8", 0x00033ec4, 0x104ada84),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libvorbisenc.so.2", 0x0016c5f4, 0x75d47364),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libvorbis.so.0", 0x00021758, 0x5e24e34b),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libogg.so.0", 0x000039e0, 0x545b4bcd),
			new KnownFile("/lib/arm-linux-gnueabihf/libresolv.so.2", 0x0000d76c, 0x04c4e6d4),
			new KnownFile("/lib/arm-linux-gnueabihf/ld-linux.so.3", 0x00016d20, 0xcfccd610),
			new KnownFile("/home/debian/emumm/host_clock_offset.bin", 0x00000004, 0x7eb9e1d1),
			new KnownFile("/home/debian/emumm/samadj.bin", 0x00000200, 0x3e6fbc21),
			new KnownFile("/home/debian/emumm/appdata/rom/mm_10.rom", 0x00080000, 0x6bd735c6) };
		public static readonly KnownFile[] AttackFromMarsRoms = {
			new KnownFile("/home/debian/emumm/emumm", 0x00053bd0, 0x15c975aa),
			new KnownFile("/lib/ld-linux-armhf.so.3", 0x00016d20, 0xcfccd610),
			new KnownFile("/etc/ld.so.cache", 0x0000f2c6, 0x91ebb690),
			new KnownFile("/usr/share/alsa/alsa.conf", 0x000023e0, 0xbca67d1e),
			new KnownFile("/usr/share/alsa/cards/aliases.conf", 0x0000057d, 0xc4ee9c1a),
			new KnownFile("/usr/share/alsa/pcm/default.conf", 0x000002fa, 0x65007604),
			new KnownFile("/usr/share/alsa/pcm/dmix.conf", 0x000005ed, 0xd7b5271f),
			new KnownFile("/usr/share/alsa/pcm/dsnoop.conf", 0x000005fc, 0xb5b5c090),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libSDL-1.2.so.0", 0x00049fec, 0x38836984),
			new KnownFile("/lib/arm-linux-gnueabihf/libpthread.so.0", 0x0001885f, 0x2ba08096),
			new KnownFile("/usr/local/lib/libSDL_mixer-1.2.so.0", 0x0001f1ac, 0x7390d524),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libdrm.so.2", 0x0000768c, 0xbbcd850d),
			new KnownFile("/lib/arm-linux-gnueabihf/libc.so.6", 0x000da074, 0x4de13e42),
			new KnownFile("/lib/arm-linux-gnueabihf/ld-linux-armhf.so.3", 0x00016d20, 0xcfccd610),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libasound.so.2", 0x00096268, 0xdd43a253),
			new KnownFile("/lib/arm-linux-gnueabihf/libm.so.6", 0x00062670, 0x281ef4f8),
			new KnownFile("/lib/arm-linux-gnueabihf/libdl.so.2", 0x00002658, 0xbf5a7848),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libpulse-simple.so.0", 0x0000264c, 0x2e2e6f9e),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libpulse.so.0", 0x00033b84, 0x17f7ba18),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libX11.so.6", 0x000e0c4c, 0x1b0e2776),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libXext.so.6", 0x000099fc, 0xc5dbf74b),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libdirectfb-1.2.so.9", 0x00050e6c, 0x8d4fb60d),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libfusion-1.2.so.9", 0x00006258, 0x1ae3438d),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libdirect-1.2.so.9", 0x00010b10, 0x4841ce32),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libcaca.so.0", 0x000bad80, 0x2fa56c07),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libts-0.0.so.0", 0x000018d4, 0xc9cb3980),
			new KnownFile("/lib/arm-linux-gnueabihf/libgcc_s.so.1", 0x0001b848, 0x2898b461),
			new KnownFile("/usr/local/lib/libmikmod.so.2", 0x000340e8, 0xe59a373c),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libvorbisfile.so.3", 0x000066b8, 0xdd45e0a4),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libFLAC.so.8", 0x00033ec4, 0x104ada84),
			new KnownFile("/usr/local/lib/libmad.so.0", 0x000135c0, 0xe80ddfec),
			new KnownFile("/lib/arm-linux-gnueabihf/librt.so.1", 0x0000580c, 0x0e1e9d02),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/pulseaudio/libpulsecommon-2.0.so", 0x00045020, 0x6b2d950e),
			new KnownFile("/lib/arm-linux-gnueabihf/libcap.so.2", 0x00002b14, 0x67e9cf55),
			new KnownFile("/lib/arm-linux-gnueabihf/libjson.so.0", 0x00006758, 0x52e068a1),
			new KnownFile("/lib/arm-linux-gnueabihf/libdbus-1.so.3", 0x000299f0, 0xbe74b876),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libxcb.so.1", 0x00012748, 0xfcd41f3f),
			new KnownFile("/lib/arm-linux-gnueabihf/libslang.so.2", 0x000cebf0, 0x9c590625),
			new KnownFile("/lib/arm-linux-gnueabihf/libncursesw.so.5", 0x0001c9c8, 0x2969bfad),
			new KnownFile("/lib/arm-linux-gnueabihf/libtinfo.so.5", 0x00018a70, 0x6f3cbe26),
			new KnownFile("/lib/arm-linux-gnueabihf/libz.so.1", 0x000106f4, 0x03f9873c),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libvorbis.so.0", 0x00021758, 0x5e24e34b),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libogg.so.0", 0x000039e0, 0x545b4bcd),
			new KnownFile("/lib/arm-linux-gnueabihf/ld-linux.so.3", 0x00016d20, 0xcfccd610),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libX11-xcb.so.1", 0x00000b18, 0x046c5dd3),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libICE.so.6", 0x0000e3fc, 0xe919c3fa),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libSM.so.6", 0x00004c78, 0xd9232c59),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libXtst.so.6", 0x000031e0, 0x03852d0a),
			new KnownFile("/lib/arm-linux-gnueabihf/libwrap.so.0", 0x00006928, 0xb9ac7fe5),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libsndfile.so.1", 0x00046aa8, 0x5180dcb1),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libasyncns.so.0", 0x000034ec, 0xfca8bbf5),
			new KnownFile("/lib/arm-linux-gnueabihf/libattr.so.1", 0x000035f4, 0xfe663e50),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libXau.so.6", 0x000018f0, 0x79b93a0c),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libXdmcp.so.6", 0x0000351c, 0x109074ee),
			new KnownFile("/lib/arm-linux-gnueabihf/libuuid.so.1", 0x000036b4, 0xf76d9d1d),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libXi.so.6", 0x000088c8, 0xe4d435c5),
			new KnownFile("/lib/arm-linux-gnueabihf/libnsl.so.1", 0x0000d7cc, 0x36082b7e),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libvorbisenc.so.2", 0x0016c5f4, 0x75d47364),
			new KnownFile("/lib/arm-linux-gnueabihf/libresolv.so.2", 0x0000d76c, 0x04c4e6d4),
			new KnownFile("/home/debian/emumm/host_clock_offset.bin", 0x00000004, 0xe0224eed),
			new KnownFile("/home/debian/emumm/samadj.bin", 0x00000200, 0x1c404631),
			new KnownFile("/home/debian/emumm/afmdata/rom/mars1_1.rom", 0x00080000, 0x13b174d9) };
		public static readonly KnownFile[] MonsterBashRoms = {
			new KnownFile("/home/debian/emumm/emumm", 0x0006464a, 0xf337d190),
			new KnownFile("/lib/ld-linux-armhf.so.3", 0x00016d20, 0xcfccd610),
			new KnownFile("/etc/ld.so.cache", 0x0000f2c6, 0x91ebb690),
			new KnownFile("/usr/share/alsa/alsa.conf", 0x000023e0, 0xbca67d1e),
			new KnownFile("/usr/share/alsa/cards/aliases.conf", 0x0000057d, 0xc4ee9c1a),
			new KnownFile("/usr/share/alsa/pcm/default.conf", 0x000002fa, 0x65007604),
			new KnownFile("/usr/share/alsa/pcm/dmix.conf", 0x000005ed, 0xd7b5271f),
			new KnownFile("/usr/share/alsa/pcm/dsnoop.conf", 0x000005fc, 0xb5b5c090),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libSDL-1.2.so.0", 0x00049fec, 0x38836984),
			new KnownFile("/lib/arm-linux-gnueabihf/libpthread.so.0", 0x0001885f, 0x2ba08096),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libdrm.so.2", 0x0000768c, 0xbbcd850d),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libasound.so.2", 0x00096268, 0xdd43a253),
			new KnownFile("/lib/arm-linux-gnueabihf/libc.so.6", 0x000da074, 0x4de13e42),
			new KnownFile("/lib/arm-linux-gnueabihf/ld-linux-armhf.so.3", 0x00016d20, 0xcfccd610),
			new KnownFile("/lib/arm-linux-gnueabihf/libm.so.6", 0x00062670, 0x281ef4f8),
			new KnownFile("/lib/arm-linux-gnueabihf/libdl.so.2", 0x00002658, 0xbf5a7848),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libpulse-simple.so.0", 0x0000264c, 0x2e2e6f9e),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libpulse.so.0", 0x00033b84, 0x17f7ba18),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libX11.so.6", 0x000e0c4c, 0x1b0e2776),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libXext.so.6", 0x000099fc, 0xc5dbf74b),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libdirectfb-1.2.so.9", 0x00050e6c, 0x8d4fb60d),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libfusion-1.2.so.9", 0x00006258, 0x1ae3438d),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libdirect-1.2.so.9", 0x00010b10, 0x4841ce32),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libcaca.so.0", 0x000bad80, 0x2fa56c07),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libts-0.0.so.0", 0x000018d4, 0xc9cb3980),
			new KnownFile("/lib/arm-linux-gnueabihf/libgcc_s.so.1", 0x0001b848, 0x2898b461),
			new KnownFile("/lib/arm-linux-gnueabihf/librt.so.1", 0x0000580c, 0x0e1e9d02),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/pulseaudio/libpulsecommon-2.0.so", 0x00045020, 0x6b2d950e),
			new KnownFile("/lib/arm-linux-gnueabihf/libcap.so.2", 0x00002b14, 0x67e9cf55),
			new KnownFile("/lib/arm-linux-gnueabihf/libjson.so.0", 0x00006758, 0x52e068a1),
			new KnownFile("/lib/arm-linux-gnueabihf/libdbus-1.so.3", 0x000299f0, 0xbe74b876),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libxcb.so.1", 0x00012748, 0xfcd41f3f),
			new KnownFile("/lib/arm-linux-gnueabihf/libslang.so.2", 0x000cebf0, 0x9c590625),
			new KnownFile("/lib/arm-linux-gnueabihf/libncursesw.so.5", 0x0001c9c8, 0x2969bfad),
			new KnownFile("/lib/arm-linux-gnueabihf/libtinfo.so.5", 0x00018a70, 0x6f3cbe26),
			new KnownFile("/lib/arm-linux-gnueabihf/libz.so.1", 0x000106f4, 0x03f9873c),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libX11-xcb.so.1", 0x00000b18, 0x046c5dd3),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libICE.so.6", 0x0000e3fc, 0xe919c3fa),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libSM.so.6", 0x00004c78, 0xd9232c59),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libXtst.so.6", 0x000031e0, 0x03852d0a),
			new KnownFile("/lib/arm-linux-gnueabihf/libwrap.so.0", 0x00006928, 0xb9ac7fe5),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libsndfile.so.1", 0x00046aa8, 0x5180dcb1),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libasyncns.so.0", 0x000034ec, 0xfca8bbf5),
			new KnownFile("/lib/arm-linux-gnueabihf/libattr.so.1", 0x000035f4, 0xfe663e50),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libXau.so.6", 0x000018f0, 0x79b93a0c),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libXdmcp.so.6", 0x0000351c, 0x109074ee),
			new KnownFile("/lib/arm-linux-gnueabihf/libuuid.so.1", 0x000036b4, 0xf76d9d1d),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libXi.so.6", 0x000088c8, 0xe4d435c5),
			new KnownFile("/lib/arm-linux-gnueabihf/libnsl.so.1", 0x0000d7cc, 0x36082b7e),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libFLAC.so.8", 0x00033ec4, 0x104ada84),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libvorbisenc.so.2", 0x0016c5f4, 0x75d47364),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libvorbis.so.0", 0x00021758, 0x5e24e34b),
			new KnownFile("/usr/lib/arm-linux-gnueabihf/libogg.so.0", 0x000039e0, 0x545b4bcd),
			new KnownFile("/lib/arm-linux-gnueabihf/libresolv.so.2", 0x0000d76c, 0x04c4e6d4),
			new KnownFile("/lib/arm-linux-gnueabihf/ld-linux.so.3", 0x00016d20, 0xcfccd610),
			new KnownFile("/home/debian/emumm/host_clock_offset.bin", 0x00000004, 0x517eeb75),
			new KnownFile("/home/debian/emumm/samadj.bin", 0x00000200, 0xc169fd00),
			new KnownFile("/home/debian/emumm/mbdata/rom/mb_106b.bin", 0x00100000, 0xc7c5d855) };
		public static readonly CgcGame MedievalMadness = new CgcGame { Name = "Medieval Madness", Set = "mmr_300", Title = "Medieval Madness 3.0.0 (Chicago Gaming remake)", Code = "code 3.0.0",
			Emmc = Emmc, Program = Program, DataDir = Data, Recursive = true,
			DataWhat = "game files", Skip = Skip, SkipSuffix = SkipSuffix, MoreData = MoreData, Roms = MedievalMadnessRoms };
		public static readonly CgcGame AttackFromMars = new CgcGame { Name = "Attack From Mars", Set = "afmr_100", Title = "Attack From Mars 1.0 (Chicago Gaming remake)", Code = "code 1.0",
			Emmc = Emmc, Program = Program, DataDir = Data, Recursive = true,
			DataWhat = "game files", Skip = Skip, SkipSuffix = SkipSuffix, MoreData = MoreData, Roms = AttackFromMarsRoms };
		public static readonly CgcGame MonsterBash = new CgcGame { Name = "Monster Bash", Set = "mbr_103", Title = "Monster Bash 1.0.3 B6 (Chicago Gaming remake)", Code = "code 1.0.3 B6",
			Emmc = Emmc, Program = Program, DataDir = Data, Recursive = true,
			DataWhat = "game files", Skip = Skip, SkipSuffix = SkipSuffix, MoreData = MoreData, Roms = MonsterBashRoms };
		public static readonly CgcGame[] Games = { MedievalMadness, AttackFromMars, MonsterBash };

		// The game's software for the machine, by the game's name: the file's, or the card image's
		// inside a .7z; null for any other
		public static CgcGame ForDownload(string path)
		{
			string name = Path.GetFileName(path);
			if (name.StartsWith("MedievalMadness", StringComparison.OrdinalIgnoreCase)) return MedievalMadness;
			if (name.StartsWith("AttackFromMars", StringComparison.OrdinalIgnoreCase)) return AttackFromMars;
			if (name.StartsWith("MonsterBash", StringComparison.OrdinalIgnoreCase)) return MonsterBash;
			return null;
		}
	}

	// The disk image as a stream read front to back; a pass opens it anew. In a zip, the largest
	// entry is the image. The zip is read here rather than through .NET's ZipArchive, which refuses
	// some cards' zips: Supreme's lists offset and disk fields in its ZIP64 extra field that its
	// header does not call for. Only the fields the header marks 0xFFFFFFFF are taken from it
	public class ImageSource
	{
		readonly string m_path;
		readonly bool m_zipped;
		long m_dataAt;      // where the entry's data starts in the zip
		int m_method;       // 0 stored, 8 deflated
		readonly string m_7zip; // 7z.exe, for a .7z: it lists the archive and unpacks the largest entry to a pipe, a pass at a time
		public long Length;
		public string EntryName;
		public string FilePath { get { return m_path; } }

		static uint U32(byte[] d, int o) { return BitConverter.ToUInt32(d, o); }
		static ushort U16(byte[] d, int o) { return BitConverter.ToUInt16(d, o); }
		static byte[] ReadAt(Stream s, long at, int count)
		{
			var b = new byte[count];
			s.Seek(at, SeekOrigin.Begin);
			for (int o = 0; o < count; ) { int n = s.Read(b, o, count - o); if (n <= 0) throw new EndOfStreamException("The zip ends early."); o += n; }
			return b;
		}

		public ImageSource(string path)
		{
			m_path = path;
			m_zipped = path.EndsWith(".zip", StringComparison.OrdinalIgnoreCase);
			if (path.EndsWith(".7z", StringComparison.OrdinalIgnoreCase))
			{
				m_7zip = Find7Zip();
				if (m_7zip == null) throw new Exception("A .7z needs 7-Zip to read it, and it is not installed: install it from www.7-zip.org, or unpack the .7z and choose the card dump inside it.");
				List7z();
				return;
			}
			if (!m_zipped) { Length = new FileInfo(path).Length; EntryName = Path.GetFileName(path); return; }
			using (var s = File.OpenRead(path))
			{
				// the end of central directory record, and the ZIP64 one where its fields are full
				int tail = (int)Math.Min(s.Length, 22 + 65535);
				byte[] t = ReadAt(s, s.Length - tail, tail);
				int e = -1;
				for (int i = tail - 22; i >= 0 && e < 0; i--) if (U32(t, i) == 0x06054b50) e = i;
				if (e < 0) throw new Exception("This is not a zip file.");
				long count = U16(t, e + 10), dirAt = U32(t, e + 16);
				if ((count == 0xffff || dirAt == 0xffffffff) && e >= 20 && U32(t, e - 20) == 0x07064b50)
				{
					byte[] z = ReadAt(s, (long)BitConverter.ToUInt64(t, e - 20 + 8), 56);
					count = (long)BitConverter.ToUInt64(z, 32);
					dirAt = (long)BitConverter.ToUInt64(z, 48);
				}
				long bestSize = -1, bestHeader = 0;
				for (long k = 0, at = dirAt; k < count; k++)
				{
					byte[] head = ReadAt(s, at, 46);
					if (U32(head, 0) != 0x02014b50) throw new Exception("The zip's directory is damaged.");
					int nameLen = U16(head, 28), extraLen = U16(head, 30), commentLen = U16(head, 32);
					byte[] rest = ReadAt(s, at + 46, nameLen + extraLen);
					long size = U32(head, 24), packed = U32(head, 20), header = U32(head, 42);
					for (int x = nameLen; x + 4 <= rest.Length; x += 4 + U16(rest, x + 2))
					{
						if (U16(rest, x) != 1) continue; // ZIP64: the full fields, in order, for those the header marks
						int f = x + 4;
						if (size == 0xffffffff) { size = (long)BitConverter.ToUInt64(rest, f); f += 8; }
						if (packed == 0xffffffff) { packed = (long)BitConverter.ToUInt64(rest, f); f += 8; }
						if (header == 0xffffffff) { header = (long)BitConverter.ToUInt64(rest, f); }
					}
					if (size > bestSize) { bestSize = size; bestHeader = header; EntryName = Encoding.UTF8.GetString(rest, 0, nameLen); m_method = U16(head, 10); }
					at += 46 + nameLen + extraLen + commentLen;
				}
				if (bestSize < 0) throw new Exception("The zip file is empty.");
				// Deflate64 (method 9), as Windows writes a big zip, and the other methods .NET does not
				// unpack: 7-Zip unpacks the entry, a pass at a time, as it does a .7z's
				if (m_method != 0 && m_method != 8) m_7zip = Find7Zip();
				byte[] local = ReadAt(s, bestHeader, 30);
				if (U32(local, 0) != 0x04034b50) throw new Exception("The zip's entry header is damaged.");
				m_dataAt = bestHeader + 30 + U16(local, 26) + U16(local, 28);
				Length = bestSize;
			}
		}

		// 7-Zip's 7z.exe: where its installer records it, in Program Files, or on the PATH
		static string Find7Zip()
		{
			var dirs = new List<string>();
			foreach (var view in new[] { Microsoft.Win32.RegistryView.Registry64, Microsoft.Win32.RegistryView.Registry32 })
				try
				{
					using (var hklm = Microsoft.Win32.RegistryKey.OpenBaseKey(Microsoft.Win32.RegistryHive.LocalMachine, view))
					using (var key = hklm.OpenSubKey(@"SOFTWARE\7-Zip"))
						if (key != null) foreach (var value in new[] { "Path64", "Path" }) { var d = key.GetValue(value) as string; if (!string.IsNullOrEmpty(d)) dirs.Add(d); }
				}
				catch (Exception) { }
			foreach (var env in new[] { "ProgramFiles", "ProgramW6432", "ProgramFiles(x86)" })
			{
				var d = Environment.GetEnvironmentVariable(env);
				if (!string.IsNullOrEmpty(d)) dirs.Add(Path.Combine(d, "7-Zip"));
			}
			dirs.AddRange((Environment.GetEnvironmentVariable("PATH") ?? "").Split(';'));
			foreach (var d in dirs)
				try { var exe = Path.Combine(d.Trim().Trim('"'), "7z.exe"); if (File.Exists(exe)) return exe; }
				catch (ArgumentException) { }
			return null;
		}

		Process Start7z(string arguments)
		{
			var info = new ProcessStartInfo(m_7zip, arguments) { UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true };
			var p = Process.Start(info);
			p.ErrorDataReceived += delegate { }; // drained, so a full pipe never stalls it
			p.BeginErrorReadLine();
			return p;
		}

		// The archive's largest entry is the card dump: 7z l -slt lists each entry's Path, Size and Folder
		void List7z()
		{
			string name = null, best = null;
			long size = -1, bestSize = -1;
			bool folder = false, entries = false;
			using (var p = Start7z("l -slt -- \"" + m_path + "\""))
			{
				Action entryDone = delegate { if (name != null && !folder && size > bestSize) { bestSize = size; best = name; } name = null; size = -1; folder = false; };
				for (string line; (line = p.StandardOutput.ReadLine()) != null; )
				{
					if (line.StartsWith("----------")) { entries = true; continue; }
					if (!entries) continue;
					if (line.Length == 0) { entryDone(); continue; }
					if (line.StartsWith("Path = ")) name = line.Substring(7);
					else if (line.StartsWith("Size = ")) long.TryParse(line.Substring(7), out size);
					else if (line.StartsWith("Folder = ")) folder = line.Substring(9) == "+";
				}
				entryDone();
				p.WaitForExit();
				if (p.ExitCode != 0) throw new Exception("7-Zip cannot read " + Path.GetFileName(m_path) + " (exit code " + p.ExitCode + ").");
			}
			if (best == null) throw new Exception(Path.GetFileName(m_path) + " holds no file.");
			EntryName = best;
			Length = bestSize;
		}

		// Ends 7-Zip's unpacking when a pass has read what it needs
		class ProcessOwner : IDisposable
		{
			readonly Process m_process;
			public ProcessOwner(Process p) { m_process = p; }
			public void Dispose()
			{
				try { if (!m_process.HasExited) m_process.Kill(); m_process.WaitForExit(5000); } catch (Exception) { }
				m_process.Dispose();
			}
		}

		public ForwardReader Open()
		{
			if (m_7zip != null)
			{
				var p = Start7z("e -so -bd -- \"" + m_path + "\" \"" + EntryName + "\"");
				return new ForwardReader(p.StandardOutput.BaseStream, new ProcessOwner(p), false);
			}
			if (!m_zipped) return new ForwardReader(File.OpenRead(m_path), null, true);
			if (m_method != 0 && m_method != 8)
				throw new Exception(EntryName + " is compressed in a way (" + (m_method == 9 ? "Deflate64" : "method " + m_method) + ") this builder reads only through 7-Zip, and it is not installed: install it from www.7-zip.org, or unpack the .zip and choose " + EntryName + ".");
			var file = File.OpenRead(m_path);
			file.Seek(m_dataAt, SeekOrigin.Begin);
			if (m_method == 0) return new ForwardReader(file, null, false);
			return new ForwardReader(new DeflateStream(file, CompressionMode.Decompress), file, false);
		}
	}

	public class ForwardReader : IDisposable
	{
		readonly Stream m_stream;
		readonly IDisposable m_owner;
		readonly bool m_seekable;
		readonly byte[] m_scratch = new byte[1 << 20];
		public long Position;

		public ForwardReader(Stream s, IDisposable owner, bool seekable) { m_stream = s; m_owner = owner; m_seekable = seekable; }
		public void Dispose() { m_stream.Dispose(); if (m_owner != null) m_owner.Dispose(); }

		public void SkipTo(long offset)
		{
			if (offset < Position) throw new InvalidOperationException("ForwardReader cannot go back");
			if (m_seekable) { m_stream.Seek(offset, SeekOrigin.Begin); Position = offset; return; }
			while (Position < offset)
			{
				int n = m_stream.Read(m_scratch, 0, (int)Math.Min(m_scratch.Length, offset - Position));
				if (n <= 0) throw new EndOfStreamException("The image ends early");
				Position += n;
			}
		}

		public void ReadExactly(byte[] buffer, int offset, int count)
		{
			while (count > 0)
			{
				int n = m_stream.Read(buffer, offset, count);
				if (n <= 0) throw new EndOfStreamException("The image ends early");
				offset += n; count -= n; Position += n;
			}
		}

		public byte[] ReadAt(long offset, int count) { SkipTo(offset); var b = new byte[count]; ReadExactly(b, 0, count); return b; }
	}

	// A file of the set, in the input numbered Input: on an image, its file system blocks (each
	// BlockSize bytes, counted from PartStart); in a package, one stored run at Source
	public class FoundFile { public string Name; public long Size; public uint[] Blocks; public long Source = -1; public long DataOffset; public uint Crc; public int Input; public long PartStart; public int BlockSize; public Nest Nest; }

	// A disk image that is a file of another one (a Chicago Gaming game's card holds the machine's
	// eMMC image as a file): the file's runs, each where it starts in the file, where on the image
	// that holds it, and how long. What no run covers reads as zeros. A file system in the nested
	// image counts its offsets in the file; they are turned into the image's here
	public class Nest
	{
		public long Length;
		public readonly List<long[]> Runs = new List<long[]>();

		// The pieces of the image a part of the file lies in: each one's place on the image, where it
		// falls in the part, and its length
		public void Each(long offset, long length, Action<long, long, long> piece)
		{
			foreach (var r in Runs)
			{
				long from = Math.Max(offset, r[0]), to = Math.Min(offset + length, r[0] + r[2]);
				if (from < to) piece(r[1] + (from - r[0]), from - offset, to - from);
			}
		}

		// A file's blocks (0: a hole), counted from partStart, as runs
		public static Nest Of(uint[] blocks, long partStart, int blockSize, long size)
		{
			var n = new Nest { Length = size };
			for (long i = 0; i < blocks.Length; )
			{
				long j = i + 1;
				if (blocks[i] == 0) { i = j; continue; }
				while (j < blocks.Length && blocks[j] == blocks[j - 1] + 1) j++;
				n.Runs.Add(new long[] { i * blockSize, partStart + (long)blocks[i] * blockSize, Math.Min((j - i) * blockSize, size - i * blockSize) });
				i = j;
			}
			return n;
		}
	}

	// A set not built, by design: it is in the output folder already, or PinMAME has no set for the
	// code version (a folder's build asks for both)
	public class SetSkipped : Exception { public SetSkipped(string message) : base(message) { } }

	// What a folder's build has finished, file by file, so that a build stopped (Stop, the window
	// closed, Ctrl+C, the machine off) can go on where it left off: one small text file for each
	// folder and output folder, in %LOCALAPPDATA%\PinMAME ROM set builder\runs, deleted when the
	// build ends. A line: what the file gave (built, skipped, failed), its path under the folder, its
	// size and last write time (a file changed since is read again), and the zip's name or why there
	// is none
	public class RunRecord
	{
		public class Entry { public string Kind, Text; }
		readonly string m_path, m_folder, m_out;
		readonly Dictionary<string, Entry> m_done = new Dictionary<string, Entry>(StringComparer.OrdinalIgnoreCase);

		public RunRecord(string folder, string outDir)
		{
			m_folder = Path.GetFullPath(folder); m_out = Path.GetFullPath(outDir);
			string key = m_folder.TrimEnd('\\').ToLowerInvariant() + "|" + m_out.TrimEnd('\\').ToLowerInvariant();
			byte[] h;
			using (var sha = System.Security.Cryptography.SHA1.Create()) h = sha.ComputeHash(Encoding.UTF8.GetBytes(key));
			var name = new StringBuilder();
			for (int i = 0; i < 8; i++) name.Append(h[i].ToString("x2"));
			m_path = Path.Combine(Path.Combine(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "PinMAME ROM set builder"), "runs"), name + ".txt");
		}

		public bool Exists { get { return File.Exists(m_path); } }

		static string Stamp(string path)
		{
			var info = new FileInfo(path);
			return info.Length + "\t" + info.LastWriteTimeUtc.Ticks;
		}

		static string Flat(string text) { return (text ?? "").Replace('\t', ' ').Replace('\r', ' ').Replace('\n', ' '); }

		public void Load()
		{
			m_done.Clear();
			if (!File.Exists(m_path)) return;
			foreach (var line in File.ReadAllLines(m_path, Encoding.UTF8))
			{
				if (line.StartsWith("#")) continue;
				var part = line.Split('\t');
				if (part.Length < 5) continue;
				m_done[part[1] + "\t" + part[2] + "\t" + part[3]] = new Entry { Kind = part[0], Text = part[4] };
			}
		}

		// What the file gave in the earlier build, if it was finished then and is unchanged since
		public Entry Finished(string shown, string path)
		{
			Entry was;
			try { return m_done.TryGetValue(shown + "\t" + Stamp(path), out was) ? was : null; }
			catch (IOException) { return null; }
		}

		// A file finished; false when the record cannot be written (the build goes on without it)
		public bool Add(string kind, string shown, string path, string text)
		{
			try
			{
				Directory.CreateDirectory(Path.GetDirectoryName(m_path));
				string line = kind + "\t" + Flat(shown) + "\t" + Stamp(path) + "\t" + Flat(text) + "\r\n";
				if (!File.Exists(m_path)) line = "# PinMAME ROM set builder: the build of " + m_folder + " into " + m_out + "\r\n" + line;
				File.AppendAllText(m_path, line, new UTF8Encoding(false));
				return true;
			}
			catch (Exception) { return false; }
		}

		public void Delete() { try { File.Delete(m_path); } catch (Exception) { } }

		// The earlier build of this folder into this output folder that did not finish, in a few
		// words; null when there is none
		public static string Earlier(string folder, string outDir)
		{
			try
			{
				var r = new RunRecord(folder, outDir);
				if (!r.Exists) return null;
				int n = 0;
				foreach (var line in File.ReadAllLines(r.m_path, Encoding.UTF8)) if (line.Length > 0 && !line.StartsWith("#")) n++;
				if (n == 0) return null;
				return n + (n == 1 ? " file was" : " files were") + " finished, the last at " + File.GetLastWriteTime(r.m_path).ToString("yyyy-MM-dd HH:mm");
			}
			catch (Exception) { return null; }
		}
	}

	public class Builder
	{
		public Action<string> Log = delegate { };
		public Action<string, double> Progress = delegate { };
		// Stops the build; a folder's build stops the file's build under it too
		public bool Cancel { get { return m_cancel || (m_parent != null && m_parent.Cancel); } set { m_cancel = value; } }
		volatile bool m_cancel;
		// Holds the build where it next looks at Cancel, until cleared (the window's Pause); a
		// folder's build holds the file's build under it too
		public bool Pause { get { return m_pause || (m_parent != null && m_parent.Pause); } set { m_pause = value; } }
		volatile bool m_pause;
		Builder m_parent;

		// Where a build may stop or wait: waits while paused, throws when cancelled
		void Check()
		{
			while (Pause && !Cancel) Thread.Sleep(100);
			if (Cancel) throw new OperationCanceledException();
		}
		// A folder's build sets these on each file's build: keep a set the output folder holds, and
		// build no zip for a code version PinMAME has no set for (SetSkipped)
		public bool KeepExisting, KnownSetsOnly;
		// The zip WriteZip is writing, until it is finished: a folder's build stopped deletes it
		string m_partial;

		class Request { public long Offset; public int Length; public Action<byte[]> Done; }
		class Partition { public long Start; public int BlockSize; public uint FirstDataBlock, InodesPerGroup, BlocksPerGroup, Groups; public int InodeSize, DescSize = 32; public bool FileType, GroupCsum; public byte[] Gdt; public Nest Nest; }

		readonly List<Request> m_pending = new List<Request>();
		readonly List<Partition> m_partitions = new List<Partition>();
		// What the files are copied from, each opened anew for its pass: the image or the .spk first,
		// then a Pedretti kit's packages
		readonly List<Func<ForwardReader>> m_inputs = new List<Func<ForwardReader>>();
		// What a partition's root directory is handed to: Spike 1's search for the game folder, unless
		// another machine's build has set its own
		Action<Partition, List<KeyValuePair<string, uint>>, List<byte>> m_rootListed;
		// A Spike 2 card's ways, each off unless its build sets it: a FAT partition is handed to
		// m_fatFound; the extended partition is set aside in m_logical, to be read only when the
		// primary ones hold no game; and a file system is read whole up front (Preload)
		Action<long> m_fatFound;
		List<long> m_logical;
		bool m_wholeUpFront;
		// Chicago Gaming's (BuildCgc): a file system in a nested image is read whole up front
		bool m_preloadNested;
		ImageSource m_image;
		// a .7z Build listed to read its card image's name, kept so the build does not list it again
		ImageSource m_listed;
		Partition m_gamePart;
		string m_folder;
		readonly List<FoundFile> m_files = new List<FoundFile>();

		static uint U32(byte[] d, int o) { return BitConverter.ToUInt32(d, o); }
		static ushort U16(byte[] d, int o) { return BitConverter.ToUInt16(d, o); }

		// A read past the end of the image is never served: a damaged file system
		void Want(long offset, int length, Action<byte[]> done)
		{
			if (offset < 0 || offset + length > m_image.Length) return;
			m_pending.Add(new Request { Offset = offset, Length = length, Done = done });
		}

		// A read of a nested image (nest null: of the image itself), served from the image's reads of
		// the pieces it lies in
		void Read(Nest nest, long offset, int length, Action<byte[]> done)
		{
			if (nest == null) { Want(offset, length, done); return; }
			if (offset < 0 || offset + length > nest.Length) return;
			var data = new byte[length];
			int left = 1;
			nest.Each(offset, length, delegate(long at, long into, long n) {
				left++;
				Want(at, (int)n, delegate(byte[] d) { Array.Copy(d, 0, data, into, d.Length); if (--left == 0) done(data); });
			});
			if (--left == 0) done(data);
		}

		// Runs the queued reads, as many forward passes as their order needs. The image is read in
		// aligned windows, which stay cached: a read that lands in one already seen (the next inode
		// in the same table block, say) is served at once instead of waiting for another pass
		const int Window = 1 << 16;
		readonly Dictionary<long, byte[]> m_windows = new Dictionary<long, byte[]>();

		bool TryServe(Request q)
		{
			long first = q.Offset / Window, last = (q.Offset + q.Length - 1) / Window;
			for (long w = first; w <= last; w++) if (!m_windows.ContainsKey(w)) return false;
			var d = new byte[q.Length];
			for (int done = 0; done < q.Length; )
			{
				long at = q.Offset + done;
				byte[] win = m_windows[at / Window];
				int from = (int)(at % Window), n = Math.Min(q.Length - done, win.Length - from);
				if (n <= 0) return false; // past the end of the image
				Array.Copy(win, from, d, done, n);
				done += n;
			}
			q.Done(d);
			return true;
		}

		void RunMetadataPasses()
		{
			for (int pass = 1; m_pending.Count > 0; pass++)
			{
				if (pass > 12) throw new Exception("The image's file system needs too many passes to read");
				string stage = "Reading the image's file system (pass " + pass + ")";
				Progress(stage, -1);
				using (var r = m_image.Open())
				{
					while (true)
					{
						Check();
						for (bool served = true; served; )
						{
							served = false;
							foreach (var q in m_pending.ToArray())
								if (TryServe(q)) { m_pending.Remove(q); served = true; }
						}
						// The read whose first window still to read comes next; one with a window to read
						// that the stream has passed waits for the next pass
						Request next = null;
						long from = 0, end = 0;
						foreach (var q in m_pending)
						{
							end = Math.Max(end, q.Offset);
							long missing = -1;
							for (long w = q.Offset / Window; w <= (q.Offset + q.Length - 1) / Window; w++)
							{
								if (m_windows.ContainsKey(w)) continue;
								if (w * Window < r.Position) { missing = -1; break; }
								if (missing < 0) missing = w;
							}
							if (missing >= 0 && (next == null || missing < from)) { next = q; from = missing; }
						}
						if (next == null) break;
						for (long w = from; w <= (next.Offset + next.Length - 1) / Window; w++)
						{
							if (m_windows.ContainsKey(w)) continue;
							Advance(r, w * Window, stage, end);
							int n = (int)Math.Min(Window, m_image.Length - w * Window);
							var win = new byte[n];
							r.ReadExactly(win, 0, n);
							m_windows[w] = win;
						}
					}
				}
			}
			m_windows.Clear();
		}

		// A long skip through the stream, with progress
		void Advance(ForwardReader r, long offset, string stage, long end)
		{
			while (r.Position < offset)
			{
				Check();
				r.SkipTo(Math.Min(offset, r.Position + (64 << 20)));
				Progress(stage, Math.Min(1.0, (double)r.Position / Math.Max(1, end)));
			}
		}

		// ---------------------------------------------------------------- partitions
		void ReadMbr(byte[] mbr) { ReadMbr(mbr, null); }

		void ReadMbr(byte[] mbr, Nest nest)
		{
			if (mbr[510] != 0x55 || mbr[511] != 0xAA) throw new Exception("This is not an SD-card image (no partition table).");
			for (int i = 0; i < 4; i++)
			{
				int e = 446 + 16 * i;
				byte type = mbr[e + 4];
				long lba = U32(mbr, e + 8);
				if (type == 0x83) AddLinux(lba, nest);
				else if (type == 0x05 || type == 0x0F) { if (m_logical != null && nest == null) m_logical.Add(lba); else ReadEbr(lba, lba, nest); }
				else if (m_fatFound != null && nest == null && (type == 0x01 || type == 0x04 || type == 0x06 || type == 0x0B || type == 0x0C || type == 0x0E)) m_fatFound(lba);
			}
		}

		void ReadEbr(long extStart, long ebr, Nest nest = null)
		{
			Read(nest, ebr * 512, 512, delegate(byte[] d) {
				if (d[510] != 0x55 || d[511] != 0xAA) return;
				if (d[446 + 4] == 0x83) AddLinux(ebr + U32(d, 446 + 8), nest);
				byte next = d[462 + 4];
				if (next == 0x05 || next == 0x0F) ReadEbr(extStart, extStart + U32(d, 462 + 8), nest);
			});
		}

		void AddLinux(long lba, Nest nest = null)
		{
			long start = lba * 512;
			Read(nest, start + 1024, 1024, delegate(byte[] sb) {
				if (U16(sb, 56) != 0xEF53) return;
				uint incompat = U32(sb, 96);
				// read: file types in directories, a journal to replay, extents, 64-bit group descriptors,
				// multiple mount protection, flexible block groups and a checksum seed (ext4, as a
				// Pedretti kit's card and a Spike 2 card's games partition have it)
				if ((incompat & ~0x23C6u) != 0) { Log("A partition uses ext4 features this script does not read (0x" + (incompat & ~0x23C6u).ToString("x") + "); skipped."); return; }
				var p = new Partition();
				p.Start = start;
				p.Nest = nest;
				if ((incompat & 0x80) != 0) p.DescSize = Math.Max(32, (int)U16(sb, 254));
				p.BlockSize = 1024 << (int)U32(sb, 24);
				p.FirstDataBlock = U32(sb, 20);
				p.BlocksPerGroup = U32(sb, 32);
				p.InodesPerGroup = U32(sb, 40);
				p.InodeSize = U32(sb, 76) >= 1 ? U16(sb, 88) : 128;
				p.FileType = (incompat & 0x2) != 0;
				p.GroupCsum = (U32(sb, 100) & (0x10 | 0x400)) != 0; // gdt_csum or metadata_csum: a group's uninit flag and unused count hold
				p.Groups = (U32(sb, 4) - p.FirstDataBlock + p.BlocksPerGroup - 1) / p.BlocksPerGroup;
				m_partitions.Add(p);
				int gdtBytes = (int)(p.Groups * p.DescSize);
				Read(nest, start + (long)(p.FirstDataBlock + 1) * p.BlockSize, (gdtBytes + p.BlockSize - 1) / p.BlockSize * p.BlockSize, delegate(byte[] gdt) {
					p.Gdt = gdt;
					if (m_wholeUpFront || (m_preloadNested && nest != null)) Preload(p);
					ReadInode(p, 2, delegate(byte[] root) { ReadDir(p, root, delegate(List<KeyValuePair<string, uint>> entries, List<byte> types) { if (m_rootListed != null) m_rootListed(p, entries, types); else RootListed(p, entries, types); }); });
				});
			});
		}

		// Asks for all that a walk through the whole file system reads: every inode table, as far as
		// it is in use, and every directory's blocks (those in use by the inode bitmaps). They stay in
		// the windows, so the walk is served from them and a deep directory tree costs no pass per
		// level: a pass for the tables, one for the directories. What it cannot make out it leaves to
		// the walk
		void Preload(Partition p)
		{
			bool wide = p.DescSize >= 64;
			for (uint g = 0; g < p.Groups; g++)
			{
				int d = (int)g * p.DescSize;
				long bitmap = U32(p.Gdt, d + 4) | (wide ? (long)U32(p.Gdt, d + 0x24) << 32 : 0);
				long table = U32(p.Gdt, d + 8) | (wide ? (long)U32(p.Gdt, d + 0x28) << 32 : 0);
				if (p.GroupCsum && (U16(p.Gdt, d + 18) & 1) != 0) continue; // no inode of the group in use
				uint unused = p.GroupCsum ? U16(p.Gdt, d + 28) | (wide ? (uint)U16(p.Gdt, d + 0x32) << 16 : 0) : 0;
				uint used = unused < p.InodesPerGroup ? p.InodesPerGroup - unused : 0;
				if (used == 0) continue;
				byte[] bm = null, tb = null;
				Action take = delegate {
					for (uint i = 0; i < used; i++)
					{
						int at = (int)i * p.InodeSize;
						if ((bm[i >> 3] >> (int)(i & 7) & 1) == 0 || (U16(tb, at) & 0xF000) != 0x4000 || U16(tb, at + 26) == 0) continue;
						var inode = new byte[p.InodeSize];
						Array.Copy(tb, at, inode, 0, p.InodeSize);
						if (SizeOf(inode) > (16 << 20)) continue;
						MapBlocks(p, inode, delegate(uint[] blocks) {
							foreach (uint b in blocks) if (b != 0) Read(p.Nest, p.Start + (long)b * p.BlockSize, p.BlockSize, delegate { });
						}, true);
					}
				};
				Read(p.Nest, p.Start + bitmap * p.BlockSize, (int)((used + 7) / 8), delegate(byte[] b) { bm = b; if (tb != null) take(); });
				Read(p.Nest, p.Start + table * p.BlockSize, (int)used * p.InodeSize, delegate(byte[] t) { tb = t; if (bm != null) take(); });
			}
		}

		// ---------------------------------------------------------------- ext2/ext3/ext4
		void ReadInode(Partition p, uint n, Action<byte[]> done)
		{
			uint g = (n - 1) / p.InodesPerGroup, i = (n - 1) % p.InodesPerGroup;
			if (n == 0 || g >= p.Groups) return; // no inode: a damaged file system
			long table = U32(p.Gdt, (int)g * p.DescSize + 8);
			if (p.DescSize >= 64) table |= (long)U32(p.Gdt, (int)g * p.DescSize + 0x28) << 32;
			Read(p.Nest, p.Start + table * p.BlockSize + (long)i * p.InodeSize, p.InodeSize, done);
		}

		static long SizeOf(byte[] inode) { long s = U32(inode, 4); if ((U16(inode, 0) & 0xF000) == 0x8000) s |= (long)U32(inode, 108) << 32; return s; }

		// The physical blocks of a file, in file order, gathered through its indirect blocks, or on
		// ext4 through its extent tree. A block left 0 is a hole, which reads as zeros. Where the tree
		// is damaged the build stops; asked to be lenient (Preload), what is damaged is left out
		void MapBlocks(Partition p, byte[] inode, Action<uint[]> done, bool lenient = false)
		{
			long size = SizeOf(inode);
			long count = (size + p.BlockSize - 1) / p.BlockSize;
			var blocks = new uint[count];
			int per = p.BlockSize / 4;
			int outstanding = 1;
			Action finish = delegate { if (--outstanding == 0) done(blocks); };
			if ((U32(inode, 32) & 0x80000) != 0)
			{
				// a node: its header (magic, entries, depth), then leaves (first block of the file, length,
				// first block on the disk) or, above them, the blocks of the nodes below
				Action<byte[], int> node = null;
				node = delegate(byte[] d, int at) {
					int entries = U16(d, at + 2), depth = U16(d, at + 6);
					if (U16(d, at) != 0xF30A || at + 12 + 12 * entries > d.Length)
					{
						if (lenient) return;
						throw new Exception("The image's file system is damaged (an extent tree).");
					}
					for (int k = 0; k < entries; k++)
					{
						int e = at + 12 + 12 * k;
						if (depth > 0)
						{
							long below = ((long)U16(d, e + 8) << 32) | U32(d, e + 4);
							outstanding++;
							Read(p.Nest, p.Start + below * p.BlockSize, p.BlockSize, delegate(byte[] b) { node(b, 0); finish(); });
							continue;
						}
						long first = U32(d, e), start = ((long)U16(d, e + 6) << 32) | U32(d, e + 8);
						int length = U16(d, e + 4);
						if (length > 32768) continue; // set aside and never written: zeros
						if (start + length > uint.MaxValue)
						{
							if (lenient) continue;
							throw new Exception("The image's file system is larger than this script reads.");
						}
						for (int i = 0; i < length && first + i < count; i++) blocks[first + i] = (uint)(start + i);
					}
				};
				node(inode, 40);
				finish();
				return;
			}
			Action<uint, long, int> indirect = null;
			indirect = delegate(uint block, long first, int depth) {
				if (block == 0 || first >= count) return;
				outstanding++;
				Read(p.Nest, p.Start + (long)block * p.BlockSize, p.BlockSize, delegate(byte[] d) {
					long span = 1; for (int k = 1; k < depth; k++) span *= per;
					for (int k = 0; k < per; k++)
					{
						long at = first + k * span;
						if (at >= count) break;
						uint b = U32(d, 4 * k);
						if (depth == 1) blocks[at] = b; else indirect(b, at, depth - 1);
					}
					finish();
				});
			};
			for (int k = 0; k < 12 && k < count; k++) blocks[k] = U32(inode, 40 + 4 * k);
			indirect(U32(inode, 40 + 48), 12, 1);
			indirect(U32(inode, 40 + 52), 12 + per, 2);
			indirect(U32(inode, 40 + 56), 12 + per + (long)per * per, 3);
			finish();
		}

		void ReadDir(Partition p, byte[] inode, Action<List<KeyValuePair<string, uint>>, List<byte>> done)
		{
			MapBlocks(p, inode, delegate(uint[] blocks) {
				var entries = new List<KeyValuePair<string, uint>>();
				var types = new List<byte>();
				int left = blocks.Length;
				if (left == 0) { done(entries, types); return; }
				var parts = new byte[blocks.Length][];
				for (int b = 0; b < blocks.Length; b++)
				{
					int index = b;
					Read(p.Nest, p.Start + (long)blocks[b] * p.BlockSize, p.BlockSize, delegate(byte[] d) {
						parts[index] = d;
						if (--left > 0) return;
						foreach (var block in parts)
							for (int o = 0; o + 8 <= block.Length; )
							{
								uint child = U32(block, o);
								int rec = U16(block, o + 4);
								int nl = p.FileType ? block[o + 6] : U16(block, o + 6);
								if (rec < 8) break;
								if (child != 0 && nl > 0 && o + 8 + nl <= block.Length)
								{
									entries.Add(new KeyValuePair<string, uint>(Encoding.UTF8.GetString(block, o + 8, nl), child));
									types.Add(p.FileType ? block[o + 7] : (byte)0);
								}
								o += rec;
							}
						done(entries, types);
					});
				}
			});
		}

		// A regular file of the game folder, mapped to its blocks
		void AddFile(Partition p, string fname, uint inode)
		{
			ReadInode(p, inode, delegate(byte[] fi) {
				if ((U16(fi, 0) & 0xF000) != 0x8000) return;
				var found = new FoundFile { Name = fname, Size = SizeOf(fi), PartStart = p.Start, BlockSize = p.BlockSize };
				m_files.Add(found);
				MapBlocks(p, fi, delegate(uint[] blocks) { found.Blocks = blocks; });
			});
		}

		// The entry so named in a directory, by its inode
		void Lookup(Partition p, uint dir, string name, Action<uint> found)
		{
			ReadInode(p, dir, delegate(byte[] ino) {
				if ((U16(ino, 0) & 0xF000) != 0x4000) return;
				ReadDir(p, ino, delegate(List<KeyValuePair<string, uint>> entries, List<byte> types) {
					foreach (var e in entries) if (e.Key == name) { found(e.Value); return; }
				});
			});
		}

		// What a symbolic link names: kept in the inode itself when short (the inode then has no
		// block of its own, but for one of extended attributes), in a block otherwise
		void ReadLink(Partition p, byte[] inode, Action<string> done)
		{
			int size = (int)U32(inode, 4);
			long attrBlocks = U32(inode, 104) != 0 ? p.BlockSize / 512 : 0;
			if (size < 60 && (U32(inode, 32) & 0x80000) == 0 && U32(inode, 28) == attrBlocks) { done(Encoding.UTF8.GetString(inode, 40, size)); return; }
			MapBlocks(p, inode, delegate(uint[] blocks) {
				if (blocks.Length != 1 || blocks[0] == 0) return;
				Read(p.Nest, p.Start + (long)blocks[0] * p.BlockSize, p.BlockSize, delegate(byte[] d) { done(Encoding.UTF8.GetString(d, 0, Math.Min(size, d.Length))); });
			});
		}

		// The inode a path names, the symbolic links on its way followed (a library is a link to the
		// file that carries its version). A path that names nothing is never found
		void Resolve(Partition p, string path, int depth, Action<uint> found)
		{
			if (depth > 40) return;
			var parts = new List<string>(path.Split(new[] { '/' }, StringSplitOptions.RemoveEmptyEntries));
			Action<uint, int> step = null;
			step = delegate(uint dir, int i) {
				if (i == parts.Count) { found(dir); return; }
				Lookup(p, dir, parts[i], delegate(uint child) {
					ReadInode(p, child, delegate(byte[] ino) {
						if ((U16(ino, 0) & 0xF000) != 0xA000) { step(child, i + 1); return; }
						ReadLink(p, ino, delegate(string target) {
							string here = "/" + string.Join("/", parts.GetRange(0, i).ToArray());
							string rest = string.Join("/", parts.GetRange(i + 1, parts.Count - i - 1).ToArray());
							string full = target.StartsWith("/") ? target : here.TrimEnd('/') + "/" + target;
							Resolve(p, full + (rest.Length > 0 ? "/" + rest : ""), depth + 1, found);
						});
					});
				});
			};
			step(2, 0);
		}

		// An ELG title's game folder (Transformers, Avengers The Pin): /usr/local/games/<name>-elg on
		// the root file system, holding the programs and a sounds directory, whose WAV files the set
		// holds under their own names
		void ElgGames(Partition p, uint games)
		{
			ReadInode(p, games, delegate(byte[] gi) {
				if ((U16(gi, 0) & 0xF000) != 0x4000) return;
				ReadDir(p, gi, delegate(List<KeyValuePair<string, uint>> folders, List<byte> ftypes) {
					for (int k = 0; k < folders.Count; k++)
					{
						string name = folders[k].Key;
						if (!name.EndsWith("-elg") || (ftypes[k] != 0 && ftypes[k] != 2)) continue;
						ReadInode(p, folders[k].Value, delegate(byte[] fi) {
							if ((U16(fi, 0) & 0xF000) != 0x4000) return;
							ReadDir(p, fi, delegate(List<KeyValuePair<string, uint>> files, List<byte> types) {
								int sounds = files.FindIndex(delegate(KeyValuePair<string, uint> f) { return f.Key == "sounds"; });
								if (sounds < 0 || m_folder != null) return;
								m_folder = name;
								m_gamePart = p;
								Log("Game folder: /usr/local/games/" + name + " (" + files.Count + " entries)");
								for (int i = 0; i < files.Count; i++)
									if (files[i].Key != "." && files[i].Key != ".." && i != sounds && (types[i] == 0 || types[i] == 1)) AddFile(p, files[i].Key, files[i].Value);
								ReadInode(p, files[sounds].Value, delegate(byte[] si) {
									if ((U16(si, 0) & 0xF000) != 0x4000) return;
									ReadDir(p, si, delegate(List<KeyValuePair<string, uint>> wavs, List<byte> wtypes) {
										for (int w = 0; w < wavs.Count; w++)
											if (wavs[w].Key != "." && wavs[w].Key != ".." && (wtypes[w] == 0 || wtypes[w] == 1)) AddFile(p, wavs[w].Key, wavs[w].Value);
									});
								});
							});
						});
					}
				});
			});
		}

		// The game folder is the partition's directory that holds "game" and "image.bin"
		void RootListed(Partition p, List<KeyValuePair<string, uint>> entries, List<byte> types)
		{
			for (int i = 0; i < entries.Count; i++)
			{
				string name = entries[i].Key;
				if (name == "." || name == ".." || name == "lost+found" || (types[i] != 0 && types[i] != 2)) continue;
				uint child = entries[i].Value;
				if (name == "usr") Lookup(p, child, "local", delegate(uint local) { Lookup(p, local, "games", delegate(uint games) { ElgGames(p, games); }); });
				ReadInode(p, child, delegate(byte[] ino) {
					if ((U16(ino, 0) & 0xF000) != 0x4000) return;
					ReadDir(p, ino, delegate(List<KeyValuePair<string, uint>> files, List<byte> ftypes) {
						bool hasGame = false, hasImage = false;
						foreach (var f in files) { if (f.Key == "game") hasGame = true; if (f.Key == "image.bin") hasImage = true; }
						if (!hasGame || !hasImage || m_folder != null) return;
						m_folder = name;
						m_gamePart = p;
						Log("Game folder: /" + name + " (" + files.Count + " entries)");
						for (int k = 0; k < files.Count; k++)
						{
							if (files[k].Key == "." || files[k].Key == "..") continue;
							if (files[k].Key == "video" && (ftypes[k] == 0 || ftypes[k] == 2))
							{
								// WWE's LCD clips: the files of the folder's video directory, under their own names
								ReadInode(p, files[k].Value, delegate(byte[] vi) {
									if ((U16(vi, 0) & 0xF000) != 0x4000) return;
									ReadDir(p, vi, delegate(List<KeyValuePair<string, uint>> clips, List<byte> ctypes) {
										for (int c = 0; c < clips.Count; c++)
											if (clips[c].Key != "." && clips[c].Key != ".." && (ctypes[c] == 0 || ctypes[c] == 1)) AddFile(p, clips[c].Key, clips[c].Value);
									});
								});
								continue;
							}
							if (ftypes[k] != 0 && ftypes[k] != 1) continue;
							AddFile(p, files[k].Key, files[k].Value);
						}
					});
				});
			}
		}

		// ---------------------------------------------------------------- a .spk package
		// 'SPKS', a CRC and a version, then groups, each 'SPK0' and its size: an index ('SIDX' and its
		// size: the group's name in 16 bytes, at 0x28 the file count, at 0x30 'STRS', its size and
		// the path table, then per file 'FINF', the record's size, and the path's offset, the size,
		// the data offset, the stored size and the mode), then 'SDAT', a size and the files' bytes.
		// The game's group is the one holding <name>/game and <name>/image.bin. An older package (WWE's)
		// starts with its installer, a gzipped tar, and the package proper follows it
		static void ReadFull(Stream s, byte[] b) { for (int o = 0; o < b.Length; ) { int n = s.Read(b, o, b.Length - o); if (n <= 0) throw new EndOfStreamException("The package ends early"); o += n; } }

		// Where 'SPKS' and its first group's 'SPK0' are, within the first 16 MB; -1 if nowhere
		static long FindSpks(Stream s)
		{
			var head = new byte[(int)Math.Min(s.Length, 16 << 20)];
			ReadFull(s, head);
			for (int i = 0; i + 16 <= head.Length; i++)
				if (head[i] == 'S' && head[i + 1] == 'P' && head[i + 2] == 'K' && head[i + 3] == 'S'
					&& head[i + 12] == 'S' && head[i + 13] == 'P' && head[i + 14] == 'K' && head[i + 15] == '0')
					return i;
			return -1;
		}

		void ReadSpk(string path)
		{
			using (var s = File.OpenRead(path))
			{
				long at = FindSpks(s);
				if (at < 0) throw new Exception("This is not a Stern .spk package.");
				if (at > 0) Log("Package: at " + at + ", past its installer");
				for (long pos = at + 12; pos + 16 <= s.Length && m_folder == null; )
				{
					s.Seek(pos, SeekOrigin.Begin);
					var g = new byte[16];
					ReadFull(s, g);
					if (Encoding.ASCII.GetString(g, 0, 4) != "SPK0" || Encoding.ASCII.GetString(g, 8, 4) != "SIDX") break;
					long start = pos + 8, next = start + U32(g, 4);
					var sidx = new byte[U32(g, 12)];
					ReadFull(s, sidx);
					string name = Encoding.ASCII.GetString(sidx, 0, 16).Split('\0')[0];
					if (Encoding.ASCII.GetString(sidx, 0x30, 4) != "STRS") throw new Exception("The package's index is not as expected.");
					int count = (int)U32(sidx, 0x28), strsAt = 0x38, strsSize = (int)U32(sidx, 0x34);
					long data = start + 8 + sidx.Length + 8; // past 'SDAT' and its size
					var files = new List<FoundFile>();
					bool hasGame = false, hasImage = false;
					for (int i = 0, fo = strsAt + strsSize; i < count; i++)
					{
						if (Encoding.ASCII.GetString(sidx, fo, 4) != "FINF") throw new Exception("The package's index is not as expected.");
						int p = fo + 8, nameAt = strsAt + (int)U32(sidx, p);
						long size = U32(sidx, p + 4), offset = U32(sidx, p + 8), stored = U32(sidx, p + 12);
						int nameEnd = Array.IndexOf(sidx, (byte)0, nameAt);
						string file = Encoding.UTF8.GetString(sidx, nameAt, nameEnd - nameAt);
						fo += 8 + (int)U32(sidx, fo + 4);
						if (!file.StartsWith(name + "/")) continue;
						string rel = file.Substring(name.Length + 1);
						if (rel == "game") hasGame = true;
						if (rel == "image.bin") hasImage = true;
						if (rel.StartsWith("video/")) rel = rel.Substring(6); // LCD clips, under their own names
						if (rel.Contains("/")) continue;
						if (stored != size) throw new Exception(rel + " is compressed in the package, which this builder does not read.");
						files.Add(new FoundFile { Name = rel, Size = size, Source = data + offset });
					}
					if (hasGame && hasImage)
					{
						m_folder = name;
						m_files.AddRange(files);
						Log("Game folder: /" + name + " (" + files.Count + " files)");
					}
					if (next <= pos) break;
					pos = next;
				}
			}
		}

		// ---------------------------------------------------------------- the zip
		static readonly uint[] CrcTable = MakeCrcTable();
		static uint[] MakeCrcTable()
		{
			var t = new uint[256];
			for (uint n = 0; n < 256; n++) { uint c = n; for (int k = 0; k < 8; k++) c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1; t[n] = c; }
			return t;
		}
		static uint Crc(uint crc, byte[] b, int o, int n) { crc = ~crc; for (int i = 0; i < n; i++) crc = CrcTable[(crc ^ b[o + i]) & 0xFF] ^ (crc >> 8); return ~crc; }

		static void PutU16(byte[] b, int o, int v) { b[o] = (byte)v; b[o + 1] = (byte)(v >> 8); }
		static void PutU32(byte[] b, int o, uint v) { b[o] = (byte)v; b[o + 1] = (byte)(v >> 8); b[o + 2] = (byte)(v >> 16); b[o + 3] = (byte)(v >> 24); }
		static void PutU64(byte[] b, int o, long v) { PutU32(b, o, (uint)v); PutU32(b, o + 4, (uint)(v >> 32)); }

		static byte[] LocalHeader(FoundFile f, byte[] name)
		{
			var h = new byte[30 + name.Length];
			PutU32(h, 0, 0x04034b50); PutU16(h, 4, 10); PutU16(h, 6, 0); PutU16(h, 8, 0);
			PutU16(h, 10, 0); PutU16(h, 12, 0x21); // 1980-01-01 00:00
			PutU32(h, 14, f.Crc); PutU32(h, 18, (uint)f.Size); PutU32(h, 22, (uint)f.Size);
			PutU16(h, 26, name.Length); PutU16(h, 28, 0);
			Array.Copy(name, 0, h, 30, name.Length);
			return h;
		}

		// ---------------------------------------------------------------- the zip, written
		// Lays the zip out, copies every file to its place in one forward pass over each input, and
		// takes the CRCs of what landed. verify then says what is wrong with them, if anything: the
		// zip is finished either way, and stays a .partial when it is refused. A set that needs it -
		// over 4 GB, or of 65535 files and more (a Spike 2 set) - is a ZIP64 zip: the entries past
		// 4 GB carry their place in a ZIP64 field of the directory, and the directory's own place and
		// count are in a ZIP64 end record. A smaller set's zip has none of it
		string WriteZip(string outDir, string setName, List<FoundFile> files, Func<FileStream, string> verify)
		{
			Directory.CreateDirectory(outDir);
			string target = Path.Combine(outDir, setName + ".zip");
			if (KeepExisting && File.Exists(target)) throw new SetSkipped(setName + ".zip is in the output folder already.");
			string partial = target + ".partial";
			m_partial = partial;
			long pos = 0, sizes = 0;
			foreach (var f in files)
			{
				if (f.Size >= uint.MaxValue) throw new Exception(f.Name + " is over 4 GB, more than a file of a set may be");
				f.DataOffset = pos + 30 + Encoding.UTF8.GetByteCount(f.Name); pos = f.DataOffset + f.Size; sizes += f.Size;
			}
			long directoryAt = pos;
			bool zip64 = directoryAt >= uint.MaxValue || files.Count >= 0xFFFF;
			try
			{
				var drive = new DriveInfo(Path.GetPathRoot(Path.GetFullPath(outDir)));
				if (drive.AvailableFreeSpace < directoryAt + (1 << 20)) throw new Exception("The set needs " + (directoryAt >> 20) + " MB; " + drive.Name + " has " + (drive.AvailableFreeSpace >> 20) + " MB free.");
			}
			catch (ArgumentException) { } // a network path: no free space to check

			var runs = new List<long[]>(); // input, offset in it, length, destination
			foreach (var f in files)
			{
				if (f.Source >= 0) { if (f.Size > 0) runs.Add(new long[] { f.Input, f.Source, f.Size, f.DataOffset }); continue; }
				int bs = f.BlockSize;
				for (long i = 0; i < f.Blocks.Length; )
				{
					long j = i + 1;
					if (f.Blocks[i] == 0) { i = j; continue; } // a hole reads as zeros
					while (j < f.Blocks.Length && f.Blocks[j] == f.Blocks[j - 1] + 1) j++;
					long len = Math.Min((j - i) * bs, f.Size - i * bs), to = f.DataOffset + i * bs;
					if (f.Nest == null) runs.Add(new long[] { f.Input, f.PartStart + (long)f.Blocks[i] * bs, len, to });
					else f.Nest.Each(f.PartStart + (long)f.Blocks[i] * bs, len, delegate(long at, long into, long n) { runs.Add(new long[] { f.Input, at, n, to + into }); });
					i = j;
				}
			}
			runs.Sort(delegate(long[] a, long[] b) { return a[0] != b[0] ? a[0].CompareTo(b[0]) : a[1].CompareTo(b[1]); });
			long total = 0; foreach (var r in runs) total += r[2];

			using (var output = new FileStream(partial, FileMode.Create, FileAccess.ReadWrite, FileShare.None, 1 << 20))
			{
				output.SetLength(directoryAt);
				// Each input is read once, front to back. Runs that share bytes of it (two names for
				// one file: hard links) are filled from the same read
				long copied = 0;
				var buf = new byte[1 << 20];
				var active = new List<long[]>();
				for (int at = 0; at < runs.Count; )
				{
					long input = runs[at][0];
					using (var reader = m_inputs[(int)input]())
						while (active.Count > 0 || (at < runs.Count && runs[at][0] == input))
						{
							Check();
							if (active.Count == 0) reader.SkipTo(runs[at][1]);
							long from = reader.Position;
							while (at < runs.Count && runs[at][0] == input && runs[at][1] <= from) active.Add(runs[at++]);
							long stop = from;
							foreach (var r in active) stop = Math.Max(stop, r[1] + r[2]);
							stop = Math.Min(stop, from + buf.Length);
							if (at < runs.Count && runs[at][0] == input) stop = Math.Min(stop, runs[at][1]);
							int n = (int)(stop - from);
							reader.ReadExactly(buf, 0, n);
							foreach (var r in active)
							{
								long upto = Math.Min(stop, r[1] + r[2]);
								if (upto <= from) continue;
								output.Seek(r[3] + (from - r[1]), SeekOrigin.Begin);
								output.Write(buf, 0, (int)(upto - from));
								copied += upto - from;
							}
							active.RemoveAll(delegate(long[] r) { return r[1] + r[2] <= stop; });
							Progress("Copying the game files", (double)copied / Math.Max(1, total));
						}
				}

				// CRCs from what landed in the zip
				long checkedBytes = 0;
				foreach (var f in files)
				{
					output.Seek(f.DataOffset, SeekOrigin.Begin);
					uint crc = 0;
					for (long left = f.Size; left > 0; )
					{
						Check();
						int n = output.Read(buf, 0, (int)Math.Min(buf.Length, left));
						if (n <= 0) throw new EndOfStreamException();
						crc = Crc(crc, buf, 0, n);
						left -= n; checkedBytes += n;
						Progress("Checking the files", (double)checkedBytes / Math.Max(1, sizes));
					}
					f.Crc = crc;
				}
				string refused = verify(output);

				// Headers and the central directory
				var central = new MemoryStream();
				foreach (var f in files)
				{
					var name = Encoding.UTF8.GetBytes(f.Name);
					var lh = LocalHeader(f, name);
					long headerAt = f.DataOffset - lh.Length;
					output.Seek(headerAt, SeekOrigin.Begin);
					output.Write(lh, 0, lh.Length);
					bool far = headerAt >= uint.MaxValue;
					var ch = new byte[46 + name.Length + (far ? 12 : 0)];
					PutU32(ch, 0, 0x02014b50); PutU16(ch, 4, far ? 45 : 20); PutU16(ch, 6, far ? 45 : 10);
					Array.Copy(lh, 6, ch, 8, 26 - 6 + 2); // flags .. name length: same fields as the local header
					PutU16(ch, 30, far ? 12 : 0); PutU16(ch, 32, 0); PutU16(ch, 34, 0); PutU16(ch, 36, 0); PutU32(ch, 38, 0);
					PutU32(ch, 42, far ? uint.MaxValue : (uint)headerAt);
					Array.Copy(name, 0, ch, 46, name.Length);
					if (far) { PutU16(ch, 46 + name.Length, 1); PutU16(ch, 48 + name.Length, 8); PutU64(ch, 50 + name.Length, headerAt); }
					central.Write(ch, 0, ch.Length);
				}
				output.Seek(directoryAt, SeekOrigin.Begin);
				central.WriteTo(output);
				if (zip64)
				{
					// the ZIP64 end record, and the locator that says where it is
					var end64 = new byte[56 + 20];
					PutU32(end64, 0, 0x06064b50); PutU64(end64, 4, 44); PutU16(end64, 12, 45); PutU16(end64, 14, 45);
					PutU64(end64, 24, files.Count); PutU64(end64, 32, files.Count); PutU64(end64, 40, central.Length); PutU64(end64, 48, directoryAt);
					PutU32(end64, 56, 0x07064b50); PutU32(end64, 60, 0); PutU64(end64, 64, directoryAt + central.Length); PutU32(end64, 72, 1);
					output.Write(end64, 0, end64.Length);
				}
				var end = new byte[22];
				PutU32(end, 0, 0x06054b50); PutU16(end, 8, Math.Min(files.Count, 0xFFFF)); PutU16(end, 10, Math.Min(files.Count, 0xFFFF));
				PutU32(end, 12, (uint)central.Length); PutU32(end, 16, zip64 ? uint.MaxValue : (uint)directoryAt);
				output.Write(end, 0, end.Length);
				if (refused != null) throw new Exception(refused);
			}
			if (File.Exists(target)) File.Delete(target);
			File.Move(partial, target);
			m_partial = null;
			return target;
		}

		// ---------------------------------------------------------------- a folder
		// A folder's build: how many sets it built, kept or passed over, and how many files gave none;
		// Summary is its last line
		public int Built, Skipped, Failed;
		public string Summary;
		// A folder's build: go on where the earlier build of the same folder into the same output
		// folder left off, if it did not finish (RunRecord), instead of starting over
		public bool ContinueRun;

		// Each game's software in a folder and its subfolders (FindSoftware), one at a time, each by a
		// builder of its own. A set the output folder holds is kept (the same game found twice, or a
		// stopped run started again), a code version PinMAME has no set for is passed over, and a file
		// that gives no set is noted and the next one read. What each file gave goes in the build's
		// record (RunRecord) until the build ends; with ContinueRun, the files an earlier build that
		// did not finish got through are not read again. Returns the output folder
		string BuildFolder(string folder, string outDir)
		{
			folder = Path.GetFullPath(folder);
			string prefix = folder.EndsWith("\\") ? folder : folder + "\\";
			Log("Folder: " + folder);
			Progress("Looking for the game's software", -1);
			var found = FindSoftware(folder);
			if (found.Count == 0) throw new Exception("No game's software in " + folder + " or its subfolders.");
			Log(found.Count + (found.Count == 1 ? " file" : " files") + " to read, one at a time. The sets go to " + outDir + "; a set there already is kept.");
			var shownAs = new List<string>();
			foreach (var path in found) shownAs.Add(path.StartsWith(prefix, StringComparison.OrdinalIgnoreCase) ? path.Substring(prefix.Length) : path);
			var record = new RunRecord(folder, outDir);
			if (ContinueRun) record.Load();
			else if (record.Exists) { record.Delete(); Log("An earlier build of this folder into this output folder did not finish; this one starts over."); }
			var earlier = new List<RunRecord.Entry>();
			int before = 0;
			for (int i = 0; i < found.Count; i++) { var was = record.Finished(shownAs[i], found[i]); earlier.Add(was); if (was != null) before++; }
			if (before > 0) Log("Going on where the earlier build of this folder left off: " + before + " of the " + found.Count + " files were finished then and are not read again.");
			else if (ContinueRun) Log("No earlier build of this folder to go on from: every file is read.");
			var built = new List<string>();
			var skipped = new List<string>();
			var failed = new List<string>();
			int finished = 0;
			bool unrecorded = false;
			try
			{
				for (int i = 0; i < found.Count; i++)
				{
					Check();
					string shown = shownAs[i];
					if (earlier[i] != null)
					{
						var was = earlier[i];
						(was.Kind == "built" ? built : was.Kind == "skipped" ? skipped : failed).Add(shown + ": " + was.Text + " (earlier build)");
						finished++;
						continue;
					}
					string count = "(" + (i + 1) + " of " + found.Count + ") ";
					Log("");
					Log("--- " + count + shown);
					var one = new Builder { m_parent = this, KeepExisting = true, KnownSetsOnly = true, Log = this.Log };
					one.Progress = delegate(string stage, double f) { Progress(count + stage, f); };
					string kind, text;
					try { text = Path.GetFileName(one.Build(found[i], outDir)); kind = "built"; built.Add(shown + ": " + text); }
					catch (SetSkipped x) { Log("Skipped: " + x.Message); kind = "skipped"; text = x.Message; skipped.Add(shown + ": " + text); }
					catch (OperationCanceledException)
					{
						if (one.m_partial != null) try { File.Delete(one.m_partial); } catch (Exception) { }
						throw;
					}
					catch (Exception x) { Log("Not built: " + x.Message); kind = "failed"; text = x.Message; failed.Add(shown + ": " + text); }
					finished++;
					if (!record.Add(kind, shown, found[i], text) && !unrecorded)
					{
						unrecorded = true;
						Log("(The build's record could not be written: stopped, this folder's build would start over.)");
					}
				}
			}
			catch (OperationCanceledException)
			{
				Summary = "Stopped. " + finished + " of the " + found.Count + " files are finished; build this folder again to go on from there.";
				throw;
			}
			finally
			{
				Built = built.Count; Skipped = skipped.Count; Failed = failed.Count;
				Log("");
				Log(Tally());
				if (built.Count > 0) { Log("Built:"); foreach (var line in built) Log("  " + line); }
				if (skipped.Count > 0) { Log("Skipped:"); foreach (var line in skipped) Log("  " + line); }
				if (failed.Count > 0) { Log("Not built:"); foreach (var line in failed) Log("  " + line); }
			}
			record.Delete();
			Summary = "Done. " + Tally();
			Progress("Done", 1);
			return outDir;
		}

		string Tally()
		{
			return Built + (Built == 1 ? " set" : " sets") + " built, " + Skipped + " skipped, " + Failed + (Failed == 1 ? " file" : " files") + " not built.";
		}

		// The game's software in a folder and its subfolders, a folder's own files before its
		// subfolders', each in name order: .iso.zip, .sdcard.raw.zip and .spk files; .iso, .img, .bin
		// and .raw files that start with a partition table (a whole card or eMMC image, not a
		// partition image or a game's own image.bin); a .7z whose largest file is such an image (or
		// that 7-Zip cannot list: its build says why); each Pedretti kit's files once for a folder, the
		// build finding the others beside the one given. Links to other folders and the system's
		// hidden folders are not followed
		public static List<string> FindSoftware(string folder)
		{
			var found = new List<string>();
			FindIn(folder, found);
			return found;
		}

		static readonly string[] RawImages = { ".iso", ".img", ".bin", ".raw" };

		static bool EndsWithAny(string name, string[] endings)
		{
			foreach (var e in endings) if (name.EndsWith(e, StringComparison.OrdinalIgnoreCase)) return true;
			return false;
		}

		static void FindIn(string folder, List<string> found)
		{
			string[] files, folders;
			try { files = Directory.GetFiles(folder); folders = Directory.GetDirectories(folder); }
			catch (UnauthorizedAccessException) { return; }
			catch (IOException) { return; }
			Array.Sort(files, StringComparer.OrdinalIgnoreCase);
			Array.Sort(folders, StringComparer.OrdinalIgnoreCase);
			var kits = new List<PedrettiKit>();
			foreach (var path in files)
			{
				string name = Path.GetFileName(path);
				PedrettiKit kit = PedrettiKit.With(name);
				if (kit != null)
				{
					if (!kits.Contains(kit)) found.Add(path);
					kits.Add(kit);
				}
				else if (EndsWithAny(name, new[] { ".iso.zip", ".sdcard.raw.zip", ".spk" })) found.Add(path);
				else if (name.EndsWith(".7z", StringComparison.OrdinalIgnoreCase)) { if (HoldsImage(path)) found.Add(path); }
				else if (name.EndsWith(".zip", StringComparison.OrdinalIgnoreCase)) { if (ZipHoldsImage(path)) found.Add(path); }
				else if (EndsWithAny(name, RawImages)) { if (HasPartitionTable(path)) found.Add(path); }
			}
			foreach (var sub in folders)
			{
				FileAttributes a;
				try { a = File.GetAttributes(sub); }
				catch (Exception) { continue; }
				if ((a & FileAttributes.ReparsePoint) != 0) continue;
				if ((a & (FileAttributes.Hidden | FileAttributes.System)) == (FileAttributes.Hidden | FileAttributes.System)) continue;
				FindIn(sub, found);
			}
		}

		// A whole disk image: an MBR (its signature, every entry's status 0 or 0x80) with a partition
		// that starts inside the file
		static bool HasPartitionTable(string path)
		{
			try
			{
				using (var s = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite))
				{
					if (s.Length < 1024) return false;
					var b = new byte[512];
					for (int o = 0; o < b.Length; ) { int n = s.Read(b, o, b.Length - o); if (n <= 0) return false; o += n; }
					return IsPartitionTable(b, s.Length);
				}
			}
			catch (IOException) { return false; }
			catch (UnauthorizedAccessException) { return false; }
		}

		static bool IsPartitionTable(byte[] b, long length)
		{
			if (b[510] != 0x55 || b[511] != 0xAA) return false;
			long sectors = length / 512;
			bool inside = false;
			for (int e = 446; e < 510; e += 16)
			{
				if (b[e] != 0 && b[e] != 0x80) return false;
				uint start = U32(b, e + 8);
				if (b[e + 4] != 0 && start > 0 && start < sectors) inside = true;
			}
			return inside;
		}

		// A .zip whose largest file is a whole card image (.img, .iso or .raw that starts with a
		// partition table), as Cactus Canyon 1.1.7's software is; not a set's zip (its largest file
		// image.bin, a library or a sound file), nor one that is not a zip. One whose image cannot be
		// unpacked here (no 7-Zip for its Deflate64) counts, so that its build says why
		static bool ZipHoldsImage(string path)
		{
			ImageSource source;
			try { source = new ImageSource(path); }
			catch (Exception) { return false; }
			if (source.Length < 1024 || !EndsWithAny(source.EntryName, new[] { ".img", ".iso", ".raw" })) return false;
			try
			{
				using (var r = source.Open())
				{
					var b = new byte[512];
					r.ReadExactly(b, 0, 512);
					return IsPartitionTable(b, source.Length);
				}
			}
			catch (Exception) { return true; }
		}

		// A .7z whose largest file is a disk image, by its name; one 7-Zip cannot list counts, so that
		// its build says why
		static bool HoldsImage(string path)
		{
			try { return EndsWithAny(new ImageSource(path).EntryName, RawImages); }
			catch (Exception) { return true; }
		}

		// ---------------------------------------------------------------- the whole job
		// The downloads named: one, or several separated by ';' (a Pedretti kit's set takes two or
		// three); or one folder
		public static List<string> Inputs(string text)
		{
			var list = new List<string>();
			text = (text ?? "").Trim();
			if (text.Length == 0) return list;
			if (File.Exists(text.Trim('"')) || Directory.Exists(text.Trim('"'))) { list.Add(text.Trim('"')); return list; }
			foreach (var part in text.Split(';'))
			{
				string one = part.Trim().Trim('"');
				if (one.Length > 0) list.Add(one);
			}
			return list;
		}

		public string Build(string image, string outDir)
		{
			var inputs = Inputs(image);
			if (inputs.Count == 1 && Directory.Exists(inputs[0])) return BuildFolder(inputs[0], outDir);
			PedrettiKit kit = PedrettiKit.Of(inputs);
			if (kit != null) return BuildKit(kit, inputs, outDir);
			if (inputs.Count != 1) throw new Exception("Choose one file - only FunHouse 2.0's and Whirlwind: Total Chaos's sets take several.");
			if (Spike2Set.IsDownload(inputs[0])) return BuildSpike2(inputs[0], outDir);
			// A Chicago Gaming game by its name: the file's, or for a .7z the card image's inside it
			var names = new List<string> { inputs[0] };
			if (inputs[0].EndsWith(".7z", StringComparison.OrdinalIgnoreCase)) { m_listed = new ImageSource(inputs[0]); names.Add(m_listed.EntryName); }
			foreach (var name in names)
			{
				if (PulpFiction.IsDownload(name)) return BuildCgc(PulpFiction.Game, inputs[0], outDir, false);
				if (CactusCanyon.IsDownload(name)) return BuildCactusCanyon(inputs[0], outDir, false);
				CgcGame remake = WpcRemakes.ForDownload(name);
				if (remake != null) return BuildCgc(remake, inputs[0], outDir, false);
			}
			return BuildSpike1(inputs[0], outDir);
		}

		// The image to read: the .7z Build listed already, or the file opened now
		ImageSource ImageOf(string path)
		{
			return m_listed != null && m_listed.FilePath == path ? m_listed : new ImageSource(path);
		}

		string BuildSpike1(string imagePath, string outDir)
		{
			m_image = ImageOf(imagePath);
			m_inputs.Add(delegate { return m_image.Open(); });
			Log("Image: " + Path.GetFileName(imagePath) + (m_image.EntryName != Path.GetFileName(imagePath) ? " (" + m_image.EntryName + ", " : " (") + (m_image.Length / 1048576) + " MB)");
			bool package = imagePath.EndsWith(".spk", StringComparison.OrdinalIgnoreCase);
			if (package) ReadSpk(imagePath);
			else { Want(0, 512, ReadMbr); RunMetadataPasses(); }
			if (m_folder == null && !package)
			{
				// No Spike 1 game: perhaps Pulp Fiction's, Cactus Canyon's or a WPC remake's files (a dump of
				// its eMMC, or its software under another name)
				Log("No Stern Spike 1 game folder: looking for Pulp Fiction's files.");
				m_partitions.Clear(); m_inputs.Clear();
				try { return BuildCgc(PulpFiction.Game, imagePath, outDir, true); }
				catch (NoGameException) { }
				Log("No Pulp Fiction: looking for Cactus Canyon's files.");
				m_partitions.Clear(); m_inputs.Clear();
				try { return BuildCactusCanyon(imagePath, outDir, true); }
				catch (NoGameException) { }
				// the WPC remakes share their program's path: the first whose ROMs match is the one (a
				// size that does not match is another machine's program, not this game's)
				foreach (CgcGame remake in WpcRemakes.Games)
				{
					Log("Looking for " + remake.Name + "'s files.");
					m_partitions.Clear(); m_inputs.Clear();
					try { return BuildCgc(remake, imagePath, outDir, true); }
					catch (NoGameException) { break; }
					catch (Exception x) { if (!x.Message.Contains(" in the set. ")) throw; }
				}
				Log("Looking for Tales of the Arabian Nights' files.");
				m_partitions.Clear(); m_inputs.Clear();
				try { return BuildTotan(imagePath, outDir); }
				catch (NoGameException) { }
				throw new Exception("No game found in the image. Is this a Stern Spike 1 SD-card image, the software of a Chicago Gaming machine, or the SD card image of Pedretti's Tales of the Arabian Nights?");
			}
			if (m_folder == null) throw new Exception("No game in the package. Is this a Stern Spike 1 .spk?");
			foreach (var f in m_files) if (f.Blocks == null && f.Source < 0) throw new Exception("Could not map " + f.Name);
			// A Spike 2 card under a name that does not say so: its game folder holds conagent, which no
			// Spike 1 folder does
			if (!package && m_files.Exists(delegate(FoundFile f) { return f.Name == "conagent"; }))
			{
				Log("A Stern Spike 2 card: read again as one.");
				m_files.Clear(); m_partitions.Clear(); m_inputs.Clear(); m_folder = null; m_gamePart = null;
				return BuildSpike2(imagePath, outDir);
			}

			// Which set: the known set from this folder whose file sizes match
			KnownSet set = null;
			foreach (var k in KnownSet.All)
			{
				if (k.Folder != m_folder) continue;
				bool all = true;
				foreach (var kf in k.Files) { var f = m_files.Find(delegate(FoundFile x) { return x.Name == kf.Name; }); if (f == null || f.Size != kf.Size) { all = false; break; } }
				if (all) { set = k; break; }
			}
			if (set == null && KnownSetsOnly) throw new SetSkipped("PinMAME has no set for this code version yet (game folder " + m_folder + ").");
			string setName = set != null ? set.Set : m_folder;
			var files = new List<FoundFile>();
			if (set != null) foreach (var kf in set.Files) files.Add(m_files.Find(delegate(FoundFile x) { return x.Name == kf.Name; }));
			else { files.AddRange(m_files); files.Sort(delegate(FoundFile a, FoundFile b) { return string.CompareOrdinal(a.Name, b.Name); }); }
			Log(set != null ? "Set: " + set.Set + " - " + set.Title : "This code version has no PinMAME set yet; the zip is named after its folder. Make-Spike1RomDef.ps1 writes the source lines for a new set from it.");

			// The CRCs of what landed, checked against the set
			string target = WriteZip(outDir, setName, files, delegate(FileStream output) {
				if (set == null) return null;
				bool ok = true;
				foreach (var landed in files)
				{
					var known = Array.Find(set.Files, delegate(KnownFile x) { return x.Name == landed.Name; });
					if (known.Crc != landed.Crc) { ok = false; Log("CRC MISMATCH: " + landed.Name + " is " + landed.Crc.ToString("x8") + ", the set needs " + known.Crc.ToString("x8")); }
				}
				return ok ? null : "The files do not match the set. Is the file complete?";
			});
			Log("Done: " + target + " (" + (new FileInfo(target).Length / 1048576) + " MB, " + files.Count + " files" + (set != null ? ", all CRCs match" : "") + ")");
			if (set != null && set.VideoKey)
				Log("The LCD videos also need their key: put it (32 hex digits) in " + set.Set + ".txt beside the zip.");
			Progress("Done", 1);
			return target;
		}

		// ---------------------------------------------------------------- a FAT partition
		// A file of the partition's root directory, by its name as the directory holds it (eight
		// characters and three, upper case, padded with spaces). Its clusters are its blocks, counted
		// from where cluster 0 would lie
		void FatRootFile(long lba, string name, Action<FoundFile> found)
		{
			long start = lba * 512;
			Want(start, 512, delegate(byte[] bs) {
				int bps = U16(bs, 11), spc = bs[13], reserved = U16(bs, 14), fats = bs[16], rootEntries = U16(bs, 17);
				if (bs[510] != 0x55 || bs[511] != 0xAA || bps < 512 || (bps & (bps - 1)) != 0 || spc == 0 || fats == 0) return;
				long sectors = U16(bs, 19) != 0 ? U16(bs, 19) : U32(bs, 32);
				long fatSectors = U16(bs, 22) != 0 ? U16(bs, 22) : U32(bs, 36);
				long rootSectors = (rootEntries * 32L + bps - 1) / bps;
				long dataSector = reserved + fats * fatSectors + rootSectors;
				long clusters = (sectors - dataSector) / spc;
				int bits = rootEntries == 0 ? 32 : clusters < 4085 ? 12 : 16;
				int clusterBytes = bps * spc;
				Want(start + (long)reserved * bps, (int)(fatSectors * bps), delegate(byte[] fat) {
					// the cluster after this one in its file's chain; -1 at the chain's end
					Func<long, long> next = delegate(long c) {
						if (bits == 12) { if (c + c / 2 + 2 > fat.Length) return -1; int v = U16(fat, (int)(c + c / 2)); v = (c & 1) != 0 ? v >> 4 : v & 0xFFF; return v >= 0xFF8 ? -1 : v; }
						if (bits == 16) { if (2 * c + 2 > fat.Length) return -1; int v = U16(fat, (int)(2 * c)); return v >= 0xFFF8 ? -1 : v; }
						if (4 * c + 4 > fat.Length) return -1;
						long w = U32(fat, (int)(4 * c)) & 0x0FFFFFFF; return w >= 0x0FFFFFF8 ? -1 : w;
					};
					Func<long, long> clusterAt = delegate(long c) { return start + (dataSector + (c - 2) * spc) * bps; };
					Action<byte[]> scan = delegate(byte[] dir) {
						for (int o = 0; o + 32 <= dir.Length; o += 32)
						{
							if (dir[o] == 0) break;
							if (dir[o] == 0xE5 || (dir[o + 11] & 0x18) != 0) continue; // deleted, long-name part, volume label, directory
							if (Encoding.ASCII.GetString(dir, o, 11) != name) continue;
							long size = U32(dir, o + 28);
							var blocks = new uint[(size + clusterBytes - 1) / clusterBytes];
							long c = U16(dir, o + 26) | (bits == 32 ? (long)U16(dir, o + 20) << 16 : 0);
							for (int i = 0; i < blocks.Length && c >= 2; i++, c = next(c)) blocks[i] = (uint)c;
							found(new FoundFile { Name = name.Trim(), Size = size, Blocks = blocks, PartStart = clusterAt(0), BlockSize = clusterBytes });
						}
					};
					if (bits != 32) { Want(start + (reserved + fats * fatSectors) * bps, (int)(rootSectors * bps), scan); return; }
					for (long c = U32(bs, 44), n = 0; c >= 2 && n < 4096; c = next(c), n++) Want(clusterAt(c), clusterBytes, scan);
				});
			});
		}

		// ---------------------------------------------------------------- Stern Spike 2
		// A game folder found on the card: the partition it is on, its place in that partition's
		// root directory, and under it every regular file, by its path from the folder
		class Tree
		{
			public Partition Part; public int At; public string Name;
			public readonly List<FoundFile> Files = new List<FoundFile>();
			public readonly List<string> Links = new List<string>();
			public readonly HashSet<uint> Seen = new HashSet<uint>();
		}

		// Every regular file under a directory, its subdirectories' with it. A symbolic link is left out
		void AddTree(Partition p, uint dir, string prefix, Tree tree)
		{
			if (!tree.Seen.Add(dir)) return;
			ReadInode(p, dir, delegate(byte[] di) {
				if ((U16(di, 0) & 0xF000) != 0x4000) return;
				ReadDir(p, di, delegate(List<KeyValuePair<string, uint>> entries, List<byte> types) {
					foreach (var entry in entries)
					{
						if (entry.Key == "." || entry.Key == "..") continue;
						string name = prefix + entry.Key;
						uint child = entry.Value;
						ReadInode(p, child, delegate(byte[] ci) {
							int kind = U16(ci, 0) & 0xF000;
							if (kind == 0x4000) AddTree(p, child, name + "/", tree);
							else if (kind == 0xA000) tree.Links.Add(name);
							else if (kind == 0x8000)
							{
								var found = new FoundFile { Name = name, Size = SizeOf(ci), PartStart = p.Start, BlockSize = p.BlockSize };
								tree.Files.Add(found);
								MapBlocks(p, ci, delegate(uint[] blocks) { found.Blocks = blocks; });
							}
						});
					}
				});
			});
		}

		// The order os.walk lists a folder's files in, which is the order of the sets
		// scripts/spike2/make_romset.py made: a directory's own files by name, then its
		// subdirectories by name, each the same way
		static int WalkOrder(string a, string b)
		{
			string[] x = a.Split('/'), y = b.Split('/');
			for (int i = 0; ; i++)
			{
				bool lastX = i == x.Length - 1, lastY = i == y.Length - 1;
				if (lastX != lastY) return lastX ? -1 : 1;
				int c = string.CompareOrdinal(x[i], y[i]);
				if (c != 0 || lastX) return c;
			}
		}

		// The set is the card's game folder - the directory that holds "game" and "image.bin", on the
		// games partition (ext4) - with its subfolders; then the root partition's (ext3) files the
		// sets take, under root/ at their paths there, their links followed; then the kernel, zImage
		// in the boot partition (FAT), as boot/zImage
		string BuildSpike2(string imagePath, string outDir)
		{
			m_image = new ImageSource(imagePath);
			m_inputs.Add(delegate { return m_image.Open(); });
			Log("Image: " + Path.GetFileName(imagePath) + (m_image.EntryName != Path.GetFileName(imagePath) ? " (" + m_image.EntryName + ", " : " (") + (m_image.Length / 1048576) + " MB)");
			var trees = new List<Tree>();
			var root = new Dictionary<string, FoundFile>();
			Partition rootPart = null;
			FoundFile kernel = null;
			m_wholeUpFront = true;
			m_logical = new List<long>();
			m_fatFound = delegate(long lba) { FatRootFile(lba, "ZIMAGE     ", delegate(FoundFile k) { if (kernel == null) { k.Name = "boot/zImage"; kernel = k; } }); };
			m_rootListed = delegate(Partition p, List<KeyValuePair<string, uint>> entries, List<byte> types) {
				// the root partition is the first that holds lib, etc and usr
				Predicate<string> has = delegate(string name) { return entries.Exists(delegate(KeyValuePair<string, uint> e) { return e.Key == name; }); };
				if (rootPart == null && has("lib") && has("etc") && has("usr"))
				{
					rootPart = p;
					foreach (var name in Spike2Set.AllRootFiles())
					{
						string rom = name;
						Resolve(p, rom.Substring(4), 0, delegate(uint inode) {
							ReadInode(p, inode, delegate(byte[] fi) {
								if ((U16(fi, 0) & 0xF000) != 0x8000 || root.ContainsKey(rom)) return;
								var found = new FoundFile { Name = rom, Size = SizeOf(fi), PartStart = p.Start, BlockSize = p.BlockSize };
								root[rom] = found;
								MapBlocks(p, fi, delegate(uint[] blocks) { found.Blocks = blocks; });
							});
						});
					}
				}
				for (int i = 0; i < entries.Count; i++)
				{
					string name = entries[i].Key;
					if (name == "." || name == "..") continue;
					uint child = entries[i].Value;
					int at = i;
					ReadInode(p, child, delegate(byte[] ino) {
						if ((U16(ino, 0) & 0xF000) != 0x4000) return;
						ReadDir(p, ino, delegate(List<KeyValuePair<string, uint>> inside, List<byte> itypes) {
							if (!inside.Exists(delegate(KeyValuePair<string, uint> f) { return f.Key == "game"; }) || !inside.Exists(delegate(KeyValuePair<string, uint> f) { return f.Key == "image.bin"; })) return;
							var tree = new Tree { Part = p, At = at, Name = name };
							trees.Add(tree);
							AddTree(p, child, "", tree);
						});
					});
				}
			};
			Want(0, 512, ReadMbr);
			RunMetadataPasses();
			if (trees.Count == 0 && m_logical.Count > 0)
			{
				// the extended partition's file systems, when the primary ones hold no game
				var logical = m_logical;
				m_logical = null;
				foreach (long lba in logical) ReadEbr(lba, lba);
				RunMetadataPasses();
			}
			if (trees.Count == 0) throw new Exception("No game folder found in the image. Is this a Stern Spike 2 SD-card image?");
			// of several game folders, the first of the first partition
			trees.Sort(delegate(Tree a, Tree b) { return a.Part.Start != b.Part.Start ? a.Part.Start.CompareTo(b.Part.Start) : a.At.CompareTo(b.At); });
			var game = trees[0];
			m_folder = game.Name;
			m_gamePart = game.Part;
			game.Files.Sort(delegate(FoundFile a, FoundFile b) { return WalkOrder(a.Name, b.Name); });
			game.Links.Sort(WalkOrder);
			Log("Game folder: /" + game.Name + " (" + game.Files.Count + " files)");
			foreach (var link in game.Links) Log("Left out the symbolic link " + link);
			for (int i = 1; i < trees.Count; i++) Log("Another game folder, /" + trees[i].Name + ", is left out.");
			foreach (var f in game.Files) if (f.Blocks == null) throw new Exception("Could not map " + f.Name);
			if (rootPart == null) throw new Exception("No root partition found in the image.");

			// Which set: the known set from this folder whose ROM sizes match
			Spike2Set set = null;
			foreach (var k in Spike2Set.All)
			{
				if (k.Folder != game.Name) continue;
				bool all = true;
				foreach (var kf in k.Roms)
				{
					FoundFile f;
					if (kf.Name.StartsWith("root/")) root.TryGetValue(kf.Name, out f); else f = game.Files.Find(delegate(FoundFile x) { return x.Name == kf.Name; });
					if (f == null || f.Size != kf.Size) { all = false; break; }
				}
				if (all) { set = k; break; }
			}
			if (set == null && KnownSetsOnly) throw new SetSkipped("PinMAME has no set for this code version yet (game folder " + game.Name + ").");
			string setName = set != null ? set.Set : game.Name;
			Log(set != null ? "Set: " + set.Set + " - " + set.Title : "This code version has no PinMAME set yet; the zip is named after its folder.");

			// The set: the game folder, the root partition's files, the kernel
			var files = new List<FoundFile>(game.Files);
			foreach (var name in Spike2Set.AllRootFiles())
			{
				if (set != null && Array.Find(set.Roms, delegate(KnownFile x) { return x.Name == name; }) == null) continue;
				FoundFile f;
				if (!root.TryGetValue(name, out f)) { if (set != null) throw new Exception("The root partition has no /" + name.Substring(5)); continue; }
				if (f.Blocks == null) throw new Exception("Could not map " + name);
				files.Add(f);
			}
			if (kernel != null) files.Add(kernel);
			else Log("The boot partition has no zImage: the game will show \"Game validation error\" after a few idle minutes.");
			var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
			foreach (var f in files) if (!names.Add(f.Name)) throw new Exception("Two files have the same name, " + f.Name); // PinMAME matches names in a zip ignoring case

			// The CRCs of what landed, the ROMs' checked against the set. A zip of this size is not
			// left behind when it is refused or the build is stopped
			string target;
			try
			{
				target = WriteZip(outDir, setName, files, delegate(FileStream output) {
					if (set == null) return null;
					bool ok = true;
					foreach (var landed in files)
					{
						var known = landed == kernel ? set.Kernel : Array.Find(set.Roms, delegate(KnownFile x) { return x.Name == landed.Name; });
						if (known == null || known.Crc == landed.Crc) continue;
						if (landed == kernel) { Log("Note: the kernel (zImage) is " + landed.Crc.ToString("x8") + ", not the " + known.Crc.ToString("x8") + " the set was made with. The set still runs."); continue; }
						ok = false;
						Log("CRC MISMATCH: " + landed.Name + " is " + landed.Crc.ToString("x8") + ", the set needs " + known.Crc.ToString("x8"));
					}
					return ok ? null : "The files do not match the set. Is the file complete?";
				});
			}
			catch
			{
				try { File.Delete(Path.Combine(outDir, setName + ".zip.partial")); } catch (Exception) { } // the build's own error is the one to show
				throw;
			}
			Log("Done: " + target + " (" + (new FileInfo(target).Length / 1048576) + " MB, " + files.Count + " files" + (set != null ? ", all ROM CRCs match" : "") + ")");
			Progress("Done", 1);
			return target;
		}

		// ---------------------------------------------------------------- Chicago Gaming
		// No game of the machine the build looked for: the caller may look for another
		class NoGameException : Exception { public NoGameException(string message) : base(message) { } }

		// Cactus Canyon: code 1.15's files, else 1.1.7's (its eMMC image lies elsewhere on the card)
		string BuildCactusCanyon(string imagePath, string outDir, bool again)
		{
			try { return BuildCgc(CactusCanyon.Game, imagePath, outDir, again); }
			catch (NoGameException) { }
			Log("No Cactus Canyon 1.15: looking for 1.1.7's files.");
			m_partitions.Clear(); m_inputs.Clear();
			try { return BuildCgc(CactusCanyon117.Game, imagePath, outDir, true); }
			catch (NoGameException) { throw new NoGameException("No Cactus Canyon found in the image. Choose Cactus Canyon's software for your machine (code 1.15 or 1.1.7), the card image in it, or a dump of the machine's eMMC."); }
		}

		// The set is the machine's files, each under root/ at its path there: the ROMs and the data
		// (Pulp Fiction's sound banks, Cactus Canyon's data folder, the WPC remakes' game folder), links followed, from the root
		// file system that holds the program. On the game's card that is in the eMMC image, a file
		// of one of the card's partitions, read as a disk where it lies; a dump of the eMMC holds it
		// directly
		string BuildCgc(CgcGame game, string imagePath, string outDir, bool again)
		{
			m_image = ImageOf(imagePath);
			m_inputs.Add(delegate { return m_image.Open(); });
			if (!again) Log("Image: " + Path.GetFileName(imagePath) + (m_image.EntryName != Path.GetFileName(imagePath) ? " (" + m_image.EntryName + ", " : " (") + (m_image.Length / 1048576) + " MB)");
			var found = new Dictionary<string, FoundFile>();
			Partition root = null;
			m_preloadNested = true;
			Action<Partition, uint, string> take = delegate(Partition p, uint inode, string guest) {
				ReadInode(p, inode, delegate(byte[] fi) {
					if ((U16(fi, 0) & 0xF000) != 0x8000 || found.ContainsKey(guest)) return;
					var f = new FoundFile { Name = "root" + guest, Size = SizeOf(fi), PartStart = p.Start, BlockSize = p.BlockSize, Nest = p.Nest };
					found[guest] = f;
					MapBlocks(p, fi, delegate(uint[] blocks) { f.Blocks = blocks; });
				});
			};
			// the data folder's files, and its subfolders' when the game's are wanted too
			Action<Partition, string, byte[]> data = null;
			data = delegate(Partition p, string dir, byte[] di) {
				ReadDir(p, di, delegate(List<KeyValuePair<string, uint>> listed, List<byte> ltypes) {
					foreach (var e in listed)
					{
						if (e.Key == "." || e.Key == "..") continue;
						if (Array.Exists(game.Skip, delegate(string k) { return string.Equals(k, e.Key, StringComparison.OrdinalIgnoreCase); })) continue;
						if (Array.Exists(game.SkipSuffix, delegate(string k) { return e.Key.EndsWith(k, StringComparison.OrdinalIgnoreCase); })) continue;
						string guest = dir + "/" + e.Key;
						if (!game.Recursive)
						{
							if (game.DataSuffix != null && !e.Key.EndsWith(game.DataSuffix)) continue;
							Resolve(p, guest, 0, delegate(uint n) { take(p, n, guest); });
							continue;
						}
						Resolve(p, guest, 0, delegate(uint n) {
							ReadInode(p, n, delegate(byte[] ni) {
								if ((U16(ni, 0) & 0xF000) == 0x4000) data(p, guest, ni);
								else if (game.DataSuffix == null || e.Key.EndsWith(game.DataSuffix)) take(p, n, guest);
							});
						});
					}
				});
			};
			m_rootListed = delegate(Partition p, List<KeyValuePair<string, uint>> entries, List<byte> types) {
				// the machine's root file system: the one with the program
				Resolve(p, game.Program, 0, delegate(uint program) {
					if (root != null) return;
					root = p;
					foreach (var rom in game.Roms)
					{
						string guest = rom.Name;
						Resolve(p, guest, 0, delegate(uint n) { take(p, n, guest); });
					}
					var dirs = new List<string>();
					dirs.Add(game.DataDir);
					dirs.AddRange(game.MoreData);
					foreach (string folder in dirs)
					{
						string dir = folder;
						Resolve(p, dir, 0, delegate(uint dataDir) {
							ReadInode(p, dataDir, delegate(byte[] di) {
								if ((U16(di, 0) & 0xF000) != 0x4000) return;
								data(p, dir, di);
							});
						});
					}
				});
				// the game's card: the eMMC image, a file in the root of one of its partitions, or at a
				// path in the card's root file system (Cactus Canyon 1.1.7's)
				if (p.Nest != null) return;
				Action<uint> emmc = delegate(uint inode) {
					ReadInode(p, inode, delegate(byte[] ei) {
						if ((U16(ei, 0) & 0xF000) != 0x8000) return;
						long size = SizeOf(ei);
						MapBlocks(p, ei, delegate(uint[] blocks) {
							var nest = Nest.Of(blocks, p.Start, p.BlockSize, size);
							Log("Card: the machine's eMMC image, " + Path.GetFileName(game.Emmc) + " (" + (size / 1048576) + " MB, " + nest.Runs.Count + " pieces)");
							Read(nest, 0, 512, delegate(byte[] mbr) { ReadMbr(mbr, nest); });
						});
					});
				};
				if (game.Emmc.StartsWith("/")) { Resolve(p, game.Emmc, 0, emmc); return; }
				int at = entries.FindIndex(delegate(KeyValuePair<string, uint> e) { return e.Key == game.Emmc; });
				if (at >= 0) emmc(entries[at].Value);
			};
			Want(0, 512, ReadMbr);
			RunMetadataPasses();
			if (root == null) throw new NoGameException("No " + game.Name + " found in the image. Choose " + game.Name + "'s software for your machine (" + game.Code + "), the card image in it, or a dump of the machine's eMMC.");

			// The set PinMAME knows: its code version's ROMs
			string version = "PinMAME's " + game.Set + " is " + game.Name + "'s " + game.Code + ".";
			foreach (var rom in game.Roms)
			{
				FoundFile has;
				if (!found.TryGetValue(rom.Name, out has)) throw new Exception("The machine's root file system has no " + rom.Name + ". " + version);
				if (has.Size != rom.Size) throw new Exception(rom.Name + " is " + has.Size + " bytes here and " + rom.Size + " in the set. " + version);
			}
			var guests = new List<string>(found.Keys);
			guests.Sort(string.CompareOrdinal);
			var files = new List<FoundFile>();
			int banks = 0;
			foreach (var guest in guests)
			{
				var f = found[guest];
				if (f.Blocks == null) throw new Exception("Could not map " + guest);
				if (guest.StartsWith(game.DataDir + "/")) banks++;
				files.Add(f);
			}
			Log("Root file system: " + (root.Nest != null ? "the eMMC image's" : "the image's") + "; " + game.Roms.Length + " ROMs and " + banks + " " + game.DataWhat);
			if (banks == 0) Log("No " + game.DataWhat + " (" + game.DataDir + "/" + (game.DataSuffix != null ? "*" + game.DataSuffix : "") + "): the game will not have them.");
			Log("Set: " + game.Set + " - " + game.Title);

			string target = WriteZip(outDir, game.Set, files, delegate(FileStream output) {
				bool ok = true;
				foreach (var rom in game.Roms)
				{
					var landed = found[rom.Name];
					if (landed.Crc != rom.Crc) { ok = false; Log("CRC MISMATCH: " + rom.Name + " is " + landed.Crc.ToString("x8") + ", the set needs " + rom.Crc.ToString("x8")); }
				}
				return ok ? null : "The files do not match the set. " + version;
			});
			Log("Done: " + target + " (" + (new FileInfo(target).Length / 1048576) + " MB, " + files.Count + " files, all ROM CRCs match)");
			Progress("Done", 1);
			return target;
		}

		// ---------------------------------------------------------------- a .code package
		// A Pedretti kit's game package is a gzipped tar. Its regular files: the path, the size, and
		// where the data starts in the unpacked stream
		class TarEntry { public string Name; public long Size, At; }

		static ForwardReader OpenGzip(string path)
		{
			var file = File.OpenRead(path);
			return new ForwardReader(new GZipStream(file, CompressionMode.Decompress), file, false);
		}

		static string TarText(byte[] d, int o, int n) { int e = Array.IndexOf(d, (byte)0, o, n); return Encoding.UTF8.GetString(d, o, (e < 0 ? o + n : e) - o); }

		// A header's number: octal digits, or (the top bit of its first byte set) binary
		static long TarNumber(byte[] h, int o, int n)
		{
			long v = 0;
			if ((h[o] & 0x80) != 0) { for (int i = 1; i < n; i++) v = v << 8 | h[o + i]; return v; }
			int at = o;
			while (at < o + n && h[at] == ' ') at++;
			for (; at < o + n && h[at] >= '0' && h[at] <= '7'; at++) v = v * 8 + (h[at] - '0');
			return v;
		}

		List<TarEntry> ListTar(string path)
		{
			var list = new List<TarEntry>();
			string file = Path.GetFileName(path);
			Progress("Reading " + file, -1);
			try
			{
				using (var r = OpenGzip(path))
				{
					var h = new byte[512];
					string nextName = null;
					long nextSize = -1;
					while (true)
					{
						Check();
						try { r.ReadExactly(h, 0, 512); } catch (EndOfStreamException) { break; }
						if (Array.TrueForAll(h, delegate(byte x) { return x == 0; })) break;
						string name = TarText(h, 0, 100);
						if (h[257] == 'u' && h[258] == 's' && h[259] == 't' && h[260] == 'a' && h[261] == 'r' && h[262] == 0 && h[345] != 0) name = TarText(h, 345, 155) + "/" + name;
						long size = TarNumber(h, 124, 12);
						char type = (char)h[156];
						if (type == 'L' || type == 'x' || type == 'g')
						{
							// what the next member is called when its header has no room for it: a long
							// name (GNU), or records "length key=value" (pax), of which path and size count
							if (size > (1 << 20)) throw new InvalidDataException();
							byte[] d = r.ReadAt(r.Position, (int)size);
							r.SkipTo((r.Position + 511) / 512 * 512);
							if (type == 'L') nextName = TarText(d, 0, d.Length);
							else if (type == 'x')
								for (int at = 0; at < d.Length; )
								{
									int space = Array.IndexOf(d, (byte)' ', at), length;
									if (space < 0 || !int.TryParse(Encoding.ASCII.GetString(d, at, space - at), out length) || length <= space - at + 1 || at + length > d.Length) break;
									string record = Encoding.UTF8.GetString(d, space + 1, at + length - space - 2);
									if (record.StartsWith("path=")) nextName = record.Substring(5);
									else if (record.StartsWith("size=")) long.TryParse(record.Substring(5), out nextSize);
									at += length;
								}
							continue;
						}
						if (nextName != null) { name = nextName; nextName = null; }
						if (nextSize >= 0) { size = nextSize; nextSize = -1; }
						if (type >= '1' && type <= '6') continue; // links, devices, directories: no data
						if (type == '0' || type == '\0' || type == '7') list.Add(new TarEntry { Name = name, Size = size, At = r.Position });
						r.SkipTo(r.Position + (size + 511) / 512 * 512);
					}
				}
			}
			catch (InvalidDataException) { throw new Exception(file + " is not a game package (.code)."); }
			catch (EndOfStreamException) { throw new Exception(file + " ends early. Is the file complete?"); }
			return list;
		}

		// The bytes an Intel HEX text loads, from its first data record's address on; none if it is
		// not such a text
		static int HexDigit(byte c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

		static byte[] HexImage(byte[] text)
		{
			byte[] image = new byte[1 << 20];
			int length = 0;
			long first = -1, upper = 0;
			var rec = new byte[300];
			for (int at = 0; at < text.Length; )
			{
				int end = Array.IndexOf(text, (byte)'\n', at);
				if (end < 0) end = text.Length;
				int a = at, b = end;
				at = end + 1;
				while (a < b && text[a] <= ' ') a++;
				while (b > a && text[b - 1] <= ' ') b--;
				if (b - a < 11 || text[a] != ':') continue;
				int n = 0;
				for (int i = a + 1; i + 1 < b && n < rec.Length; i += 2)
				{
					int hi = HexDigit(text[i]), lo = HexDigit(text[i + 1]);
					if (hi < 0 || lo < 0) return new byte[0];
					rec[n++] = (byte)(hi << 4 | lo);
				}
				int count = rec[0], addr = rec[1] << 8 | rec[2], kind = rec[3];
				if (n < 5 + count) return new byte[0];
				if (kind == 0)
				{
					long where = upper + addr;
					if (first < 0) first = where;
					if (where < first) continue;
					long need = where - first + count;
					if (need > (64 << 20)) return new byte[0];
					if (need > image.Length) Array.Resize(ref image, (int)Math.Max(need, image.Length * 2L));
					for (int i = length; i < where - first; i++) image[i] = 0xff;
					Array.Copy(rec, 4, image, (int)(where - first), count);
					if (need > length) length = (int)need;
				}
				else if (kind == 4 && count >= 2) upper = (long)(rec[4] << 8 | rec[5]) << 16;
				else if (kind == 2 && count >= 2) upper = (long)(rec[4] << 8 | rec[5]) << 4;
				else if (kind == 1) break;
			}
			Array.Resize(ref image, length);
			return image;
		}

		// ---------------------------------------------------------------- Pedretti's 2.0 kits
		// The set is the machine's files, each under root/ at its path there: from the card's root
		// file system (ext4, the image's Linux partition) the dynamic linker, the libraries the game
		// loads and /opt/os.txt, their links followed, so that a library is stored under the name the
		// game opens; from the packages, the full one first and an update over it, the program and its
		// assets, the sounds and the emulation board's firmware (PedrettiKit.GuestOf)
		string BuildKit(PedrettiKit kit, List<string> inputs, string outDir)
		{
			string theirNames = string.Join(" and ", kit.Packages);
			bool onePackage = kit.Packages.Length == 1;
			// The card and the packages: those named, and for the rest the published names beside them
			string card = null;
			var packages = new List<string>();
			foreach (var given in inputs)
			{
				if (given.EndsWith(".code", StringComparison.OrdinalIgnoreCase)) packages.Add(given);
				else if (card == null) card = given;
				else throw new Exception(kit.Name + "'s set takes one SD card image and the game's " + (onePackage ? "package" : "packages") + " (.code): " + Path.GetFileName(card) + " and " + Path.GetFileName(given) + " are both images.");
			}
			Func<string, string> beside = delegate(string name) {
				foreach (var near in inputs)
				{
					string there = Path.Combine(Path.GetDirectoryName(Path.GetFullPath(near)), name);
					if (File.Exists(there)) return there;
				}
				return null;
			};
			if (card == null) card = beside(kit.Card);
			if (card == null) throw new Exception(kit.Name + "'s set also needs the kit's SD card image, " + kit.Card + ": choose it too, or put it beside the package.");
			if (packages.Count < kit.Packages.Length)
				foreach (var published in kit.Packages)
				{
					if (packages.Exists(delegate(string x) { return string.Equals(Path.GetFileName(x), published, StringComparison.OrdinalIgnoreCase); })) continue;
					string there = beside(published);
					if (there != null) packages.Add(there);
				}
			if (packages.Count == 0) throw new Exception(kit.Name + "'s set also needs the game's " + (onePackage ? "package, " + theirNames + ": choose it too, or put it" : "packages, " + theirNames + ": choose them too, or put them") + " beside the card image.");

			// The card: the files of its root file system, by their paths on the machine
			var wanted = new Dictionary<string, FoundFile>();
			m_image = new ImageSource(card);
			m_inputs.Add(delegate { return m_image.Open(); });
			Log("Card: " + Path.GetFileName(card) + (m_image.EntryName != Path.GetFileName(card) ? " (" + m_image.EntryName + ", " : " (") + (m_image.Length / 1048576) + " MB)");
			m_rootListed = delegate(Partition p, List<KeyValuePair<string, uint>> entries, List<byte> types) {
				if (!entries.Exists(delegate(KeyValuePair<string, uint> e) { return e.Key == "opt"; })) return;
				foreach (var path in PedrettiKit.RootFiles)
				{
					string guest = path;
					Resolve(p, guest, 0, delegate(uint inode) {
						ReadInode(p, inode, delegate(byte[] fi) {
							if ((U16(fi, 0) & 0xF000) != 0x8000 || wanted.ContainsKey(guest)) return;
							var found = new FoundFile { Name = "root" + guest, Size = SizeOf(fi), PartStart = p.Start, BlockSize = p.BlockSize };
							wanted[guest] = found;
							MapBlocks(p, fi, delegate(uint[] blocks) { found.Blocks = blocks; });
						});
					});
				}
			};
			Want(0, 512, ReadMbr);
			RunMetadataPasses();
			foreach (var path in PedrettiKit.RootFiles)
			{
				FoundFile on;
				if (!wanted.TryGetValue(path, out on) || on.Blocks == null) throw new Exception("The card image has no " + path + ". Is this the kit's SD card image, " + kit.Card + "?");
			}
			Log(PedrettiKit.RootFiles.Length + " files from the card's root file system");

			// The packages: the full one (it carries the sounds) first, the updates over it
			var listed = new List<KeyValuePair<string, List<TarEntry>>>();
			foreach (var package in packages) listed.Add(new KeyValuePair<string, List<TarEntry>>(package, ListTar(package)));
			Comparison<KeyValuePair<string, List<TarEntry>>> order = delegate(KeyValuePair<string, List<TarEntry>> a, KeyValuePair<string, List<TarEntry>> b) {
				bool fullA = a.Value.Exists(delegate(TarEntry e) { return PedrettiKit.IsIn(kit.Sounds[0], e.Name); }), fullB = b.Value.Exists(delegate(TarEntry e) { return PedrettiKit.IsIn(kit.Sounds[0], e.Name); });
				return fullA != fullB ? (fullA ? -1 : 1) : string.CompareOrdinal(Path.GetFileName(a.Key), Path.GetFileName(b.Key));
			};
			listed.Sort(order);
			foreach (var pair in listed)
			{
				string package = pair.Key;
				int input = m_inputs.Count, taken = 0;
				m_inputs.Add(delegate { return OpenGzip(package); });
				foreach (var member in pair.Value)
				{
					string guest = kit.GuestOf(member.Name);
					if (guest == null) continue;
					wanted[guest] = new FoundFile { Name = "root" + guest, Size = member.Size, Source = member.At, Input = input };
					taken++;
				}
				Log("Package: " + Path.GetFileName(package) + (taken > 0 ? " (" + taken + " files)" : " holds nothing of this game: left out"));
			}

			// The set PinMAME knows runs one code version's program with this card's dynamic linker
			string version = "PinMAME's " + kit.Set + " is " + kit.Code + ".";
			foreach (var rom in kit.Roms)
			{
				FoundFile has;
				if (!wanted.TryGetValue(rom.Name, out has)) throw new Exception("The " + (onePackage ? "package holds" : "packages hold") + " no game program (" + rom.Name + "). " + version);
				if (has.Size != rom.Size) throw new Exception(rom.Name + " is " + has.Size + " bytes here and " + rom.Size + " in the set. " + version);
			}
			var guests = new List<string>(wanted.Keys);
			guests.Sort(string.CompareOrdinal);
			var files = new List<FoundFile>();
			foreach (var guest in guests) files.Add(wanted[guest]);
			Log("Set: " + kit.Set + " - " + kit.Title);

			bool classic = false;
			string target = WriteZip(outDir, kit.Set, files, delegate(FileStream output) {
				bool ok = true;
				foreach (var rom in kit.Roms)
				{
					var landed = wanted[rom.Name];
					if (landed.Crc != rom.Crc) { ok = false; Log("CRC MISMATCH: " + rom.Name + " is " + landed.Crc.ToString("x8") + ", the set needs " + rom.Crc.ToString("x8")); }
				}
				// the 1990 game's ROM, which PinMAME takes out of the emulation board's firmware
				FoundFile firmware;
				if (kit.ClassicSize > 0 && wanted.TryGetValue("/" + kit.Firmware, out firmware) && firmware.Size < (64 << 20))
				{
					var text = new byte[firmware.Size];
					output.Seek(firmware.DataOffset, SeekOrigin.Begin);
					ReadFull(output, text);
					byte[] image = HexImage(text);
					classic = image.Length >= kit.ClassicAt + kit.ClassicSize && Crc(0, image, kit.ClassicAt, kit.ClassicSize) == kit.ClassicCrc;
				}
				return ok ? null : "The files do not match the set. " + version;
			});
			foreach (var sound in kit.Sounds)
				if (!guests.Exists(delegate(string guest) { return PedrettiKit.IsIn("/mnt/" + sound.Substring(7), guest); }))
					Log("The " + (onePackage ? "package holds" : "packages hold") + " no " + sound + ": that game will have no sound.");
			Log(classic ? kit.Classic : kit.NoClassic);
			Log("Done: " + target + " (" + (new FileInfo(target).Length / 1048576) + " MB, " + files.Count + " files, the program and the dynamic linker match the set)");
			Progress("Done", 1);
			return target;
		}

		// ---------------------------------------------------------------- Tales of the Arabian Nights
		// The set is the files the game loads, each under root/ at its path on the machine, out of the
		// root file system of the machine's SD card image (ext4, the image's Linux partition): the
		// program and its data (/home/pi/pp), the dynamic linker and the libraries, their links
		// followed, so that a library is stored under the name the game opens. Nothing else of the card
		// is read. Tried on an image that holds none of the other machines' games
		string BuildTotan(string imagePath, string outDir)
		{
			m_image = ImageOf(imagePath);
			m_inputs.Add(delegate { return m_image.Open(); });
			var wanted = new Dictionary<string, FoundFile>();
			Partition root = null;
			m_rootListed = delegate(Partition p, List<KeyValuePair<string, uint>> entries, List<byte> types) {
				if (!entries.Exists(delegate(KeyValuePair<string, uint> e) { return e.Key == "home"; })) return;
				// the machine's root file system: the one with the program
				Resolve(p, TotanRemake.Files[0].Name, 0, delegate(uint program) {
					if (root != null) return;
					root = p;
					foreach (var file in TotanRemake.Files)
					{
						string guest = file.Name;
						Resolve(p, guest, 0, delegate(uint inode) {
							ReadInode(p, inode, delegate(byte[] fi) {
								if ((U16(fi, 0) & 0xF000) != 0x8000 || wanted.ContainsKey(guest)) return;
								var found = new FoundFile { Name = "root" + guest, Size = SizeOf(fi), PartStart = p.Start, BlockSize = p.BlockSize };
								wanted[guest] = found;
								MapBlocks(p, fi, delegate(uint[] blocks) { found.Blocks = blocks; });
							});
						});
					}
				});
			};
			Want(0, 512, ReadMbr);
			RunMetadataPasses();
			if (root == null) throw new NoGameException("No Tales of the Arabian Nights program (" + TotanRemake.Files[0].Name + ") on the card.");

			// The set PinMAME knows is the game's version 0.9.92, with the libraries of the card it came on
			string version = "PinMAME's " + TotanRemake.Set + " is the game's version " + TotanRemake.Version + ".";
			foreach (var file in TotanRemake.Files)
			{
				FoundFile has;
				if (!wanted.TryGetValue(file.Name, out has) || has.Blocks == null) throw new Exception("The card has no " + file.Name + ". " + version);
				if (has.Size != file.Size)
				{
					if (KnownSetsOnly) throw new SetSkipped("PinMAME has no set for this code version yet (Tales of the Arabian Nights: " + file.Name + " is " + has.Size + " bytes, " + TotanRemake.Version + "'s " + file.Size + ").");
					throw new Exception(file.Name + " is " + has.Size + " bytes here and " + file.Size + " in the set. " + version);
				}
			}
			var guests = new List<string>(wanted.Keys);
			guests.Sort(string.CompareOrdinal);
			var files = new List<FoundFile>();
			foreach (var guest in guests) files.Add(wanted[guest]);
			Log(files.Count + " files from the card's root file system");
			Log("Set: " + TotanRemake.Set + " - " + TotanRemake.Title);

			string target = WriteZip(outDir, TotanRemake.Set, files, delegate(FileStream output) {
				bool ok = true;
				foreach (var file in TotanRemake.Files)
				{
					var landed = wanted[file.Name];
					if (landed.Crc != file.Crc) { ok = false; Log("CRC MISMATCH: " + file.Name + " is " + landed.Crc.ToString("x8") + ", the set needs " + file.Crc.ToString("x8")); }
				}
				return ok ? null : "The files do not match the set. " + version;
			});
			Log("Done: " + target + " (" + (new FileInfo(target).Length / 1048576) + " MB, " + files.Count + " files, each matches the set)");
			Progress("Done", 1);
			return target;
		}
	}

	// ---------------------------------------------------------------- the window
	public class App : Form
	{
		readonly TextBox m_image = new TextBox(), m_out = new TextBox(), m_log = new TextBox();
		readonly ProgressBar m_bar = new ProgressBar();
		readonly Label m_stage = new Label(), m_outLabel = new Label();
		readonly Button m_build = new Button(), m_pause = new Button(), m_close = new Button(), m_pickOut = new Button();
		Builder m_builder;
		Thread m_thread;
		// The stage the build last gave (shown after "Paused: " while paused); Stop pressed; close once stopped
		string m_stageText = "";
		bool m_stopping, m_closeWhenStopped;

		public App(string image, string outDir)
		{
			Text = "PinMAME ROM set builder (Stern Spike 1 and 2, Pedretti's FunHouse 2.0, Whirlwind and Tales of the Arabian Nights, Pulp Fiction, Chicago Gaming's remakes)";
			Font = new Font("Segoe UI", 9.5f);
			ClientSize = new Size(640, 496);
			MinimumSize = new Size(520, 400);
			StartPosition = FormStartPosition.CenterScreen;

			var table = new TableLayoutPanel { Dock = DockStyle.Fill, Padding = new Padding(12), ColumnCount = 3, RowCount = 7 };
			table.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
			table.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
			table.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
			for (int i = 0; i < 5; i++) table.RowStyles.Add(new RowStyle(SizeType.AutoSize));
			table.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
			table.RowStyles.Add(new RowStyle(SizeType.AutoSize));

			var intro = new Label { Text = "Builds the PinMAME ROM set from the game's software for your machine, which you obtain yourself. Stern: the SD-card image (Spike 1: .iso.zip, .iso; Spike 2: .sdcard.raw.zip), a card dump (.bin, .img, .raw, or a .7z with 7-Zip installed) or update package (.spk). FunHouse 2.0's set takes three files, " + PedrettiKit.FunHouse.Card + ", " + string.Join(" and ", PedrettiKit.FunHouse.Packages) + ", and Whirlwind: Total Chaos's two, " + PedrettiKit.Whirlwind.Card + " and " + PedrettiKit.Whirlwind.Packages[0] + ": choose one, and the others are found beside it. Tales of the Arabian Nights (Pedretti's remake): the machine's SD card image, or the zip it comes in. Chicago Gaming's Pulp Fiction, Cactus Canyon and WPC remakes (Medieval Madness, Attack From Mars, Monster Bash): the game's software (a .7z needs 7-Zip), the card image in it, or a dump of the machine's eMMC. Nothing in them is changed. Choose the software, or drop it on this window. Or a folder (Folder..., or drop it): a set is built from each game's software in it and its subfolders, one at a time; a set already in the folder you save to is kept, and a stopped build goes on where it left off.", AutoSize = true, MaximumSize = new Size(600, 0), Margin = new Padding(0, 0, 0, 10) };
			table.Controls.Add(intro, 0, 0); table.SetColumnSpan(intro, 3);

			table.Controls.Add(new Label { Text = "Game software", AutoSize = true, Anchor = AnchorStyles.Left }, 0, 1);
			m_image.Dock = DockStyle.Fill; m_image.Text = image ?? "";
			table.Controls.Add(m_image, 1, 1);
			var pickImage = new Button { Text = "Browse...", AutoSize = true };
			pickImage.Click += delegate {
				using (var d = new OpenFileDialog { Filter = "The game's software, or a card dump (*.iso.zip;*.sdcard.raw.zip;*.iso;*.spk;*.bin;*.img;*.raw;*.7z;*.zip;*.code)|*.iso.zip;*.sdcard.raw.zip;*.iso;*.spk;*.bin;*.img;*.raw;*.7z;*.zip;*.code|All files (*.*)|*.*", Title = "The game's software", Multiselect = true })
					if (d.ShowDialog(this) == DialogResult.OK) m_image.Text = string.Join("; ", d.FileNames);
			};
			var pickFolder = new Button { Text = "Folder...", AutoSize = true };
			pickFolder.Click += delegate {
				using (var d = new FolderBrowserDialog { Description = "A folder of the game's software: each game in it and its subfolders gets its set", ShowNewFolderButton = false })
					if (d.ShowDialog(this) == DialogResult.OK) m_image.Text = d.SelectedPath;
			};
			var picks = new FlowLayoutPanel { AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink, WrapContents = false, Margin = new Padding(0) };
			picks.Controls.Add(pickImage); picks.Controls.Add(pickFolder);
			table.Controls.Add(picks, 2, 1);

			m_outLabel.Text = "Save the set in"; m_outLabel.AutoSize = true; m_outLabel.Anchor = AnchorStyles.Left;
			table.Controls.Add(m_outLabel, 0, 2);
			m_out.Dock = DockStyle.Fill; m_out.Text = outDir ?? "";
			table.Controls.Add(m_out, 1, 2);
			m_pickOut.Text = "Browse..."; m_pickOut.AutoSize = true;
			m_pickOut.Click += delegate {
				using (var d = new FolderBrowserDialog { Description = "Folder for the ROM set (PinMAME's roms folder)", SelectedPath = m_out.Text })
					if (d.ShowDialog(this) == DialogResult.OK) m_out.Text = d.SelectedPath;
			};
			table.Controls.Add(m_pickOut, 2, 2);

			m_stage.AutoSize = true; m_stage.Text = "Ready."; m_stage.Margin = new Padding(0, 10, 0, 2);
			table.Controls.Add(m_stage, 0, 3); table.SetColumnSpan(m_stage, 3);
			m_bar.Dock = DockStyle.Fill; m_bar.Maximum = 1000;
			table.Controls.Add(m_bar, 0, 4); table.SetColumnSpan(m_bar, 3);

			m_log.Multiline = true; m_log.ReadOnly = true; m_log.ScrollBars = ScrollBars.Vertical; m_log.Dock = DockStyle.Fill;
			m_log.Font = new Font("Consolas", 9f);
			table.Controls.Add(m_log, 0, 5); table.SetColumnSpan(m_log, 3);

			var buttons = new FlowLayoutPanel { FlowDirection = FlowDirection.RightToLeft, Dock = DockStyle.Fill, AutoSize = true };
			m_close.Text = "Close"; m_close.AutoSize = true; m_close.Click += delegate { if (m_builder != null) Stop(); else Close(); };
			m_pause.Text = "Pause"; m_pause.AutoSize = true; m_pause.Visible = false; m_pause.Click += delegate { TogglePause(); };
			m_build.Text = "Build ROM set"; m_build.AutoSize = true; m_build.Click += delegate { Start(); };
			buttons.Controls.Add(m_close); buttons.Controls.Add(m_pause); buttons.Controls.Add(m_build);
			table.Controls.Add(buttons, 0, 6); table.SetColumnSpan(buttons, 3);
			Controls.Add(table);
			AcceptButton = m_build;

			// Drops need the window's thread to be STA (the .cmd starts it so)
			if (Thread.CurrentThread.GetApartmentState() == ApartmentState.STA) AcceptDrops(this);
			FormClosing += OnClosing;
		}

		// Drops: files or a folder dropped anywhere on the window are the game's software, and one
		// folder dropped on "Save the set in" is the output folder. Not while a build runs
		void AcceptDrops(Control c)
		{
			c.AllowDrop = true;
			c.DragEnter += OnDragOver;
			c.DragOver += OnDragOver;
			c.DragDrop += OnDragDrop;
			foreach (Control child in c.Controls) AcceptDrops(child);
		}

		string[] Dropped(DragEventArgs e)
		{
			if (m_builder != null || e.Data == null || !e.Data.GetDataPresent(DataFormats.FileDrop)) return null;
			var paths = e.Data.GetData(DataFormats.FileDrop) as string[];
			return paths != null && paths.Length > 0 ? paths : null;
		}

		void OnDragOver(object sender, DragEventArgs e) { e.Effect = Dropped(e) != null ? DragDropEffects.Copy : DragDropEffects.None; }

		void OnDragDrop(object sender, DragEventArgs e)
		{
			var paths = Dropped(e);
			if (paths == null) return;
			bool onOut = sender == m_out || sender == m_outLabel || sender == m_pickOut;
			if (onOut && paths.Length == 1 && Directory.Exists(paths[0])) m_out.Text = paths[0];
			else m_image.Text = string.Join("; ", paths);
			Activate();
		}

		// Pause holds the build where it is (a file's build, or between a folder's files); Resume goes on
		void TogglePause()
		{
			if (m_builder == null || m_stopping) return;
			bool pause = !m_builder.Pause;
			m_builder.Pause = pause;
			m_pause.Text = pause ? "Resume" : "Pause";
			m_stage.Text = (pause ? "Paused: " : "") + m_stageText;
			SetBarState(pause ? 3 : 1);
			Say(pause ? "Paused." : "Resumed.");
		}

		// Stop: the build in hand ends and its unfinished zip is deleted; a folder's build goes on
		// from there when that folder is built again
		void Stop()
		{
			if (m_builder == null || m_stopping) return;
			m_stopping = true;
			m_builder.Cancel = true;
			m_builder.Pause = false;
			m_close.Enabled = false; m_pause.Visible = false;
			m_stage.Text = "Stopping...";
		}

		// Closing while a build runs: asks, then stops the build and closes once it has stopped
		void OnClosing(object sender, FormClosingEventArgs e)
		{
			if (m_builder == null) return;
			// Windows shutting down, or Task Manager: no question; the build is stopped (a few seconds at
			// most, so that its unfinished zip goes) and the window closes
			if (e.CloseReason == CloseReason.WindowsShutDown || e.CloseReason == CloseReason.TaskManagerClosing)
			{
				m_builder.Cancel = true; m_builder.Pause = false;
				if (m_thread != null) m_thread.Join(3000);
				return;
			}
			e.Cancel = true;
			if (m_closeWhenStopped) return;
			if (MessageBox.Show(this, "A build is running. Stop it and close the window? A folder's build goes on where it left off when that folder is built again.", Text, MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes) return;
			m_closeWhenStopped = true;
			Stop();
		}

		[System.Runtime.InteropServices.DllImport("user32.dll")]
		static extern IntPtr SendMessage(IntPtr window, int message, IntPtr wParam, IntPtr lParam);

		// The bar's state (PBM_SETSTATE): 1 normal, 3 paused (yellow)
		void SetBarState(int state) { if (m_bar.IsHandleCreated) SendMessage(m_bar.Handle, 0x410, (IntPtr)state, IntPtr.Zero); }

		// From the build's thread to the window's; nothing once the window is gone
		void Post(Action a)
		{
			try { if (!IsDisposed && IsHandleCreated) BeginInvoke(a); }
			catch (InvalidOperationException) { }
		}

		void Say(string line) { Post(delegate { m_log.AppendText(line + Environment.NewLine); }); }

		void Start()
		{
			string image = m_image.Text.Trim(), outDir = m_out.Text.Trim().Trim('"');
			var inputs = Builder.Inputs(image);
			bool folder = inputs.Count == 1 && Directory.Exists(inputs[0]);
			if (inputs.Count == 0 || !(folder || inputs.TrueForAll(File.Exists))) { MessageBox.Show(this, "Choose the game's software first: Stern's .iso.zip, .iso, .sdcard.raw.zip, a card dump (.bin, .img, .raw, .7z) or .spk, one of FunHouse 2.0's or Whirlwind: Total Chaos's files, Tales of the Arabian Nights' card image, or a Chicago Gaming game's software or card image; or a folder that holds the software.", Text); return; }
			if (outDir.Length == 0) { MessageBox.Show(this, "Choose a folder for the ROM set.", Text); return; }
			// A folder's build that did not finish: go on with it, or start over
			bool goOn = false;
			if (folder)
			{
				string earlier = RunRecord.Earlier(inputs[0], outDir);
				if (earlier != null)
				{
					var answer = MessageBox.Show(this, "A build of this folder into this output folder did not finish: " + earlier + ".\r\n\r\nYes: go on where it left off. The files it finished are not read again.\r\nNo: start over. The sets already in the output folder are still kept.", Text, MessageBoxButtons.YesNoCancel, MessageBoxIcon.Question);
					if (answer == DialogResult.Cancel) return;
					goOn = answer == DialogResult.Yes;
				}
			}
			m_build.Enabled = false; m_close.Text = "Stop"; m_pause.Text = "Pause"; m_pause.Visible = true; m_stopping = false; m_log.Clear();
			m_builder = new Builder();
			m_builder.ContinueRun = goOn;
			m_builder.Log = Say;
			string lastStage = null; int lastValue = -1;
			m_builder.Progress = delegate(string stage, double f) {
				int v = f < 0 ? -1 : (int)(f * 1000);
				if (stage == lastStage && v == lastValue) return;
				lastStage = stage; lastValue = v;
				Post(delegate {
					if (m_stopping || m_builder == null) return;
					m_stageText = stage + (f >= 0 && f < 1 ? string.Format(" ({0:0}%)", f * 100) : "");
					m_stage.Text = (m_builder.Pause ? "Paused: " : "") + m_stageText;
					m_bar.Style = f < 0 ? ProgressBarStyle.Marquee : ProgressBarStyle.Continuous;
					if (f >= 0) m_bar.Value = Math.Max(0, Math.Min(1000, v));
					if (m_builder.Pause) SetBarState(3);
				});
			};
			var builder = m_builder;
			var t = new Thread(delegate() {
				string error = null;
				bool stopped = false;
				try { builder.Build(image, outDir); }
				catch (OperationCanceledException) { stopped = true; }
				catch (Exception e) { error = e.Message; }
				Post(delegate {
					m_builder = null; m_build.Enabled = true; m_close.Text = "Close"; m_close.Enabled = true; m_pause.Visible = false;
					SetBarState(1);
					if (stopped || error != null)
					{
						m_stage.Text = stopped && builder.Summary != null ? builder.Summary : "Stopped.";
						m_bar.Style = ProgressBarStyle.Continuous; m_bar.Value = 0;
						m_log.AppendText((stopped ? "Stopped." : "ERROR: " + error) + Environment.NewLine);
					}
					else m_stage.Text = builder.Summary ?? "Done. The ROM set is ready.";
					if (m_closeWhenStopped) Close();
				});
			});
			t.IsBackground = true;
			m_thread = t;
			t.Start();
		}

		public static void Show(string image, string outDir)
		{
			Application.EnableVisualStyles();
			Application.Run(new App(image, outDir));
		}
	}
}
'@

if (-not ('PinmameRomSet.Builder' -as [type])) {
  Add-Type -TypeDefinition $source -ReferencedAssemblies System.Core.dll, System.Windows.Forms.dll, System.Drawing.dll, System.IO.Compression.dll -Language CSharp
}

# The roms folder of VPX's PinMAME plugin, when VPX's settings name one: the VPinballX.ini of the
# newest %APPDATA%\VPinballX\<version> folder that has one, VPX 10.9 or newer
function Get-DefaultRomsDir([string]$image) {
  $ini = $null
  $newest = $null
  $base = if ($env:APPDATA) { Join-Path $env:APPDATA 'VPinballX' } else { '' }
  if ($base -and (Test-Path -LiteralPath $base -PathType Container)) {
    foreach ($dir in Get-ChildItem -LiteralPath $base -Directory -ErrorAction SilentlyContinue) {
      if ($dir.Name -notmatch '^\d{1,4}\.\d{1,4}$') { continue }
      $version = [Version]$dir.Name
      if ($version -lt [Version]'10.9' -or ($newest -and $version -le $newest)) { continue }
      $file = Join-Path $dir.FullName 'VPinballX.ini'
      if (Test-Path -LiteralPath $file -PathType Leaf) { $ini = $file; $newest = $version }
    }
  }
  if ($ini) {
    $section = ''
    foreach ($line in Get-Content -LiteralPath $ini) {
      if ($line -match '^\s*\[(.+)\]\s*$') { $section = $Matches[1]; continue }
      if ($section -eq 'Plugin.PinMAME' -and $line -match '^\s*PinMAMEPath\s*=\s*(.+?)\s*$' -and $Matches[1]) {
        return (Join-Path $Matches[1] 'roms')
      }
    }
  }
  if ($image) {
    if (Test-Path -LiteralPath $image -PathType Container) { return $image }
    return (Split-Path -Parent $image)
  }
  return [Environment]::GetFolderPath('MyDocuments')
}

$first = [PinmameRomSet.Builder]::Inputs($Image) | Select-Object -First 1
if (-not $OutDir) { $OutDir = Get-DefaultRomsDir $first }

if ($Image -and -not $Gui) {
  $builder = New-Object PinmameRomSet.Builder
  $builder.ContinueRun = [bool]$Continue
  $builder.Log = [Action[string]] { param($line) Write-Host $line }
  $last = @{ Stage = ''; Pct = -1 }
  $builder.Progress = [Action[string, double]] {
    param($stage, $f)
    $pct = if ($f -lt 0) { -1 } else { [int]($f * 100) }
    if ($stage -ne $last.Stage -or $pct -ne $last.Pct) {
      $last.Stage = $stage; $last.Pct = $pct
      if ($pct -ge 0) { Write-Progress -Activity 'ROM set' -Status $stage -PercentComplete $pct } else { Write-Progress -Activity 'ROM set' -Status $stage }
    }
  }
  $resolved = foreach ($one in [PinmameRomSet.Builder]::Inputs($Image)) { (Resolve-Path $one).Path }
  $null = $builder.Build(($resolved -join ';'), $OutDir)
  Write-Progress -Activity 'ROM set' -Completed
  if ($builder.Failed -gt 0) { exit 1 } # a folder's build: a file gave no set
} else {
  [PinmameRomSet.App]::Show($Image, $OutDir)
}
