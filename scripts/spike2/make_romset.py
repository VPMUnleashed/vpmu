"""Spike 2 ROM set from an extracted SD card (developer tool).

    make_romset.py <root partition dir> <game folder name> <set name> <roms dir>
                   [--rom-block <file>] [--folder] [--no-zip] [--boot <boot partition dir>]

The set is the title's game folder as it is on the card - the program, image.bin, the node
firmware, conagent, and every file under assets/ - and the files of the root partition the game
needs: Stern's dynamic linker and the libraries the program needs, as their ELF headers name them
(the eight the host provides in their place are left out), and the few other files it reads. Each
file is under its own path: assets/lcd/.../0.asset as in the game folder, root/lib/libc.so.6 for
the root partition's /lib/libc.so.6. With --boot, the kernel from the card's boot partition (its
first, FAT: 7z e <card>/0.fat zImage) as boot/zImage: while the game stands idle it mounts that
partition and checks the kernel's digest, and without it shows "Game validation error, Update SD
card" (the subsystem gives boot/... at /mnt/boot/...). Not a ROM: a set without it still runs.

The set is one zip, <roms dir>/<set name>.zip - stored, not compressed, ZIP64 when over 4 GB - or,
with --folder, the folder <roms dir>/<set name>/ holding the same files (hard links to the
extracted card where the volume allows, copies otherwise); --no-zip writes no zip.

Only the small files are ROMs, which PinMAME loads and checks: the root partition's and the game
folder's own top-level files but its images (the program, conagent, the node firmware). The rest -
clips, scenes, image.bin, gigabytes - the subsystem maps from the set and the game reads as it goes
(src/spike2/spike2_set.cpp). --rom-block writes the set's ROM_START ... ROM_END for
src/wpc/spike2.c: the ROMs in REGION_USER1, at 4 KB-aligned offsets.
"""
import hashlib
import os
import shutil
import sys
import time
import zipfile
import zlib

# The root partition's files the game reads besides its libraries
ROOT_FILES = ['/etc/fstab', '/etc/ld.so.cache', '/usr/local/spike/VERSION.txt']

# The libraries the host provides in place of the board's (src/spike2/spike2_hle.cpp)
PROVIDED = {'libEGL.so.1', 'libGLESv2.so.2', 'libgstreamer-0.10.so.0', 'libgstapp-0.10.so.0',
            'libgstvideo-0.10.so.0', 'libasound.so.2', 'libglib-2.0.so.0', 'libgobject-2.0.so.0'}
LIB_DIRS = ['/lib', '/usr/lib']

REGION_LIMIT = 0xC0000000   # 3 GB: well under PinMAME's 32-bit region length
ALIGN = 0x1000


def resolve(root, guest_path):
    """The host file behind a guest path, following the image's symlinks (relative or absolute) within root"""
    path = guest_path
    for _ in range(16):
        host = os.path.join(root, path.lstrip('/'))
        if os.path.islink(host):
            target = os.readlink(host)
            path = target if target.startswith('/') else os.path.normpath(os.path.join(os.path.dirname(path), target)).replace('\\', '/')
            continue
        return host
    raise RuntimeError('symlink loop at ' + guest_path)


def elf_needs(path):
    """An ARM ELF's interpreter (PT_INTERP) and the libraries it needs (DT_NEEDED)"""
    with open(path, 'rb') as f:
        e = f.read()
    if e[:4] != b'\x7fELF' or e[4] != 1:
        return None, []
    u16 = lambda o: int.from_bytes(e[o:o + 2], 'little')
    u32 = lambda o: int.from_bytes(e[o:o + 4], 'little')
    phoff, phentsize, phnum = u32(28), u16(42), u16(44)
    loads, dynamic, interp = [], None, None
    for i in range(phnum):
        p = phoff + i * phentsize
        kind, offset, vaddr, filesz = u32(p), u32(p + 4), u32(p + 8), u32(p + 16)
        if kind == 1:
            loads.append((vaddr, offset, filesz))
        elif kind == 2:
            dynamic = (offset, filesz)
        elif kind == 3:
            interp = e[offset:offset + filesz].split(b'\0')[0].decode()
    if not dynamic:
        return interp, []
    entries = [(u32(o), u32(o + 4)) for o in range(dynamic[0], dynamic[0] + dynamic[1], 8)]
    strtab = next(v for t, v in entries if t == 5)
    strtab = next(o + strtab - v for v, o, n in loads if v <= strtab < v + n)
    needed = []
    for t, v in entries:
        if t == 1:
            needed.append(e[strtab + v:e.index(b'\0', strtab + v)].decode())
    return interp, needed


def libraries(root, program):
    """The guest paths of the program's interpreter and every library it needs, transitively, but
    those the host provides"""
    interp, queue = elf_needs(program)
    found = [interp] if interp else []
    seen = set()
    while queue:
        soname = queue.pop(0)
        if soname in seen or soname in PROVIDED or soname.startswith('ld-linux'):
            continue  # the dynamic linker itself (ld-linux-armhf.so.3) is loaded already, as the interpreter
        seen.add(soname)
        for d in LIB_DIRS:
            guest = d + '/' + soname
            host = resolve(root, guest)
            if os.path.isfile(host):
                found.append(guest)
                queue += elf_needs(host)[1]
                break
        else:
            raise RuntimeError('%s is not on the root partition' % soname)
    return found


def is_rom(name):
    """The files PinMAME loads as ROMs: the root partition's, and the game folder's top-level files
    but its images (image.bin, Deadpool's image-scNN.bin); the rest is mapped on demand"""
    if name.startswith('root/'):
        return True
    return '/' not in name and not (name.startswith('image') and name.endswith('.bin'))


def hashes(host):
    crc, sha = 0, hashlib.sha1()
    with open(host, 'rb') as f:
        while True:
            b = f.read(1 << 22)
            if not b:
                break
            crc = zlib.crc32(b, crc)
            sha.update(b)
    return crc & 0xffffffff, sha.hexdigest()


def link(host, dst):
    """A file of the folder set: a hard link to the extracted card where the volume allows"""
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if os.path.exists(dst):
        return
    try:
        os.link(host, dst)
    except OSError:
        shutil.copyfile(host, dst)


def store(zf, name, host):
    """Writes one file to the zip, stored, and returns its CRC-32 and SHA-1 from the same pass"""
    info = zipfile.ZipInfo(name, time.localtime(os.path.getmtime(host))[:6])
    info.compress_type = zipfile.ZIP_STORED
    info.file_size = os.path.getsize(host)
    crc, sha = 0, hashlib.sha1()
    with open(host, 'rb') as src, zf.open(info, 'w') as dst:
        while True:
            b = src.read(1 << 22)
            if not b:
                break
            crc = zlib.crc32(b, crc)
            sha.update(b)
            dst.write(b)
    return crc & 0xffffffff, sha.hexdigest()


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    block_file = sys.argv[sys.argv.index('--rom-block') + 1] if '--rom-block' in sys.argv else None
    if block_file in args:
        args.remove(block_file)
    boot_dir = sys.argv[sys.argv.index('--boot') + 1] if '--boot' in sys.argv else None
    if boot_dir in args:
        args.remove(boot_dir)
    root, folder, set_name, roms = args[:4]
    game_dir = os.path.join(root, 'games', folder)
    files = []   # (rom name, host path, size)
    for dirpath, dirs, names in os.walk(game_dir):
        dirs.sort()
        for n in sorted(names):
            host = os.path.join(dirpath, n)
            files.append((os.path.relpath(host, game_dir).replace('\\', '/'), host, os.path.getsize(host)))
    for g in sorted(libraries(root, os.path.join(game_dir, 'game'))) + ROOT_FILES:
        host = resolve(root, g)
        files.append(('root' + g, host, os.path.getsize(host)))
    if boot_dir:
        host = os.path.join(boot_dir, 'zImage')
        files.append(('boot/zImage', host, os.path.getsize(host)))
    if len({f[0].lower() for f in files}) != len(files):
        raise RuntimeError('two files have the same ROM name')  # PinMAME matches names in a zip ignoring case

    roms_ = [f for f in files if is_rom(f[0])]
    lines = ['ROM_START(%s)' % set_name]
    entries, at = [], 0
    for f in roms_:
        entries.append((f, at))
        at = (at + f[2] + ALIGN - 1) // ALIGN * ALIGN
    if at > REGION_LIMIT:
        raise RuntimeError('the ROMs do not fit one region')
    rom_hash = {}
    if '--no-zip' not in sys.argv:
        out = os.path.join(roms, set_name + '.zip')
        with zipfile.ZipFile(out, 'w', zipfile.ZIP_STORED, allowZip64=True) as zf:
            for name, host, length in files:
                h = store(zf, name, host)
                if is_rom(name):
                    rom_hash[name] = h
        print('%s: %d files, %.2f GB' % (out, len(files), os.path.getsize(out) / 2**30))
    if '--folder' in sys.argv:
        out = os.path.join(roms, set_name)
        for name, host, length in files:
            link(host, os.path.join(out, *name.split('/')))
        print('%s/: %d files' % (out, len(files)))
    lines.append('  ROM_REGION(0x%08x, REGION_USER1, 0)' % at)
    for (name, host, length), offset in entries:
        crc, sha = rom_hash.get(name) or hashes(host)
        lines.append('    ROM_LOAD("%s", 0x%08x, 0x%08x, CRC(%08x) SHA1(%s))' % (name, offset, length, crc, sha))
    lines.append('ROM_END')
    if block_file:
        with open(block_file, 'w', newline='\n') as f:
            f.write('\n'.join(lines) + '\n')
    print('ROMs: %d files, %.1f MB; mapped on demand: %d files, %.2f GB; longest name %d characters' % (
        len(roms_), at / 2**20, len(files) - len(roms_), sum(f[2] for f in files if not is_rom(f[0])) / 2**30,
        max(len(f[0]) for f in files)))


if __name__ == '__main__':
    main()
