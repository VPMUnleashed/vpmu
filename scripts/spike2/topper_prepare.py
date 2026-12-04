#!/usr/bin/env python3
# license:BSD-3-Clause
"""Prepare a topper's photographs for the PinTopper VPX plugin (src/vpx-topper).

usage: topper_prepare.py <out folder> <crop x,y,w,h> <width> <base photo> [<state photo> ...]
                         [--match x,y,w,h] [--mask x,y,w,h] [--names base,state1,...]

The plugin draws one photograph of the topper (the base, e.g. the chest shut) and fades in regions of
the others (the chest open on its teeth, on its gold) over it. That only works when every photograph
is in the base's frame, so each other photo is aligned to the base: SIFT features matched between them,
only those inside --match (what must line up best: the chest's body, which shifts against the wall
behind it between camera positions) and outside --mask (what differs: the lid), a similarity transform
(scale, rotation, shift) by RANSAC, the photo warped onto the base. The plugin softens a state
region's edge, where the rest of the photographs then meet. Then each is cropped to the topper (crop: fractions of the base photo,
0-1) and scaled to <width> pixels, and written as <name>.jpg into <out folder>. The layout file the
plugin reads gives its coordinates in the pixels of these prepared images.

The photographs are whoever took them's: keep them and their prepared copies out of any repository.
Needs Python 3 with numpy, Pillow and OpenCV (cv2).
"""
import argparse
import os
import sys

import cv2
import numpy as np


def rect(text):
    v = [float(x) for x in text.split(',')]
    if len(v) != 4:
        raise argparse.ArgumentTypeError('expected x,y,w,h')
    return v


def gray_small(img, scale):
    g = cv2.cvtColor(img, cv2.COLOR_BGR2GRAY)
    return cv2.resize(g, None, fx=scale, fy=scale, interpolation=cv2.INTER_AREA)


def inside(pt, frac, shape):
    x, y, w, h = frac
    H, W = shape
    return x * W <= pt[0] < (x + w) * W and y * H <= pt[1] < (y + h) * H


def align(base, other, mask_frac, match_frac, work=2000):
    """The similarity transform taking `other` into `base`'s frame (full-size pixels), and its inliers. Only
    matches whose point in the base lies inside match_frac (when given) and outside mask_frac (when given) count:
    both are fractions of the base photo"""
    sb, so = work / base.shape[1], work / other.shape[1]
    gb, go = gray_small(base, sb), gray_small(other, so)
    sift = cv2.SIFT_create(12000)
    kb, db = sift.detectAndCompute(gb, None)
    ko, do = sift.detectAndCompute(go, None)
    pairs = cv2.BFMatcher(cv2.NORM_L2).knnMatch(do, db, k=2)
    good = [m for m, n in (p for p in pairs if len(p) == 2) if m.distance < 0.7 * n.distance]
    good = [m for m in good
            if (not match_frac or inside(kb[m.trainIdx].pt, match_frac, gb.shape))
            and (not mask_frac or not inside(kb[m.trainIdx].pt, mask_frac, gb.shape))]
    if len(good) < 12:
        raise SystemExit('too few matches (%d) to align a photo' % len(good))
    src = np.float32([ko[m.queryIdx].pt for m in good]) / so
    dst = np.float32([kb[m.trainIdx].pt for m in good]) / sb
    M, inl = cv2.estimateAffinePartial2D(src, dst, method=cv2.RANSAC, ransacReprojThreshold=4.0 / sb)
    if M is None:
        raise SystemExit('no transform found')
    inl = inl.ravel().astype(bool)
    err = np.sqrt(((cv2.transform(src[inl][None], M)[0] - dst[inl]) ** 2).sum(1))
    return M, int(inl.sum()), len(good), float(np.median(err))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('out')
    ap.add_argument('crop', type=rect, help='x,y,w,h of the topper in the base photo, fractions 0-1')
    ap.add_argument('width', type=int)
    ap.add_argument('photos', nargs='+', help='the base photo first, then the others')
    ap.add_argument('--mask', type=rect, help='x,y,w,h (fractions of the base) to leave out when aligning: what differs')
    ap.add_argument('--match', type=rect, help='x,y,w,h (fractions of the base) to align on alone: what the states '
                    'swap in must match best (a chest nearer the camera than the wall behind it shifts between photos)')
    ap.add_argument('--names', help='output names, comma separated (default: the photos\' own names)')
    a = ap.parse_args()
    names = a.names.split(',') if a.names else [os.path.splitext(os.path.basename(p))[0] for p in a.photos]
    if len(names) != len(a.photos):
        raise SystemExit('--names needs one name per photo')
    os.makedirs(a.out, exist_ok=True)
    base = cv2.imread(a.photos[0], cv2.IMREAD_COLOR)
    if base is None:
        raise SystemExit('cannot read ' + a.photos[0])
    H, W = base.shape[:2]
    x, y, w, h = a.crop
    box = (int(x * W), int(y * H), int(w * W), int(h * H))
    height = round(a.width * box[3] / box[2])
    for path, name in zip(a.photos, names):
        img = base if path == a.photos[0] else cv2.imread(path, cv2.IMREAD_COLOR)
        if img is None:
            raise SystemExit('cannot read ' + path)
        if img is not base:
            M, inliers, matches, err = align(base, img, a.mask, a.match)
            scale = float(np.hypot(M[0, 0], M[1, 0]))
            angle = float(np.degrees(np.arctan2(M[1, 0], M[0, 0])))
            print('%s: %d of %d matches agree, median error %.1f px; scale %.4f, rotation %.2f deg, shift %.0f,%.0f'
                  % (name, inliers, matches, err, scale, angle, M[0, 2], M[1, 2]))
            img = cv2.warpAffine(img, M, (W, H), flags=cv2.INTER_AREA, borderMode=cv2.BORDER_REPLICATE)
        part = img[box[1]:box[1] + box[3], box[0]:box[0] + box[2]]
        part = cv2.resize(part, (a.width, height), interpolation=cv2.INTER_AREA)
        out = os.path.join(a.out, name + '.jpg')
        cv2.imwrite(out, part, [cv2.IMWRITE_JPEG_QUALITY, 92])
        print('%s -> %s (%dx%d)' % (path, out, a.width, height))


if __name__ == '__main__':
    sys.exit(main())
