#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Make private read-only boot media for the stock CM5 kernel and host."""
import argparse
from pathlib import Path
import struct
import sys
import zlib

MODELS = ('a500', '8372a', '8373', '8372a-8373', 'a500plus', 'a600')


def pack(model, rom, disk=b'', ntsc=False, slow=False, expanded=False):
    index = MODELS.index(model)
    if len(rom) not in (262144, 524288) or len(disk) not in (0, 901120):
        raise ValueError('expected 256/512 KiB Kickstart and optional 880 KiB ADF')
    if slow and index >= 4 or expanded and index < 4:
        raise ValueError('use --slow for A500 boards or --2m for A500+/A600')
    head = struct.pack('<8s4BII', b'PI4K0001', index, ntsc, slow, expanded, len(rom), len(disk))
    body = rom + disk
    return head + struct.pack('<I', zlib.crc32(head+body)) + body


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    if sys.argv[1:2] == ['--verify']:
        cli.add_argument('--verify', type=Path)
        data = cli.parse_args().verify.read_bytes()
        if len(data) < 24 or data[8] >= len(MODELS) or max(data[9:12]) > 1:
            cli.error('invalid stock media header')
        end = 24 + int.from_bytes(data[12:16], 'little')
        try:
            if pack(MODELS[data[8]], data[24:end], data[end:], *data[9:12]) != data:
                cli.error('damaged stock media')
        except ValueError as error:
            cli.error(str(error))
        sys.exit(0)
    cli.add_argument('model', choices=MODELS)
    cli.add_argument('rom', type=Path)
    cli.add_argument('output', type=Path)
    cli.add_argument('--disk', type=Path)
    cli.add_argument('--ntsc', action='store_true')
    cli.add_argument('--slow', action='store_true')
    cli.add_argument('--2m', dest='expanded', action='store_true')
    args = cli.parse_args()
    try:
        media = pack(args.model, args.rom.read_bytes(), args.disk.read_bytes() if args.disk else b'',
                     args.ntsc, args.slow, args.expanded)
        with args.output.open('xb') as stream:
            stream.write(media)
    except (ValueError, OSError) as error:
        cli.error(str(error))
