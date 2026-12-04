#!/usr/bin/env python3
# license:BSD-3-Clause
"""Builds FunHouse 2.0 / Rudy's Nightmare's PinMAME ROM set from Pedretti's own downloads.

    make_fh2_romset.py <sdcard10.zip> <pinball-fh2-10.code> <pinball-fh2-1010_1.code> <roms folder>
                       [--set fh2_11] [--zip] [--work <folder>]

The inputs are public: the factory SD card image (teampinball.com/uploads/sdcard10.zip) and the 1.0
and 1.1 game packages (linked from pinballremakes.com/downloads). The set is the folder
<roms folder>/<set>/ with each file under root/ at its path on the machine:

  - from the SD card's root filesystem (ext4, its second partition): the dynamic linker and the
    libraries the game loads (by its own trace: boot, attract and a game), and /opt/os.txt;
  - from pinball-fh2-10.code, then pinball-fh2-1010_1.code over it: update/pinball/* at /opt, as the
    machine's run.sh installs them (the program /opt/pinterface and its assets);
  - from pinball-fh2-10.code: the sound packs Funhouse_20.pspack (Rudy's Nightmare) and
    Funhouse_Original.pspack (the classic game) at /mnt, where the machine keeps them (its USB
    stick), and the WPC emulation board's firmware at /update/fast/fh_e112_f201.hex, which holds the
    1990 game's ROM (FunHouse L-9: PinMAME takes it from there, and it is checked here).

Links in the image are followed: a library is stored under the name the game opens. The program and
the dynamic linker are checked against src/wpc/cgcfh2.c's ROMs. The SD image (4.2 GB inflated) is
unpacked to a temporary file in --work (default: the roms folder) and removed afterwards.
--zip also writes <roms folder>/<set>.zip: stored, in a fixed order with a fixed date, so the same
files always make the same zip. PinMAME uses the folder if both are there.
"""
import argparse
import os
import shutil
import struct
import sys
import tarfile
import zipfile
import zlib

# the root filesystem's files the game reads (a trace through boot, attract and a game)
ROOT_FILES = [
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
]
PACKS = ["update/Funhouse_20.pspack", "update/Funhouse_Original.pspack"]
# the WPC emulation board's firmware (Intel HEX, loaded at 0x60000000), kept at its package path, and
# the Williams ROM in it: (offset, size, CRC32) - PinMAME's funh_l9.rom
FIRMWARE = "update/fast/fh_e112_f201.hex"
CLASSIC_ROM = (0x2f2c8, 0x40000, 0xc8f90ff8)
# src/wpc/cgcfh2.c's ROMs: (path, size, CRC32)
ROMS = [("/opt/pinterface", 0x003309d0, 0x76d204cf), ("/lib/ld-linux-armhf.so.3", 0x0002c83c, 0x5886e281)]


class Ext4:
    """Just enough of ext4 (and ext2/3) to read files: extents or block maps, directories, links."""

    def __init__(self, f, offset):
        self.f, self.base = f, offset
        sb = self.read(1024, 1024)
        if struct.unpack_from("<H", sb, 56)[0] != 0xEF53:
            raise ValueError("no ext filesystem in the image's second partition")
        self.bs = 1024 << struct.unpack_from("<I", sb, 24)[0]
        self.ipg = struct.unpack_from("<I", sb, 40)[0]
        self.isize = struct.unpack_from("<H", sb, 88)[0] if struct.unpack_from("<I", sb, 76)[0] else 128
        incompat = struct.unpack_from("<I", sb, 96)[0]
        self.desc = struct.unpack_from("<H", sb, 254)[0] if incompat & 0x80 else 32
        self.gdt = (struct.unpack_from("<I", sb, 20)[0] + 1) * self.bs

    def read(self, at, n):
        self.f.seek(self.base + at)
        return self.f.read(n)

    def inode(self, n):
        g, i = divmod(n - 1, self.ipg)
        d = self.read(self.gdt + g * self.desc, self.desc)
        table = struct.unpack_from("<I", d, 8)[0] | ((struct.unpack_from("<I", d, 0x28)[0] << 32) if self.desc >= 64 else 0)
        return self.read(table * self.bs + i * self.isize, self.isize)

    def blocks(self, ino):
        """(logical block, physical block, count, initialised) runs of an inode's data."""
        flags = struct.unpack_from("<I", ino, 32)[0]
        ib = ino[40:100]
        if flags & 0x80000:  # extents
            out = []

            def walk(node):
                magic, entries, _, depth = struct.unpack_from("<HHHH", node, 0)
                if magic != 0xF30A:
                    raise ValueError("a broken extent tree")
                for k in range(entries):
                    e = node[12 + 12 * k: 24 + 12 * k]
                    if depth == 0:
                        lblk, ln, hi, lo = struct.unpack("<IHHI", e)
                        out.append((lblk, (hi << 32) | lo, ln - 32768 if ln > 32768 else ln, ln <= 32768))
                    else:
                        _, lo, hi = struct.unpack("<IIH", e[:10])
                        walk(self.read(((hi << 32) | lo) * self.bs, self.bs))
            walk(ib)
            return out
        out, per = [], self.bs // 4
        ptrs = struct.unpack("<15I", ib)

        def ind(block, level, lblk):
            if not block:
                return lblk + per ** level
            if level == 0:
                out.append((lblk, block, 1, True))
                return lblk + 1
            for p in struct.unpack("<%dI" % per, self.read(block * self.bs, self.bs)):
                lblk = ind(p, level - 1, lblk)
            return lblk
        lblk = 0
        for k in range(12):
            if ptrs[k]:
                out.append((k, ptrs[k], 1, True))
        lblk = 12
        for level, p in ((1, ptrs[12]), (2, ptrs[13]), (3, ptrs[14])):
            lblk = ind(p, level, lblk)
        return out

    def data(self, n):
        ino = self.inode(n)
        size = struct.unpack_from("<I", ino, 4)[0] | (struct.unpack_from("<I", ino, 108)[0] << 32)
        if struct.unpack_from("<I", ino, 32)[0] & 0x10000000:  # inline data
            return ino[40:100][:size]
        buf = bytearray(size)
        for lblk, pblk, count, init in self.blocks(ino):
            start = lblk * self.bs
            if start >= size or not init:
                continue
            n_bytes = min(count * self.bs, size - start)
            buf[start:start + n_bytes] = self.read(pblk * self.bs, n_bytes)
        return bytes(buf)

    def mode(self, n):
        return struct.unpack_from("<H", self.inode(n), 0)[0] & 0xF000

    def link_target(self, n):
        ino = self.inode(n)
        size = struct.unpack_from("<I", ino, 4)[0]
        if size < 60 and not struct.unpack_from("<I", ino, 32)[0] & 0x80000:
            return ino[40:40 + size].decode()
        return self.data(n).decode()

    def listdir(self, n):
        d, out, p = self.data(n), {}, 0
        while p + 8 <= len(d):
            ino, rec, nl = struct.unpack_from("<IHB", d, p)
            if rec < 8:
                break
            if ino:
                out[d[p + 8:p + 8 + nl].decode("utf-8", "replace")] = ino
            p += rec
        return out

    def resolve(self, path, depth=0):
        """The inode of a path, its links followed"""
        if depth > 40:
            raise ValueError("too many links: " + path)
        n, parts = 2, [x for x in path.split("/") if x]
        for i, part in enumerate(parts):
            entries = self.listdir(n)
            if part not in entries:
                raise FileNotFoundError(path)
            m = entries[part]
            if self.mode(m) == 0xA000:
                target = self.link_target(m)
                here = "/" + "/".join(parts[:i])
                full = target if target.startswith("/") else here.rstrip("/") + "/" + target
                rest = "/".join(parts[i + 1:])
                return self.resolve(full + ("/" + rest if rest else ""), depth + 1)
            n = m
        return n


def put(out, guest, data, files):
    dst = os.path.join(out, "root", *[p for p in guest.split("/") if p])
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    with open(dst, "wb") as f:
        f.write(data)
    files[guest] = dst


def install_package(code, out, files, with_pack):
    n = 0
    with tarfile.open(code, "r:gz") as t:
        for m in t:
            if not m.isfile():
                continue
            if m.name.startswith("update/pinball/"):
                put(out, "/opt/" + m.name[len("update/pinball/"):], t.extractfile(m).read(), files)
                n += 1
            elif with_pack and m.name in PACKS:
                put(out, "/mnt/" + os.path.basename(m.name), t.extractfile(m).read(), files)
                n += 1
            elif with_pack and m.name == FIRMWARE:
                put(out, "/" + FIRMWARE, t.extractfile(m).read(), files)
                n += 1
    return n


def hex_image(text):
    """The bytes an Intel HEX text loads, from its first data record's address on."""
    image = bytearray()
    upper = base = None
    for line in text.splitlines():
        line = line.strip()
        if not line.startswith(b":") or len(line) < 11:
            continue
        rec = bytes.fromhex(line[1:].decode("ascii"))
        n, addr, kind, data = rec[0], rec[1] << 8 | rec[2], rec[3], rec[4:4 + rec[0]]
        if kind == 0:
            at = (upper or 0) + addr
            if base is None:
                base = at
            if at >= base:
                if len(image) < at - base + n:
                    image.extend(bytes([0xff]) * (at - base + n - len(image)))
                image[at - base:at - base + n] = data
        elif kind == 4:
            upper = (data[0] << 8 | data[1]) << 16
        elif kind == 2:
            upper = (data[0] << 8 | data[1]) << 4
        elif kind == 1:
            break
    return bytes(image)


def write_zip(path, files):
    tmp = path + ".tmp"
    with zipfile.ZipFile(tmp, "w", zipfile.ZIP_STORED, allowZip64=True) as z:
        for guest in sorted(files):
            info = zipfile.ZipInfo("root" + guest, date_time=(1980, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_STORED
            info.external_attr = 0o644 << 16
            with open(files[guest], "rb") as f, z.open(info, "w", force_zip64=True) as o:
                shutil.copyfileobj(f, o, 1 << 20)
    os.replace(tmp, path)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("sdcard")
    ap.add_argument("code10")
    ap.add_argument("code1010")
    ap.add_argument("roms")
    ap.add_argument("--set", default="fh2_11")
    ap.add_argument("--zip", action="store_true", help="also write <roms folder>/<set>.zip")
    ap.add_argument("--work", help="where the SD image is unpacked (default: the roms folder)")
    a = ap.parse_args()

    out = os.path.join(a.roms, a.set)
    if os.path.exists(out):
        sys.exit("%s exists: remove it first" % out)
    work = a.work or a.roms
    os.makedirs(work, exist_ok=True)
    img = os.path.join(work, a.set + ".sdcard.img.tmp")
    files = {}
    try:
        print("unpacking the SD image ...")
        with zipfile.ZipFile(a.sdcard) as z:
            name = next((n for n in z.namelist() if n.lower().endswith(".img")), None)
            if not name:
                sys.exit("no .img in " + a.sdcard)
            with z.open(name) as src, open(img, "wb") as dst:
                shutil.copyfileobj(src, dst, 1 << 22)
        with open(img, "rb") as f:
            mbr = f.read(512)
            if mbr[510:512] != b"\x55\xaa":
                sys.exit("the SD image has no partition table")
            lba = struct.unpack_from("<I", mbr, 446 + 16 + 8)[0]  # the second partition: the root
            fs = Ext4(f, lba * 512)
            for g in ROOT_FILES:
                put(out, g, fs.data(fs.resolve(g)), files)
        print("%d files from the root filesystem" % len(ROOT_FILES))
    finally:
        if os.path.exists(img):
            os.remove(img)
    print("%d files from %s" % (install_package(a.code10, out, files, True), os.path.basename(a.code10)))
    print("%d files from %s" % (install_package(a.code1010, out, files, False), os.path.basename(a.code1010)))

    bad = 0
    for guest, size, crc in ROMS:
        data = open(files[guest], "rb").read() if guest in files else b""
        got = zlib.crc32(data) & 0xffffffff
        ok = len(data) == size and got == crc
        bad += not ok
        print("%-30s %s (size 0x%08x, CRC %08x)" % (guest, "ok" if ok else "DOES NOT MATCH THE DRIVER", len(data), got))
    guest = "/" + FIRMWARE
    at, size, crc = CLASSIC_ROM
    rom = hex_image(open(files[guest], "rb").read())[at:at + size] if guest in files else b""
    got = zlib.crc32(rom) & 0xffffffff
    if len(rom) == size and got == crc:
        print("%-30s ok (FunHouse L-9 in it: size 0x%08x, CRC %08x)" % (guest, len(rom), got))
    else:
        print("%-30s NO FunHouse L-9 ROM IN IT: the set will play Rudy's Nightmare only" % guest)
    total = sum(os.path.getsize(p) for p in files.values())
    print("%s: %d files, %.1f MB" % (out, len(files), total / 1048576.0))
    if a.zip:
        write_zip(out + ".zip", files)
        print("%s.zip: %d bytes" % (out, os.path.getsize(out + ".zip")))
    if bad:
        sys.exit("the program or its dynamic linker is not the driver's: check the packages' versions")


if __name__ == "__main__":
    main()
