#!/usr/bin/env python3
"""Prepare a separate local 68060-only A1200 46.143 test ROM for task switching."""
import argparse
from hashlib import sha256
from pathlib import Path
import struct
import subprocess
import tempfile

ORIGINAL = 'f797db0b99856d9c8219ee1f11e16285fd7dbdc0cbca2e149befd3a3986eb007'
ADAPTED = '6f51df958d985546605bb7822c246de40e99496150e30db0ca0705284b78845d'
DEFERRED = '03fe1419c1b8c360566b8097b9e94c1827fc7bcf3a1762f3ddfddda7240c4d42'


def checksum(image):
    total = sum(struct.unpack('>131072I', image))
    while total >> 32:
        total = (total & 0xffffffff) + (total >> 32)
    return total


def stage(source, output, profile='original'):
    """Use the supplied ROM unchanged unless a regression selects an adaptation."""
    if profile == 'original':
        data = source.read_bytes()
        if sha256(data).hexdigest() in (ADAPTED, DEFERRED):
            raise ValueError('supply the original Kickstart ROM')
        with output.open('xb') as f:
            f.write(data)
        if output.read_bytes() != data:
            raise ValueError('Kickstart copy mismatch')
    elif profile in ('early', 'deferred'):
        prepare(source, output, defer_fpu=profile == 'deferred')
    else:
        raise ValueError('unknown ROM profile')
    return sha256(output.read_bytes()).hexdigest()


def prepare(source, output, *, defer_fpu=False):
    if output.exists() or output.is_symlink():
        raise FileExistsError(f'choose a new output file: {output}')
    image = bytearray(source.read_bytes())
    if sha256(image).hexdigest() != ORIGINAL:
        raise ValueError('expected the tested unmodified A1200 Kickstart 46.143 ROM')
    with tempfile.TemporaryDirectory() as tmp:
        obj = Path(tmp)/'switch.bin'
        subprocess.run(['vasmm68k_mot', '-quiet', '-m68060', '-Fbin', '-o', obj,
                        Path(__file__).with_suffix('.s')], check=True)
        code = obj.read_bytes()
    # Accept a successful FSAVE/FRESTORE probe even for a 12-byte NULL.
    # An unavailable FPU still takes the probe's original exception path.
    if not defer_fpu:
        image[0xd26:0xd28] = bytes.fromhex('4e71')
    for start, end in ((0x1a4, 0x1c2), (0x1d4, 0x1d6), (0x1e0, 0x1f4)):
        image[0x1500+start:0x1500+end] = code[start:end]
    image[-24:-20] = bytes(4)
    image[-24:-20] = struct.pack('>I', checksum(image) ^ 0xffffffff)
    if checksum(image) != 0xffffffff or sha256(image).hexdigest() != (DEFERRED if defer_fpu else ADAPTED):
        raise ValueError('unexpected assembled task switch or checksum')
    with output.open('xb') as f:
        f.write(image)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path, help='new private ROM file outside the repository')
    parser.add_argument('--defer-fpu', action='store_true',
                        help='leave initial FPU detection to the stock CPU library')
    args = parser.parse_args()
    try:
        prepare(args.source, args.output, defer_fpu=args.defer_fpu)
    except (ValueError, OSError, subprocess.CalledProcessError) as exc:
        parser.error(str(exc))
    print('Use only with a full 68060, never with the default 68040 kernel.')
