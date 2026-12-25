#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Independent, read-only host verification after disconnect and remount."""
import hashlib
import re
import sys
from pathlib import Path

PART = 1 << 30

def check(folder):
    flags = [f for f in ('LIMITED', 'VERIFIED') if (folder / f).is_file()]
    if len(flags) != 1:
        raise ValueError('missing or ambiguous completion marker')
    expected = {}
    regions = {}
    for line in (folder / 'Sizes.tsv').read_text().splitlines():
        name, size = line.split('\t')
        size = int(size)
        if (not re.fullmatch(r'mmcblk[0-9]+(?:(?:boot|gp)[0-9]+)?|nand[a-z0-9]*|mtd[0-9]+', name)
                or name in regions or not 0 < size <= PART * 1000000):
            raise ValueError('invalid region')
        regions[name] = size
        for offset in range(0, size, PART):
            expected[f'{name}.img.{offset // PART:06d}'] = min(PART, size - offset)
    if not regions or (folder / flags[0]).read_text().split() != [str(len(regions)), str(sum(regions.values()))]:
        raise ValueError('region count or total length mismatch')
    if flags == ['VERIFIED']:
        bases = [n for n in regions if re.fullmatch(r'mmcblk[0-9]+', n)]
        if len(bases) != 1 or not all(bases[0]+b in regions for b in ('boot0','boot1')):
            raise ValueError('missing main eMMC or boot areas')
    if {p.name for p in folder.glob('*.img.*') if not p.name.startswith('._')} != set(expected):
        raise ValueError('missing or unexpected parts')
    for line in (folder / 'SHA256SUMS').read_text().splitlines():
        digest, name = line.split('  ')
        if name not in expected:
            raise ValueError('unexpected checksum entry')
        p = folder / name
        if p.is_symlink() or not p.is_file() or p.stat().st_size != expected.pop(name):
            raise ValueError('invalid file or length for '+name)
        sha = hashlib.sha256()
        with p.open('rb') as f:
            for block in iter(lambda: f.read(1024*1024), b''):
                sha.update(block)
        if sha.hexdigest() != digest:
            raise ValueError('checksum failure for '+name)
        print(name, 'OK')
    if expected:
        raise ValueError('missing checksums')
    print(flags[0], len(regions), 'regions,', sum(regions.values()), 'bytes match')
    return flags[0] == 'VERIFIED'

if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit('Usage: python3 verify.py /path/to/run.XXXXXX')
    try:
        sys.exit(0 if check(Path(sys.argv[1])) else 3)
    except (OSError, ValueError) as error:
        sys.exit('FAILED: '+str(error))
