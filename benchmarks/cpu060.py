#!/usr/bin/env python3
"""Build a private CPU 45.10 copy with integrated 68060 FPU reporting."""
import argparse
from hashlib import sha256
from pathlib import Path
import subprocess
import tempfile

ORIGINAL = 'c99da1009bdf053a843ca2857537cf44b37e1c10642ab4c4d394a8a4f14babf5'
CORRECTED = 'e9e015c4a656f05b68075af20daea99634429e66ed409488a4a91249ab885759'
START, END = 0xf5e, 0xf8c


def prepare(source, output):
    image = source.read_bytes()
    if sha256(image).hexdigest() != ORIGINAL:
        raise ValueError('expected the original Workbench 3.1.4 CPU 45.10')
    with tempfile.TemporaryDirectory() as tmp:
        obj = Path(tmp)/'selector.bin'
        subprocess.run(['vasmm68k_mot', '-quiet', '-m68000', '-Fbin', '-o', obj,
                        Path(__file__).with_suffix('.s')], check=True)
        selector = obj.read_bytes()
    fixed = image[:START]+selector+image[END:]
    if len(selector) != END-START or sha256(fixed).hexdigest() != CORRECTED:
        raise ValueError('unexpected CPU selector or output hash')
    with output.open('xb') as file:
        file.write(fixed)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path, help='new local file, e.g. CPU060')
    args = parser.parse_args()
    try:
        prepare(args.source, args.output)
    except (ValueError, OSError, subprocess.CalledProcessError) as exc:
        parser.error(str(exc))
