#!/usr/bin/env python3
# license:BSD-3-Clause
"""Builds Pulp Fiction's PinMAME ROM set from its extracted root filesystem.

    make_pf_romset.py <rootfs> <roms folder> [--set pulpf_102|pulpf_104] [--block <file>] [--zip]

The set is a folder, <roms folder>/<set>/, of hard links (copies where a link cannot be made) to
the files the game reads, each under root/ at its path on the BeagleBone: the program, its PRU
firmware, the dynamic linker and the libraries it loads, the ALSA configuration SDL reads and the
sound banks (no /etc/localtime: the card's zone file is empty, so the game runs on UTC). The rootfs's symlinks are followed (the extraction's absolute ones point
into the host's copy of the rootfs). --block writes src/wpc/cgcpf.c's ROM_START block: the small
files as ROMs, 4 KB aligned in one user region; the sound banks are mapped from the set.
--zip also writes the same files as <roms folder>/<set>.zip: stored, as the game maps them from
it, in a fixed order with a fixed date, so the same files always make the same zip. PinMAME looks
for the folder first, so a zip in the same place is used only once the folder is gone.
"""
import argparse
import hashlib
import os
import shutil
import sys
import zipfile
import zlib

# the files the game reads, by its own trace (pf-boot's PF_OPENLOG through boot, a game and the
# service menu), plus the program and its dynamic linker, which the machine loads itself
FILES = [
    "/home/ubuntu/pin/pin",
    "/home/ubuntu/pin/pru_spi.bin",
    "/lib/ld-linux-armhf.so.3",
    "/etc/ld.so.cache",
    "/lib/arm-linux-gnueabihf/libc.so.6",
    "/lib/arm-linux-gnueabihf/libdl.so.2",
    "/lib/arm-linux-gnueabihf/libgcc_s.so.1",
    "/lib/arm-linux-gnueabihf/libm.so.6",
    "/lib/arm-linux-gnueabihf/libpthread.so.0",
    "/lib/arm-linux-gnueabihf/librt.so.1",
    "/usr/lib/arm-linux-gnueabihf/libFLAC.so.8",
    "/usr/lib/arm-linux-gnueabihf/libSDL_mixer-1.2.so.0",
    "/usr/lib/arm-linux-gnueabihf/libasound.so.2",
    "/usr/lib/arm-linux-gnueabihf/libdrm.so.2",
    "/usr/lib/arm-linux-gnueabihf/libmad.so.0",
    "/usr/lib/arm-linux-gnueabihf/libmikmod.so.2",
    "/usr/lib/arm-linux-gnueabihf/libogg.so.0",
    "/usr/lib/arm-linux-gnueabihf/libvorbis.so.0",
    "/usr/lib/arm-linux-gnueabihf/libvorbisfile.so.3",
    "/usr/local/lib/libSDL-1.2.so.0",
    "/usr/local/lib/libz.so.1",
    "/usr/share/alsa/alsa.conf",
    "/usr/share/alsa/cards/aliases.conf",
    "/usr/share/alsa/pcm/default.conf",
    "/usr/share/alsa/pcm/dmix.conf",
    "/usr/share/alsa/pcm/dsnoop.conf",
]
# what a later program loads besides: 1.04's for Scorbit (its SDK, found through /etc/ld.so.cache,
# and the two libraries it was linked against beside it). Not its key files
# (home/ubuntu/pin/scorbit/scorbit_key.txt, /root/.local/state/scorbit/hardware-key.json): they are
# the machine's own
EXTRA = {
    "pulpf_104": [
        "/lib/arm-linux-gnueabihf/libcrypto.so.1.0.0",
        "/opt/scorbit/lib/libscorbit_sdk.so.2",
        "/usr/local/lib/libjansson.so.4",
    ],
}
# the sound banks: every one in data/ (the speech bank in use follows a setting)
BANKS = "/home/ubuntu/pin/data"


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
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("rootfs")
    ap.add_argument("roms")
    ap.add_argument("--set", default="pulpf_102")
    ap.add_argument("--block", help="write the ROM_START block here")
    ap.add_argument("--zip", action="store_true", help="also write <roms folder>/<set>.zip")
    a = ap.parse_args()

    guests = list(FILES) + EXTRA.get(a.set, [])
    banks_host = host_path(a.rootfs, BANKS)
    guests += sorted(BANKS + "/" + n for n in os.listdir(banks_host) if n.endswith(".bnk"))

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
        if not g.startswith(BANKS + "/"):
            data = open(src, "rb").read()
            roms.append(("root" + g, len(data), zlib.crc32(data) & 0xffffffff, hashlib.sha1(data).hexdigest()))
        print("%-60s %10d" % (g, os.path.getsize(src)))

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
