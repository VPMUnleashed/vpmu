#!/usr/bin/env python3
"""cgc_devices.py <roms folder> <gamedefs machines folder> [-o src/wpc/cgc_devnames.h] [--check]

Writes src/wpc/cgc_devnames.h: the names the Chicago Gaming drivers put in a device list
(PINMAME_DEVICES, src/cgc/README.md) for the sets numbered as the Williams games are - Cactus Canyon
(ccr_115, ccr_117), Medieval Madness (mmr_300), Attack From Mars (afmr_100), Monster Bash (mbr_103).
Pulp Fiction's come from its program as it runs (src/wpc/cgcpf.c), so it has none here.

  switches  the game's own switch test names:
            Cactus Canyon: pin 1.15's hook_switch_english (by WPC linear number: D1-D8 are 1-8,
              the matrix 11-88 is 9-72) and hook_flipper_switch_english (111-118), by its symbols;
            the WPC remakes: the stock ROM's switch and flipper switch tables, found by what they are
              (big-endian pointers to names in their own bank, entry 0 the text for a bad number:
              page_tables). A leading '*' is the ROM's opto mark.
  lamps     the game's own lamp test names:
            Cactus Canyon: pin 1.15's hook_lamp_english, name i being lamp hook_lamp_table[i]
              (WPC linear, 1-64 = 11-88);
            the WPC remakes: the ROM's lamp table, 64 names in lamp order after its NULL entry.
  GI strings: Cactus Canyon: pin 1.15's hook_gi_english (ILLUM. STRING 1-5 = strings 0-4).
  solenoids the game's own coil, flasher and flipper coil test names:
            Cactus Canyon: pin 1.15's hook_coil_english (entries 1-17 are solenoids 1-17, the rest
              matched to the manual's numbers by what they name: CC_COIL_TEST), hook_flash_english
              (CC_FLASH_TEST) and hook_flipper_coil_english (1-4: 45-48);
            the WPC remakes: the ROM's coil and flasher tests, each name's solenoid number from the
              test's own table of numbers (wpc_numbers), and its flipper coil names (1-4: 45-48).
            Kinds, and the names of solenoids the game's tests leave out: VPX's machine definitions
            (pinmame-game-defs, MIT; VPX's plugins/pinmame/gamedefs/machines/author-ready), which name
            them from the manuals. Rows the definitions mark virtual are left out; so are the coin meter
            and the tests' NOT USED entries.
  the WPC remakes' GI strings: the machine definitions.
  Cactus Canyon's RGB channels: the names and connectors of pin 1.15's channel table (channel n's
            entry at 0x791b38 + 0x44 n, as z5_rgb_channel_set indexes it; filled at power-up, so read
            from a memory dump), channels 0-63.

--check prints each name beside the machine definitions' label for the same number, to see that
the numbering agrees.
"""
import argparse
import itertools
import json
import os
import struct
import sys
import zipfile

PAGE = 0x4000
NAME_STARTS = b'ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"\'(.*#/'  # what a name in a WPC ROM begins with

SETS = {
    # set: (title, the program or ROM in the set, gamedefs file)
    'ccr_115': ('Cactus Canyon', 'root/home/debian/pin/pin', 'bally/cactus-canyon-1998.json'),
    'mmr_300': ('Medieval Madness', 'root/home/debian/emumm/appdata/rom/mm_10.rom', 'williams/medieval-madness-1997.json'),
    'afmr_100': ('Attack From Mars', 'root/home/debian/emumm/afmdata/rom/mars1_1.rom', 'bally/attack-from-mars-1995.json'),
    'mbr_103': ('Monster Bash', 'root/home/debian/emumm/mbdata/rom/mb_106b.bin', 'williams/monster-bash-1998.json'),
}

# pin 1.15's RGB channels 0-63 by name and connector: the entries of its channel table (0x791b38 + 0x44 n,
# z5_rgb_channel_set; g_z5io + 0x7c88), read from a memory dump at power-up.
# Channel 15 has no name (its connector field reads LMPV) and 64-111 none at all: left out
CC_RGB = [('GI3G', 'PL4.3'), ('GI3R', 'PL4.2'), ('GI2B', 'PL2.4'), ('GI2G', 'PL2.3'), ('GI2R', 'PL2.2'),
          ('GI1B', 'PL1.4'), ('GI1G', 'PL1.3'), ('GI1R', 'PL1.2'), ('GI3B', 'PL4.4'), ('BRTR', 'PL5.2'),
          ('BRTG', 'PL5.3'), ('BRTB', 'PL5.4'), ('MINR', 'PL6.2'), ('MING', 'PL6.3'), ('MINB', 'PL6.4'),
          ('', 'LMPV'), ('DTR1', 'PL9.3'), ('DTR2', 'PL9.4'), ('DTR3', 'PL9.5'), ('DTR4', 'PL9.6'),
          ('TRR1', 'PL10.3'), ('TRR2', 'PL10.4'), ('TRR3', 'PL10.5'), ('TRR4', 'PL10.6'), ('TL2G', 'PL8.6'),
          ('TL2R', 'PL8.5'), ('TL1G', 'PL8.4'), ('TL1R', 'PL8.3'), ('DTL4', 'PL7.6'), ('DTL3', 'PL7.5'),
          ('DTL2', 'PL7.4'), ('DTL1', 'PL7.3'), ('BRTB', 'J7.8'), ('BRTG', 'J7.7'), ('BRTR', 'J7.6'),
          ('W4EL', 'J7.5'), ('W4RF', 'J7.4'), ('W4BL', 'J7.3'), ('W3EL', 'J8.10'), ('W3RF', 'J8.9'),
          ('W3BL', 'J8.8'), ('W2EL', 'J8.7'), ('W2RF', 'J8.6'), ('W2BL', 'J8.5'), ('W1EL', 'J8.4'),
          ('W1RF', 'J8.3'), ('W1BL', 'J8.2'), ('STAT', ''), ('W6EL', 'J11.8'), ('W6RF', 'J11.7'),
          ('W6BL', 'J11.6'), ('W5EL', 'J11.5'), ('W5RF', 'J11.4'), ('W5BL', 'J11.3'), ('W8EL', 'J12.8'),
          ('W8RF', 'J12.7'), ('W8BL', 'J12.6'), ('W7EL', 'J12.4'), ('W7RF', 'J12.3'), ('W7BL', 'J12.2'),
          ('BKGB', 'J13.5'), ('BKGG', 'J13.4'), ('BKGR', 'J13.3'), ('BLDW', 'J14.1')]


# pin 1.15's coil and flasher test entries past the first 17, by the solenoid each one names (the
# manual's number: MINE MOTOR 17, L./R. LOOP GATE 21/22, MOVE BART TOY 33, BART TOY HAT 36, TRAIN
# FORWARD 38, TRAIN REVERSE 37; FRONT R./MINE/FRONT L. FLASHER 20/18/19, BEACON 24, MID. R. 25, SALOON 26,
# BACK R. 27, BACK L. 28). Its UNUSED entries and the coin meter are left out
CC_COIL_TEST = {19: 21, 20: 22, 21: 33, 24: 36, 25: 38, 26: 37}
CC_FLASH_TEST = {1: 20, 2: 18, 3: 19, 4: 24, 5: 25, 6: 26, 7: 27, 8: 28}


def wpc_numbers(rom, names, first):
    """The solenoid numbers of a WPC ROM's coil or flasher test: a table of {number, flag} for each of
    its names, entry 0 (0) for the NULL one, after the count and the entry size (2)"""
    n = len(names)
    p = rom.find(bytes([n, 2, 0]))
    while p != -1:
        nums = [rom[p + 2 + 2 * k] for k in range(1, n)]
        if nums[0] == first and all(a < b for a, b in zip(nums, nums[1:])) and nums[-1] <= 64:
            return nums
        p = rom.find(bytes([n, 2, 0]), p + 1)
    return None


def wpc_switch_no(linear):
    """WPC linear switch number (1-8 the coin door, 9-72 the matrix) -> PinMAME's"""
    return linear if linear <= 8 else (linear - 9) // 8 * 10 + (linear - 9) % 8 + 11


def wpc_lamp_no(linear):
    return (linear - 1) // 8 * 10 + (linear - 1) % 8 + 11


# ---- an ELF's symbols (Cactus Canyon 1.15 is not stripped)
class Elf:
    def __init__(self, data):
        self.d = d = data
        phoff, = struct.unpack_from('<I', d, 0x1c)
        phn, = struct.unpack_from('<H', d, 0x2c)
        self.loads = []
        for i in range(phn):
            t, off, va, pa, fs, ms, fl, al = struct.unpack_from('<8I', d, phoff + 32 * i)
            if t == 1:
                self.loads.append((va, off, fs))
        shoff, = struct.unpack_from('<I', d, 0x20)
        shentsize, shnum, shstrndx = struct.unpack_from('<HHH', d, 0x2e)
        secs = [struct.unpack_from('<10I', d, shoff + shentsize * i) for i in range(shnum)]
        self.sym = {}
        for sec in secs:
            if sec[1] != 2:  # SHT_SYMTAB
                continue
            strs = secs[sec[6]]
            for k in range(sec[5] // 16):
                nm, val, size, info, oth, shn = struct.unpack_from('<IIIBBH', d, sec[4] + 16 * k)
                o = strs[4] + nm
                self.sym[d[o:d.index(b'\0', o)].decode('latin-1')] = (val, size)

    def off(self, va):
        for v, o, fs in self.loads:
            if v <= va < v + fs:
                return o + va - v
        raise KeyError(hex(va))

    def u32(self, va):
        return struct.unpack_from('<I', self.d, self.off(va))[0]

    def string(self, va):
        o = self.off(va)
        return self.d[o:self.d.index(b'\0', o)].decode('latin-1')

    def names(self, symbol):
        va, size = self.sym[symbol]
        return [self.string(self.u32(va + 4 * i)) for i in range(size // 4)]


def cactus_canyon(data):
    e = Elf(data)
    if 'hook_switch_english' not in e.sym:
        sys.exit('cgc_devices: the Cactus Canyon program has no symbols (1.15 is the one with them)')
    out = {'s': {}, 'l': {}, 'g': {}}
    for i, n in enumerate(e.names('hook_gi_english')[1:6]):
        out['g'][i] = n
    for i, n in enumerate(e.names('hook_switch_english')):
        if i:
            out['s'][wpc_switch_no(i)] = n
    for i, n in enumerate(e.names('hook_flipper_switch_english')[1:9]):
        out['s'][111 + i] = n
    va, size = e.sym['hook_lamp_table']
    table = e.d[e.off(va):e.off(va) + size]
    for i, n in enumerate(e.names('hook_lamp_english')):
        if i and 1 <= table[i] <= 64:
            out['l'][wpc_lamp_no(table[i])] = n
    # the coil and flasher tests: entries 1-17 are solenoids 1-17; the rest, by what they name
    out['c'], out['f'] = {}, {}
    for i, n in enumerate(e.names('hook_coil_english')):
        no = i if 1 <= i <= 17 else CC_COIL_TEST.get(i)
        if no and not unused(n) and 'NOT USED' not in n:
            out['c'][no] = n
    for i, n in enumerate(e.names('hook_flash_english')):
        if i in CC_FLASH_TEST:
            out['f'][CC_FLASH_TEST[i]] = n
    for i, n in enumerate(e.names('hook_flipper_coil_english')[1:5]):
        out['c'][45 + i] = n
    return out


# ---- a WPC ROM's test tables, by shape
def page_tables(rom, base):
    """The tables of names in one bank of the ROM, [(offset, names)] in order: eight words or more in a
    row that each point at the start of a name in the same bank. A name that happens to follow a
    printable byte does not look like a start, so a table also takes the words before it that
    point into text at all"""
    bank = rom[base:base + PAGE]
    # for each byte, how much text runs from it up to a 0 byte (-1: something else comes first)
    text = [-1] * (len(bank) + 1)
    for at in range(len(bank) - 1, -1, -1):
        if bank[at] == 0:
            text[at] = 0
        elif 0x20 <= bank[at] <= 0x7e and text[at + 1] >= 0:
            text[at] = text[at + 1] + 1

    def target(word, start):
        at = (bank[word] << 8 | bank[word + 1]) - PAGE  # a bank is seen at 0x4000-0x7fff
        if not 0 < at < len(bank) or not 2 <= text[at] <= 31 or bank[at] not in NAME_STARTS:
            return None
        if start and 0x20 <= bank[at - 1] <= 0x7e:
            return None
        return bank[at:at + text[at]].decode('ascii')

    tables = []
    for odd in (0, 1):
        words = range(odd, len(bank) - 1, 2)
        for is_name, group in itertools.groupby(words, lambda w: target(w, True) is not None):
            group = list(group)
            if not is_name or len(group) < 8:
                continue
            while group[0] >= 2 and target(group[0] - 2, False) is not None:
                group.insert(0, group[0] - 2)
            tables.append((base + group[0], [target(w, False) for w in group]))
    return sorted(tables)


def wpc_rom(rom):
    for base in range(0, len(rom) - PAGE + 1, PAGE):
        if b'LEFT COIN SLOT\x00' not in rom[base:base + PAGE]:
            continue
        runs = page_tables(rom, base)
        sw = fl = coils = flashers = flipcoils = None
        for i, (off, names) in enumerate(runs):
            if coils is None and names[0].upper() == 'NULL' and names[1] == 'AUTO PLUNGER':
                coils = names
                if i + 1 < len(runs) and runs[i + 1][1][0].upper() == 'NULL':
                    flashers = runs[i + 1][1]
            if flipcoils is None and names[0] == 'INVALID FLIPPER' and names[1] == 'R. FLIP. POWER':
                flipcoils = names[1:5]
        for off, names in runs:
            for k in range(len(names) - 8):
                if sw is None and names[k].startswith('INVALID SW') and len(names) - k >= 65 \
                        and names[k + 1] == 'LEFT COIN SLOT' and names[k + 8] == 'ENTER':
                    sw = names[k + 1:]
                if fl is None and names[k] == 'R. FLIPPER E.O.S.' and names[k + 1] == 'R. FLIPPER BUTTON':
                    fl = names[k:k + 8]
        if not sw:
            continue
        out = {'s': {}, 'l': {}, 'c': {}, 'f': {}}
        for i, n in enumerate(sw[:72]):
            out['s'][wpc_switch_no(i + 1)] = n
        for i, n in enumerate(fl or []):
            out['s'][111 + i] = n
        for names, key, first in ((coils, 'c', 1), (flashers, 'f', 17)):
            nums = wpc_numbers(rom, names, first) if names else None
            if not nums:
                sys.exit('cgc_devices: no solenoid numbers for the ROM\'s %s test' % ('coil' if key == 'c' else 'flasher'))
            for no, n in zip(nums, names[1:]):
                if n != 'COIN METER' and not unused(n):
                    out[key][no] = n
        for i, n in enumerate(flipcoils or []):
            out['c'][45 + i] = n
        # the lamp table: anywhere in the ROM, the run that ends LAUNCH BUTTON, START BUTTON or
        # has START BUTTON as lamp 88, after a NULL
        for b2 in range(0, len(rom) - PAGE + 1, PAGE):
            for off, names in page_tables(rom, b2):
                if 'START BUTTON' not in names:
                    continue
                at = names.index('START BUTTON')
                if at >= 64 and names[at - 64].upper() == 'NULL':
                    for i, n in enumerate(names[at - 63:at + 1]):
                        out['l'][wpc_lamp_no(i + 1)] = n
                    return out
        return out
    sys.exit('cgc_devices: no switch table in the ROM')


def unused(name):
    n = name.upper().lstrip('*')
    return n.startswith(('NOT USED', 'UNUSED', 'NOT USED')) or n in ('', 'NULL')


def gamedefs(path):
    d = json.load(open(path, encoding='utf-8'))
    out = {'c': {}, 'g': {}, 'S': {}, 'L': {}, 'K': {}}
    for o in d['outputs']:
        group, no, label, kind = o['binding']['group'], o['binding']['device'], o['label'], o.get('kind')
        if group.endswith('solenoid'):
            if kind != 'virtual':
                out['K'][no] = kind
            if kind != 'virtual' and not label.startswith(('Not Used', 'Unused')):
                out['c'][no] = (label, kind)
        elif group.endswith('gi'):
            out['g'][no] = (label, kind)
        elif group.endswith('lamp'):
            out['L'][no] = label
    for i in d['inputs']:
        out['S'][i['binding']['device']] = (i['label'], i.get('physical', {}).get('switch_type'))
    return out


def c_string(s):
    return '"' + s.replace('\\', '\\\\').replace('"', '\\"') + '"'


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument('roms')
    ap.add_argument('gamedefs')
    ap.add_argument('-o', '--output', default=os.path.join(os.path.dirname(__file__), '..', '..', 'src', 'wpc', 'cgc_devnames.h'))
    ap.add_argument('--check', action='store_true')
    a = ap.parse_args(argv)

    lines = [
        '// license:BSD-3-Clause',
        '',
        "/* Generated by scripts/cgc/cgc_devices.py from the sets and VPX's machine definitions: do not edit.",
        "   The names a device list (PINMAME_DEVICES) gives the devices of the Chicago Gaming sets numbered as",
        "   the Williams games are: the game's own switch, coil, flasher, lamp and GI test names (Cactus Canyon:",
        "   pin 1.15's tables, without the '*' it marks its optos with; the WPC remakes: the stock ROM's), and",
        "   Cactus Canyon's RGB channels' names and connectors (pin 1.15's channel table). Kinds, and the names",
        "   of solenoids and GI strings the game's tests do not have: pinmame-game-defs (MIT), as VPX ships them. */",
        '',
        '#pragma once',
        '',
        "/* cgc_devname, its kinds and sources: cgc.h. Include cgc.h first */",
        '',
    ]
    for set_, (title, member, gdef) in SETS.items():
        z = zipfile.ZipFile(os.path.join(a.roms, set_ + '.zip'))
        data = z.read(member)
        own = cactus_canyon(data) if set_ == 'ccr_115' else wpc_rom(data)
        g = gamedefs(os.path.join(a.gamedefs, gdef))
        rows = []
        for no, n in sorted(own['s'].items()):
            if not unused(n):
                rows.append(('s', 'p', no, n.lstrip('*'), None))
        for no in sorted(set(own['c']) | set(own['f']) | set(g['c'])):
            kind = g['K'].get(no) or ('flasher' if no in own['f'] else 'coil')
            kind = {'flasher': 'f', 'motor': 'm', 'control_signal': 'k'}.get(kind, 'c')
            if no in own['c'] or no in own['f']:
                rows.append((kind, 'p', no, own['c'].get(no) or own['f'][no], None))
            else:
                rows.append((kind, 'd', no, g['c'][no][0], None))
        for no, n in sorted(own['l'].items()):
            if not unused(n):
                rows.append(('l', 'p', no, n, None))
        for no, label in sorted(g['L'].items()):
            if no > 88 and set_ != 'ccr_115':
                rows.append(('l', 'd', no, label, None))  # AFM's saucer LEDs
        if own.get('g'):
            for no, n in sorted(own['g'].items()):
                rows.append(('g', 'p', no, n, None))
        else:
            for no, (label, kind) in sorted(g['g'].items()):
                rows.append(('g', 'd', no, label, None))
        if set_ == 'ccr_115':
            for ch, (n, where) in enumerate(CC_RGB):
                if n:
                    rows.append(('r', 'p', ch, n, where or None))
        if a.check:
            print('== %s: %d switches, %d lamps from the %s' % (set_, len(own['s']), len(own['l']), 'program' if set_ == 'ccr_115' else 'ROM'))
            for no, n in sorted(own['s'].items()):
                print('  sw %3d %-22s | %s' % (no, n, g['S'].get(no, ('-',))[0]))
            for no, n in sorted(own['l'].items()):
                print('  lamp %3d %-22s | %s' % (no, n, g['L'].get(no, '-')))
            for no in sorted(set(own['c']) | set(own['f']) | set(g['c'])):
                print('  sol %3d %-22s | %s' % (no, own['c'].get(no) or own['f'].get(no) or '-', g['c'].get(no, ('-',))[0]))
        name = set_.split('_')[0]
        lines.append('/* %s (%s): %d entries */' % (title, set_, len(rows)))
        lines.append('static const cgc_devname cgc_devnames_%s[] = {' % name)
        for kind, src, no, n, where in rows:
            lines.append("  { '%s', '%s', %3d, %s, %s }," % (kind, src, no, c_string(n), c_string(where) if where else 'NULL'))
        lines.append('  { 0 }')
        lines.append('};')
        lines.append('')
    with open(a.output, 'w', newline='\n') as f:
        f.write('\n'.join(lines))
    print('cgc_devices: wrote', os.path.normpath(a.output))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
