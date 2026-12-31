#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Collect immutable live Mandelbrot records or decode a saved capture."""
import argparse
import csv
import math
from pathlib import Path
from statistics import median
import struct
import sys

RECORD = struct.Struct('!184I')
PMU_RECORD = struct.Struct('!189I')
COUNTERS = 'cycles instructions branches misses l1i_refills'.split()
LIMIT = 320
FIELDS = 'rows dispatch requests runs ops column row compare body resume_loop resume_update'.split()


def capture(c, pmu=False):
    tag = 180 if pmu else 178
    record = PMU_RECORD if pmu else RECORD
    count, = struct.unpack('!I', c.request(12, LIMIT, tag)[2])
    if not 0 < count <= LIMIT:
        raise ValueError('No completed Mandelbrot frames')
    data = bytearray()
    for index in range(count):
        packet = c.request(12, index, tag)[2]
        if len(packet) != record.size:
            raise ValueError('Invalid profile length')
        data.extend(packet)
    return data


def single(v):
    return struct.unpack('!f', struct.pack('!f', v))[0]


def single_significand(value):
    # FSGLMUL rounds to 24 significant bits with an extended exponent.
    # All scales in a full capture fit binary64, even beyond zoom 1140.
    fraction, exponent = math.frexp(value)
    return math.ldexp(single(fraction), exponent)


def decode(data, pmu=False):
    record = PMU_RECORD if pmu else RECORD
    if not data or len(data) % record.size or len(data) > LIMIT*record.size:
        raise ValueError('Incomplete profile')
    factor = 1.
    zoom = 0
    for i, r in enumerate(record.iter_unpack(data)):
        scale, = struct.unpack('!d', struct.pack('!II', *r[1:3]))
        if scale == single(.01):
            zoom, factor = 0, 1.
        if scale != single_significand(single(.01)*factor):
            raise ValueError(f'Unexpected FP5 scale at frame {i}: {scale}')
        result = dict(zip(FIELDS, r[5:16]))
        visits, exits = r[16:100], r[100:184]
        if pmu:
            result.update(zip(COUNTERS, r[184:]))
        ticks = (r[4]-r[3]) & 0xffffffff
        if (not i < r[0] <= LIMIT or result['rows'] != 200 or not ticks or
                sum(visits) != result['dispatch'] or sum(exits) != result['requests'] or
                any(a < b for a, b in zip(visits, exits)) or
                sum(r[10:14]) != result['runs'] or
                not result['runs'] <= result['ops'] <= 8*result['runs']):
            raise ValueError(f'Inconsistent frame {i}')
        yield dict(frame=i, zoom=zoom, scale=scale, ms=round(ticks/54000, 4), **result,
                   **{f'{tag}_{j*2-28}': v for tag, bins in [('entry', visits), ('request', exits)]
                      for j, v in enumerate(bins)})
        zoom += 5
        for _ in range(5):
            factor = single_significand(factor*single(.93))


def bounded(rows):
    """One complete 1.22 sweep window. The replay checks 48 updates/pixel."""
    window = [r for r in rows if 120 <= r['zoom'] <= 650]
    if [r['zoom'] for r in window] != list(range(120, 651, 5)):
        raise ValueError('Expected exactly one complete zoom 120–650 window')
    if any(not r['cycles'] or not r['instructions'] for r in window):
        raise ValueError('Missing PMU samples')
    stats = {k: median(r[k] for r in window)
             for k in ('ms', 'dispatch', *COUNTERS)}
    updates = 320 * 200 * 48
    return dict(frames=len(window), software_runs=sum(r['runs'] for r in window),
                **stats, **{k+'_per_update': round(stats[k]/updates, 5)
                            for k in ('cycles', 'instructions', 'branches')})


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('file', type=Path)
    p.add_argument('--pmu', action='store_true', help='Use WP180 hardware counter records')
    p.add_argument('--bounded', action='store_true',
                   help='summarise the fixed 1.22 window from a PMU capture')
    p.add_argument('--host', help='Collect into a new file from the running trial')
    p.add_argument('--key', type=Path)
    args = p.parse_args()
    if args.bounded and not args.pmu:
        p.error('--bounded requires --pmu')
    if args.host:
        if not args.key or args.file.exists():
            p.error('Collection requires --key and a new destination')
        from controller import Controller
        c = Controller(args.key, args.host)
        try:
            c.discover()
            data = capture(c, args.pmu)
        finally:
            c.sock.close()
        with args.file.open('xb') as f:
            f.write(data)
    rows = list(decode(args.file.read_bytes(), args.pmu))
    if args.bounded:
        rows = [bounded(rows)]
    writer = csv.DictWriter(sys.stdout, list(rows[0]))
    writer.writeheader()
    writer.writerows(rows)


if __name__ == '__main__':
    main()
