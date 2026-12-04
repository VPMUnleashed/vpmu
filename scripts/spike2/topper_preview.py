#!/usr/bin/env python3
# license:BSD-3-Clause
"""Draw a PinTopper layout (src/vpx-topper) as the plugin does, into a PNG - to place a layout's lights and
states without VPX.

usage: topper_preview.py <layout.topper.json> <out.png> [--lamps all|none|<n>=<level>,...] [--closed <switch>,...]
                         [--outline]

--lamps   the lamps' levels, 0-1: all at 1 (default), none, or a list (the rest 0); an RGB light's three lamps
          take theirs from the list too (e.g. 335=1,336=0,337=1 for the lid's left LED purple)
--closed  switches closed: each state with one of them is shown fully (no fade)
--outline draws each light's rectangle and each state's region with its name, to check where they are

The order is the plugin's: the base photograph at the layout's "dark" brightness; each shown state's region of
its photograph, as dark; each lamp's patch of the lit photograph (whichever shows there), soft-edged, as bright as
the lamp; each RGB light a soft spot of its colour. Needs Python 3 with numpy and Pillow.
"""
import argparse
import json
import os
import sys

import numpy as np
from PIL import Image, ImageDraw


def load(folder, name):
    return np.asarray(Image.open(os.path.join(folder, name)).convert('RGB'), dtype=np.float32) / 255.0


def ellipse_alpha(w, h, feather, r):
    """The plugin's patch: opaque inside 1 - feather of the half-size, smoothstep to 0 at the ellipse"""
    ys, xs = np.mgrid[0:h, 0:w].astype(np.float32)
    x0, y0 = max(0.0, np.floor(r[0])), max(0.0, np.floor(r[1]))
    dx =(x0 + xs + 0.5 - (r[0] + r[2] / 2)) / (r[2] / 2)
    dy = (y0 + ys + 0.5 - (r[1] + r[3] / 2)) / (r[3] / 2)
    d = np.sqrt(dx * dx + dy * dy)
    inner = min(max(1.0 - feather, 0.0), 0.99)
    a = np.clip(1.0 - (d - inner) / (1.0 - inner), 0.0, 1.0)
    return a * a * (3 - 2 * a)


def glow_alpha(w, h):
    ys, xs = np.mgrid[0:h, 0:w].astype(np.float32)
    dx = (xs + 0.5) / (w / 2) - 1
    dy = (ys + 0.5) / (h / 2) - 1
    d2 = np.minimum(1.0, dx * dx + dy * dy)
    return (1 - d2) ** 2


def over(dst, x0, y0, rgb, alpha):
    """Alpha-blend rgb (h,w,3) with alpha (h,w) onto dst at x0,y0, clipped"""
    H, W = dst.shape[:2]
    h, w = alpha.shape
    xa, ya, xb, yb = max(0, x0), max(0, y0), min(W, x0 + w), min(H, y0 + h)
    if xb <= xa or yb <= ya:
        return
    s = (slice(ya - y0, yb - y0), slice(xa - x0, xb - x0))
    a = alpha[s][..., None]
    dst[ya:yb, xa:xb] = dst[ya:yb, xa:xb] * (1 - a) + rgb[s] * a


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('layout')
    ap.add_argument('out')
    ap.add_argument('--lamps', default='all')
    ap.add_argument('--closed', default='')
    ap.add_argument('--outline', action='store_true')
    a = ap.parse_args()
    doc = json.load(open(a.layout, encoding='utf-8'))
    folder = os.path.dirname(os.path.abspath(a.layout))
    base = load(folder, doc['image'])
    dark, feather = doc.get('dark', 0.35), doc.get('feather', 0.45)
    levels = {}
    if a.lamps not in ('all', 'none'):
        for item in a.lamps.split(','):
            n, v = item.split('=')
            levels[int(n)] = float(v)
    level = (lambda n: 1.0) if a.lamps == 'all' else (lambda n: 0.0) if a.lamps == 'none' else (lambda n: levels.get(n, 0.0))
    closed = {int(s) for s in a.closed.split(',') if s}

    out = base * dark
    states = []
    for s in doc.get('states', []):
        pic = load(folder, s['image'])
        if pic.shape != base.shape:
            raise SystemExit(s.get('name', '?') + "'s photograph is not the base's size")
        shown = 1.0 if s['switch'] in closed else 0.0
        states.append((s, pic, shown))
        if shown:
            r = s['rect']
            x0, y0 = int(max(0, np.floor(r[0]))), int(max(0, np.floor(r[1])))
            x1, y1 = int(min(base.shape[1], np.ceil(r[0] + r[2]))), int(min(base.shape[0], np.ceil(r[1] + r[3])))
            h, w = y1 - y0, x1 - x0
            edge = s.get('edge', doc.get('edge', 24))
            ys, xs = np.mgrid[0:h, 0:w].astype(np.float32)
            inset = np.minimum(np.minimum(xs, ys), np.minimum(w - 1 - xs, h - 1 - ys)) + 0.5
            ea = np.clip(inset / edge, 0, 1) if edge > 0 else np.ones((h, w), np.float32)
            ea = ea * ea * (3 - 2 * ea)
            over(out, x0, y0, pic[y0:y1, x0:x1] * dark, ea * shown)
    for l in doc.get('lights', []):
        r = l['rect']
        gate = 1.0
        if l.get('in'):
            gate = min(1.0, sum(shown for s, _, shown in states if s.get('name') in l['in']))
            if gate <= 0:
                continue
        tint = np.ones(3, np.float32)
        if 'color' in l:
            c = int(l['color'][1:], 16)
            tint = np.array([(c >> 16) & 255, (c >> 8) & 255, c & 255], np.float32) / 255
        strength = l.get('strength', 1.0)
        if l.get('glow'):
            lamps = l['rgb'] if 'rgb' in l else [l['lamp']] * 3
            c = np.array([level(n) for n in lamps], np.float32)
            peak = float(c.max())
            if peak < 1 / 255:
                continue
            w, h = int(round(r[2])), int(round(r[3]))
            rgb = np.ones((h, w, 3), np.float32) * (c / peak * tint)
            over(out, int(round(r[0])), int(round(r[1])), rgb, glow_alpha(w, h) * min(1.0, peak * strength) * gate)
            continue
        if 'rgb' in l:  # its patch at its brightest channel, the photograph tinted toward its colour
            c = np.array([level(n) for n in l['rgb']], np.float32)
            peak = float(c.max())
            if peak < 1 / 255:
                continue
            mix = l.get('mix', 0.5)
            tint = tint * (1 - mix + mix * c / peak)
        else:
            peak = level(l['lamp'])
        v = min(1.0, peak * strength) * gate
        if v < 1 / 255:
            continue
        x0, y0 = int(max(0, np.floor(r[0]))), int(max(0, np.floor(r[1])))
        x1, y1 = int(min(base.shape[1], np.ceil(r[0] + r[2]))), int(min(base.shape[0], np.ceil(r[1] + r[3])))
        alpha = ellipse_alpha(x1 - x0, y1 - y0, feather, r)
        rest = 1.0
        cx, cy = r[0] + r[2] / 2, r[1] + r[3] / 2
        for s, pic, shown in states:
            sx, sy, sw, sh = s['rect']
            if shown and sx <= cx < sx + sw and sy <= cy < sy + sh:
                over(out, x0, y0, pic[y0:y1, x0:x1] * tint, alpha * v * shown)
                rest -= shown
        if rest > 0:
            over(out, x0, y0, base[y0:y1, x0:x1] * tint, alpha * v * rest)

    img = Image.fromarray((np.clip(out, 0, 1) * 255 + 0.5).astype(np.uint8))
    if a.outline:
        d = ImageDraw.Draw(img)
        for s, _, _ in states:
            x, y, w, h = s['rect']
            d.rectangle([x, y, x + w, y + h], outline=(0, 255, 255), width=3)
            d.text((x + 4, y + 4), s.get('name', ''), fill=(0, 255, 255))
        for l in doc.get('lights', []):
            x, y, w, h = l['rect']
            d.rectangle([x, y, x + w, y + h], outline=(255, 255, 0), width=2)
            d.text((x + 2, y + 2), l.get('name', ''), fill=(255, 255, 0))
    img.save(a.out)
    print(a.out)


if __name__ == '__main__':
    sys.exit(main())
