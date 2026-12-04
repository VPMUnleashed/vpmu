#!/usr/bin/env python3
# license:BSD-3-Clause
"""Stern's own pictures for four of Batman 66's Villain Vision stills, from the owner's set.

usage: b66_tv_card.py --harness <spike2boot.exe> --set <bm66_114h.zip | bm66_114h folder> --tv <bm66_114h_tv folder>

The board's stills live in its own flash, not on the card, so the folder beside the set holds stand-ins
(<number>.ppm). Four of them are pictures the card has too, in the LCD's clips (scene.assets/137.asset,
240x180): 591 the Batmobile (clip 27, picture 45), 601 the Gotham City sign (clip 27, picture 65), 2359
the Joker (clip 305, picture 21) and 3026 Catwoman (clip 503, picture 0), pictures counted from 0 in the
order shown. This decodes those pictures with the harness (spike2boot --decode <clip>@<n>, the colours
as the game's own shader makes them: BT.601, studio range) and writes them over the stand-ins, each
stand-in kept as <number>.standin.ppm (never overwritten). The logo, 54, stays the stand-in: the card's
own is a texture inside an LCD scene (scene.radium), a format not read here.

Which card pictures are which stills: found by PAD (Pinball Asset Decryptor,
https://github.com/davidvanderburgh/pinball-asset-decryptor, MIT, Copyright (c) 2026 David Vanderburgh),
lcdstills.py:77-100 at e161080e; confirmed by eye against the stand-in
bank (each the same scene).
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile

STILLS = [(591, 27, 45), (601, 27, 65), (2359, 305, 21), (3026, 503, 0)]


def read_clip(set_path, clip):
    """The clip's bytes: scene.assets/137.asset/<clip>.asset, wherever the set keeps it"""
    tail = 'scene.assets/137.asset/%d.asset' % clip
    if os.path.isdir(set_path):
        for root, _, files in os.walk(set_path):
            p = os.path.join(root, '%d.asset' % clip)
            if os.path.basename(root) == '137.asset' and os.path.basename(os.path.dirname(root)) == 'scene.assets' \
                    and os.path.exists(p):
                return open(p, 'rb').read()
        return None
    with zipfile.ZipFile(set_path) as z:
        names = [n for n in z.namelist() if n.endswith(tail)]
        return z.read(names[0]) if len(names) == 1 else None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--harness', required=True)
    ap.add_argument('--set', required=True)
    ap.add_argument('--tv', required=True)
    a = ap.parse_args()
    if not os.path.isdir(a.tv):
        sys.exit('%s: no such folder' % a.tv)
    with tempfile.TemporaryDirectory() as tmp:
        for still, clip, picture in STILLS:
            data = read_clip(a.set, clip)
            if data is None:
                sys.exit('%s: clip %d (scene.assets/137.asset) not found once' % (a.set, clip))
            src = os.path.join(tmp, '%d.asset' % clip)
            open(src, 'wb').write(data)
            r = subprocess.run([a.harness, '--decode', '%s@%d' % (src, picture)], capture_output=True, text=True)
            ppm = '%s@%d.ppm' % (src, picture)
            if r.returncode or not os.path.exists(ppm):
                sys.exit('clip %d picture %d: not decoded\n%s%s' % (clip, picture, r.stdout, r.stderr))
            out = os.path.join(a.tv, '%d.ppm' % still)
            keep = os.path.join(a.tv, '%d.standin.ppm' % still)
            if os.path.exists(out) and not os.path.exists(keep):
                shutil.copyfile(out, keep)
            shutil.copyfile(ppm, out)
            print('%d.ppm <- clip %d picture %d (240x180)%s' % (still, clip, picture,
                  ', stand-in kept as %d.standin.ppm' % still if os.path.exists(keep) else ''))


if __name__ == '__main__':
    main()
