#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare private CM5 captures locally. A review means insufficient visual agreement."""
import argparse
import hashlib
import json
from pathlib import Path

from PIL import Image, ImageChops, ImageStat


def tiles(folder):
    frames = []
    for i in range(7):
        with Image.open(folder/f'{i:02}.png') as sheet:
            if sheet.size != (800, 240) or sheet.mode != 'L':
                raise ValueError('Expected seven 800x240 greyscale scene sheets')
            for n in range(20):
                x, y = n % 5 * 160, n // 5 * 60
                frames.append(sheet.crop((x, y, x+160, y+60)))
    return frames


def error(a, b):
    channels = ImageStat.Stat(ImageChops.difference(a, b)).mean
    return sum(channels)/len(channels)


def door_score(ref, current):
    # Align the approach using the opposite wall, outside the affected panel.
    # Keep one offset through the entire shot so a frozen door cannot match
    # different points of the reference independently.
    def score(offset, box, indices):
        return sum(error(ref[i].crop(box), current[i+offset].crop(box))
                   for i in indices) / len(indices)

    alignment = (78, 0, 156, 60)
    background, offset = min((score(d, alignment, range(100, 108)), d) for d in range(-12, 13))
    panel = score(offset, (0, 24, 63, 60), range(103, 106))
    return dict(offset=offset, alignment=round(background, 3), panel=round(panel, 3))


def doors(clean, broken, candidate):
    good, bad, current = map(tiles, (clean, broken, candidate))
    match = door_score(good, current)
    defect = door_score(bad, current)
    if door_score(good, bad)['panel'] < 8:
        raise ValueError('The supplied references do not distinguish the defect')
    start = 100 + match['offset']
    moving = [current[i].crop((0, 24, 63, 60)) for i in range(start, start+8)]
    motion = max(error(a, b) for a, b in zip(moving, moving[1:]))
    # A large flat polygon can cover the wall in a different colour
    # from the faulty reference. Check for local loss of texture as well.
    def texture(frames, offset):
        return min(ImageStat.Stat(frames[i+offset].crop((1, 24, 65, 59))).stddev[0]
                   for i in range(103, 106))

    contrast = texture(current, match['offset'])
    lost_wall = contrast < 0.75 * texture(good, 0)
    verdict = 'review'
    if min(match['alignment'], defect['alignment']) < 24 and motion > 5:
        if lost_wall and match['panel'] >= 16:
            verdict = 'defect'
        elif defect['alignment'] < 24 and defect['panel'] < 10 and defect['panel']+4 < match['panel']:
            verdict = 'defect'
        elif match['alignment'] < 24 and not lost_wall and match['panel'] < 16 and match['panel']+4 < defect['panel']:
            verdict = 'match'
    return dict(verdict=verdict, clean=match, broken=defect, motion=round(motion, 3),
                panel_contrast=round(contrast, 3), lost_wall=lost_wall)


def samples(folder):
    if (folder/'result.json').exists() or (folder/'results.json').exists():
        path = folder/'result.json'
        data = json.loads((path if path.exists() else folder/'results.json').read_text())
        return [(float(c.get('at_seconds', c.get('seconds'))), folder/c['path']/'screen.png')
                for c in data['captures']]
    return [(int(path.stem.split('-')[-1]), path) for path in sorted(folder.glob('screen-*.png'))]


def picture(path):
    with Image.open(path) as image:
        rgb = image.convert('RGB')
        return (rgb.size, hashlib.sha256(rgb.tobytes()).hexdigest(),
                rgb.resize((96, 64), Image.Resampling.BOX))


def compare(reference, candidate, window):
    # Bound both the time skew and the number of times a sample can be used.
    refs, frames = samples(reference), samples(candidate)
    if not refs or not frames or window < 0:
        raise ValueError('Missing captures or invalid window')
    entries = []
    used = -1
    for t, path in refs:
        size, digest, thumb = picture(path)
        choices = []
        for i, (when, test) in enumerate(frames):
            if i <= used or abs(t-when) > window:
                continue
            dims, sha, small = picture(test)
            if dims == size:
                delta = ImageChops.difference(thumb, small)
                worst = max(sum(ImageStat.Stat(delta.crop((x,y,x+16,y+16))).mean)/3
                            for x in range(0,96,16) for y in range(0,64,16))
                choices.append((error(thumb, small), abs(t-when), i, worst, sha == digest))
        if not choices:
            entries.append(dict(reference=t, verdict='missing'))
            continue
        mean, _, used, worst, exact = min(choices)
        verdict = 'exact' if exact else 'close' if mean <= 10 and worst <= 32 else 'review'
        entries.append(dict(reference=t, candidate=frames[used][0], verdict=verdict,
                            mean=round(mean, 3), worst_tile=round(worst, 3)))
    return entries


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('reference', type=Path)
    p.add_argument('candidate', type=Path)
    p.add_argument('--broken', type=Path, help='Compare Silkcut sheets with a known faulty recording')
    p.add_argument('--window', type=float, default=5, help='Seconds, or indices for screen-NNN.png')
    args = p.parse_args()
    if args.broken:
        result = doors(args.reference, args.broken, args.candidate)
        ok = result['verdict'] == 'match'
    else:
        result = compare(args.reference, args.candidate, args.window)
        ok = all(c['verdict'] in ('exact', 'close') for c in result)
    print(json.dumps(result, indent=2))
    raise SystemExit(0 if ok else 1)
