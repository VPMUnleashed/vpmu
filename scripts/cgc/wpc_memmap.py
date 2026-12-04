#!/usr/bin/env python3
# license:BSD-3-Clause
"""PinMAME's memory maps for Chicago Gaming's WPC remakes (mmr_300, afmr_100, mbr_103), in the
pinmame-nvram-maps format.

usage: wpc_memmap.py --title mm|afm|mb --stock <stock map.json> [--adjustments <adjustments.json>]
                     [-o <map.json>] [--platform <platform.json>]

The remakes run CGC's emumm, which emulates a WPC-95 board running the stock Williams ROM (mm_10,
afm_11, mb_106b). The driver (src/wpc/cgcwpc.c, core_readMemoryHook) answers a map's reads from
0x0000-0xFFFF with the 6809's 64 KB, as PinMAME's own WPC games have it, and from 0x10000 on with
emumm's own memory. So a map is three parts:

  the stock map   --stock: pinmame-nvram-maps' map of the Williams ROM (maps/williams/wpc/mm_10,
                  afm_11, mb_106): game state, high scores, mode champions, audits, checksums, as
                  they are. Its adjustments, if any, are replaced by the next part.
  Williams        --adjustments (default wpc_adjustments/<rom>.json beside this script): every
  adjustments     adjustment the ROM's tables define, A.1 Standard to A.5 Printer. Each is a 16-bit
                  word in the 6809's NVRAM, in table order after the Adjustments checksum block's
                  first word (system rows, then game rows); a list item is the word's low byte.
                  Labels, ranges, value lists and display texts are the ROM's; defaults are the
                  factory NVRAM of the stock set booted in PinMAME. mm_10's A.1 and A.2 are
                  pinmame-nvram-maps' own (measured on screen) as they are. How the ROM tables were
                  read: wpc_adjustments/README.md
  CGC's menus     emumm's own operator menus (the Remake sections): each setting is a 32-bit word in
                  emumm's `sam` block (MM from sam + 0x428, AFM and MB from sam + 0x20C), the block
                  emumm loads from and saves to samadj.bin. The menus (sam_menu_main and the others)
                  give each item's name and type; sam_menu_adjust gives the type's word and range;
                  the value texts are emumm's own, from running its menu_adjustment_name() on each
                  value; defaults are the image's samadj.bin. RED, GREEN and BLUE show as percent
                  (value x 100 / 31)

The addresses from 0x10000 on are those of each image's emumm build (MM 3.0.0, AFM 1.0, MB 1.0.3
B6), which is not stripped: `sam` is its own symbol.
"""
import argparse
import copy
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TITLES = {'mm': ('mmr_300', 'mm_10', 'Medieval Madness'), 'afm': ('afmr_100', 'afm_11', 'Attack From Mars'),
          'mb': ('mbr_103', 'mb_106b', 'Monster Bash')}

# per title: emumm's sam block; its menus as (section, [(item, type)]); each type's setting as
# (offset in sam, samadj.bin's default, kind): ('enum', texts) | ('percent', min, max) | ('int', min, max)
CGC = {
    'mm': {
        'sam': 0x4D4868, 'block': 0x428,
        'menus': [
            ('Remake: Main', [('DISPLAY COLOR', 1), ('RED', 2), ('GREEN', 3), ('BLUE', 4), ('INCANDESCENT EMULATION', 6), ('BACKBOX BRIGHTNESS', 11), ('PLAYFIELD BRIGHTNESS', 14), ('COLORIZE', 12)]),
            ('Remake: Coils', [('FLIPPER STRENGTH', 5), ('POPPER STRENGTH', 8), ('CATAPULT STRENGTH', 9), ('TROUGH POP STRENGTH', 13), ('SOLENOID STRENGTH', 10), ('SHAKER STRENGTH', 7)]),
        ],
        'settings': {
            1: (0x428, 6, ('enum', ['AMBER', 'AMBER 2', 'AMBER 3', 'GOLD', 'SCHOOL BUS', 'LIME', 'GREEN', 'CYAN', 'SKY', 'BLUE', 'AZURE', 'MAGENTA', 'VIOLET', 'FLAMINGO', 'RED', 'SILVER', 'WHITE'])),
            2: (0x42C, 10, ('percent', 0, 31)),
            3: (0x430, 31, ('percent', 0, 31)),
            4: (0x434, 5, ('percent', 0, 31)),
            5: (0x43C, 26, ('enum', ['FULL', '-25', '-24', '-23', '-22', '-21', '-20', '-19', '-18', 'MIN', '-16', '-15', '-14', '-13', '-12', '-11', '-10', '-9', '-8', '-7', '-6', '-5', '-4', '-3', '-2', '-1', 'DEFAULT', '+1', '+2', '+3', '+4', '+5', 'MAX'])),
            6: (0x438, 1, ('enum', ['OFF', 'SLOW', 'MEDIUM', 'FAST'])),
            7: (0x440, 2, ('enum', ['OFF', 'LIGHT', 'DEFAULT', 'STRONG'])),
            8: (0x448, 2, ('enum', ['MAX', 'MIN', 'DEFAULT', '+1'])),
            9: (0x44C, 1, ('enum', ['MAX', 'DEFAULT', '+1', '+2'])),
            10: (0x450, 1, ('enum', ['MIN', 'DEFAULT', '+1', 'MAX'])),
            11: (0x454, 4, ('enum', ['MIN', '-3', '-2', '-1', 'MAX'])),
            12: (0x478, 1, ('enum', ['OFF', 'ON'])),
            13: (0x47C, 1, ('enum', ['MIN', 'DEFAULT', '+1', 'MAX'])),
            14: (0x480, 0, ('enum', ['NORMAL', 'LOW'])),
        },
    },
    'afm': {
        'sam': 0x4CAC04, 'block': 0x20C,
        'menus': [
            ('Remake: Display', [('DISPLAY COLOR', 1), ('RED', 2), ('GREEN', 3), ('BLUE', 4), ('COLORIZE', 12)]),
            ('Remake: Lighting', [('INCANDESCENT EMULATION', 6), ('BACKBOX GI CONTROL', 25), ('BACKBOX BRIGHTNESS', 11), ('PLAYFIELD GI', 16), ('PLAYFIELD LED', 17), ('MINI-SAUCERS', 18), ('SPEAKER LED', 21), ('BIG SAUCER', 19)]),
            ('Remake: Coils', [('FLIPPER STRENGTH', 5), ('TROUGH POP STRENGTH', 13), ('JETS STRENGTH', 31), ('SLINGS STRENGTH', 32), ('AUTO PLUNGER STRENGTH', 30), ('DIVERTER STRENGTH', 33), ('SHAKER STRENGTH', 7)]),
            ('Remake: Game', [('L POPPER STRENGTH', 23), ('R POPPER STRENGTH', 24), ('MARTIAN STRENGTH', 15), ('STROBE LIGHT', 34)]),
            ('Remake: Topper', [('MARTIAN DURATION', 26), ('CITY LEDS', 27), ('MINI-SAUCERS', 28)]),
        ],
        'settings': {
            1: (0x20C, 6, ('enum', ['AMBER', 'AMBER 2', 'AMBER 3', 'GOLD', 'SCHOOL BUS', 'LIME', 'GREEN', 'CYAN', 'SKY', 'BLUE', 'AZURE', 'MAGENTA', 'VIOLET', 'FLAMINGO', 'RED', 'SILVER', 'WHITE'])),
            2: (0x210, 10, ('percent', 0, 31)),
            3: (0x214, 31, ('percent', 0, 31)),
            4: (0x218, 5, ('percent', 0, 31)),
            5: (0x220, 26, ('enum', ['FULL', 'MIN', '-24', '-23', '-22', '-21', '-20', '-19', '-18', '-17', '-16', '-15', '-14', '-13', '-12', '-11', '-10', '-9', '-8', '-7', '-6', '-5', '-4', '-3', '-2', '-1', 'DEFAULT', '+1', '+2', '+3', '+4', '+5', 'MAX'])),
            6: (0x21C, 1, ('enum', ['OFF', 'SLOW', 'MEDIUM', 'FAST'])),
            7: (0x224, 2, ('enum', ['OFF', 'LIGHT', 'DEFAULT', 'STRONG'])),
            11: (0x238, 4, ('enum', ['MIN', '-3', '-2', '-1', 'MAX'])),
            12: (0x25C, 1, ('enum', ['OFF', 'ON'])),
            13: (0x260, 1, ('enum', ['MIN', 'DEFAULT', '+1', 'MAX'])),
            15: (0x27C, 2, ('enum', ['OFF', 'LIGHT', 'MEDIUM', 'STRONG'])),
            16: (0x26C, 4, ('enum', ['MIN', '-3', '-2', '-1', 'MAX'])),
            17: (0x268, 4, ('enum', ['MIN', '-3', '-2', '-1', 'MAX'])),
            18: (0x274, 3, ('enum', ['OFF', 'RED', 'GREEN', 'INTERACTIVE'])),
            19: (0x278, 4, ('enum', ['OFF', 'RED', 'GREEN', 'BLUE', 'INTERACTIVE'])),
            21: (0x280, 4, ('enum', ['OFF', 'RED', 'GREEN', 'BLUE', 'INTERACTIVE'])),
            23: (0x29C, 3, ('enum', ['-3', '-2', '-1', 'MAX'])),
            24: (0x2A0, 3, ('enum', ['-3', '-2', '-1', 'MAX'])),
            25: (0x2A4, 0, ('enum', ['STOCK', 'MIRROR PF. GI', 'ALWAYS ON'])),
            26: (0x2A8, 2, ('enum', ['OFF', 'LIGHT', 'FULL'])),
            27: (0x2AC, 5, ('enum', ['OFF', 'RED', 'GREEN', 'BLUE', 'WHITE', 'INTERACTIVE'])),
            28: (0x2B0, 2, ('enum', ['OFF', 'ON', 'INTERACTIVE'])),
            30: (0x2B8, 1, ('enum', ['MIN', 'DEFAULT', '+1', 'MAX'])),
            31: (0x2BC, 1, ('enum', ['MIN', 'DEFAULT', '+1', 'MAX'])),
            32: (0x2C0, 1, ('enum', ['MIN', 'DEFAULT', '+1', 'MAX'])),
            33: (0x2C4, 1, ('enum', ['MIN', 'DEFAULT', '+1', 'MAX'])),
            34: (0x2C8, 1, ('enum', ['MIN', 'DEFAULT', '+1', 'MAX'])),
        },
    },
    'mb': {
        'sam': 0x46BB97C, 'block': 0x20C,
        'menus': [
            ('Remake: Display', [('DISPLAY COLOR', 1), ('RED', 2), ('GREEN', 3), ('BLUE', 4), ('COLORIZE', 12)]),
            ('Remake: Lighting (LE)', [('INCANDESCENT EMULATION', 6), ('PLAYFIELD LED BRIGHTNESS', 17), ('BACKBOX BRIGHTNESS', 11), ('BACKBOX GI CONTROL', 25), ('SPEAKER LED', 21), ('UPPER STRIP', 51), ('STRIP BRIGHTNESS', 38)]),
            ('Remake: Lighting (CE)', [('INCANDESCENT EMULATION', 6), ('PLAYFIELD LED BRIGHTNESS', 17), ('BACKBOX BRIGHTNESS', 11), ('BACKBOX GI CONTROL', 25), ('PLAYFIELD GI BRIGHTNESS', 16)]),
            ('Remake: GI', [('PLAYFIELD GI BRIGHTNESS', 16), ('RGB GI ACTION', 39), ('WHITE RGB GI PRESETS', 40), ('RED', 35), ('GRN', 36), ('BLU', 37)]),
            ('Remake: Coils', [('FLIPPER STRENGTH', 5), ('TROUGH POP STRENGTH', 13), ('JETS STRENGTH', 31), ('SLINGS STRENGTH', 32), ('AUTO PLUNGER STRENGTH', 30), ('SHAKER STRENGTH', 7), ('SHAKER MODE', 53)]),
            ('Remake: Game', [('L EJECT STRENGTH', 23), ('R POPPER STRENGTH', 24), ('R POPPER EXTRA TIME', 54)]),
        ],
        'settings': {
            1: (0x20C, 6, ('enum', ['AMBER', 'AMBER 2', 'AMBER 3', 'GOLD', 'SCHOOL BUS', 'LIME', 'GREEN', 'CYAN', 'SKY', 'BLUE', 'AZURE', 'MAGENTA', 'VIOLET', 'FLAMINGO', 'RED', 'SILVER', 'WHITE'])),
            2: (0x210, 10, ('percent', 0, 31)),
            3: (0x214, 31, ('percent', 0, 31)),
            4: (0x218, 5, ('percent', 0, 31)),
            5: (0x220, 26, ('enum', ['FULL', 'MIN', '-24', '-23', '-22', '-21', '-20', '-19', '-18', '-17', '-16', '-15', '-14', '-13', '-12', '-11', '-10', '-9', '-8', '-7', '-6', '-5', '-4', '-3', '-2', '-1', 'DEFAULT', '+1', '+2', '+3', '+4', '+5', 'MAX'])),
            6: (0x21C, 1, ('enum', ['OFF', 'SLOW', 'MEDIUM', 'FAST'])),
            7: (0x224, 2, ('enum', ['OFF', 'LIGHT', 'DEFAULT', 'STRONG'])),
            11: (0x238, 4, ('enum', ['MIN', '-3', '-2', '-1', 'MAX'])),
            12: (0x25C, 1, ('enum', ['OFF', 'ON'])),
            13: (0x260, 1, ('enum', ['MIN', 'DEFAULT', '+1', 'MAX'])),
            16: (0x26C, 4, ('enum', ['MIN', '-3', '-2', '-1', 'MAX'])),
            17: (0x268, 4, ('enum', ['MIN', '-3', '-2', '-1', 'MAX'])),
            21: (0x280, 4, ('enum', ['OFF', 'RED', 'GREEN', 'BLUE', 'INTERACTIVE'])),
            23: (0x29C, 1, ('enum', ['MIN', 'DEFAULT', '+1', 'MAX'])),
            24: (0x2A0, 1, ('enum', ['MIN', 'DEFAULT', '+1', 'MAX'])),
            25: (0x2A4, 0, ('enum', ['STOCK', 'MIRROR PF. GI', 'ALWAYS ON'])),
            30: (0x2B8, 1, ('enum', ['MIN', 'DEFAULT', '+1', 'MAX'])),
            31: (0x2BC, 1, ('enum', ['MIN', 'DEFAULT', '+1', 'MAX'])),
            32: (0x2C0, 1, ('enum', ['MIN', 'DEFAULT', '+1', 'MAX'])),
            35: (0x2CC, 255, ('int', 0, 255)),
            36: (0x2D0, 125, ('int', 0, 255)),
            37: (0x2D4, 125, ('int', 0, 255)),
            38: (0x2D8, 2, ('enum', ['LOW', 'MEDIUM', 'DEFAULT', 'HIGH'])),
            39: (0x2DC, 1, ('enum', ['WHITE', 'INTERACTIVE'])),
            40: (0x2E0, 1, ('enum', ['CUSTOM', 'WARM WHITE', 'COOL WHITE', 'CE UPGRADE WHITE'])),
            51: (0x30C, 5, ('enum', ['OFF', 'RED', 'GREEN', 'BLUE', 'WHITE', 'INTERACTIVE'])),
            53: (0x310, 0, ('enum', ['DEFAULT', 'LENGTHY', 'SHAKY'])),
            54: (0x314, 0, ('enum', ['DEFAULT', '+1', '+2', 'MAX'])),
        },
    },
}


def hexa(v):
    return '0x%08X' % v


def cgc_sections(title):
    t = CGC[title]
    out = {}
    for section, rows in t['menus']:
        sect = {}
        for n, (label, ty) in enumerate(rows):
            off, default, kind = t['settings'][ty]
            f = {'label': label.title().replace('Gi', 'GI').replace('Led', 'LED').replace('Rgb', 'RGB'),
                 'start': hexa(t['sam'] + off), 'encoding': kind[0] if kind[0] != 'percent' else 'int', 'length': 4,
                 'endian': 'little', 'default': default}
            if kind[0] == 'enum':
                f['values'] = kind[1]
            else:
                f['min'], f['max'] = kind[1], kind[2]
                if kind[0] == 'percent':
                    f['_notes'] = 'Shown as a percentage: value x 100 / 31.'
            sect['%02d' % (n + 1)] = f
        out[section] = sect
    return out


def platform():
    return {
        '_notes': [
            'Chicago Gaming\'s WPC remakes (Medieval Madness, Attack From Mars, Monster Bash): CGC\'s',
            'emumm, an ARM Linux program on a BeagleBone Black, emulating a WPC-95 board that runs the',
            'stock Williams ROM. PinMAME runs emumm in its own memory (src/cgc), not as CPU 0, and reads',
            'it for a map through the driver (core_readMemoryHook): 0x0000-0xFFFF is the 6809\'s 64 KB,',
            'as for PinMAME\'s WPC games (big endian, NVRAM at 0x0000-0x2FFF); from 0x10000 on, emumm\'s',
            'own memory (little endian: those fields say so).'
        ],
        'cpu': '6809',
        'endian': 'big',
        'memory_layout': [
            {'label': 'NVRAM', 'address': '0x0000', 'size': '0x3000', 'type': 'nvram'},
            {'label': 'Banked ROM', 'address': '0x4000', 'size': '0x4000', 'type': 'banked'},
            {'label': 'System ROM', 'address': '0x8000', 'size': '0x8000', 'type': 'rom'},
            {'label': 'emumm program data', 'address': '0x00010000', 'size': '0x04FF0000', 'type': 'ram'}
        ]
    }


def build(title, stock, williams):
    rom_set, rom, name = TITLES[title]
    m = copy.deepcopy(stock)
    m['_notes'] = ['Generated by PinMAME\'s scripts/cgc/wpc_memmap.py for Chicago Gaming\'s %s remake (%s):' % (name, rom_set),
                   'pinmame-nvram-maps\' map of the Williams ROM it runs (%s, version %s), every Williams adjustment'
                   % (rom, stock.get('_metadata', {}).get('version')),
                   'from the ROM\'s tables, and CGC\'s own menus (the Remake sections) at emumm\'s addresses.'] + \
                  ['Stock map: ' + n for n in (stock.get('_notes') or []) if isinstance(n, str)]
    md = m.setdefault('_metadata', {})
    md['platform'] = 'chicago-gaming-wpc-remake'
    md['roms'] = [rom_set]
    md.pop('version', None)
    md['version'] = 1
    adj = copy.deepcopy(williams)
    adj.update(cgc_sections(title))
    m['adjustments'] = adj
    # keep the stock map's key order, adjustments after the audits
    order = [k for k in m if k != 'adjustments']
    i = order.index('audits') + 1 if 'audits' in order else len(order)
    order.insert(i, 'adjustments')
    return {k: m[k] for k in order}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--title', required=True, choices=sorted(TITLES))
    ap.add_argument('--stock', required=True, help='pinmame-nvram-maps\' map of the Williams ROM')
    ap.add_argument('--adjustments', help='the Williams adjustments (default wpc_adjustments/<rom>.json)')
    ap.add_argument('-o', '--output')
    ap.add_argument('--platform', help='also write the platform file here')
    a = ap.parse_args()
    rom = TITLES[a.title][1]
    stock = json.load(open(a.stock))
    williams = json.load(open(a.adjustments or os.path.join(HERE, 'wpc_adjustments', rom + '.json')))
    text = json.dumps(build(a.title, stock, williams), indent=2) + '\n'
    if a.output:
        open(a.output, 'w', newline='\n').write(text)
    else:
        sys.stdout.write(text)
    if a.platform:
        open(a.platform, 'w', newline='\n').write(json.dumps(platform(), indent=2) + '\n')


if __name__ == '__main__':
    main()
