#!/usr/bin/env python3
# license:BSD-3-Clause
"""Measures a Spike 2 title's game-state addresses for spike2_memmap.py, with the harness.

usage: spike2_gamestate.py --harness <spike2boot.exe> --set <zip|folder> --folder <game folder>
                           --game <the set's game program> --nvram <a .nv after Guided Setup>
                           --work <scratch dir> [--key <set name> --state <spike2_memmap_state.json>]
                           [--extra "<harness arguments for every run>"] [--keep]

The game keeps credits, players, the player up, the ball, game over and the scores in plain variables
that no table names (the games are stripped). This runs the game in the harness ten times, runs that
differ in one thing, dumps the program's own data and bss (fixed addresses: the program is a
fixed-address executable) at the end of each and at times during some (spike2boot --dump, --dump-at,
--dump-range: some 150 snapshots of a megabyte or so) and finds the addresses whose values move as
each of those must:

  attract                  credits, players 0; the game-over bit set (snapshots every 2 s from 30 s, two
                           just after 8 coins, two more in each START run: a bit an attract animation or
                           the coin-up screen moves drops out)
  4 coins, 8 coins         credits rise
  START once, twice        credits fall by one a START; players 1, 2; player 1 up, ball 1
  1 player, ball ended     ball 1 scored on, then tilted (tilt warnings + 1, no ball save) and drained:
                           ball 2, player 1, a score
  2 players, ball ended    the same with two players: player 2 up, ball 1, then player 2 scores
  a game tilted out        every ball tilted: the game-over bit set again, the score kept; clear at
                           every second of the game (a bit a display effect moves is not)
  a game played            balls served, plunged, scored on and drained (spike2boot --keeper): the
                           game-over bit clear at every second while the game surely lasts
  1 player, scoring        ball 1 in play, scored on: the score is there while the ball is (copies made
                           when a ball ends are not)

Values are relative (more credits, one fewer), never read off the LCD, so the pricing does not matter.
The switches come from the harness's own list by name: a left coin, START, the tilt bob, the trough
(the highest-numbered trough switch, which opens as a ball leaves), the shooter lane and a pop bumper
(else a slingshot, else a spinner) for points. Titles that need more to start a game (D&D's dragon hold,
TMNT's van) take it in --extra. Where several addresses match, one in the blocks the game keeps across
power cycles (adjustments, audits, high scores, credits: its NVRAM) comes last. Prints each address
with what else matched; with --state it writes the set's entry. Rush 1.19 gives what was measured by
hand (spike2_memmap_state.json's notes).
"""
import argparse
import json
import os
import re
import shlex
import struct
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from spike2_memmap import Program, find_tables  # noqa: E402


def harness_list(a):
    out = subprocess.run([a.harness, '--set', a.set, '--folder', a.folder, '--list', '--seconds', '0.5'],
                         capture_output=True, text=True, errors='replace').stdout
    switches = {}
    for line in out.splitlines():
        m = re.match(r'switch\s+(\d+)\s+(.+?)\s+node (\d+) input (\d+)(.*)$', line)
        if m:
            switches[m.group(2).strip()] = int(m.group(1))
    m = re.search(r'(\d+) balls', out)
    return switches, int(m.group(1)) if m else 6


def pick(switches, *patterns, avoid=None):
    for pat in patterns:
        for name in switches:
            if re.search(pat, name, re.I) and not (avoid and re.search(avoid, name, re.I)):
                return name
    return None


def adjustment_default(p, t, label, fallback):
    data, count, size = t['adjustments']
    for i in range(1, count):
        if (p.text(p.u32(data + i * size + 0x18)) or '').strip() == label:
            return struct.unpack('<i', struct.pack('<I', p.u32(data + i * size + 4)))[0]
    return fallback


PLAY_DRAIN = 25  # seconds a ball stays in play in the 'play' run


def plan(names, balls, tilts):
    """The runs: name -> (seconds, harness switch arguments)"""
    coin, start, tilt, trough, shooter, score = (names[k] for k in ('coin', 'start', 'tilt', 'trough', 'shooter', 'score'))
    sw = lambda at, name, ms=100: ['--switch', '%g:%s:%d' % (at, name, ms)]
    coins = lambda n: sum((sw(35 + k, coin) for k in range(n)), [])
    starts = lambda n: sum((sw(47 + k, start) for k in range(n)), [])

    def ball(s, end_with_tilt=True):
        """A ball from s: it leaves the trough, the shooter lane, two hits, tilts, the drain. Returns the
        arguments and when the next ball can start"""
        drain = s + 6 + 3 * tilts + 2
        args = ['--switch', '%g:!%s:%d' % (s, trough, int((drain - s) * 1000) if end_with_tilt else 999000)]
        args += sw(s, shooter, 2000) + sw(s + 3, score, 60) + sw(s + 4, score, 60)
        if end_with_tilt:
            for k in range(tilts):
                args += sw(s + 6 + 3 * k, tilt)
        return args, drain + 3

    b1, next1 = ball(49)
    live, _ = ball(49, end_with_tilt=False)
    p2, _ = ball(next1, end_with_tilt=False)
    game, at = [], 49
    for _ in range(balls):
        args, at = ball(at)
        game += args
    # the game-over bit must be clear at every second of a game (a bit a display effect moves is not):
    # snapshots each second through the tilted-out game, and through a game whose balls move
    # (spike2boot --keeper: served, plunged, a pop bumper every 2 s, drained PLAY_DRAIN s after the
    # launch) while it surely lasts (a game may serve the ball again: a pop bumper alone need not
    # count as the ball reaching the playfield)
    play_end = 47 + balls * PLAY_DRAIN - 5
    # name -> (seconds, arguments, times of extra snapshots in the run: a game-over bit must be set at
    # every one of them, which an attract animation's bits or a coin-up screen's are not)
    return {
        'attract': (60, [], list(range(30, 60, 2))),
        'coins4': (60, coins(4)),
        'coins8': (60, coins(8), [43, 46]),
        'start1': (60, coins(8) + starts(1), [50, 54]),
        'start2': (60, coins(8) + starts(2), [50, 54]),
        'scoring': (58, coins(8) + starts(1) + live),
        'ball2': (next1 + 8, coins(8) + starts(1) + b1),
        'player2': (next1 + 10, coins(8) + starts(2) + b1 + p2),
        'gameover': (at + 25, coins(8) + starts(1) + game, list(range(50, at - 4))),
        'play': (play_end, coins(8) + starts(1) + ['--keeper', '%g:%s:2' % (PLAY_DRAIN, score)],
                 list(range(50, play_end))),
    }


def run_all(a, runs):
    def one(item):
        name, run = item
        seconds, args = run[0], run[1]
        extra = run[2] if len(run) > 2 else []
        dump = os.path.join(a.work, name + '.dump')
        dumps = {name: dump}
        for at in extra:
            dumps['%s@%g' % (name, at)] = os.path.join(a.work, '%s@%g.dump' % (name, at))
            args = args + ['--dump-at', '%g:%s' % (at, dumps['%s@%g' % (name, at)])]
        nv = os.path.join(a.work, name + '.nv')
        with open(a.nvram, 'rb') as f, open(nv, 'wb') as g:
            g.write(f.read())
        cmd = [a.harness, '--set', a.set, '--folder', a.folder, '--nvram', nv, '--seconds', str(seconds), '--dump', dump,
               '--dump-range', '%x:%x' % a.range] + shlex.split(a.extra or '') + args
        with open(os.path.join(a.work, name + '.txt'), 'w') as log:
            subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT)
        return dumps
    out = {}
    with ThreadPoolExecutor(max_workers=len(runs)) as ex:
        for dumps in ex.map(one, runs.items()):
            out.update(dumps)
    return out


def load(path, lo, hi):
    out = bytearray(hi - lo)
    b = open(path, 'rb').read()
    p = 0
    while p + 8 <= len(b):
        addr, n = struct.unpack_from('<II', b, p)
        p += 8
        s, e = max(addr, lo), min(addr + n, hi)
        if s < e:
            out[s - lo:e - lo] = b[p + s - addr:p + e - addr]
        p += n
    return bytes(out)


def saved_area(p, t):
    """[first, last] address of the blocks the game keeps across power cycles (its NVRAM): the
    adjustments', audits' and high scores' blocks, as the tables give them"""
    blocks = []
    data, count, size = t['adjustments']
    blocks += [p.u32(data + i * size) for i in range(1, count)]
    data, count, size = t['audit_values']
    blocks += [p.u32(data + i * size) for i in range(1, count)]
    data, count, size = t['hstd']
    blocks += [p.u32(data + i * size) for i in range(1, count)]
    blocks = [b for b in blocks if p.rw[0] <= b < p.rw[0] + p.rw[3]]
    return (min(blocks), max(blocks) + 0x60) if blocks else (0, 0)


def find(mem, lo, set_all, clear_any):
    """The game-state addresses from the runs' memory (name -> bytes of [lo, hi)), as offsets from lo;
    set_all and clear_any fold the snapshots taken during the runs: the bits set in every attract one,
    the bits set in any taken in a game"""
    import numpy as np
    m = {r: np.frombuffer(b, dtype=np.uint8) for r, b in mem.items()}
    n = len(m['attract'])
    found = {}
    b = lambda r: m[r].astype(np.int32)
    # 4- and 8-byte values at addresses aligned to their size (lo itself need not be)
    a4, a8 = (-lo) % 4, (-lo) % 8
    w32 = lambda r: m[r][a4:a4 + (n - a4) // 4 * 4].view('<u4').astype(np.int64)
    w64 = lambda r: m[r][a8:a8 + (n - a8) // 8 * 8].view('<u8')

    c = np.nonzero((b('coins4') > b('attract')) & (b('coins8') > b('coins4'))
                   & (b('start1') == b('coins8') - 1) & (b('start2') == b('coins8') - 2))[0]
    found['credits'] = [int(o) for o in c]
    pc = np.nonzero((w32('attract') == 0) & (w32('coins8') == 0) & (w32('start1') == 1) & (w32('start2') == 2)
                    & (w32('ball2') == 1) & (w32('player2') == 2))[0]
    found['player_count'] = [a4 + int(o) * 4 for o in pc]
    found['current_player'] = [int(o) for o in np.nonzero((b('start1') == 1) & (b('start2') == 1) & (b('ball2') == 1) & (b('player2') == 2))[0]]
    found['current_ball'] = [int(o) for o in np.nonzero((b('start1') == 1) & (b('start2') == 1) & (b('ball2') == 2) & (b('player2') == 1))[0]]
    mask = m['gameover'] & set_all & ~clear_any
    for r in m:
        if r.startswith(('attract', 'coins')):
            mask = mask & m[r]
        elif r.startswith(('start', 'ball2', 'player2', 'scoring', 'play')):
            mask = mask & ~m[r]
    over = []
    for bit in (0x10, 0x01, 0x02, 0x04, 0x08, 0x20, 0x40, 0x80):
        over += [(int(o), bit) for o in np.nonzero(mask & bit)[0]]
    # a flags byte holds the bit alone in attract (Deadpool: 0x10 in attract, 0 in a game, 0x98 as the
    # game ends); bytes of a value that happens to go to zero in a game hold more
    found['game_over'] = sorted(over, key=lambda x: (int(m['attract'][x[0]]) != x[1], x[1] != 0x10, x[0]))
    s1, s2, b2, p2, go = (w64(r) for r in ('start1', 'start2', 'ball2', 'player2', 'gameover'))
    k = len(s1) - 3
    sc = w64('scoring')
    ok = ((s1[:k] == 0) & (s2[:k] == 0) & (sc[:k] > 0) & (b2[:k] > 0) & (p2[:k] > 0) & (b2[:k] % 10 == 0) & (go[:k] > 0)
          & (b2[1:k + 1] == 0) & (p2[1:k + 1] > 0))
    for r in (s1, s2, b2, p2):
        ok &= (r[2:k + 2] == 0) & (r[3:k + 3] == 0)
    # a feature's tally (Rush's pop bumper value: 10,000 a pop) can move with the score; the score is the
    # whole of what was awarded, so the largest comes first
    found['scores'] = [a8 + o * 8 for o in sorted((int(i) for i in np.nonzero(ok)[0]), key=lambda i: (-int(b2[i]) - int(p2[i]), i))]
    # the player up and the ball are a pair in the games measured (Rush: player, then ball)
    balls = set(found['current_ball'])
    pairs = [o for o in found['current_player'] if o + 1 in balls]
    if pairs:
        found['current_player'] = pairs + [o for o in found['current_player'] if o not in pairs]
        found['current_ball'] = [o + 1 for o in pairs] + [o for o in found['current_ball'] if o - 1 not in pairs]
    return found


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--harness', required=True)
    ap.add_argument('--set', required=True)
    ap.add_argument('--folder', required=True)
    ap.add_argument('--game', required=True)
    ap.add_argument('--nvram', required=True)
    ap.add_argument('--work', required=True)
    ap.add_argument('--extra', default='')
    ap.add_argument('--key')
    ap.add_argument('--state')
    ap.add_argument('--keep', action='store_true', help='keep the dumps')
    a = ap.parse_args()
    os.makedirs(a.work, exist_ok=True)

    p = Program(a.game)
    t = find_tables(p)
    if 'adjustments' not in t:
        raise SystemExit('%s: no adjustment table (a title older than this form?)' % a.game)
    balls = adjustment_default(p, t, 'BALLS PER GAME', 3)
    tilts = adjustment_default(p, t, 'TILT WARNINGS', 2) + 1
    switches, trough_balls = harness_list(a)
    m = re.search(r'--balls\s+(\d+)', a.extra)
    if m:
        trough_balls = int(m.group(1))
    troughs = sorted((int(re.search(r'(\d+)$', s).group(1)), s) for s in switches if re.match(r'^trough \d+$', s, re.I))
    names = {
        'coin': pick(switches, r'^left coin$', r'^1st coin$', r'coin$', avoid='door'),
        'start': pick(switches, r'^start button$', r'^start$', avoid='tournament'),
        'tilt': pick(switches, r'^tilt pendulum$', r'^tilt$', r'tilt', avoid='slam|virtual|ball'),
        'trough': next((s for k, s in troughs if k == trough_balls), troughs[-1][1] if troughs else None),
        'shooter': pick(switches, r'^shooter lane$', r'^shooter$', r'shooter lane'),
        'score': pick(switches, r'pop bumper', r'bumper', r'sling', r'spinner', avoid='flash|virtual'),
    }
    missing = [k for k, v in names.items() if not v]
    if missing:
        raise SystemExit('no switch found for: %s (switches: %s)' % (', '.join(missing), ', '.join(sorted(switches))))
    print('switches: %s; %d balls a game, %d tilts end a ball' % (names, balls, tilts))

    lo = p.rw[0]
    hi = p.rw[0] + p.rw[3]
    a.range = (lo, hi)
    dumps = run_all(a, plan(names, balls, tilts))
    import numpy as np
    # the runs' end states whole; the snapshots during them folded as they are read
    mem, set_all, clear_any, folded = {}, np.full(hi - lo, 0xff, np.uint8), np.zeros(hi - lo, np.uint8), 0
    for r, path in dumps.items():
        if not os.path.exists(path):
            print('missing: %s (see %s.txt)' % (r, r.split('@')[0]))
            continue
        if '@' not in r:
            mem[r] = load(path, lo, hi)
        else:
            snap = np.frombuffer(load(path, lo, hi), dtype=np.uint8)
            if r.startswith(('attract', 'coins')):
                set_all &= snap
            else:
                clear_any |= snap
            folded += 1
        if not a.keep:
            os.remove(path)
    if 'play' not in mem:
        print('no whole game (the play run: spike2boot --keeper needs TROUGH <n>, SHOOTER LANE and a trough coil)')
    print('%d snapshots during the runs' % folded)
    found = find(mem, lo, set_all, clear_any)
    # a copy in the saved blocks (kept for a power failure) only when nothing else matched
    first, last = saved_area(p, t)
    saved = lambda o: first <= lo + (o[0] if isinstance(o, tuple) else o) <= last
    for k in ('player_count', 'game_over', 'scores'):
        found[k] = [o for o in found[k] if not saved(o)] + [o for o in found[k] if saved(o)]

    result = {}
    for k in ('credits', 'player_count', 'current_player', 'current_ball', 'game_over', 'scores'):
        c = found[k]
        if k == 'game_over':
            shown = ['%#010x/%#x' % (lo + o, bit) for o, bit in c[:6]]
        else:
            shown = ['%#010x' % (lo + o) for o in c[:6]]
        print('%-15s %s%s' % (k, ', '.join(shown) or 'NOT FOUND', ' (+%d more)' % (len(c) - 6) if len(c) > 6 else ''))
        if c:
            if k == 'game_over':
                result['game_over'] = '0x%08X' % (lo + c[0][0])
                result['game_over_mask'] = '0x%02X' % c[0][1]
            else:
                result[k] = '0x%08X' % (lo + c[0])
    if a.state and a.key:
        if len(result) < 7:
            raise SystemExit('not all found: %s not written' % a.key)
        state = json.load(open(a.state)) if os.path.exists(a.state) else {}
        state[a.key] = result
        open(a.state, 'w', newline='\n').write(json.dumps(state, indent=2) + '\n')
        print('written: %s in %s' % (a.key, a.state))


if __name__ == '__main__':
    main()
