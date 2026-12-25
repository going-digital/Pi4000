#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Compare two offline controller-decoded traces. No hardware I/O."""
from pathlib import Path
import argparse
import hashlib
import struct
import sys

from inspect_backup import HASHES, ID, regular, require

BLOCKS, PAGES = 58, 64
HEADER = struct.Struct('<8s8sHHHH')
META = struct.Struct('<HHBBH')


def compare(first, second):
    for path in (first, second):
        require(not path.is_symlink() and path.is_file(), 'Expected regular capture')
    require(not first.samefile(second), 'Two separate captures required')
    with first.open('rb') as a, second.open('rb') as b:
        header = a.read(HEADER.size)
        require(header == b.read(HEADER.size), 'Different header')
        tag, chip, blocks, pages, width, spare = HEADER.unpack(header)
        require((tag, chip.hex(), blocks, pages, width) ==
                (b'TA12P001', ID, BLOCKS, PAGES, 2048), 'Unexpected chip or geometry')
        require(0 < spare <= 512, 'Unknown spare length')
        for path in (first, second):
            regular(path, HEADER.size+blocks*pages*(META.size+width+spare))
        hashes = [hashlib.sha256(), hashlib.sha256()]
        lengths = [49152, 1261568+32768]
        consumed = [0, 0]
        package = bytearray()
        corrected = [0, 0]
        skipped = []
        for block in range(blocks):
            stage = int(block >= 8)
            for page in range(pages):
                bad_flags = []
                reads = []
                for i, stream in enumerate((a, b)):
                    x, y, bad, status, bits = META.unpack(stream.read(META.size))
                    require((x, y) == (block, page) and bad in (0, 1), 'Page order or flag')
                    require((status == 0 and bits == 0) or (status == 1 and bits > 0),
                            f'Unknown or failed ECC at {x}:{y}')
                    corrected[i] += bits
                    bad_flags.append(bad)
                    reads.append(stream.read(width+spare))
                require(bad_flags[0] == bad_flags[1], 'Conflicting block status')
                if page == 0:
                    block_bad = bad_flags[0]
                    if block_bad:
                        skipped.append(block)
                require(block_bad == bad_flags[0], 'Inconsistent bad block flag')
                require(len(reads[0]) == width+spare and reads[0] == reads[1],
                        f'Unstable data or spare bytes at {block}:{page}')
                if block_bad or consumed[stage] == lengths[stage]:
                    continue
                # Only test the index-zero candidate. No slot repair or fallback.
                if not stage:
                    require(block == 0, 'Primary Boot0 block unavailable')
                n = min(1024 if not stage else width, lengths[stage]-consumed[stage])
                part = reads[0][:n]
                if stage:
                    package.extend(part)
                else:
                    hashes[0].update(part)
                consumed[stage] += n
        require(consumed == lengths, 'Insufficient readable pages')
        hashes[1].update(package[:-32768])
        for name, digest in zip(('Boot0.bin', 'Boot1.bin'), hashes):
            require(digest.hexdigest() == HASHES[name], name+' page mismatch')
        require(hashlib.sha256(package[-32768:]).hexdigest() == HASHES['NandInfo.bin'],
                'NAND info mismatch')
        print('Index-zero candidate matches, flagged blocks', skipped, 'corrected bits', corrected)
        print('Controller ECC reports only. Secondary copies and restore remain unverified.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('first', type=Path)
    parser.add_argument('second', type=Path)
    args = parser.parse_args()
    try:
        compare(args.first, args.second)
    except (OSError, ValueError, struct.error) as exc:
        sys.exit('STOP: '+str(exc))
