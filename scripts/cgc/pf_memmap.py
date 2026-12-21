#!/usr/bin/env python3
# license:BSD-3-Clause
"""PinMAME's memory map for Pulp Fiction (pulpf_102, pulpf_104), in the pinmame-nvram-maps format.

usage: pf_memmap.py [--set pulpf_102|pulpf_104] [-o <map.json>] [--platform <platform.json>]

The game is Play Mechanix's `pin`, a Linux program without a symbol table, so the addresses are
each build's. 1.02's were found by reading the program's memory while it played (cgc_lptest
--dump-memory) against what its displays and its service menu showed; 1.04's from 1.02's, by the
code that uses each (the same routines, moved), then checked the same way. The addresses below are
1.02's (PROGRAMS has 1.04's). The FRAM and its layout, the adjustment table (129 records, the same
in both) and the audits do not change. libpinmame reads them through the driver
(core_readMemoryHook):

  game_state      the program's state word (0x4503B4: attract mode, a game, the service menu, a
                  ball search), the players in the game (0x456C24; it keeps the last game's count
                  once that is over) and the credits, in the program's copy of its FRAM's credit
                  block (0x44F7AC; 0x44C208 holds them too). Game over, the ball, the player up and
                  the scores are words the driver answers at 0x1000 (src/cgc/cgc_pinmame.cpp): the
                  program keeps them in a block that is not at a fixed address

The state word and the second credit count are from David Vanderburgh's cgcpf_emu, which runs the
same program (github.com/davidvanderburgh/pinball-asset-decryptor, tools/cgcpf_emu), checked here.
  high_scores,    the program's working copy of its FRAM, at 0xEDF58: a 32-bit score, then the
  mode_champions  initials back to front. Grand Champion is at 0xDC of the FRAM, High Score 1-4
                  after it, the mode champions from 0x104, in the order of the program's list of
                  them (0xAD030)
  adjustments     the same copy: every adjustment, a 16-bit value at 0x3A4 + 2 x its index in the
                  program's adjustment table (0x9DFA4, 129 records of 28 bytes: default, index,
                  min, max, step, scale, display type, flags, the two words of its name, its value
                  list). The menus show index 0-46 as System 1-47, 50-91 as Game 1-42, 110-123 as
                  HSTD 1-14 and 94-104 as Coil Strength 1-11 (the manual's 04.01-04.11); the other
                  records are named UNUSED. Keyed by the menu's item number. A list-type value is
                  an index into its list (value - min); the pricing presets are the program's own
                  table (0x9EE14: CUSTOM is 0, then 59 presets), the currencies two words a line.
                  Scores are stored / 1000 (scale), times in seconds, tenths or hundredths of a
                  second as the display type shows them; a numeric item's value list names its
                  minimum ('OFF', 'NONE', 'DISABLE'). Labels follow the manual (PFP 1.6)
  audits          the same copy, 32-bit counts: the earnings audits at 0x338, their lifetime totals
                  56 bytes after them, and the standard audits from Starts (0x30) to Kahuna 6X
                  (0x9C). Placed by the counts the program logs at power-up (its "Powerup Audit
                  Dump" in /tmp/z4.log: PF_GAMELOG, src/cgc/README.md) against the FRAM, and the
                  feature totals (the dump's "Feature Historic Totals": the games played at 0x16C,
                  then a count and its points for each of 33 features, 12 bytes apart from 0x170).
                  Not Watchdogs, Exceptions and Badtraps: always 0 here, so their place is not
                  pinned down
"""
import argparse
import json
import sys

# Each release's addresses: the state word, the players in the game, the credits (the program's
# copy of its FRAM's credit block), its working copy of the FRAM and its data and bss
PROGRAMS = {
    'pulpf_102': {'version': '1.02', 'state': 0x4503B4, 'players': 0x456C24, 'credits': 0x44F7AC,
                  'fram': 0xEDF58, 'data': (0x9CEC4, 0x4E55EC)},
    'pulpf_104': {'version': '1.04', 'state': 0x45AB18, 'players': 0x46182C, 'credits': 0x459F14,
                  'fram': 0xF85EC, 'data': (0xA6EAC, 0x4F0208)},
}
P = PROGRAMS['pulpf_102']  # the set being written (main)
FRAM = P['fram']  # the program's working copy of its FRAM
STATE = 0x1000  # the driver's words: game over, ball, player up, -, the four scores

ADJ_AT = 0x3A4  # adjustment i (its index in the program's table) at FRAM + ADJ_AT + 2i
# (menu, first index, items): item n of the menu is index first + n - 1
MENUS = [('System', 0, 47), ('Game', 50, 42), ('High Scores', 110, 14), ('Coil Strength', 94, 11)]
# The program's adjustment table: (index, label, kind, default, min, max, extra); kind: int, enum,
# score (stored / 1000), seconds, tenths, hundredths (of a second); extra: values, special, suffix
PRESETS = [
    'CUSTOM', 'USA 1', 'USA 2', 'USA 3', 'USA 5', 'USA 7', 'USA 8', 'USA 9', 'USA 10', 'USA 11', 'USA 12', 'USA 13',
    'AUS 1', 'AUS 2', 'AUS 3', 'AUS 4', 'AUS 5', 'AUS 6', 'CAN 1', 'CAN 2', 'HRV 1', 'DNK 1', 'DNK 2', 'EUR 1',
    'EUR 2', 'EUR 3', 'EUR 4', 'EUR 5', 'EUR 6', 'EUR 7', 'EUR 8', 'EUR 9', 'EUR 10', 'EUR 11', 'EUR 12', 'JPN 1',
    'JPN 2', 'NZL 1', 'NZL 2', 'NOR 1', 'NOR 2', 'NOR 3', 'NOR 4', 'RUS 1', 'ZAF 1', 'ZAF 2', 'SWE 1', 'SWE 2',
    'CHE 1', 'CHE 2', 'TWN 1', 'GBR 1', 'GBR 2', 'GBR 3', 'GBR 4', 'GBR 5', 'GBR 6', 'TOKEN', 'SWIPE', 'TAP',
]
CURRENCIES = [
    'USA DOLLAR', 'AUS DOLLAR', 'CAN DOLLAR', 'HRV KUNA', 'DNK KRONER', 'EU EURO', 'JPN YEN', 'NZL DOLLAR',
    'NOR KRONE', 'RUS RUBLE', 'ZAF RAND', 'SWE KRONA', 'SWISS FRANC', 'TWN DOLLAR', 'GBR POUND', 'GENERIC TOKEN',
    'GENERIC SWIPE', 'GENERIC TAP',
]
ADJUSTMENTS = [
    (0, 'Pricing Preset', 'enum', 9, 0, 59, {'values': PRESETS}),
    (1, 'Left Coin Units', 'int', 1, 1, 255, {}),
    (2, 'Right Coin Units', 'int', 1, 1, 255, {}),
    (3, 'Dollar Bill Validator Units', 'int', 1, 1, 255, {}),
    (4, 'Currency Type', 'enum', 0, 0, 17, {'values': CURRENCIES}),
    (5, 'Units / Currency', 'int', 4, 1, 19, {}),
    (6, 'Units / Credit', 'int', 4, 1, 20, {}),
    (7, 'Units Bonus 1', 'int', 8, 0, 200, {'special': {0: 'OFF'}}),
    (8, 'Bonus 1 Credits', 'int', 1, 0, 20, {}),
    (9, 'Units Bonus 2', 'int', 0, 0, 200, {'special': {0: 'OFF'}}),
    (10, 'Bonus 2 Credits', 'int', 0, 0, 20, {}),
    (11, 'Free Play', 'enum', 0, 0, 1, {'values': ['NO', 'YES']}),
    (12, 'Maximum Credits', 'int', 20, 20, 99, {}),
    (13, 'Display Brightness', 'enum', 2, 0, 2, {'values': ['LOW', 'MEDIUM', 'HIGH']}),
    (14, 'Lamp Ramp', 'enum', 2, 0, 3, {'values': ['OFF', 'SLOW', 'NORMAL', 'FAST']}),
    (15, 'Lamp Brightness', 'int', 255, 25, 255, {}),
    (16, 'G.I. Brightness', 'int', 255, 150, 255, {}),
    (17, 'G.I. Color', 'enum', 0, 0, 2, {'values': ['WARM', 'COOL', 'CUSTOM']}),
    (18, 'Custom G.I. Red', 'int', 255, 0, 255, {}),
    (19, 'Custom G.I. Green', 'int', 160, 0, 255, {}),
    (20, 'Custom G.I. Blue', 'int', 15, 0, 255, {}),
    (21, 'Volume, Game', 'int', 8, 0, 32, {}),
    (22, 'Volume, Attract', 'int', 1, 0, 32, {}),
    (23, 'Balance, Music', 'int', 30, 0, 32, {}),
    (24, 'Balance, Backbox', 'int', 28, 0, 32, {}),
    (25, 'Balance, Cabinet', 'int', 32, 0, 32, {}),
    (26, 'Minimum Volume', 'int', 0, 0, 5, {}),
    (27, 'Attract Sounds', 'enum', 1, 0, 2, {'values': ['OFF', 'SOME', 'ALWAYS']}),
    (28, 'Balls Per Game', 'int', 3, 1, 5, {}),
    (29, 'Tilt Warnings', 'int', 3, 0, 10, {}),
    (30, 'Maximum Extra Balls', 'int', 2, 0, 20, {}),
    (31, 'Maximum Extra Balls Per Ball', 'int', 2, 0, 20, {}),
    (32, 'Replay System', 'enum', 0, 0, 1, {'values': ['FIXED', 'AUTO %']}),
    (33, 'Auto Replay Percent', 'int', 5, 0, 20, {'suffix': '%'}),
    (34, 'Auto Replay Start', 'score', 2500, 0, 9900, {}),
    (35, 'Auto Replay Levels', 'int', 1, 1, 4, {}),
    (36, 'Replay Boost', 'score', 100, 0, 3000, {'special': {0: 'OFF'}}),
    (37, 'Replay Level 1', 'score', 2500, 0, 9900, {}),
    (38, 'Replay Level 2', 'score', 0, 0, 9900, {}),
    (39, 'Replay Level 3', 'score', 0, 0, 9900, {}),
    (40, 'Replay Level 4', 'score', 0, 0, 9900, {}),
    (41, 'Replay Award', 'enum', 0, 0, 2, {'values': ['CREDIT', 'BALL', 'AUDIT']}),
    (42, 'Match', 'int', 5, 0, 20, {'special': {0: 'OFF'}, 'suffix': '%'}),
    (43, 'Custom Message', 'enum', 1, 0, 1, {'values': ['NO', 'YES']}),
    (44, 'Set Custom Message', 'enum', 0, 0, 1, {'values': ['NO', 'YES']}),
    (45, 'Game Restart', 'enum', 1, 0, 2, {'values': ['NEVER', 'SLOW', 'INSTANT']}),
    (46, '8-Bit Reset', 'enum', 1, 0, 1, {'values': ['DISABLE', 'ENABLE']}),
    (50, 'Ball Save', 'seconds', 7, 0, 30, {'special': {0: 'OFF'}}),
    (51, 'Ball Save, 3 Balls', 'seconds', 10, 0, 30, {'special': {0: 'OFF'}}),
    (52, 'Ball Save, 4 Balls', 'seconds', 15, 0, 30, {'special': {0: 'OFF'}}),
    (53, 'Safety, Magnet', 'tenths', 15, 0, 50, {'special': {0: 'OFF'}}),
    (54, 'Safety, Subway', 'tenths', 25, 0, 50, {'special': {0: 'OFF'}}),
    (55, 'Safety, Case', 'tenths', 30, 0, 50, {'special': {0: 'OFF'}}),
    (56, 'Safety, Right Eject', 'tenths', 20, 0, 50, {'special': {0: 'OFF'}}),
    (57, 'Flipper Plunger', 'enum', 0, 0, 1, {'values': ['NO', 'YES']}),
    (58, 'Timed Plunger', 'seconds', 0, 0, 300, {'special': {0: 'OFF'}}),
    (59, 'Idle Time', 'seconds', 0, 0, 600, {'special': {0: 'OFF'}}),
    (60, 'Super Skill Timeout', 'seconds', 3, 0, 15, {'special': {0: 'OFF'}}),
    (61, 'Royale With Cheese Timeout', 'seconds', 10, 1, 40, {}),
    (62, 'Drive Fast Timeout', 'seconds', 10, 1, 30, {}),
    (63, 'Drive Fast Reset', 'seconds', 5, 1, 15, {}),
    (64, 'Extra Ball MPH', 'int', 146, 49, 200, {'special': {49: 'DISABLE'}}),
    (65, 'Saucer Cycle', 'hundredths', 75, 25, 475, {}),
    (66, 'Character Start', 'enum', 0, 0, 1, {'values': ['MULTI', 'FIXED']}),
    (67, 'Cast Hold Timeout', 'seconds', 0, 0, 60, {'special': {0: 'BALLEND'}}),
    (68, 'Case Difficulty', 'enum', 1, 0, 2, {'values': ['EASY', 'MEDIUM', 'HARD']}),
    (69, 'Pawn Shop Difficulty', 'enum', 1, 0, 2, {'values': ['EASY', 'MEDIUM', 'HARD']}),
    (70, 'Virtual Locks', 'enum', 0, 0, 1, {'values': ['OFF', 'ON']}),
    (71, 'Lock Count Reset', 'enum', 0, 0, 1, {'values': ['NO', 'YES']}),
    (72, 'Pulp Fiction Difficulty', 'enum', 0, 0, 2, {'values': ['EASY', 'MEDIUM', 'HARD']}),
    (73, 'Frenzy Shots', 'int', 110, 11, 220, {}),
    (74, 'Roll Scene Start', 'enum', 4, 0, 4, {'values': ['TWIST', 'WALLET', 'GOLD-W', 'CLEAN', 'RANDOM']}),
    (75, 'Roll Scene Time', 'seconds', 40, 15, 60, {}),
    (76, 'Extra Ball Level', 'enum', 5, 0, 9, {'values': ['OFF', '2X', '3X', '4X', '5X', '6X', '7X', '8X', '9X', '10X']}),
    (77, 'Kahuna Maximum', 'enum', 3, 3, 6, {'values': ['n/a', 'n/a', 'n/a', '3X', '4X', '5X', '6X']}),
    (78, 'Pulp Fiction Color', 'enum', 0, 0, 1, {'values': ['WARM', 'CUSTOM']}),
    (79, 'Pulp Fiction Red', 'int', 255, 0, 255, {}),
    (80, 'Pulp Fiction Green', 'int', 140, 0, 255, {}),
    (81, 'Pulp Fiction Blue', 'int', 20, 0, 255, {}),
    (82, 'Speech', 'enum', 0, 0, 1, {'values': ['CLEAN', 'PROFANE']}),
    (83, 'Competition Mode', 'enum', 0, 0, 1, {'values': ['NO', 'YES']}),
    (84, 'Coin Door Ball Save', 'enum', 0, 0, 1, {'values': ['NO', 'YES']}),
    (85, 'Coin Door Tilt Off', 'enum', 0, 0, 1, {'values': ['NO', 'YES']}),
    (86, 'Shaker Off', 'enum', 0, 0, 1, {'values': ['NO', 'YES']}),
    (87, "'6' Targets Off", 'enum', 0, 0, 1, {'values': ['NO', 'YES']}),
    (88, 'RS Target Off', 'enum', 0, 0, 1, {'values': ['NO', 'YES']}),
    (89, '3-Bank Off', 'enum', 0, 0, 1, {'values': ['NO', 'YES']}),
    (90, 'RS Ball Save', 'enum', 1, 0, 1, {'values': ['OFF', 'ON']}),
    (91, 'Warp', 'enum', 0, 0, 1, {'values': ['NO', 'YES']}),
    (94, 'Flipper Power', 'int', 220, 75, 255, {}),
    (95, 'Trough Power', 'int', 170, 75, 255, {}),
    (96, 'Shooter Power', 'int', 215, 75, 255, {}),
    (97, 'Jet Power', 'int', 215, 75, 255, {}),
    (98, 'Sling Power', 'int', 215, 75, 255, {}),
    (99, 'Saucer Power', 'int', 182, 75, 255, {}),
    (100, 'Right Eject Power', 'int', 182, 75, 255, {}),
    (101, 'Popper Power', 'int', 255, 75, 255, {}),
    (102, 'Subway Power', 'int', 210, 75, 255, {}),
    (103, 'Single Drop Target Power', 'int', 185, 75, 255, {}),
    (104, '3-Bank Drop Target Power', 'int', 185, 75, 255, {}),
    (110, 'High Scores', 'enum', 1, 0, 1, {'values': ['OFF', 'ON']}),
    (111, 'High Score Award', 'enum', 1, 0, 1, {'values': ['NONE', 'CREDIT']}),
    (112, 'Grand Champion', 'enum', 1, 0, 1, {'values': ['OFF', 'ON']}),
    (113, 'Grand Champion Credits', 'int', 1, 0, 10, {'special': {0: 'NONE'}}),
    (114, 'High Score 1 Credits', 'int', 1, 0, 10, {'special': {0: 'NONE'}}),
    (115, 'High Score 2 Credits', 'int', 1, 0, 10, {'special': {0: 'NONE'}}),
    (116, 'High Score 3 Credits', 'int', 1, 0, 10, {'special': {0: 'NONE'}}),
    (117, 'High Score 4 Credits', 'int', 1, 0, 10, {'special': {0: 'NONE'}}),
    (118, 'High Score Reset', 'int', 0, 0, 20000, {'special': {0: 'OFF'}}),
    (119, 'Grand Champion Backup', 'score', 3400, 0, 9000, {}),
    (120, 'High Score 1 Backup', 'score', 3100, 0, 9000, {}),
    (121, 'High Score 2 Backup', 'score', 3000, 0, 9000, {}),
    (122, 'High Score 3 Backup', 'score', 2800, 0, 9000, {}),
    (123, 'High Score 4 Backup', 'score', 2600, 0, 9000, {}),
]
CHAMPIONS = ['Best Boogie', 'Best Panic', 'Best Roll Scene', 'Best Twist', 'Best BMF', 'Best Gold Watch', 'Best Clean',
             'Best Shot', 'Best Chaos', 'Best Frenzy', 'Best Divine', 'Best MPH', 'Most Combos']


def hexa(v):
    return '0x%08X' % v


def field(label, start, encoding, length=None, **more):
    f = {'label': label, 'start': hexa(start), 'encoding': encoding}
    if length is not None:
        f['length'] = length
    f.update(more)
    return f


def item(index):
    return FRAM + ADJ_AT + 2 * index


def game_state():
    return {
        'player_count': field('Player Count', P['players'], 'int', 4),
        'current_player': field('Player', STATE + 8, 'int', 4),
        'current_ball': field('Ball', STATE + 4, 'int', 4),
        'credits': field('Credits', P['credits'], 'int', 4),
        'game_over': field('Game Over', STATE, 'bool', 1),
        'status': field('Game Status', P['state'], 'enum', 4,
                        values=['starting', 'attract', 'game', 'service menu', 'ball search']),
        'free_play': field('Free Play', item(11), 'bool', 2),
        'ball_count': field('Balls Per Game', item(28), 'int', 2),
        'max_credits': field('Maximum Credits', item(12), 'int', 2),
        'scores': [field('Player %d' % (n + 1), STATE + 0x10 + 4 * n, 'int', 4) for n in range(4)],
    }


def board(label, at, value='score'):
    """A score and its initials, back to front after it."""
    return {'label': label,
            'initials': {'offsets': [hexa(FRAM + at + 6), hexa(FRAM + at + 5), hexa(FRAM + at + 4)], 'encoding': 'ch'},
            value: {'start': hexa(FRAM + at), 'encoding': 'int', 'length': 4}}


def adjustment(index, label, kind, default, lo, hi, extra):
    if kind == 'enum':
        f = field(label, item(index), 'enum', 2, default=default, values=extra['values'])
    else:
        f = field(label, item(index), 'int', 2, min=lo, max=hi, default=default)
        if kind == 'score':
            f['scale'] = 1000
            f['_notes'] = 'Stored / 1000: min, max and default are the stored values.'
        elif kind in ('seconds', 'tenths', 'hundredths'):
            f['units'] = {'seconds': 'seconds', 'tenths': 'tenths of a second', 'hundredths': 'hundredths of a second'}[kind]
    if extra.get('special'):
        f['special_values'] = {str(v): t for v, t in extra['special'].items()}
    if extra.get('suffix'):
        f['suffix'] = extra['suffix']
    return f


def adjustments():
    table = {row[0]: row for row in ADJUSTMENTS}
    return {name: {'%02d' % (index - first + 1): adjustment(*table[index])
                   for index in range(first, first + count) if index in table}
            for name, first, count in MENUS}


# The audits: FRAM offset and name, in the order of the program's power-up dump
EARNINGS = [(0x338, 'Coins Left Slot'), (0x33C, 'Coins Right Slot'), (0x340, 'Coins Center Slot'),
            (0x344, 'Coins Fourth Slot'), (0x348, 'Paid Credits'), (0x34C, 'Service Credits'), (0x354, 'Up Time')]
LIFETIME = 0x38  # each earnings audit's lifetime total is this far after it
STANDARD = [(0x30, 'Starts')] + [(0x3C + 4 * i, name) for i, name in enumerate([
    'Game Overs', '1 Player Games', '2 Player Games', '3 Player Games', '4 Player Games', 'Total Play Time',
    'Total Balls Played', 'Center Drains', 'Right Drains', 'Left Drains', 'Replay Awards', 'Match Awards',
    'HSTD Awards', 'Extra Balls', 'Replay 1', 'Replay 2', 'Replay 3', 'Replay 4', 'Games Aborted', 'Tilts',
    'Kahuna 2X', 'Kahuna 3X', 'Kahuna 4X', 'Kahuna 5X', 'Kahuna 6X'])]
# The feature totals ("Feature Historic Totals" in the dump): the games played at 0x16C, then one
# 12-byte record a feature from 0x170, its count first and its points 4 bytes on, in the order of
# the program's list of feature names (0x7B574 on)
FEATURE_GAMES = 0x16C
FEATURES = 0x170
FEATURE_NAMES = [
    'Hurry Up', '1234 Complete', 'Twist Build', 'BMF Build', 'Gold Watch Build', 'Clean Car Build', 'Twist Finish',
    'BMF Finish', 'Gold Watch Finish', 'Clean Car Finish', 'Roll Scene Finish', 'MPH Award', 'Briefcase Boogie',
    'Pawn Shop Panic', 'The Shot', 'Cast Chaos', 'PF Frenzy', 'Wizard', 'Character Start', 'Character Finish',
    'Loop Shot', 'Skill Shot', 'Gun Bonus', 'Kahuna X Advance', 'Extra Ball', 'Hold Cast', 'Pawn Shop Finish',
    'Briefcase Finish', 'Super Skill Shot', 'Combo', 'Replay', 'Ball Save Lit', 'Ball Save Used']


def audits():
    features = {'00': field('Games Played', FRAM + FEATURE_GAMES, 'int', 4)}
    features.update({'%02d' % (n + 1): field(label, FRAM + FEATURES + 12 * n, 'int', 4)
                     for n, label in enumerate(FEATURE_NAMES)})
    return {
        'Earnings': {'%02d' % (n + 1): field(label, FRAM + at, 'int', 4) for n, (at, label) in enumerate(EARNINGS)},
        'Lifetime': {'%02d' % (n + 1): field(label.replace(' Slot', ''), FRAM + at + LIFETIME, 'int', 4)
                     for n, (at, label) in enumerate(EARNINGS)},
        'Standard': {'%02d' % (n + 1): field(label, FRAM + at, 'int', 4) for n, (at, label) in enumerate(STANDARD)},
        'Features': features,
        'Feature Points': {'%02d' % (n + 1): field(label, FRAM + FEATURES + 12 * n + 4, 'int', 4)
                           for n, label in enumerate(FEATURE_NAMES)},
    }


DATA = (min(p['data'][0] for p in PROGRAMS.values()), max(p['data'][1] for p in PROGRAMS.values()))
PLATFORM = {
    '_notes': [
        'Chicago Gaming\'s Pulp Fiction (2020): Play Mechanix\'s `pin`, an ARMv7 Linux program on a',
        'BeagleBone Black. PinMAME runs it in its own memory (src/cgc), not as CPU 0, and reads it for',
        'a map through the driver (core_readMemoryHook). The program\'s variables are at fixed',
        'addresses in its data and bss, which each release has in its own place (1.02: 0x0009CEC4 to',
        '0x004E55EC, 1.04: 0x000A6EAC to 0x004F0208), so each set has its own map; its settings and',
        'high scores are there too, in its working copy of the 8 KB FRAM. The ball, the player up and the scores',
        'are in a block the program allocates for each game, not at a fixed address: the driver',
        'answers them at 0x1000, in the program\'s first page, which is never mapped.',
        'These maps read that live memory. PinMAME\'s .nv file for the set is the FRAM itself, laid',
        'out as the program\'s copy is: an entry at the copy + n (1.02: 0x000EDF58, 1.04: 0x000F85EC)',
        'is byte n of the file.'
    ],
    'cpu': 'Cortex-A8',
    'endian': 'little',
    'memory_layout': [
        {'label': 'Game state, from the driver', 'address': '0x00001000', 'size': '0x00000020', 'type': 'ram'},
        {'label': 'Program data (every release\'s)', 'address': hexa(DATA[0]), 'size': hexa(DATA[1] - DATA[0]), 'type': 'ram'}
    ]
}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('-o', '--output')
    ap.add_argument('--platform', help='also write the platform file here')
    ap.add_argument('--set', default='pulpf_102', choices=sorted(PROGRAMS))
    a = ap.parse_args()
    global P, FRAM
    P = PROGRAMS[a.set]
    FRAM = P['fram']
    m = {
        '_notes': [
            'Generated by PinMAME\'s scripts/cgc/pf_memmap.py. The addresses are those of the game',
            'program %s (%s). Adjustments are keyed by their service menu\'s item number;' % (P['version'], a.set),
            'values of list-type adjustments are their index in the list.'
        ],
        '_fileformat': 0.9,
        '_metadata': {
            'version': 1,
            'license': 'Open Data Commons Open Database License (ODbL) v1.0',
            'platform': 'chicago-gaming-pulp-fiction',
            'roms': [a.set]
        },
        'game_state': game_state(),
        'high_scores': [board('Grand Champion', 0xDC)] + [board('High Score %d' % i, 0xE4 + 8 * (i - 1)) for i in range(1, 5)],
        'mode_champions': [board(name, 0x104 + 8 * i, 'counter' if name == 'Most Combos' else 'score')
                           for i, name in enumerate(CHAMPIONS)],
        'adjustments': adjustments(),
        'audits': audits()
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
