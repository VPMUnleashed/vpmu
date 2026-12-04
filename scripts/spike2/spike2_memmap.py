#!/usr/bin/env python3
# license:BSD-3-Clause
"""PinMAME memory maps for Stern Spike 2 titles, from the game program's own tables.

usage: spike2_memmap.py <game program> <rom> [<rom>...] [-o <map.json>] [--platform <platform.json>] [--list]
                       [--state <spike2_memmap_state.json>]

A Spike 2 game is a dynamically linked ARM Linux program, a fixed-address executable (loaded at
0x8000) and stripped: its variables sit at fixed addresses, which libpinmame reads through the
driver (core_readMemoryHook), but there are no symbols to name them (Spike 1's spike1_memmap.py
reads those). The service menu's tables are found by their structure instead: each has a 12-byte
descriptor {data, count, entry size} in the program's writable segment, and its entries point at
their names. Everything comes from the program, nothing is typed in by hand:

  adjustments     44-byte entries: +0 the value's block (an i32, then its check word), +4 default,
                  +8 minimum, +0xc maximum, +0x10 step, +0x18 the name, +0x20 its help text.
                  Keyed by the table's own index
  audits          the service menu's audit entries, 28 bytes: +0 a function (computed audits), +4
                  the name, +8 its names in five languages, +0xc help, +0x10 the audit's index
                  << 16 | its kind; the index picks a 16-byte entry of the audit table, whose first
                  word is the audit's block (a u32 count first). Keyed by the menu's index
  game_state      free play, balls per game and the credit limit from the adjustments; credits,
                  players, the player up, the ball, game over and the four scores at the addresses
                  measured for the title in spike2_memmap_state.json (beside this script, or
                  --state): the game keeps those in plain variables that no table names, found by
                  running the game in the harness (how: that file's notes)
  high_scores,    36-byte entries: +0 the entry's block (initials at +0x20, the value at +0x48 as a
  mode_champions  u64), +4 the default initials, +8 a default name, +0x14 the title. GRAND
                  CHAMPION and HIGH SCORE #n are the high scores, the rest the mode champions (a
                  champion's value is whatever that mode counts: a score or a tally)

Found in Deadpool 1.16, D&D 1.01, King Kong 0.97, Bond 60th 1.11, Jurassic Park 1.16, Star Wars
1.31, The Beatles 1.29, Rush 1.19, Iron Maiden 1.18, Stranger Things 1.13, TMNT 1.59 (Guardians
1.15: no high-score table of this form; Aerosmith 1.15: none of them). The platform file
(--platform) is the same for every title. --list prints the tables found and exits.
"""
import argparse
import json
import os
import struct
import sys


class Program:
    """A 32-bit little-endian ARM ELF: the bytes of its loaded segments."""

    def __init__(self, path):
        self.b = open(path, 'rb').read()
        b = self.b
        if b[:4] != b'\x7fELF' or b[4] != 1 or b[5] != 1:
            raise SystemExit('%s: not a 32-bit little-endian ELF' % path)
        phoff, = struct.unpack_from('<I', b, 0x1c)
        phentsize, phnum = struct.unpack_from('<HH', b, 0x2a)
        self.segs = []
        for i in range(phnum):
            t, off, va, pa, fsz, msz, fl, al = struct.unpack_from('<8I', b, phoff + i * phentsize)
            if t == 1:  # PT_LOAD
                self.segs.append((va, off, fsz, msz, fl))
        rw = [s for s in self.segs if s[4] & 2]
        if not rw:
            raise SystemExit('%s: no writable segment' % path)
        self.rw = rw[0]

    def off(self, va):
        for sva, off, fsz, msz, fl in self.segs:
            if sva <= va < sva + fsz:
                return off + va - sva
        return None

    def u32(self, va):
        o = self.off(va)
        return struct.unpack_from('<I', self.b, o)[0] if o is not None else 0

    def words(self, va, n):
        o = self.off(va)
        return struct.unpack_from('<%dI' % n, self.b, o) if o is not None else (0,) * n

    def text(self, va, limit=96):
        """A printable NUL-terminated string at va, else None."""
        o = self.off(va) if va else None
        if o is None:
            return None
        e = self.b.find(b'\0', o, o + limit)
        if e < 0:
            return None
        s = self.b[o:e].decode('latin1')
        return s if all(32 <= ord(c) < 127 or c == '\n' for c in s) else None


def descriptors(p):
    """Every {data, count, size} in the writable segment that describes a table inside it."""
    va0, off0, fsz, msz, fl = p.rw
    out = []
    for o in range(off0, off0 + fsz - 12, 4):
        data, count, size = struct.unpack_from('<III', p.b, o)
        if 2 <= count <= 5000 and 4 <= size <= 0x100 and size % 4 == 0 and va0 <= data and data + count * size <= va0 + fsz:
            out.append((data, count, size))
    return out


def names_at(p, data, count, size, field, sample=40):
    n = min(count - 1, sample)
    return sum(1 for i in range(1, n + 1) if p.text(p.u32(data + i * size + field))) >= 0.6 * n if n > 0 else False


def find_tables(p):
    t = {}
    descs = descriptors(p)
    for data, count, size in descs:
        if size == 0x2c and 'adjustments' not in t and names_at(p, data, count, size, 0x18) \
                and p.text(p.u32(data + 0x18)) == 'INVALID':
            t['adjustments'] = (data, count, size)
        elif size == 0x1c and 'audit_display' not in t and names_at(p, data, count, size, 4) \
                and p.text(p.u32(data + 4)) == 'INVALID':
            t['audit_display'] = (data, count, size)
        elif size == 0x24 and 'hstd' not in t and names_at(p, data, count, size, 0x14) and names_at(p, data, count, size, 4) \
                and any(p.text(p.u32(data + i * size + 0x14)) == 'GRAND CHAMPION' for i in range(1, min(count, 4))):
            t['hstd'] = (data, count, size)
    if 'audit_display' in t:
        data, count, size = t['audit_display']
        # the audit table: an entry for every index the menu uses (King Kong 0.97 has 287 for its
        # menu's 279: audits it does not show), each a block in the writable segment
        top = max(p.u32(data + i * size + 0x10) >> 16 for i in range(count))
        fits = [(c - top, (d, c, s)) for d, c, s in descs
                if top < c <= top + 64 and s == 0x10 and all(p.rw[0] <= p.u32(d + i * s) < p.rw[0] + p.rw[3] for i in range(1, min(c, 8)))]
        if fits:
            t['audit_values'] = min(fits)[1]
    return t


def hexa(v):
    return '0x%08X' % v


def field(label, start, encoding, length=None, **more):
    f = {'label': label, 'start': hexa(start), 'encoding': encoding}
    if length is not None:
        f['length'] = length
    f.update(more)
    return f


def adjustments(p, t):
    out = {}
    data, count, size = t['adjustments']
    for i in range(1, count):
        block = p.u32(data + i * size)
        label = (p.text(p.u32(data + i * size + 0x18)) or '').strip()
        if not block or not label or label == 'INVALID':
            continue
        out['%03d' % i] = field(label, block, 'int', 4)
    return {'Adjustments': out}


def audits(p, t):
    out = {}
    vdata, vcount, vsize = t['audit_values']
    data, count, size = t['audit_display']
    for i in range(1, count):
        func, name, langs, help_text, kind_index = p.words(data + i * size, 5)
        label = (p.text(name) or '').strip()
        index = kind_index >> 16
        if func or not index or index >= vcount or not label or label.startswith('HIDDEN'):
            continue
        block = p.u32(vdata + index * vsize)
        if block:
            out['%03d' % i] = field(label, block, 'int', 4)
    return {'Audits': out}


def game_state(p, t, measured):
    """Free play, balls per game and the credit limit from the adjustments (every title); the rest -
    credits, players, the player up, the ball, game over, the scores - at the addresses measured for
    the title (spike2_memmap_state.json): the game keeps them in plain variables, which the program
    reaches through addresses built in its code, so no table names them"""
    gs = {}
    data, count, size = t['adjustments']
    by_name = {}
    for i in range(1, count):
        label = (p.text(p.u32(data + i * size + 0x18)) or '').strip()
        by_name.setdefault(label, p.u32(data + i * size))
    for key, label, encoding in (('free_play', 'FREE PLAY', 'bool'), ('ball_count', 'BALLS PER GAME', 'int'), ('max_credits', 'CREDIT LIMIT', 'int')):
        if by_name.get(label):
            gs[key] = field(label.title(), by_name[label], encoding, 4)
    if measured:
        a = lambda k: int(measured[k], 16)
        gs['credits'] = field('Credits', a('credits'), 'int', 1)
        gs['player_count'] = field('Player Count', a('player_count'), 'int', 4)
        gs['current_player'] = field('Player', a('current_player'), 'int', 1)
        gs['current_ball'] = field('Ball', a('current_ball'), 'int', 1)
        gs['game_over'] = field('Game Over', a('game_over'), 'bool', 1, mask=measured.get('game_over_mask', '0x10'))
        gs['scores'] = [field('Player %d' % (i + 1), a('scores') + 8 * i, 'int', 8) for i in range(4)]
    return gs


def high_scores(p, t):
    scores, champions = [], []
    data, count, size = t['hstd']
    for i in range(1, count):
        block, initials, name, getter, unused, title = p.words(data + i * size, 6)
        title = (p.text(title) or '').strip()
        if not block or not title or title == 'INVALID':
            continue
        row = {'label': title.title(),
               'initials': {'start': hexa(block + 0x20), 'encoding': 'ch', 'length': 3, 'null': 'terminate'},
               'score': {'start': hexa(block + 0x48), 'encoding': 'int', 'length': 8}}
        (scores if title == 'GRAND CHAMPION' or title.startswith('HIGH SCORE') else champions).append(row)
    return scores, champions


PLATFORM = {
    '_notes': [
        'Stern Spike 2: a dynamically linked ARMv7 Linux program on an i.MX6 CPU board. PinMAME runs',
        'it in its own memory (src/spike2), not as CPU 0, and reads it for a map through the driver',
        '(core_readMemoryHook). The game\'s variables are at the program\'s fixed addresses: its data',
        'and bss, from 0x8000, below the brk heap and the mmap area. Settings, audits and high scores',
        'live there too, loaded from the game\'s NVRAM files at boot and saved as they change.'
    ],
    'cpu': 'ARMv7',
    'endian': 'little',
    'memory_layout': [
        {'label': 'Program data', 'address': '0x00008000', 'size': '0x37FF8000', 'type': 'ram'}
    ]
}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('program')
    ap.add_argument('roms', nargs='*')
    ap.add_argument('-o', '--output')
    ap.add_argument('--platform', help='also write the platform file here')
    ap.add_argument('--list', action='store_true', help='print the tables found and exit')
    ap.add_argument('--state', default=os.path.join(os.path.dirname(os.path.abspath(__file__)), 'spike2_memmap_state.json'),
                    help='measured game-state addresses, by set')
    a = ap.parse_args()
    p = Program(a.program)
    t = find_tables(p)
    if a.list:
        for k in ('adjustments', 'audit_display', 'audit_values', 'hstd'):
            print('%-14s %s' % (k, 'data %#x, %d entries of %#x' % t[k] if k in t else 'not found'))
        return
    missing = [k for k in ('adjustments', 'audit_display', 'audit_values', 'hstd') if k not in t]
    if missing:
        raise SystemExit('%s: not found: %s (a title older than this table form?)' % (a.program, ', '.join(missing)))
    if not a.roms:
        raise SystemExit('name the ROM (set) the map is for')
    scores, champions = high_scores(p, t)
    measured = None
    if os.path.exists(a.state):
        states = json.load(open(a.state))
        measured = next((states[r] for r in a.roms if r in states), None)
    m = {
        '_notes': [
            'Generated by PinMAME\'s scripts/spike2/spike2_memmap.py from the game program\'s own',
            'tables. Adjustments are keyed by the game\'s adjustment table index, audits by its audit',
            'menu index (the service menu\'s order); values of list-type adjustments are their index',
            'in the list. A mode champion\'s value is what that mode counts.'
        ],
        '_fileformat': 0.9,
        '_metadata': {
            'version': 1,
            'license': 'Open Data Commons Open Database License (ODbL) v1.0',
            'platform': 'stern-spike2',
            'roms': a.roms
        },
        'game_state': game_state(p, t, measured),
        'high_scores': scores,
        'mode_champions': champions,
        'adjustments': adjustments(p, t),
        'audits': audits(p, t)
    }
    text = json.dumps(m, indent=2) + '\n'
    if a.output:
        open(a.output, 'w', newline='\n').write(text)
    else:
        sys.stdout.write(text)
    if a.platform:
        open(a.platform, 'w', newline='\n').write(json.dumps(PLATFORM, indent=2) + '\n')


if __name__ == '__main__':
    main()
