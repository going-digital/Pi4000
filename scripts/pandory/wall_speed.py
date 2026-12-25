#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Compare the 5 shared Speed loops using host or physical timer ticks."""
from pathlib import Path
import re
from statistics import median

NAMES = ('integer', 'branch', 'fp', 'mixed', 'register')


def timings(text):
    rows = []
    for line in text.splitlines():
        if not re.fullmatch(r'[\da-fA-F]{8}(?: +[\da-fA-F]{8}){5}', line.strip()):
            continue
        hz, *counts = (int(x, 16) for x in line.split())
        if not hz or not all(counts):
            raise ValueError('zero clock or empty sample')
        rows.append([1000 * n / hz for n in counts])
    if len(rows) != 3:
        raise ValueError('expected three Speed samples')
    return dict(zip(NAMES, map(median, zip(*rows))))


def summary(text, reference=None):
    times = timings(text)
    ref = timings(reference) if reference else {}
    lines = []
    for key, ms in times.items():
        ratio = f', {ref[key]/ms:.3f}x reference throughput' if ref else ''
        lines.append(f'{key}: {ms:.4f} ms{ratio}')
    # 8 dependent ADDQ.L operations per iteration, 100,000 iterations.
    # The model excludes loop overhead, setup, stalls and timer calls.
    lines.append(f'Dependent ADDQ rate {800/times["register"]:.2f} M/s, '
                 f'{800/times["register"]/66:.3f}x ideal 66 M/s arithmetic target')
    return '\n'.join(lines)


if __name__ == '__main__':
    import argparse
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('log', type=Path)
    p.add_argument('--reference', type=Path, help='native Speed66 output or CM5 speed guest.txt')
    args = p.parse_args()
    print(summary(args.log.read_text(),
                  args.reference.read_text() if args.reference else None))
