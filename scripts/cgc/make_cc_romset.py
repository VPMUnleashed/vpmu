#!/usr/bin/env python3
# license:BSD-3-Clause
"""Builds Cactus Canyon's (Chicago Gaming remake) PinMAME ROM set from its extracted root filesystem.

    make_cc_romset.py <rootfs> <roms folder> [--set ccr_115] [--program <path>] [--block <file>] [--zip]

The rootfs is the eMMC image's first partition, extracted
with its symlinks (7-Zip: x -snl). 1.1.6 and 1.1.7 come on CGC OS, whose installer image carries the
eMMC image at /opt/pinstall/emmc.img, and keep the game at /opt/pin: --program /opt/pin/pin. The
set is a folder, <roms folder>/<set>/, of hard links (copies where a link cannot be made) to the
files the game reads, each under root/ at its path on the BeagleBone:
- the program, /home/debian/pin/pin (--program), and its data folder ccdata/ (art, fonts, the encrypted
  libraries cgc.so, usb.so and i2c.so, the DCS map dcsrom.c, the Williams ROMs in rom/);
- the dynamic linker, /etc/ld.so.cache, and every library the program loads: its DT_NEEDED
  closure, found as the dynamic linker finds it (the program's RPATH /usr/local/lib, then the
  multiarch and plain library folders). Debian's SDL 1.2 pulls in X11, PulseAudio, DirectFB, caca
  and tslib, which the machine loads too;
- ALSA's configuration, which SDL's ALSA driver reads before it falls back to OSS.
The rootfs's symlinks are followed (a soname is stored under its own name with its target's bytes).
--block writes the driver's ROM_START block: the program, the linker, the libraries and the small
files as ROMs, 4 KB aligned in one user region; the subsystem maps the rest (ccdata's big files)
from the set. --zip also writes <roms folder>/<set>.zip: stored, in a fixed order with a fixed date.
PinMAME looks for the folder first, so a zip in the same place is used only once the folder is gone.
"""
import argparse
import hashlib
import os
import shutil
import struct
import sys
import zipfile
import zlib

PROGRAM = "/home/debian/pin/pin"
DATA = "/home/debian/pin/ccdata"
FIXED = [
    "/lib/ld-linux-armhf.so.3",
    "/etc/ld.so.cache",
    "/lib/libgcc_s.so.1",  # CGC OS: glibc loads it when a thread exits (pthread_exit unwinds)
    "/etc/asound.conf",
    "/usr/share/alsa/alsa.conf",
    "/usr/share/alsa/cards/aliases.conf",
    "/usr/share/alsa/pcm/default.conf",
    "/usr/share/alsa/pcm/dmix.conf",
    "/usr/share/alsa/pcm/dsnoop.conf",
]
LIBRARY_DIRS = ["/lib/arm-linux-gnueabihf", "/usr/lib/arm-linux-gnueabihf", "/lib", "/usr/lib"]
# files in ccdata/ the subsystem maps from the set rather than loading as ROMs: the big ones (the
# art, the encrypted libraries, the Williams ROMs in rom/)
MAPPED_FROM = 1 << 20
SKIP = {"desktop.ini"}


def host_path(rootfs, guest, depth=0):
    """The rootfs's file behind a guest path, following its symlinks."""
    if depth > 16:
        raise RuntimeError("symlink loop at " + guest)
    parts = [p for p in guest.split("/") if p]
    at = "/"
    for i, part in enumerate(parts):
        nxt = at.rstrip("/") + "/" + part
        host = os.path.join(rootfs, *[p for p in nxt.split("/") if p])
        if os.path.islink(host):
            target = os.readlink(host).replace("\\", "/")
            if target.startswith("//?/"):
                target = target[4:]
            low = target.lower()
            cut = low.find("/rootfs/")
            if cut >= 0:            # an absolute link the extraction pointed into the host's rootfs
                target = "/" + target[cut + len("/rootfs/"):]
            elif not target.startswith("/"):
                target = at.rstrip("/") + "/" + target
            rest = "/".join(parts[i + 1:])
            return host_path(rootfs, os.path.normpath(target).replace("\\", "/") + ("/" + rest if rest else ""), depth + 1)
        at = nxt
    return os.path.join(rootfs, *parts)


def elf_dynamic(path):
    """An ELF32 little-endian file's DT_NEEDED names and its DT_RPATH/DT_RUNPATH folders."""
    data = open(path, "rb").read()
    if data[:4] != b"\x7fELF" or data[4] != 1:
        return [], []
    phoff, = struct.unpack_from("<I", data, 0x1c)
    phentsize, phnum = struct.unpack_from("<HH", data, 0x2a)
    loads, dyn = [], None
    for i in range(phnum):
        t, off, va, pa, fs, ms, fl, al = struct.unpack_from("<8I", data, phoff + i * phentsize)
        if t == 1:
            loads.append((va, off, fs))
        elif t == 2:
            dyn = (off, fs)
    if not dyn:
        return [], []

    def file_off(va):
        for v, o, fs in loads:
            if v <= va < v + fs:
                return o + va - v
        return None

    entries = []
    for k in range(dyn[1] // 8):
        tag, val = struct.unpack_from("<iI", data, dyn[0] + 8 * k)
        if tag == 0:
            break
        entries.append((tag, val))
    strtab = next((file_off(v) for t, v in entries if t == 5), None)
    if strtab is None:
        return [], []

    def string(o):
        e = data.index(b"\0", strtab + o)
        return data[strtab + o:e].decode("latin-1")

    needed = [string(v) for t, v in entries if t == 1]
    paths = []
    for t, v in entries:
        if t in (15, 29):  # DT_RPATH, DT_RUNPATH
            paths += [p for p in string(v).split(":") if p]
    return needed, paths


def library_closure(rootfs, program):
    """The guest paths of the libraries the dynamic linker loads for the program."""
    found, order = {}, []
    todo = [(program, [])]
    while todo:
        guest, inherited = todo.pop(0)
        needed, rpath = elf_dynamic(host_path(rootfs, guest))
        search = rpath + inherited
        for name in needed:
            if name in found:
                continue
            for d in search + LIBRARY_DIRS:
                g = d.rstrip("/") + "/" + name
                if os.path.isfile(host_path(rootfs, g)):
                    found[name] = g
                    order.append(g)
                    todo.append((g, search if guest == program else []))
                    break
            else:
                sys.exit("library not found: %s (needed by %s)" % (name, guest))
    return order


def write_zip(path, files):
    """A stored zip of (name in the set, file on the host), through a temporary file."""
    tmp = path + ".tmp"
    with zipfile.ZipFile(tmp, "w", zipfile.ZIP_STORED) as z:
        for name, src in sorted(files):
            info = zipfile.ZipInfo(name, date_time=(1980, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_STORED
            info.external_attr = 0o644 << 16
            with open(src, "rb") as f, z.open(info, "w") as out:
                shutil.copyfileobj(f, out, 1 << 20)
    os.replace(tmp, path)


def main():
    global PROGRAM, DATA
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("rootfs")
    ap.add_argument("roms")
    ap.add_argument("--set", default="ccr_115")
    ap.add_argument("--program", default=PROGRAM, help="the program's path on the machine (1.1.6, 1.1.7: /opt/pin/pin)")
    ap.add_argument("--block", help="write the ROM_START block here")
    ap.add_argument("--zip", action="store_true", help="also write <roms folder>/<set>.zip")
    a = ap.parse_args()

    PROGRAM = a.program
    DATA = PROGRAM.rsplit("/", 1)[0] + "/ccdata"
    guests = [PROGRAM] + [g for g in FIXED if os.path.isfile(host_path(a.rootfs, g))]
    guests += [g for g in library_closure(a.rootfs, PROGRAM) if g not in guests]
    data_host = host_path(a.rootfs, DATA)
    for top, dirs, names in os.walk(data_host):
        dirs.sort()
        for n in sorted(names):
            if n.lower() in SKIP:
                continue
            rel = os.path.relpath(os.path.join(top, n), data_host).replace("\\", "/")
            guests.append(DATA + "/" + rel)

    out = os.path.join(a.roms, a.set)
    roms, files = [], []
    for g in guests:
        src = host_path(a.rootfs, g)
        if not os.path.isfile(src):
            sys.exit("missing: %s (%s)" % (g, src))
        files.append(("root" + g, src))
        dst = os.path.join(out, "root", *[p for p in g.split("/") if p])
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if os.path.exists(dst):
            os.remove(dst)
        try:
            os.link(src, dst)
        except OSError:
            shutil.copyfile(src, dst)
        size = os.path.getsize(src)
        if not (g.startswith(DATA + "/") and size >= MAPPED_FROM):
            data = open(src, "rb").read()
            roms.append(("root" + g, len(data), zlib.crc32(data) & 0xffffffff, hashlib.sha1(data).hexdigest()))
        print("%-64s %10d" % (g, size))

    if a.block:
        lines, at = [], 0
        for name, size, crc, sha in roms:
            lines.append('    ROM_LOAD("%s", 0x%08x, 0x%08x, CRC(%08x) SHA1(%s))' % (name, at, size, crc, sha))
            at = (at + size + 0xfff) & ~0xfff
        with open(a.block, "w", newline="\n") as f:
            f.write("ROM_START(%s)\n  ROM_REGION(0x%08x, REGION_USER1, 0)\n%s\nROM_END\n" % (a.set, at, "\n".join(lines)))
    print("%s: %d files, %d of them ROMs" % (out, len(guests), len(roms)))
    if a.zip:
        zip_path = out + ".zip"
        write_zip(zip_path, files)
        print("%s: %d bytes" % (zip_path, os.path.getsize(zip_path)))


if __name__ == "__main__":
    main()
