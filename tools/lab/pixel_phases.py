#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Read REPORT 192 after the last bounded frame and decode relative PMU ticks."""
import argparse
from pathlib import Path
from statistics import median
import struct
import sys


def collect(controller):
    return b''.join(controller.request(12, i, 192)[2] for i in range(16))


def decode(data):
    if len(data) != 8192:
        raise ValueError("Expected 256 samples")
    ring = list(struct.iter_unpack('!8I', data))
    pos = ring[0][0]
    if pos >= len(ring):
        raise ValueError("Invalid cursor")
    samples = ring[pos+1:] + ring[:pos+1]
    for sample, following in zip(samples, samples[1:]):
        stamps = sample[1:7] + following[1:2]
        delta = [(b-a) & 0xffffffff for a, b in zip(stamps, stamps[1:])]
        # Ignore stale or incomplete slots and long interrupts.
        if all(0 < n < 10000 for n in delta):
            yield delta


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('file', type=Path)
    parser.add_argument('--host')
    parser.add_argument('--key', type=Path)
    parser.add_argument('--chains', action='store_true', help='Use REPORT 193 instead')
    args = parser.parse_args()
    if args.host:
        if not args.key or args.file.exists():
            parser.error('Provide a key and a new output path')
        from controller import Controller
        client = Controller(args.key, args.host)
        try:
            client.discover()
            data = client.request(12, 0, 193)[2] if args.chains else collect(client)
        finally:
            client.sock.close()
        with args.file.open('xb') as stream:
            stream.write(data)
    data = args.file.read_bytes()
    if args.chains:
        for label, cycles in zip(('single', 'parallel', 'fused'), struct.unpack('!3I', data)):
            print(label, cycles/4096, 'cycles per update')
        sys.exit()
    rows = list(decode(data))
    if not rows:
        sys.exit("No complete bounded pixels")
    print(len(rows), "pixels, raw median cycles")
    for name, values in zip(('setup', 'entry', 'updates', 'exit', 'marker', 'output'),
                            zip(*rows)):
        print(name, median(values))
