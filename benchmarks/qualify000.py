#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare PAL OCS/ECS probes with pinned vAmigaTS inputs and A500 photographs."""
import argparse
import csv
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

import a500

ROOT = Path(__file__).resolve().parents[1]
MEDIA = ROOT/'scripts/m68000/cm5/media.py'
# Original 1024x768 photos at vAmigaTS 119af0adc097a93ce5b6d3bfd30f72efd44f0fa8.
# Centres of the first bar and repeating pitch after normalising to 800x600.
PHOTOS = {
    'a500': ('OCS5', 93, 17.5, '75e3a93117ef685894d47931f3c99c142c94f6d5bed1dc9eb90af2826644f1ea'),
    '8372a-8373': ('ECS', 100, 16.45, 'dee1f80ff0e8654fc46bfcafce2d5a349399e3fd2e1d8fb03d735b49faccbb08'),
}


def photograph(directory, model):
    from PIL import Image, ImageStat
    label, first, pitch, digest = PHOTOS[model]
    path = directory/f'cycle01vh_A500_{label}.JPG'
    if a500.digest(path) != digest:
        raise ValueError(f'uncalibrated reference {path}')
    with Image.open(path) as photo:
        rgb = photo.convert('RGB').resize((800, 600))
    value = 0
    for i in range(16):
        y = round(first+i*pitch)
        intensity = min(ImageStat.Stat(rgb.crop((240, y-3, 530, y+3))).mean)
        if 100 < intensity < 160:
            raise ValueError(f'ambiguous bar {i} in {path}')
        value = (value << 1) | int(intensity >= 160)
    return value


def capture(path):
    """Return ordered bus landmarks from one PAL field. Ignore unrelated DMA."""
    events = []
    with path.open() as stream:
        for r in csv.DictReader(stream):
            op = r['op']
            if op == 'ACK':
                address = None
            elif op in ('R', 'W'):
                address = int(r['address'], 16)
                if (op, address) not in (('R', 0xdff006), ('W', 0xdff09c)):
                    continue
            else:
                continue
            events.append((op, address, int(r['data'], 16), int(r['vpos']), int(r['hpos'])))
    if set(e[0] for e in events) != {'ACK', 'R', 'W'}:
        raise ValueError(f'incomplete capture {path}')
    return events


def compare(host, hardware):
    actual, reference = capture(host), capture(hardware)
    for i, (a, b) in enumerate(zip(actual, reference, strict=True)):
        if a != b:
            raise ValueError(f'bus event {i}: emulated {a}, measured {b}')
    return len(actual)


def denise_word(picture):
    from PIL import Image
    with Image.open(picture) as im:
        word = 0
        for bit in range(16):
            sample = im.getpixel((325, (52+8*bit-26)*2))
            word = word*2 + {(51,)*3: 0, (204,)*3: 1}[sample]
        return word


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('host', 'rom', 'references', 'out'):
        parser.add_argument(name, type=Path)
    parser.add_argument('--traces', type=Path, help='optional measured cycle01vh CSV directory')
    args = parser.parse_args()
    base = json.loads(Path(__file__).with_name('a500-frames.json').read_text())
    if a500.digest(args.rom) != base['rom']:
        parser.error('requires stock 34.005')
    args.out.mkdir(parents=True)
    report = {}
    for model in PHOTOS:
        flags = () if model == 'a500' else ('--8372a', '--8373')
        probes = dict(a500.REFERENCE, deniseid='Denise/Misc/Id')
        for case, folder in probes.items():
            stem = f'{model}-{case}'
            adf = args.references/folder/case/(case+'.adf')
            if a500.digest(adf) != base[case]['disk']:
                raise ValueError(f'different disk {adf}')
            picture = args.out/(stem+'.ppm')
            trace = args.out/(stem+'.csv')
            env = {k: v for k, v in os.environ.items() if not k.startswith('A500_TRACE')}
            if case == 'cycle01vh':
                env.update(A500_TRACE=str(trace), A500_TRACE_FRAME='520')
            with TemporaryDirectory() as tmp:
                blob = Path(tmp)/'stock.bin'
                subprocess.run([sys.executable, MEDIA, model, args.rom, blob, '--disk', adf], check=True)
                p = subprocess.run([args.host.resolve(), '--stock', blob, picture, '520'],
                                   env=env, stderr=subprocess.PIPE, text=True, check=True, timeout=120)
            (args.out/(stem+'.log')).write_text(p.stderr)
            row = a500.verify(case, p.stderr, picture, 520, flags)
            expected = base[case]
            # cont1 is free-running. Different startup times change its phase.
            key = 'ecs_frame' if model != 'a500' and 'ecs_frame' in expected else 'frame'
            if case == 'deniseid':
                row['deniseid'] = denise_word(picture)
                if (row['deniseid'] == 0xfc) != (model == '8372a-8373'):
                    raise ValueError(f'{model}: unexpected Denise ID')
            if row['frame_sha256'] != expected[key]:
                raise ValueError(f'changed regression frame {picture}')
            if case == 'cycle01vh':
                row['ack_hpos'] = a500.check_trace(trace)
                row['photo_word'] = photograph(adf.parent, model)
                if row['photo_word'] != row['beam_probe']:
                    raise ValueError(f'{model}: photographed and emulated beam words differ')
                row['measured_events'] = compare(trace, args.traces/trace.name) if args.traces else None
            report[stem] = row
            (args.out/'results.json').write_text(json.dumps(report, indent=2)+'\n')
            print(stem, 'pass', flush=True)


if __name__ == '__main__':
    main()
