<#
.SYNOPSIS
  Builds a PinMAME Stern Spike 2 ROM set from Stern's own download.

.DESCRIPTION
  Stern publishes each Spike 2 code version as an SD-card image,
  <title>-<version>.Release.<n>G.sdcard.raw.zip: an 8 or 16 GB card. Its boot partition (FAT) holds
  the kernel, zImage; its root partition (ext3) Stern's Linux; its games partition (ext4) the game
  folder - the program, conagent, the node board firmware, image.bin and the assets the game shows
  and plays. PinMAME's set is that folder, the root partition's files the program loads (under
  root/...) and the kernel as boot/zImage, which the game checks while it stands idle, in one zip
  named after the set.

  This script reads the card straight out of the .sdcard.raw.zip - no 8-16 GB temporary copy - in a
  few forward passes, writes <set>.zip (stored, not compressed, so PinMAME maps its files in place;
  ZIP64 when over 4 GB) and checks the ROMs against the set's CRCs.

  Without -Image it opens a window. Start it with "Build ROM set.cmd", or drop the .sdcard.raw.zip
  onto that file.

.PARAMETER Image
  Stern's .sdcard.raw.zip, or the .sdcard.raw inside it.

.PARAMETER OutDir
  Where <set>.zip goes. Default: the roms folder of VPX's PinMAME plugin (PinMAMEPath in the
  VPinballX.ini of VPX 10.9 or newer), else the folder of the image.
#>
param(
  [string]$Image,
  [string]$OutDir,
  [switch]$Gui
)

$ErrorActionPreference = 'Stop'

# The C# below targets Windows PowerShell's .NET Framework (part of every Windows 10 and 11);
# PowerShell 7 hands over to it
if ($PSVersionTable.PSEdition -eq 'Core') {
  $relay = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-STA', '-File', $PSCommandPath)
  if ($Image) { $relay += @('-Image', $Image) }
  if ($OutDir) { $relay += @('-OutDir', $OutDir) }
  if ($Gui) { $relay += '-Gui' }
  & "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" @relay
  exit $LASTEXITCODE
}

$source = @'
using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.IO.Compression;
using System.Text;
using System.Threading;
using System.Windows.Forms;

namespace Spike2Rom
{
	// The sets PinMAME knows: the game folder each comes from, its ROMs - the ROM block in
	// src/wpc/spike2.c: the folder's top-level files but its images, and the root partition's files
	// under root/ - and the kernel the set was made with (boot/zImage, not a ROM)
	public class KnownFile { public string Name; public long Size; public uint Crc; public KnownFile(string n, long s, uint c) { Name = n; Size = s; Crc = c; } }
	public class KnownSet
	{
		public string Set, Folder, Title;
		public KnownFile[] Roms;
		public KnownFile Kernel;

		// The root partition's ROMs: the same on all five cards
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

		public static readonly KnownSet[] All = new KnownSet[] {
			new KnownSet { Set = "aero_115h", Folder = "aerosmith_le", Title = "Aerosmith LE 1.15.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "aero_116h", Folder = "aerosmith_le", Title = "Aerosmith LE 1.16.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "aero_115", Folder = "aerosmith", Title = "Aerosmith Pro 1.15.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "aero_116", Folder = "aerosmith", Title = "Aerosmith Pro 1.16.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "dpool_116h", Folder = "deadpool_le", Title = "Deadpool LE 1.16.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "dpool_116", Folder = "deadpool_pro", Title = "Deadpool Pro 1.16.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "dnd_101h", Folder = "dungeons_and_dragons_le", Title = "Dungeons & Dragons LE 1.01.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "dnd_110h", Folder = "dungeons_and_dragons_le", Title = "Dungeons & Dragons LE 1.10.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "dnd_111h", Folder = "dungeons_and_dragons_le", Title = "Dungeons & Dragons LE 1.11.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "dnd_111", Folder = "dungeons_and_dragons_pro", Title = "Dungeons & Dragons Pro 1.11.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "jb60_111h", Folder = "james_bond_60th_le", Title = "James Bond 007 60th Anniversary LE 1.11.0", Kernel = new KnownFile("boot/zImage", 0x005c2e70, 0xd1f37fd2), Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "jb007_106h", Folder = "james_bond_le", Title = "James Bond 007 LE 1.06.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "jb007_106", Folder = "james_bond_pro", Title = "James Bond 007 Pro 1.06.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "kkong_097h", Folder = "king_kong_le", Title = "King Kong: Myth of Terror Island LE 0.97.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "kkong_100h", Folder = "king_kong_le", Title = "King Kong: Myth of Terror Island LE 1.00.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "kkong_101h", Folder = "king_kong_le", Title = "King Kong: Myth of Terror Island LE 1.01.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "kkong_103h", Folder = "king_kong_le", Title = "King Kong: Myth of Terror Island LE 1.03.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_44_0.hex", 0x00010ec1, 0x9aeda38e),
				new KnownFile("coil4node-LPC1112_101-1_44_0.hex", 0x00008784, 0xd805f37f),
				new KnownFile("coil4node-LPC1112_201-1_44_0.hex", 0x00008784, 0x2b530d51),
				new KnownFile("coil4node-LPC1313-1_44_0.hex", 0x00010ec1, 0x433da3e5),
				new KnownFile("conagent", 0x0003e9cc, 0x934dcf8f),
				new KnownFile("game", 0x008937d4, 0x5799f520),
				new KnownFile("hdmi_ws2812node-LPC1313-1_44_0.hex", 0x00009e0c, 0x2d17c26c),
				new KnownFile("hdminode-LPC1313-1_44_0.hex", 0x000092c8, 0xd187bad1),
				new KnownFile("lcdnode-LPC1113_302-1_44_0.hex", 0x0000bfe5, 0x00f491c6),
				new KnownFile("magsensornode-LPC812-1_44_0.hex", 0x00008784, 0x7fb0ced9),
				new KnownFile("node4-LPC1124_303-1_44_0.hex", 0x00009e0c, 0x5c1c0f9f),
				new KnownFile("node4-LPC812-1_44_0.hex", 0x00008784, 0xf6f755bf),
				new KnownFile("pinnode-LPC1112_101-1_44_0.hex", 0x00008784, 0xbb559fb2),
				new KnownFile("pinnode-LPC1112_201-1_44_0.hex", 0x00008784, 0x05b0dab4),
				new KnownFile("pinnode-LPC1313-1_44_0.hex", 0x00011a12, 0xa386a51e),
				new KnownFile("tmc2590node-LPC1313-1_44_0.hex", 0x000092c8, 0x95d953e1),
				new KnownFile("tmc5041node-LPC1313-1_44_0.hex", 0x0000a950, 0x59fe1c15),
				new KnownFile("ws2812node-LPC1313-1_44_0.hex", 0x00009e0c, 0xc524035c),
				new KnownFile("ws2812pinnode-LPC1313-1_44_0.hex", 0x0000cb29, 0xd7b07846) }) },
			new KnownSet { Set = "kkong_101", Folder = "king_kong_pro", Title = "King Kong: Myth of Terror Island Pro 1.01.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "kkong_103", Folder = "king_kong_pro", Title = "King Kong: Myth of Terror Island Pro 1.03.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_44_0.hex", 0x00010ec1, 0x9aeda38e),
				new KnownFile("coil4node-LPC1112_101-1_44_0.hex", 0x00008784, 0xd805f37f),
				new KnownFile("coil4node-LPC1112_201-1_44_0.hex", 0x00008784, 0x2b530d51),
				new KnownFile("coil4node-LPC1313-1_44_0.hex", 0x00010ec1, 0x433da3e5),
				new KnownFile("conagent", 0x0003e9cc, 0x607f988d),
				new KnownFile("game", 0x0087d8c8, 0x398215bf),
				new KnownFile("hdmi_ws2812node-LPC1313-1_44_0.hex", 0x00009e0c, 0x2d17c26c),
				new KnownFile("hdminode-LPC1313-1_44_0.hex", 0x000092c8, 0xd187bad1),
				new KnownFile("lcdnode-LPC1113_302-1_44_0.hex", 0x0000bfe5, 0x00f491c6),
				new KnownFile("magsensornode-LPC812-1_44_0.hex", 0x00008784, 0x7fb0ced9),
				new KnownFile("node4-LPC1124_303-1_44_0.hex", 0x00009e0c, 0x5c1c0f9f),
				new KnownFile("node4-LPC812-1_44_0.hex", 0x00008784, 0xf6f755bf),
				new KnownFile("pinnode-LPC1112_101-1_44_0.hex", 0x00008784, 0xbb559fb2),
				new KnownFile("pinnode-LPC1112_201-1_44_0.hex", 0x00008784, 0x05b0dab4),
				new KnownFile("pinnode-LPC1313-1_44_0.hex", 0x00011a12, 0xa386a51e),
				new KnownFile("tmc2590node-LPC1313-1_44_0.hex", 0x000092c8, 0x95d953e1),
				new KnownFile("tmc5041node-LPC1313-1_44_0.hex", 0x0000a950, 0x59fe1c15),
				new KnownFile("ws2812node-LPC1313-1_44_0.hex", 0x00009e0c, 0xc524035c),
				new KnownFile("ws2812pinnode-LPC1313-1_44_0.hex", 0x0000cb29, 0xd7b07846) }) },
			new KnownSet { Set = "jpark_116h", Folder = "jurassic_park_le", Title = "Jurassic Park LE 1.16.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "jpark_116hc", Folder = "jurassic_park_le", Title = "Jurassic Park LE 1.16.0, director's cut MOD", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_33_0.hex", 0x00010ec1, 0xd1e65858),
				new KnownFile("coil4node-LPC1112_101-1_33_0.hex", 0x00008784, 0xcaf83e91),
				new KnownFile("coil4node-LPC1112_201-1_33_0.hex", 0x00008784, 0x0548c3bc),
				new KnownFile("coil4node-LPC1313-1_33_0.hex", 0x00010ec1, 0xc234f622),
				new KnownFile("conagent", 0x0003cd88, 0x957b63a9),
				new KnownFile("game", 0x00790000, 0x589e213d),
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
			new KnownSet { Set = "jpark_115hc", Folder = "jurassic_park_le", Title = "Jurassic Park LE 1.15.0, custom assets MOD", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4node-LPC1112_101-1_19_0.hex", 0x00008784, 0x30778a56),
				new KnownFile("coil4node-LPC1112_201-1_19_0.hex", 0x00008784, 0x5d4ed878),
				new KnownFile("coil4node-LPC1313-1_19_0.hex", 0x0000f839, 0x4e66d74e),
				new KnownFile("conagent", 0x0003ccac, 0x21e6a76c),
				new KnownFile("game", 0x00678dc0, 0xc6fd2336),
				new KnownFile("hdmi_ws2812node-LPC1313-1_19_0.hex", 0x00009e0c, 0xa4579e73),
				new KnownFile("hdminode-LPC1313-1_19_0.hex", 0x0000b494, 0x43bf4e7e),
				new KnownFile("lcdnode-LPC1113_302-1_19_0.hex", 0x0000bfe5, 0xb99d4913),
				new KnownFile("magsensornode-LPC812-1_19_0.hex", 0x00008784, 0xc9da3b9d),
				new KnownFile("node4-LPC1124_303-1_19_0.hex", 0x00009e0c, 0x8459fbbe),
				new KnownFile("node4-LPC812-1_19_0.hex", 0x00008784, 0xcbb8b4ee),
				new KnownFile("pinnode-LPC1112_101-1_19_0.hex", 0x00008784, 0xec011c79),
				new KnownFile("pinnode-LPC1112_201-1_19_0.hex", 0x00008784, 0xb7855f41),
				new KnownFile("pinnode-LPC1313-1_19_0.hex", 0x0001037d, 0x3b0205a9),
				new KnownFile("tmc2590node-LPC1313-1_19_0.hex", 0x00008784, 0x9d3fff98),
				new KnownFile("tmc5041node-LPC1313-1_19_0.hex", 0x00009e0c, 0xa4168162),
				new KnownFile("ws2812node-LPC1313-1_19_0.hex", 0x00009e0c, 0x90ba5b44) }) },
			new KnownSet { Set = "jpark_116", Folder = "jurassic_park_pro", Title = "Jurassic Park Pro 1.16.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "jpark_105e", Folder = "jurassic_park_the_pin", Title = "Jurassic Park Home Edition 1.05.0", Kernel = new KnownFile("boot/zImage", 0x005c2e70, 0xd1f37fd2), Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "swars_131h", Folder = "star_wars_le", Title = "Star Wars LE 1.31.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "swars_131", Folder = "star_wars_pro", Title = "Star Wars Pro 1.31.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "swars_110e", Folder = "star_wars_elg", Title = "Star Wars Home Edition 1.10.0", Kernel = new KnownFile("boot/zImage", 0x005c2e70, 0xd1f37fd2), Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "beatles_128h", Folder = "beatles", Title = "The Beatles 1.28.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "beatles_129h", Folder = "beatles", Title = "The Beatles 1.29.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "rush_119h", Folder = "rush_le", Title = "Rush LE 1.19.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "rush_119", Folder = "rush_pro", Title = "Rush Pro 1.19.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "munsters_128h", Folder = "munsters_le", Title = "The Munsters LE 1.28.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "munsters_128", Folder = "munsters_pro", Title = "The Munsters Pro 1.28.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "iron_117h", Folder = "iron_maiden_le", Title = "Iron Maiden: Legacy of the Beast LE 1.17.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "iron_118h", Folder = "iron_maiden_le", Title = "Iron Maiden: Legacy of the Beast LE 1.18.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "iron_118", Folder = "iron_maiden_pro", Title = "Iron Maiden: Legacy of the Beast Pro 1.18.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "beastie_116h", Folder = "iron_maiden_le", Title = "Beastie Boys (Iron Maiden: Legacy of the Beast LE 1.16.0 unofficial MOD)", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4node-LPC1112_101-1_19_0.hex", 0x00008784, 0xa5a06d17),
				new KnownFile("coil4node-LPC1112_201-1_19_0.hex", 0x00008784, 0xb2e723c6),
				new KnownFile("coil4node-LPC1313-1_19_0.hex", 0x0000f839, 0x4dd91f8c),
				new KnownFile("conagent", 0x0003ccac, 0x9c00ff1e),
				new KnownFile("game", 0x00567b00, 0xf68e858f),
				new KnownFile("hdmi_ws2812node-LPC1313-1_19_0.hex", 0x00009e0c, 0x58ff2acb),
				new KnownFile("hdminode-LPC1313-1_19_0.hex", 0x0000b494, 0xc952289f),
				new KnownFile("lcdnode-LPC1113_302-1_19_0.hex", 0x0000bfe5, 0x0ebf18a9),
				new KnownFile("magsensornode-LPC812-1_19_0.hex", 0x00008784, 0x0da36615),
				new KnownFile("node4-LPC1124_303-1_19_0.hex", 0x00009e0c, 0x53f56022),
				new KnownFile("node4-LPC812-1_19_0.hex", 0x00008784, 0x02990403),
				new KnownFile("pinnode-LPC1112_101-1_19_0.hex", 0x00008784, 0x0b1b98ca),
				new KnownFile("pinnode-LPC1112_201-1_19_0.hex", 0x00008784, 0xd9a44970),
				new KnownFile("pinnode-LPC1313-1_19_0.hex", 0x0001037d, 0x70dab867),
				new KnownFile("tmc2590node-LPC1313-1_19_0.hex", 0x00008784, 0x88b1a848),
				new KnownFile("tmc5041node-LPC1313-1_19_0.hex", 0x00009e0c, 0x66fa9468),
				new KnownFile("ws2812node-LPC1313-1_19_0.hex", 0x00009e0c, 0xde805c5e) }) },
			new KnownSet { Set = "beastie_116", Folder = "iron_maiden_pro", Title = "Beastie Boys (Iron Maiden: Legacy of the Beast Pro 1.16.0 unofficial MOD)", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4node-LPC1112_101-1_19_0.hex", 0x00008784, 0xa5a06d17),
				new KnownFile("coil4node-LPC1112_201-1_19_0.hex", 0x00008784, 0xb2e723c6),
				new KnownFile("coil4node-LPC1313-1_19_0.hex", 0x0000f839, 0x4dd91f8c),
				new KnownFile("conagent", 0x0003ccac, 0x792f512a),
				new KnownFile("game", 0x0054fdd8, 0x684ea005),
				new KnownFile("hdmi_ws2812node-LPC1313-1_19_0.hex", 0x00009e0c, 0x58ff2acb),
				new KnownFile("hdminode-LPC1313-1_19_0.hex", 0x0000b494, 0xc952289f),
				new KnownFile("lcdnode-LPC1113_302-1_19_0.hex", 0x0000bfe5, 0x0ebf18a9),
				new KnownFile("magsensornode-LPC812-1_19_0.hex", 0x00008784, 0x0da36615),
				new KnownFile("node4-LPC1124_303-1_19_0.hex", 0x00009e0c, 0x53f56022),
				new KnownFile("node4-LPC812-1_19_0.hex", 0x00008784, 0x02990403),
				new KnownFile("pinnode-LPC1112_101-1_19_0.hex", 0x00008784, 0x0b1b98ca),
				new KnownFile("pinnode-LPC1112_201-1_19_0.hex", 0x00008784, 0xd9a44970),
				new KnownFile("pinnode-LPC1313-1_19_0.hex", 0x0001037d, 0x70dab867),
				new KnownFile("tmc2590node-LPC1313-1_19_0.hex", 0x00008784, 0x88b1a848),
				new KnownFile("tmc5041node-LPC1313-1_19_0.hex", 0x00009e0c, 0x66fa9468),
				new KnownFile("ws2812node-LPC1313-1_19_0.hex", 0x00009e0c, 0xde805c5e) }) },
			new KnownSet { Set = "gotg_115h", Folder = "guardians_le", Title = "Guardians of the Galaxy LE 1.15.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "gotg_115", Folder = "guardians", Title = "Guardians of the Galaxy Pro 1.15.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "stle_112h", Folder = "stranger_things_le", Title = "Stranger Things LE 1.12.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "stle_113h", Folder = "stranger_things_le", Title = "Stranger Things LE 1.13.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "stp_113", Folder = "stranger_things", Title = "Stranger Things Pro 1.13.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "ff_104h", Folder = "foo_fighters_le", Title = "Foo Fighters LE 1.04.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "ff_104", Folder = "foo_fighters_pro", Title = "Foo Fighters Pro 1.04.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "ff_105h", Folder = "foo_fighters_le", Title = "Foo Fighters LE 1.05.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "ff_105", Folder = "foo_fighters_pro", Title = "Foo Fighters Pro 1.05.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "ff_106h", Folder = "foo_fighters_le", Title = "Foo Fighters LE 1.06.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_44_0.hex", 0x00010ec1, 0x3e5b8970),
				new KnownFile("coil4node-LPC1112_101-1_44_0.hex", 0x00008784, 0x8719ea35),
				new KnownFile("coil4node-LPC1112_201-1_44_0.hex", 0x00008784, 0x5c748a39),
				new KnownFile("coil4node-LPC1313-1_44_0.hex", 0x00010ec1, 0x34e3eb12),
				new KnownFile("conagent", 0x0003e9cc, 0x8aee078b),
				new KnownFile("game", 0x03bf778c, 0x15798314),
				new KnownFile("hdmi_ws2812node-LPC1313-1_44_0.hex", 0x00009e0c, 0x2a21228e),
				new KnownFile("hdminode-LPC1313-1_44_0.hex", 0x000092c8, 0x93322396),
				new KnownFile("lcdnode-LPC1113_302-1_44_0.hex", 0x0000bfe5, 0x0ac48dcb),
				new KnownFile("magsensornode-LPC812-1_44_0.hex", 0x00008784, 0x793ec783),
				new KnownFile("node4-LPC1124_303-1_44_0.hex", 0x00009e0c, 0xcf60013b),
				new KnownFile("node4-LPC812-1_44_0.hex", 0x00008784, 0x33d554e9),
				new KnownFile("pinnode-LPC1112_101-1_44_0.hex", 0x00008784, 0x0f23fada),
				new KnownFile("pinnode-LPC1112_201-1_44_0.hex", 0x00008784, 0x5992f694),
				new KnownFile("pinnode-LPC1313-1_44_0.hex", 0x00011a12, 0xf12a1107),
				new KnownFile("tmc2590node-LPC1313-1_44_0.hex", 0x000092c8, 0x061f8e1a),
				new KnownFile("tmc5041node-LPC1313-1_44_0.hex", 0x0000a950, 0xa8d0e235),
				new KnownFile("ws2812node-LPC1313-1_44_0.hex", 0x00009e0c, 0xb694fd76),
				new KnownFile("ws2812pinnode-LPC1313-1_44_0.hex", 0x0000cb29, 0x7206542e) }) },
			new KnownSet { Set = "ff_106", Folder = "foo_fighters_pro", Title = "Foo Fighters Pro 1.06.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
				new KnownFile("coil4_lednode-LPC1313-1_44_0.hex", 0x00010ec1, 0x3e5b8970),
				new KnownFile("coil4node-LPC1112_101-1_44_0.hex", 0x00008784, 0x8719ea35),
				new KnownFile("coil4node-LPC1112_201-1_44_0.hex", 0x00008784, 0x5c748a39),
				new KnownFile("coil4node-LPC1313-1_44_0.hex", 0x00010ec1, 0x34e3eb12),
				new KnownFile("conagent", 0x0003e9cc, 0x98a220b3),
				new KnownFile("game", 0x03be6ff4, 0x50869fe0),
				new KnownFile("hdmi_ws2812node-LPC1313-1_44_0.hex", 0x00009e0c, 0x2a21228e),
				new KnownFile("hdminode-LPC1313-1_44_0.hex", 0x000092c8, 0x93322396),
				new KnownFile("lcdnode-LPC1113_302-1_44_0.hex", 0x0000bfe5, 0x0ac48dcb),
				new KnownFile("magsensornode-LPC812-1_44_0.hex", 0x00008784, 0x793ec783),
				new KnownFile("node4-LPC1124_303-1_44_0.hex", 0x00009e0c, 0xcf60013b),
				new KnownFile("node4-LPC812-1_44_0.hex", 0x00008784, 0x33d554e9),
				new KnownFile("pinnode-LPC1112_101-1_44_0.hex", 0x00008784, 0x0f23fada),
				new KnownFile("pinnode-LPC1112_201-1_44_0.hex", 0x00008784, 0x5992f694),
				new KnownFile("pinnode-LPC1313-1_44_0.hex", 0x00011a12, 0xf12a1107),
				new KnownFile("tmc2590node-LPC1313-1_44_0.hex", 0x000092c8, 0x061f8e1a),
				new KnownFile("tmc5041node-LPC1313-1_44_0.hex", 0x0000a950, 0xa8d0e235),
				new KnownFile("ws2812node-LPC1313-1_44_0.hex", 0x00009e0c, 0xb694fd76),
				new KnownFile("ws2812pinnode-LPC1313-1_44_0.hex", 0x0000cb29, 0x7206542e) }) },
			new KnownSet { Set = "tmnt_159h", Folder = "turtles_le", Title = "Teenage Mutant Ninja Turtles LE 1.59.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "tmnt_159", Folder = "turtles_pro", Title = "Teenage Mutant Ninja Turtles Pro 1.59.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "godzilla_114h", Folder = "godzilla_le", Title = "Godzilla LE 1.14.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "godzilla_115h", Folder = "godzilla_le", Title = "Godzilla LE 1.15.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "godzilla_116h", Folder = "godzilla_le", Title = "Godzilla LE 1.16.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "godzilla_117h", Folder = "godzilla_le", Title = "Godzilla LE 1.17.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "godzilla_116", Folder = "godzilla_pro", Title = "Godzilla Pro 1.16.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "godzilla_117", Folder = "godzilla_pro", Title = "Godzilla Pro 1.17.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "mtlr_104h", Folder = "metallica_spike", Title = "Metallica Remastered LE 1.04.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "mtlr_105h", Folder = "metallica_spike", Title = "Metallica Remastered LE 1.05.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "bm66_113h", Folder = "batman", Title = "Batman 66 LE 1.13.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "bm66_114h", Folder = "batman", Title = "Batman 66 LE 1.14.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "aiq_110h", Folder = "avengers_infinity_le", Title = "Avengers: Infinity Quest LE 1.10.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "aiq_112h", Folder = "avengers_infinity_le", Title = "Avengers: Infinity Quest LE 1.12.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "aiq_112", Folder = "avengers_infinity_pro", Title = "Avengers: Infinity Quest Pro 1.12.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "jw_102h", Folder = "john_wick_le", Title = "John Wick LE 1.02.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "jw_102", Folder = "john_wick_pro", Title = "John Wick Pro 1.02.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "bksor_119h", Folder = "sword_of_rage_le", Title = "Black Knight: Sword of Rage LE 1.19.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "bksor_119", Folder = "sword_of_rage_pro", Title = "Black Knight: Sword of Rage Pro 1.19.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "ehoh_113h", Folder = "elvira3", Title = "Elvira's House of Horrors LE 1.13.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "jaws_102h", Folder = "jaws_le", Title = "JAWS LE 1.02.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "jaws_102", Folder = "jaws_pro", Title = "JAWS Pro 1.02.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "lz_122h", Folder = "led_zeppelin_le", Title = "Led Zeppelin LE 1.22.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "lz_122", Folder = "led_zeppelin_pro", Title = "Led Zeppelin Pro 1.22.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "mando_145h", Folder = "mando_le", Title = "The Mandalorian LE 1.45.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "mando_145", Folder = "mando_pro", Title = "The Mandalorian Pro 1.45.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "uxm_098h", Folder = "uncanny_xmen_le", Title = "The Uncanny X-Men LE 0.98.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "uxm_098hc", Folder = "uncanny_xmen_le", Title = "The Uncanny X-Men LE 0.98.0, Animated Series MOD", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "uxm_098", Folder = "uncanny_xmen_pro", Title = "The Uncanny X-Men Pro 0.98.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "uxm_098c", Folder = "uncanny_xmen_pro", Title = "The Uncanny X-Men Pro 0.98.0, Animated Series MOD", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "venom_107h", Folder = "venom_le", Title = "Venom LE 1.07.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
			new KnownSet { Set = "venom_107", Folder = "venom_pro", Title = "Venom Pro 1.07.0", Kernel = Kernel2021, Roms = WithRoot(new KnownFile[] {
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
	}

	// The disk image as a stream read front to back; a pass opens it anew
	public class ImageSource
	{
		readonly string m_path;
		readonly bool m_zipped;
		public long Length;
		public string EntryName;

		public ImageSource(string path)
		{
			m_path = path;
			m_zipped = path.EndsWith(".zip", StringComparison.OrdinalIgnoreCase);
			if (!m_zipped) { Length = new FileInfo(path).Length; EntryName = Path.GetFileName(path); return; }
			using (var zip = new ZipArchive(File.OpenRead(path), ZipArchiveMode.Read))
			{
				ZipArchiveEntry best = null;
				foreach (var e in zip.Entries) if (best == null || e.Length > best.Length) best = e;
				if (best == null) throw new Exception("The zip file is empty.");
				Length = best.Length;
				EntryName = best.FullName;
			}
		}

		public ForwardReader Open()
		{
			if (!m_zipped) return new ForwardReader(File.OpenRead(m_path), null, true);
			var zip = new ZipArchive(File.OpenRead(m_path), ZipArchiveMode.Read);
			return new ForwardReader(zip.GetEntry(EntryName).Open(), zip, false);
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
	}

	// A file of the set: where its bytes are in the image ({ image offset, length, offset in the
	// file }; what no run covers reads as zeros) and where they go in the zip
	public class FoundFile { public string Name; public long Size; public List<long[]> Runs; public long DataOffset; public uint Crc; }

	public class Builder
	{
		public Action<string> Log = delegate { };
		public Action<string, double> Progress = delegate { };
		public volatile bool Cancel;

		class Request { public long Offset; public int Length; public Action<byte[]> Done; }
		class Entry { public string Name; public uint Inode; }
		class ExtFs
		{
			public long Start; public int BlockSize, InodeSize, DescSize; public uint FirstDataBlock, InodesPerGroup, BlocksPerGroup, Groups;
			public bool FileType, GroupCsum;
			public readonly Dictionary<uint, byte[]> Inodes = new Dictionary<uint, byte[]>();
			public readonly Dictionary<uint, List<Entry>> Dirs = new Dictionary<uint, List<Entry>>();
			public int Loading;
		}

		readonly List<Request> m_pending = new List<Request>();
		readonly List<ExtFs> m_ext = new List<ExtFs>();
		readonly List<long> m_logical = new List<long>(); // extended partitions, read only when the primary ones hold no game folder
		ImageSource m_image;
		string m_folder;
		readonly List<FoundFile> m_files = new List<FoundFile>();   // the game folder's, in the order make_romset.py lists them
		readonly Dictionary<string, FoundFile> m_root = new Dictionary<string, FoundFile>();
		FoundFile m_kernel;
		bool m_rootSeen;

		static uint U32(byte[] d, int o) { return BitConverter.ToUInt32(d, o); }
		static ushort U16(byte[] d, int o) { return BitConverter.ToUInt16(d, o); }

		void Want(long offset, int length, Action<byte[]> done) { m_pending.Add(new Request { Offset = offset, Length = length, Done = done }); }

		// Runs the queued reads, as many forward passes as their order needs. The image is read in
		// aligned windows, which stay cached: a read that lands in one already seen (the next inode
		// in the same table block, say) is served at once instead of waiting for another pass
		const int Window = 1 << 16;
		readonly Dictionary<long, byte[]> m_windows = new Dictionary<long, byte[]>();
		int m_pass;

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
			while (m_pending.Count > 0)
			{
				if (++m_pass > 12) throw new Exception("The image's file systems need too many passes to read");
				string stage = "Reading the card's file systems (pass " + m_pass + ")";
				Progress(stage, -1);
				using (var r = m_image.Open())
				{
					while (true)
					{
						if (Cancel) throw new OperationCanceledException();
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
						if (next.Offset + next.Length > m_image.Length) { m_pending.Remove(next); continue; } // past the end: a damaged file system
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
		}

		// A long skip through the stream, with progress
		void Advance(ForwardReader r, long offset, string stage, long end)
		{
			while (r.Position < offset)
			{
				if (Cancel) throw new OperationCanceledException();
				r.SkipTo(Math.Min(offset, r.Position + (64 << 20)));
				Progress(stage, Math.Min(1.0, (double)r.Position / Math.Max(1, end)));
			}
		}

		// ---------------------------------------------------------------- partitions
		void ReadMbr(byte[] mbr)
		{
			if (mbr[510] != 0x55 || mbr[511] != 0xAA) throw new Exception("This is not a Spike 2 SD-card image (no partition table).");
			for (int i = 0; i < 4; i++)
			{
				int e = 446 + 16 * i;
				byte type = mbr[e + 4];
				long lba = U32(mbr, e + 8);
				if (type == 0x83) AddExt(lba);
				else if (type == 0x01 || type == 0x04 || type == 0x06 || type == 0x0B || type == 0x0C || type == 0x0E) AddFat(lba);
				else if (type == 0x05 || type == 0x0F) m_logical.Add(lba);
			}
		}

		void ReadEbr(long extStart, long ebr)
		{
			Want(ebr * 512, 512, delegate(byte[] d) {
				if (d[510] != 0x55 || d[511] != 0xAA) return;
				if (d[446 + 4] == 0x83) AddExt(ebr + U32(d, 446 + 8));
				byte next = d[462 + 4];
				if (next == 0x05 || next == 0x0F) ReadEbr(extStart, extStart + U32(d, 462 + 8));
			});
		}

		// ---------------------------------------------------------------- the boot partition (FAT)
		// The kernel, zImage, in the root directory
		void AddFat(long lba)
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
					Func<long, long> next = delegate(long c) {
						if (bits == 12) { int v = U16(fat, (int)(c + c / 2)); v = (c & 1) != 0 ? v >> 4 : v & 0xFFF; return v >= 0xFF8 ? -1 : v; }
						if (bits == 16) { int v = U16(fat, (int)(2 * c)); return v >= 0xFFF8 ? -1 : v; }
						long w = U32(fat, (int)(4 * c)) & 0x0FFFFFFF; return w >= 0x0FFFFFF8 ? -1 : w;
					};
					Func<long, long> clusterAt = delegate(long c) { return start + (dataSector + (c - 2) * spc) * bps; };
					Action<byte[]> scan = delegate(byte[] dir) {
						for (int o = 0; o + 32 <= dir.Length; o += 32)
						{
							if (dir[o] == 0) break;
							if (dir[o] == 0xE5 || (dir[o + 11] & 0x18) != 0) continue; // deleted, long-name part, volume label, directory
							if (Encoding.ASCII.GetString(dir, o, 11) != "ZIMAGE     " || m_kernel != null) continue;
							var k = new FoundFile { Name = "boot/zImage", Size = U32(dir, o + 28), Runs = new List<long[]>() };
							long c = U16(dir, o + 26) | (bits == 32 ? (long)U16(dir, o + 20) << 16 : 0);
							for (long at = 0; at < k.Size && c >= 2; at += clusterBytes, c = next(c))
								AddRun(k.Runs, clusterAt(c), Math.Min(clusterBytes, k.Size - at), at);
							m_kernel = k;
						}
					};
					if (bits != 32) { Want(start + (reserved + fats * fatSectors) * bps, (int)(rootSectors * bps), scan); return; }
					for (long c = U32(bs, 44), n = 0; c >= 2 && n < 4096; c = next(c), n++) Want(clusterAt(c), clusterBytes, scan);
				});
			});
		}

		// A run of a file, joined to the one before when it continues it in the image
		static void AddRun(List<long[]> runs, long imageAt, long length, long fileAt)
		{
			if (length <= 0) return;
			if (runs.Count > 0)
			{
				var last = runs[runs.Count - 1];
				if (last[0] + last[1] == imageAt && last[2] + last[1] == fileAt) { last[1] += length; return; }
			}
			runs.Add(new long[] { imageAt, length, fileAt });
		}

		// ---------------------------------------------------------------- ext2/ext3/ext4
		// A partition is read whole up front: every inode in use (from the inode tables, through the
		// bitmaps), then every directory. Paths are then looked up in memory, and an ext4 card's
		// deep directory tree costs no extra pass per level
		void AddExt(long lba)
		{
			long start = lba * 512;
			Want(start + 1024, 1024, delegate(byte[] sb) {
				if (U16(sb, 56) != 0xEF53) return;
				uint incompat = U32(sb, 96);
				// filetype, needs recovery, extents, 64bit, mmp, flex_bg, csum_seed
				const uint readable = 0x2 | 0x4 | 0x40 | 0x80 | 0x100 | 0x200 | 0x2000;
				if ((incompat & ~readable) != 0) { Log("A partition uses ext4 features this script does not read (0x" + (incompat & ~readable).ToString("x") + "); skipped."); return; }
				var p = new ExtFs();
				p.Start = start;
				p.BlockSize = 1024 << (int)U32(sb, 24);
				p.FirstDataBlock = U32(sb, 20);
				p.BlocksPerGroup = U32(sb, 32);
				p.InodesPerGroup = U32(sb, 40);
				p.InodeSize = U32(sb, 76) >= 1 ? U16(sb, 88) : 128;
				p.DescSize = (incompat & 0x80) != 0 ? Math.Max(32, (int)U16(sb, 254)) : 32;
				p.FileType = (incompat & 0x2) != 0;
				p.GroupCsum = (U32(sb, 100) & (0x10 | 0x400)) != 0; // gdt_csum or metadata_csum: the uninit flags and unused counts hold
				long blocks = U32(sb, 4) | ((incompat & 0x80) != 0 ? (long)U32(sb, 0x150) << 32 : 0);
				p.Groups = (uint)((blocks - p.FirstDataBlock + p.BlocksPerGroup - 1) / p.BlocksPerGroup);
				m_ext.Add(p);
				int gdtBytes = (int)(p.Groups * p.DescSize);
				Want(start + (long)(p.FirstDataBlock + 1) * p.BlockSize, (gdtBytes + p.BlockSize - 1) / p.BlockSize * p.BlockSize, delegate(byte[] gdt) { ReadInodes(p, gdt); });
			});
		}

		void ReadInodes(ExtFs p, byte[] gdt)
		{
			p.Loading = 1;
			for (uint g = 0; g < p.Groups; g++)
			{
				int d = (int)g * p.DescSize;
				bool wide = p.DescSize >= 64;
				long bitmap = U32(gdt, d + 4) | (wide ? (long)U32(gdt, d + 0x24) << 32 : 0);
				long table = U32(gdt, d + 8) | (wide ? (long)U32(gdt, d + 0x28) << 32 : 0);
				if (p.GroupCsum && (U16(gdt, d + 18) & 1) != 0) continue; // INODE_UNINIT: none in use
				uint unused = p.GroupCsum ? U16(gdt, d + 28) | (wide ? (uint)U16(gdt, d + 0x32) << 16 : 0) : 0;
				uint used = unused < p.InodesPerGroup ? p.InodesPerGroup - unused : 0;
				if (used == 0) continue;
				uint group = g;
				byte[] bm = null, tb = null;
				Action take = delegate {
					for (uint i = 0; i < used; i++)
					{
						if ((bm[i >> 3] >> (int)(i & 7) & 1) == 0) continue;
						var inode = new byte[Math.Min(p.InodeSize, 160)];
						Array.Copy(tb, (int)i * p.InodeSize, inode, 0, inode.Length);
						p.Inodes[group * p.InodesPerGroup + i + 1] = inode;
					}
					if (--p.Loading == 0) ReadDirs(p);
				};
				p.Loading++;
				Want(p.Start + bitmap * p.BlockSize, (int)((used + 7) / 8), delegate(byte[] b) { bm = b; if (tb != null) take(); });
				Want(p.Start + table * p.BlockSize, (int)used * p.InodeSize, delegate(byte[] t) { tb = t; if (bm != null) take(); });
			}
			if (--p.Loading == 0) ReadDirs(p);
		}

		static bool IsDir(byte[] inode) { return (U16(inode, 0) & 0xF000) == 0x4000; }
		static bool IsFile(byte[] inode) { return (U16(inode, 0) & 0xF000) == 0x8000; }
		static bool IsLink(byte[] inode) { return (U16(inode, 0) & 0xF000) == 0xA000; }
		static long SizeOf(byte[] inode) { long s = U32(inode, 4); if (IsFile(inode)) s |= (long)U32(inode, 108) << 32; return s; }

		void ReadDirs(ExtFs p)
		{
			p.Loading = 1;
			foreach (var kv in p.Inodes)
			{
				if (!IsDir(kv.Value) || U16(kv.Value, 26) == 0) continue;
				uint n = kv.Key;
				p.Loading++;
				ReadWhole(p, kv.Value, delegate(byte[] data) {
					if (data != null) p.Dirs[n] = ParseDir(p, data);
					if (--p.Loading == 0) Listed(p);
				});
			}
			if (--p.Loading == 0) Listed(p);
		}

		List<Entry> ParseDir(ExtFs p, byte[] data)
		{
			var entries = new List<Entry>();
			for (int b = 0; b + p.BlockSize <= data.Length; b += p.BlockSize)
				for (int o = b; o + 8 <= b + p.BlockSize; )
				{
					uint child = U32(data, o);
					int rec = U16(data, o + 4);
					int nl = p.FileType ? data[o + 6] : U16(data, o + 6);
					if (rec < 8 || o + rec > b + p.BlockSize) break;
					if (child != 0 && nl > 0 && 8 + nl <= rec) entries.Add(new Entry { Name = Encoding.UTF8.GetString(data, o + 8, nl), Inode = child });
					o += rec;
				}
			return entries;
		}

		// The image runs of a file (null when its block map cannot be read)
		void MapFile(ExtFs p, byte[] inode, Action<List<long[]>> done)
		{
			long size = SizeOf(inode);
			var blocks = new List<long[]>(); // file block, image block, count
			int outstanding = 1;
			bool bad = false;
			Action finish = delegate {
				if (--outstanding > 0) return;
				if (bad) { done(null); return; }
				blocks.Sort(delegate(long[] a, long[] b) { return a[0].CompareTo(b[0]); });
				var runs = new List<long[]>();
				foreach (var x in blocks)
				{
					long at = x[0] * p.BlockSize;
					if (at < size) AddRun(runs, p.Start + x[1] * p.BlockSize, Math.Min(x[2] * p.BlockSize, size - at), at);
				}
				done(runs);
			};
			if ((U32(inode, 32) & 0x80000) != 0)
			{
				// ext4 extents: a tree of 12-byte entries under a 12-byte header
				Action<byte[], int> walk = null;
				walk = delegate(byte[] node, int at) {
					if (U16(node, at) != 0xF30A) { bad = true; return; }
					int n = U16(node, at + 2), depth = U16(node, at + 6);
					for (int k = 0; k < n; k++)
					{
						int e = at + 12 + 12 * k;
						if (e + 12 > node.Length) { bad = true; return; }
						if (depth == 0)
						{
							long len = U16(node, e + 4);
							if (len > 32768) continue; // uninitialized: reads as zeros
							blocks.Add(new long[] { U32(node, e), U32(node, e + 8) | (long)U16(node, e + 6) << 32, len });
							continue;
						}
						long child = U32(node, e + 4) | (long)U16(node, e + 8) << 32;
						outstanding++;
						Want(p.Start + child * p.BlockSize, p.BlockSize, delegate(byte[] d) { walk(d, 0); finish(); });
					}
				};
				walk(inode, 40);
				finish();
				return;
			}
			// ext2/ext3: twelve direct blocks, then single, double and triple indirect ones
			long count = (size + p.BlockSize - 1) / p.BlockSize;
			int per = p.BlockSize / 4;
			Action<long, long> direct = delegate(long fileBlock, long block) { if (block != 0 && fileBlock < count) blocks.Add(new long[] { fileBlock, block, 1 }); };
			Action<uint, long, int> indirect = null;
			indirect = delegate(uint block, long first, int depth) {
				if (block == 0 || first >= count) return;
				outstanding++;
				Want(p.Start + (long)block * p.BlockSize, p.BlockSize, delegate(byte[] d) {
					long span = 1; for (int k = 1; k < depth; k++) span *= per;
					for (int k = 0; k < per; k++)
					{
						long at = first + k * span;
						if (at >= count) break;
						if (depth == 1) direct(at, U32(d, 4 * k)); else indirect(U32(d, 4 * k), at, depth - 1);
					}
					finish();
				});
			};
			for (int k = 0; k < 12; k++) direct(k, U32(inode, 40 + 4 * k));
			indirect(U32(inode, 40 + 48), 12, 1);
			indirect(U32(inode, 40 + 52), 12 + per, 2);
			indirect(U32(inode, 40 + 56), 12 + per + (long)per * per, 3);
			finish();
		}

		// A small file's bytes (a directory, a symlink's target)
		void ReadWhole(ExtFs p, byte[] inode, Action<byte[]> done)
		{
			MapFile(p, inode, delegate(List<long[]> runs) {
				if (runs == null || SizeOf(inode) > (16 << 20)) { done(null); return; }
				var data = new byte[SizeOf(inode)];
				int left = runs.Count + 1;
				foreach (var run in runs)
				{
					var r = run;
					Want(r[0], (int)r[1], delegate(byte[] d) { Array.Copy(d, 0, data, r[2], d.Length); if (--left == 0) done(data); });
				}
				if (--left == 0) done(data);
			});
		}

		List<Entry> DirOf(ExtFs p, uint n) { List<Entry> e; return p.Dirs.TryGetValue(n, out e) ? e : new List<Entry>(); }
		static uint Find(List<Entry> dir, string name) { foreach (var e in dir) if (e.Name == name) return e.Inode; return 0; }

		// A partition read: the root partition gives the root files, the games partition the game folder
		void Listed(ExtFs p)
		{
			var top = DirOf(p, 2);
			if (!m_rootSeen && Find(top, "lib") != 0 && Find(top, "etc") != 0 && Find(top, "usr") != 0)
			{
				m_rootSeen = true;
				foreach (var name in KnownSet.AllRootFiles())
				{
					string rom = name;
					Resolve(p, rom.Substring(4), 0, delegate(uint n) {
						byte[] inode;
						if (n == 0 || !p.Inodes.TryGetValue(n, out inode) || !IsFile(inode)) return;
						var f = new FoundFile { Name = rom, Size = SizeOf(inode) };
						m_root[rom] = f;
						MapFile(p, inode, delegate(List<long[]> runs) { f.Runs = runs; });
					});
				}
			}
			// The game folder is the partition's directory that holds "game" and "image.bin"
			foreach (var e in top)
			{
				byte[] inode;
				if (e.Name == "." || e.Name == ".." || !p.Inodes.TryGetValue(e.Inode, out inode) || !IsDir(inode)) continue;
				var dir = DirOf(p, e.Inode);
				if (Find(dir, "game") == 0 || Find(dir, "image.bin") == 0) continue;
				if (m_folder != null) { Log("Another game folder, /" + e.Name + ", is left out."); continue; }
				m_folder = e.Name;
				AddTree(p, e.Inode, "", new HashSet<uint>());
				Log("Game folder: /" + e.Name + " (" + m_files.Count + " files)");
			}
		}

		// Every regular file under a directory, as os.walk lists them: a directory's own files by
		// name, then its subdirectories by name
		void AddTree(ExtFs p, uint dirNode, string prefix, HashSet<uint> seen)
		{
			if (!seen.Add(dirNode)) return;
			var entries = new List<Entry>(DirOf(p, dirNode));
			entries.Sort(delegate(Entry a, Entry b) { return string.CompareOrdinal(a.Name, b.Name); });
			var subdirs = new List<Entry>();
			foreach (var e in entries)
			{
				byte[] inode;
				if (e.Name == "." || e.Name == ".." || !p.Inodes.TryGetValue(e.Inode, out inode)) continue;
				if (IsDir(inode)) { subdirs.Add(e); continue; }
				if (IsLink(inode)) { Log("Left out the symbolic link " + prefix + e.Name); continue; }
				if (!IsFile(inode)) continue;
				var f = new FoundFile { Name = prefix + e.Name, Size = SizeOf(inode) };
				m_files.Add(f);
				MapFile(p, inode, delegate(List<long[]> runs) { f.Runs = runs; });
			}
			foreach (var e in subdirs) AddTree(p, e.Inode, prefix + e.Name + "/", seen);
		}

		// A path's inode, through the image's symbolic links (0 when it is not there)
		void Resolve(ExtFs p, string path, int links, Action<uint> done)
		{
			var parts = new List<string>(path.Split(new char[] { '/' }, StringSplitOptions.RemoveEmptyEntries));
			var trail = new List<uint> { 2 }; // the directories walked through, the root first
			for (int i = 0; i < parts.Count; i++)
			{
				string part = parts[i];
				if (part == ".") continue;
				if (part == "..") { if (trail.Count > 1) trail.RemoveAt(trail.Count - 1); continue; }
				uint n = Find(DirOf(p, trail[trail.Count - 1]), part);
				byte[] inode;
				if (n == 0 || !p.Inodes.TryGetValue(n, out inode)) { done(0); return; }
				if (IsLink(inode))
				{
					if (links >= 16) { done(0); return; }
					string here = DirPath(p, trail), rest = string.Join("/", parts.GetRange(i + 1, parts.Count - i - 1).ToArray());
					Action<string> follow = delegate(string target) {
						if (target == null) { done(0); return; }
						Resolve(p, (target.StartsWith("/") ? target : here + "/" + target) + "/" + rest, links + 1, done);
					};
					// a target under 60 bytes is in the inode itself (no data block but an extended attribute block)
					long size = SizeOf(inode), attrBlocks = U32(inode, 104) != 0 ? p.BlockSize / 512 : 0;
					if (size < 60 && (U32(inode, 32) & 0x80000) == 0 && U32(inode, 28) == attrBlocks) follow(Encoding.UTF8.GetString(inode, 40, (int)size));
					else ReadWhole(p, inode, delegate(byte[] d) { follow(d == null ? null : Encoding.UTF8.GetString(d)); });
					return;
				}
				trail.Add(n);
			}
			done(trail[trail.Count - 1]);
		}

		// The path of the directory at the end of a trail, from the names its parents give it
		string DirPath(ExtFs p, List<uint> trail)
		{
			var sb = new StringBuilder();
			for (int i = 1; i < trail.Count; i++)
				foreach (var e in DirOf(p, trail[i - 1]))
					if (e.Inode == trail[i] && e.Name != "." && e.Name != "..") { sb.Append('/').Append(e.Name); break; }
			return sb.ToString();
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

		// Copies every run to its place in the zip, in one pass through the image. Runs that share
		// bytes of the image (hard links) are filled from the same read
		void CopyRuns(FileStream output, List<long[]> runs, long total)
		{
			runs.Sort(delegate(long[] a, long[] b) { return a[0].CompareTo(b[0]); });
			var buf = new byte[1 << 20];
			var active = new List<long[]>();
			long copied = 0;
			int next = 0;
			using (var reader = m_image.Open())
				while (next < runs.Count || active.Count > 0)
				{
					if (Cancel) throw new OperationCanceledException();
					if (active.Count == 0) reader.SkipTo(Math.Max(reader.Position, runs[next][0]));
					long at = reader.Position;
					while (next < runs.Count && runs[next][0] <= at) active.Add(runs[next++]);
					long end = at + buf.Length, reach = at;
					foreach (var r in active) reach = Math.Max(reach, r[0] + r[1]);
					end = Math.Min(end, reach);
					if (next < runs.Count) end = Math.Min(end, Math.Max(at + 1, runs[next][0]));
					int n = (int)(end - at);
					reader.ReadExactly(buf, 0, n);
					foreach (var r in active)
					{
						long upto = Math.Min(end, r[0] + r[1]);
						if (upto <= at) continue;
						output.Seek(r[2] + (at - r[0]), SeekOrigin.Begin);
						output.Write(buf, 0, (int)(upto - at));
						copied += upto - at;
					}
					active.RemoveAll(delegate(long[] r) { return r[0] + r[1] <= end; });
					Progress("Copying the game files", (double)copied / Math.Max(1, total));
				}
		}

		// ---------------------------------------------------------------- the whole job
		public string Build(string imagePath, string outDir)
		{
			m_image = new ImageSource(imagePath);
			Log("Image: " + Path.GetFileName(imagePath) + (m_image.EntryName != Path.GetFileName(imagePath) ? " (" + m_image.EntryName + ", " : " (") + (m_image.Length / 1048576) + " MB)");
			Want(0, 512, ReadMbr);
			RunMetadataPasses();
			if (m_folder == null && m_logical.Count > 0)
			{
				foreach (long lba in m_logical) ReadEbr(lba, lba);
				RunMetadataPasses();
			}
			m_windows.Clear();
			if (m_folder == null) throw new Exception("No game folder found in the image. Is this a Stern Spike 2 SD-card image?");
			foreach (var f in m_files) if (f.Runs == null) throw new Exception("Could not map " + f.Name);
			if (!m_rootSeen) throw new Exception("No root partition found in the image.");

			// Which set: the known set from this folder whose ROM sizes match
			KnownSet set = null;
			foreach (var k in KnownSet.All)
			{
				if (k.Folder != m_folder) continue;
				bool all = true;
				foreach (var kf in k.Roms)
				{
					FoundFile f;
					if (kf.Name.StartsWith("root/")) m_root.TryGetValue(kf.Name, out f); else f = m_files.Find(delegate(FoundFile x) { return x.Name == kf.Name; });
					if (f == null || f.Size != kf.Size) { all = false; break; }
				}
				if (all) { set = k; break; }
			}
			string setName = set != null ? set.Set : m_folder;
			Log(set != null ? "Set: " + set.Set + " - " + set.Title : "This code version has no PinMAME set yet; the zip is named after its folder.");

			// The set: the game folder, the root partition's files, the kernel
			var files = new List<FoundFile>(m_files);
			foreach (var name in KnownSet.AllRootFiles())
			{
				if (set != null && Array.Find(set.Roms, delegate(KnownFile x) { return x.Name == name; }) == null) continue;
				FoundFile f;
				if (!m_root.TryGetValue(name, out f)) { if (set != null) throw new Exception("The root partition has no /" + name.Substring(5)); continue; }
				if (f.Runs == null) throw new Exception("Could not map " + name);
				files.Add(f);
			}
			if (m_kernel != null) files.Add(m_kernel);
			else Log("The boot partition has no zImage: the game will show \"Game validation error\" after a few idle minutes.");
			var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
			foreach (var f in files)
			{
				if (!names.Add(f.Name)) throw new Exception("Two files have the same name, " + f.Name); // PinMAME matches names in a zip ignoring case
				if (f.Size >= uint.MaxValue) throw new Exception(f.Name + " is over 4 GB");
			}

			// Lay the zip out, then copy every file's runs to their place in one pass
			Directory.CreateDirectory(outDir);
			string target = Path.Combine(outDir, setName + ".zip");
			string partial = target + ".partial";
			long pos = 0, total = 0;
			foreach (var f in files) { f.DataOffset = pos + 30 + Encoding.UTF8.GetByteCount(f.Name); pos = f.DataOffset + f.Size; total += f.Size; }
			long directoryAt = pos;
			try
			{
				var drive = new DriveInfo(Path.GetPathRoot(Path.GetFullPath(outDir)));
				if (drive.AvailableFreeSpace < directoryAt + (1 << 20)) throw new Exception("The set needs " + (directoryAt >> 20) + " MB; " + drive.Name + " has " + (drive.AvailableFreeSpace >> 20) + " MB free.");
			}
			catch (ArgumentException) { } // a network path: no free space to check

			var runs = new List<long[]>(); // image offset, length, zip offset
			foreach (var f in files) foreach (var r in f.Runs) runs.Add(new long[] { r[0], r[1], f.DataOffset + r[2] });
			try
			{
				using (var output = new FileStream(partial, FileMode.Create, FileAccess.ReadWrite, FileShare.None, 1 << 20))
				{
					output.SetLength(directoryAt);
					CopyRuns(output, runs, total);

					// CRCs from what landed in the zip, checked against the set
					bool ok = true;
					long checkedBytes = 0;
					var buf = new byte[1 << 20];
					foreach (var f in files)
					{
						output.Seek(f.DataOffset, SeekOrigin.Begin);
						uint crc = 0;
						for (long left = f.Size; left > 0; )
						{
							if (Cancel) throw new OperationCanceledException();
							int n = output.Read(buf, 0, (int)Math.Min(buf.Length, left));
							if (n <= 0) throw new EndOfStreamException();
							crc = Crc(crc, buf, 0, n);
							left -= n; checkedBytes += n;
							Progress("Checking the files", (double)checkedBytes / Math.Max(1, total));
						}
						f.Crc = crc;
						if (set == null) continue;
						var kf = f == m_kernel ? set.Kernel : Array.Find(set.Roms, delegate(KnownFile x) { return x.Name == f.Name; });
						if (kf == null || kf.Crc == crc) continue;
						if (f == m_kernel) { Log("Note: the kernel (zImage) is " + crc.ToString("x8") + ", not the " + kf.Crc.ToString("x8") + " the set was made with. The set still runs."); continue; }
						ok = false;
						Log("CRC MISMATCH: " + f.Name + " is " + crc.ToString("x8") + ", the set needs " + kf.Crc.ToString("x8"));
					}

					// Headers and the central directory; ZIP64 fields where an offset passes 4 GB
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
						Array.Copy(lh, 8, ch, 10, 26 - 8 + 2); // method .. name length: the same fields as the local header
						PutU16(ch, 30, far ? 12 : 0); PutU16(ch, 32, 0); PutU16(ch, 34, 0); PutU16(ch, 36, 0); PutU32(ch, 38, 0);
						PutU32(ch, 42, far ? uint.MaxValue : (uint)headerAt);
						Array.Copy(name, 0, ch, 46, name.Length);
						if (far) { PutU16(ch, 46 + name.Length, 1); PutU16(ch, 48 + name.Length, 8); PutU64(ch, 50 + name.Length, headerAt); }
						central.Write(ch, 0, ch.Length);
					}
					output.Seek(directoryAt, SeekOrigin.Begin);
					central.WriteTo(output);
					bool zip64 = directoryAt >= uint.MaxValue || files.Count >= 0xFFFF;
					if (zip64)
					{
						var end64 = new byte[56 + 20];
						PutU32(end64, 0, 0x06064b50); PutU64(end64, 4, 44); PutU16(end64, 12, 45); PutU16(end64, 14, 45);
						PutU64(end64, 24, files.Count); PutU64(end64, 32, files.Count); PutU64(end64, 40, central.Length); PutU64(end64, 48, directoryAt);
						PutU32(end64, 56, 0x07064b50); PutU32(end64, 60, 0); PutU64(end64, 64, directoryAt + central.Length); PutU32(end64, 72, 1);
						output.Write(end64, 0, end64.Length);
					}
					var end = new byte[22];
					PutU32(end, 0, 0x06054b50);
					PutU16(end, 8, Math.Min(files.Count, 0xFFFF)); PutU16(end, 10, Math.Min(files.Count, 0xFFFF));
					PutU32(end, 12, (uint)central.Length); PutU32(end, 16, zip64 ? uint.MaxValue : (uint)directoryAt);
					output.Write(end, 0, end.Length);
					if (!ok) throw new Exception("The files do not match the set. Is the download complete?");
				}
			}
			catch
			{
				try { File.Delete(partial); } catch (IOException) { }
				throw;
			}
			if (File.Exists(target)) File.Delete(target);
			File.Move(partial, target);
			Log("Done: " + target + " (" + (new FileInfo(target).Length / 1048576) + " MB, " + files.Count + " files" + (set != null ? ", all ROM CRCs match" : "") + ")");
			Progress("Done", 1);
			return target;
		}
	}

	// ---------------------------------------------------------------- the window
	public class App : Form
	{
		readonly TextBox m_image = new TextBox(), m_out = new TextBox(), m_log = new TextBox();
		readonly ProgressBar m_bar = new ProgressBar();
		readonly Label m_stage = new Label();
		readonly Button m_build = new Button(), m_close = new Button();
		Builder m_builder;

		public App(string image, string outDir)
		{
			Text = "Spike 2 ROM set builder";
			Font = new Font("Segoe UI", 9.5f);
			ClientSize = new Size(640, 400);
			MinimumSize = new Size(520, 360);
			StartPosition = FormStartPosition.CenterScreen;

			var table = new TableLayoutPanel { Dock = DockStyle.Fill, Padding = new Padding(12), ColumnCount = 3, RowCount = 7 };
			table.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
			table.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
			table.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
			for (int i = 0; i < 5; i++) table.RowStyles.Add(new RowStyle(SizeType.AutoSize));
			table.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
			table.RowStyles.Add(new RowStyle(SizeType.AutoSize));

			var intro = new Label { Text = "Builds the PinMAME ROM set from Stern's SD-card image (.sdcard.raw.zip). Nothing in the image is changed.", AutoSize = true, Margin = new Padding(0, 0, 0, 10) };
			table.Controls.Add(intro, 0, 0); table.SetColumnSpan(intro, 3);

			table.Controls.Add(new Label { Text = "Stern image", AutoSize = true, Anchor = AnchorStyles.Left }, 0, 1);
			m_image.Dock = DockStyle.Fill; m_image.Text = image ?? "";
			table.Controls.Add(m_image, 1, 1);
			var pickImage = new Button { Text = "Browse...", AutoSize = true };
			pickImage.Click += delegate {
				using (var d = new OpenFileDialog { Filter = "Stern SD-card image (*.sdcard.raw.zip;*.sdcard.raw)|*.sdcard.raw.zip;*.sdcard.raw|All files (*.*)|*.*", Title = "Stern image" })
					if (d.ShowDialog(this) == DialogResult.OK) m_image.Text = d.FileName;
			};
			table.Controls.Add(pickImage, 2, 1);

			table.Controls.Add(new Label { Text = "Save the set in", AutoSize = true, Anchor = AnchorStyles.Left }, 0, 2);
			m_out.Dock = DockStyle.Fill; m_out.Text = outDir ?? "";
			table.Controls.Add(m_out, 1, 2);
			var pickOut = new Button { Text = "Browse...", AutoSize = true };
			pickOut.Click += delegate {
				using (var d = new FolderBrowserDialog { Description = "Folder for the ROM set (PinMAME's roms folder)", SelectedPath = m_out.Text })
					if (d.ShowDialog(this) == DialogResult.OK) m_out.Text = d.SelectedPath;
			};
			table.Controls.Add(pickOut, 2, 2);

			m_stage.AutoSize = true; m_stage.Text = "Ready."; m_stage.Margin = new Padding(0, 10, 0, 2);
			table.Controls.Add(m_stage, 0, 3); table.SetColumnSpan(m_stage, 3);
			m_bar.Dock = DockStyle.Fill; m_bar.Maximum = 1000;
			table.Controls.Add(m_bar, 0, 4); table.SetColumnSpan(m_bar, 3);

			m_log.Multiline = true; m_log.ReadOnly = true; m_log.ScrollBars = ScrollBars.Vertical; m_log.Dock = DockStyle.Fill;
			m_log.Font = new Font("Consolas", 9f);
			table.Controls.Add(m_log, 0, 5); table.SetColumnSpan(m_log, 3);

			var buttons = new FlowLayoutPanel { FlowDirection = FlowDirection.RightToLeft, Dock = DockStyle.Fill, AutoSize = true };
			m_close.Text = "Close"; m_close.AutoSize = true; m_close.Click += delegate { if (m_builder != null) m_builder.Cancel = true; else Close(); };
			m_build.Text = "Build ROM set"; m_build.AutoSize = true; m_build.Click += delegate { Start(); };
			buttons.Controls.Add(m_close); buttons.Controls.Add(m_build);
			table.Controls.Add(buttons, 0, 6); table.SetColumnSpan(buttons, 3);
			Controls.Add(table);
			AcceptButton = m_build;
		}

		void Say(string line) { BeginInvoke((Action)delegate { m_log.AppendText(line + Environment.NewLine); }); }

		void Start()
		{
			string image = m_image.Text.Trim().Trim('"'), outDir = m_out.Text.Trim().Trim('"');
			if (!File.Exists(image)) { MessageBox.Show(this, "Choose Stern's .sdcard.raw.zip file first.", Text); return; }
			if (outDir.Length == 0) { MessageBox.Show(this, "Choose a folder for the ROM set.", Text); return; }
			m_build.Enabled = false; m_close.Text = "Cancel"; m_log.Clear();
			m_builder = new Builder();
			m_builder.Log = Say;
			string lastStage = null; int lastValue = -1;
			m_builder.Progress = delegate(string stage, double f) {
				int v = f < 0 ? -1 : (int)(f * 1000);
				if (stage == lastStage && v == lastValue) return;
				lastStage = stage; lastValue = v;
				BeginInvoke((Action)delegate {
					m_stage.Text = stage + (f >= 0 && f < 1 ? string.Format(" ({0:0}%)", f * 100) : "");
					m_bar.Style = f < 0 ? ProgressBarStyle.Marquee : ProgressBarStyle.Continuous;
					if (f >= 0) m_bar.Value = Math.Max(0, Math.Min(1000, v));
				});
			};
			var builder = m_builder;
			var t = new Thread(delegate() {
				string error = null;
				try { builder.Build(image, outDir); }
				catch (OperationCanceledException) { error = "Cancelled."; }
				catch (Exception e) { error = e.Message; }
				BeginInvoke((Action)delegate {
					m_builder = null; m_build.Enabled = true; m_close.Text = "Close";
					if (error != null) { m_stage.Text = "Stopped."; m_bar.Style = ProgressBarStyle.Continuous; m_bar.Value = 0; m_log.AppendText("ERROR: " + error + Environment.NewLine); }
					else m_stage.Text = "Done. The ROM set is ready.";
				});
			});
			t.IsBackground = true;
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

if (-not ('Spike2Rom.Builder' -as [type])) {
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
  if ($image) { return (Split-Path -Parent $image) }
  return [Environment]::GetFolderPath('MyDocuments')
}

if (-not $OutDir) { $OutDir = Get-DefaultRomsDir $Image }

if ($Image -and -not $Gui) {
  $builder = New-Object Spike2Rom.Builder
  $builder.Log = [Action[string]] { param($line) Write-Host $line }
  $last = @{ Stage = ''; Pct = -1 }
  $builder.Progress = [Action[string, double]] {
    param($stage, $f)
    $pct = if ($f -lt 0) { -1 } else { [int]($f * 100) }
    if ($stage -ne $last.Stage -or $pct -ne $last.Pct) {
      $last.Stage = $stage; $last.Pct = $pct
      if ($pct -ge 0) { Write-Progress -Activity 'Spike 2 ROM set' -Status $stage -PercentComplete $pct } else { Write-Progress -Activity 'Spike 2 ROM set' -Status $stage }
    }
  }
  $null = $builder.Build((Resolve-Path $Image).Path, $OutDir)
  Write-Progress -Activity 'Spike 2 ROM set' -Completed
} else {
  [Spike2Rom.App]::Show($Image, $OutDir)
}
