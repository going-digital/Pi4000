#!/usr/bin/env python3
"""Check a raw Fault060/1 report against Emu68's MMULib-compatible frames."""
import argparse
from pathlib import Path
import re

PROBES = ('byte', 'word', 'long', 'odd-word', 'odd-long')
BUS = (1, 2, 0, 2, 0)
MANUAL = (0, 1, 2, 1, 2)


def check(text):
    lines = text.splitlines()
    if (len(lines) != 21 or lines[0] != 'Fault060/1' or
            any(not re.fullmatch('[0-9a-fA-F]{8}', line) for line in lines[1:])):
        raise ValueError('invalid or truncated Fault060/1 capture')
    values = [int(line, 16) for line in lines[1:]]
    sizes = tuple((word >> 21) & 3 for word in values[3::4])
    errors = []
    for index, name in enumerate(PROBES):
        fmt, pc, va, status = values[4*index:4*index+4]
        if (fmt, pc, va) != (0x4008, 0, 0):
            errors.append(f'{name} frame {fmt:04X}, PC delta {pc:08X}, address delta {va:08X}')
        expected = 0x00810088 | (BUS[index] << 21)
        if status != expected:
            errors.append(f'{name} FSLW {status:08X}, Emu68 {expected:08X}')
    return sizes, errors


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    args = parser.parse_args()
    try:
        sizes, errors = check(args.capture.read_text())
    except (ValueError, OSError) as exc:
        parser.error(str(exc))
    print('SIZE', *sizes, {BUS: 'bus encoding', MANUAL: 'manual table'}.get(sizes, 'other'))
    for message in errors:
        print(message)
    raise SystemExit(int(bool(errors)))
