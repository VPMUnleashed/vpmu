# license:BSD-3-Clause
"""Compares spooky_warden_test with the Python board it was ported from.

    spooky_warden_test.py <spooky_warden_test program> <pinball-asset-decryptor>/tools/spooky_emu [seeds]

Random messages and switches go to both on one made-up clock; every reply, pulse, held coil, LED and servo must
agree."""
import os, random, subprocess, sys, tempfile

prog, tools = sys.argv[1:3]
seeds = int(sys.argv[3]) if len(sys.argv) > 3 else 20
sys.path.insert(0, tools)
sys.dont_write_bytecode = True
import spkwarden as W

NOW = [0]
W.time.monotonic = lambda: NOW[0] / 1000.0


def run(seed, steps=1500):
    r = random.Random(seed)
    b = W.Board(tempfile.mkdtemp(), pty=False, title="ed")
    b.state, b.bridged = {}, True                     # as with a table attached: it owns the balls
    due, order = [], [0]

    def later(secs, fn, *a):
        order[0] += 1
        if a and a[-1] == "flipper stroke":             # the original holds a stroke 120 ms; a real one opens at once
            a += (True,)
        due.append((NOW[0] + round(secs * 1000), order[0], fn, a))
    b.later = later
    script, want = [], []

    def drain():
        out = b""
        while not b.outq.empty():
            out += b.outq.get()
        if out:
            want.append("o " + out.hex())

    def ticked():
        ready = [d for d in due if d[0] <= NOW[0]]
        for d in ready:
            due.remove(d)
            d[2](*d[3])
    # 150 is the firmware's name, VPMU's own; 183 (24-bit breathe) is missing from the original's LED_OPS
    ops = [o for o in W.ARGS if o not in (150, 183)]
    down = {}
    NOW[0] = 1000
    for bank in (0, 1):                               # the game gives its chains' lengths first
        script.append("h 1000 3e9a%02x3c" % bank)
        b.host_bytes(bytes([0x3E, 154, bank, 60]))
    for _ in range(steps):
        NOW[0] += r.choice([1, 5, 20, 40, 130])
        ticked()
        if r.random() < 0.6:
            o = r.choice(ops)
            a = [r.randrange(256) for _ in range(W.ARGS[o])]
            if o == 154:
                a = [r.randrange(2), 60]
            if o == 144:                              # buttons the cabinet has, strokes the board has
                a = [r.choice([80, 82, 83, 86]), r.randrange(32), r.randrange(32), r.choice([17, 20, 21, 52])]
            if o in W.LED_OPS and o not in (155, 174):
                a[0] %= 60                            # on the chain, runs included
                if o in (192, 193, 194, 195, 196, 197, 198, 199):
                    a[1] %= 60
            if o in (167, 180):
                a[1] &= 15                            # 12-bit colours
            if o == 191:
                a[1] = 0
            data = bytes([0x3E, o] + a)
            if r.random() < 0.1:
                data = bytes([r.randrange(0x3E)]) + data
            script.append("h %d %s" % (NOW[0], data.hex()))
            b.host_bytes(data)
        else:
            n = r.choice(list(range(1, 80)) + [80, 82, 83, 86] + [85, 87, 91, 94])
            if n in (17, 20, 21, 52):
                continue
            on = not down.get(n)
            if n > 80 and NOW[0] - down.get("t%d" % n, 0) < 260:
                continue                              # a re-press within the hold: the original lets it go early
            down[n], down["t%d" % n] = on, NOW[0]
            script.append("s %d %d %d" % (NOW[0], n, on))
            b.set_switch(n, on, "table", n < 81 or n in b.flippers)
        drain()
    NOW[0] += 5000
    ticked()
    script.append("t %d" % NOW[0])
    NOW[0] += 1000                                    # the last pulses have ended
    script.append("q %d" % NOW[0])
    drain()
    s = "q"
    s += "".join(" p%d=%d" % x for x in sorted(b.coil_fired.items()))
    held = set(b.coil_held)
    for button, (hi, lo, _) in b.flippers.items():
        if b.state.get(button):
            held |= {c for c in (hi, lo) if c < 255}
    s += "".join(" c%d" % c for c in sorted(held))
    s += "".join(" l%d=%02x%02x%02x" % ((n,) + tuple(c)) for n, c in sorted(b.lit().items()) if n < 120)
    s += "".join(" v%d=%d" % x for x in sorted(b.servos.items()))
    want.append(s)
    b.log.close()
    got = subprocess.run([prog], input="\n".join(script) + "\n", capture_output=True, text=True).stdout.split("\n")
    got = [x for x in got if x]
    got = [" ".join(p for p in x.split() if not (p[0] == "l" and int(p[1:].split("=")[0]) >= 120)) for x in got]
    for i, (g, w) in enumerate(zip(got, want)):
        if g != w:
            gs, ws = g.split(), w.split()
            return "seed %d differs at output %d of %d\n  ours   %s\n  theirs %s" % (
                seed, i, len(want), [x for x in gs if x not in ws][:8] or g[:200], [x for x in ws if x not in gs][:8] or w[:200])
    return None if len(got) == len(want) else "seed %d: %d outputs, not %d" % (seed, len(got), len(want))


bad = [x for x in (run(s) for s in range(seeds)) if x]
print("\n".join(bad[:4]))
print("%d of %d seeds agree" % (seeds - len(bad), seeds))
sys.exit(bool(bad))
