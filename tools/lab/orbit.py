# SPDX-License-Identifier: MIT
"""Fixed grid identity and CPU-core event deltas from the Orbit trial."""
from statistics import median

EXPECTED = {'wide': (89412, 2591, 0x3771b7b4),
            'close': (155937, 1795, 0xa8bea3fd),
            'bounded': (196608, 0, 0)}
PIXELS = {'zoom0': (1003246, 48053, 0x292108b4),
          'zoom20': (2739500, 10418, 0x79eaa72f)}
TRANSITIONS = 'runs software_ops mul_long immediate register compare'.split()
FIELDS = 'updates escapes checksum ticks cycles insns predictions misses refills dispatch requests translations'.split()


def decode(text):
    lines = text.splitlines()
    pixel = lines[:1] == ['pixel']
    expected = PIXELS if pixel else EXPECTED
    fields = FIELDS + TRANSITIONS if pixel else FIELDS
    if len(lines) != 2+3*len(expected) or lines[0] not in ('orbit', 'pixel'):
        raise ValueError('Incomplete orbit report')
    hz = int(lines[1], 16)
    if hz <= 0:
        raise ValueError('Missing timer frequency')
    rows = []
    for i, line in enumerate(lines[2:]):
        values = [int(v, 16) for v in line.split()]
        name = list(expected)[i // 3]
        if len(values) != len(fields) or tuple(values[:3]) != expected[name]:
            raise ValueError(f'Wrong {name} orbit results at sample {i}')
        if min(values[3:7]) <= 0 or min(values) < 0 or max(values) > 0xffffffff:
            raise ValueError('Invalid timer or performance counters')
        row = dict(zip(fields, values))
        if pixel and (not row['runs'] <= row['software_ops'] <= 8*row['runs']
                      or sum(row[k] for k in TRANSITIONS[2:]) > row['runs']):
            raise ValueError('Inconsistent software FP counters')
        tests = row['updates'] + row['escapes']
        row.update(grid=name, tests=tests, ns=1e9*row['ticks']/hz/tests)
        rows.append(row)
    samples = [{name: 1000*rows[i*3+j]['ticks']/hz for i, name in enumerate(expected)}
               for j in range(3)]
    return dict(orbit=rows, timer_hz=hz, samples_ms=samples,
                median_ms={k: round(median(s[k] for s in samples), 5) for k in expected})


def summary(data):
    """Median each metric independently. Counts cover the whole grid."""
    for name in data['median_ms']:
        rows = [r for r in data['orbit'] if r['grid'] == name]
        def mid(field):
            return median(r[field] for r in rows)

        yield {'grid': name, 'tests': mid('tests'), 'ns/test': round(mid('ns'), 3),
               'cycles/test': round(mid('cycles')/mid('tests'), 3),
               'insns/test': round(mid('insns')/mid('tests'), 3),
               **{k: mid(k) for k in FIELDS[6:]+TRANSITIONS if k in rows[0]}}


if __name__ == '__main__':
    import argparse
    import csv
    from pathlib import Path
    import sys

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('reports', nargs='+', type=Path, help='speed/guest.txt from each trial')
    writer = None
    for report in parser.parse_args().reports:
        for row in summary(decode(report.read_text())):
            if writer is None:
                writer = csv.DictWriter(sys.stdout, ['report', 'grid', 'tests', 'ns/test', 'cycles/test', 'insns/test', *FIELDS[6:], *TRANSITIONS])
                writer.writeheader()
            writer.writerow({'report': str(report), **row})
