#!/usr/bin/env python3
"""Record Pi4000 CDC logs or validate a captured read-only CM5 test."""
import argparse
import fcntl
import os
from pathlib import Path
import re
import select
import struct
import termios
import time
import tty


def capture(port, output, seconds):
    with output.open('xb') as log, open(port, 'r+b', buffering=0, opener=lambda path, flags:
            os.open(path, flags | os.O_NOCTTY | os.O_NONBLOCK)) as serial:
        fd = serial.fileno()
        saved = termios.tcgetattr(fd)
        try:
            tty.setraw(fd, termios.TCSANOW)
            fcntl.ioctl(fd, termios.TIOCMBIS, struct.pack('I', termios.TIOCM_DTR))
            end = time.monotonic()+seconds
            partial = False
            while time.monotonic() < end or (partial and time.monotonic() < end+.5):
                if select.select([fd], [], [], .2)[0]:
                    chunk = os.read(fd, 8192)
                    if not chunk:
                        raise SystemExit('CDC disconnected')
                    partial = not chunk.endswith(b"\n")
                    log.write(chunk)
                    log.flush()
        finally:
            termios.tcsetattr(fd, termios.TCSANOW, saved)


def validate(text, expected):
    sectors, first, eight = expected
    lines = text.splitlines()
    for line in ['[IO] init=0 sectors=%d' % sectors,
                 '[IO] read=1 rc=0 cksum=%d' % first,
                 '[IO] read=8 rc=0 cksum=%d' % eight,
                 '[CDC] start=0']:
        if lines.count(line) != 1:
            raise SystemExit('Missing or repeated record: '+line)
    times = [int(t) for t in re.findall(r'^\[IO\] Pi4000 CM5 seconds=(\d+) dropped=0$', text, re.M)]
    if len(times) < 3 or times != list(range(1, times[-1]+1)) or 'Exception with vector' in text:
        raise SystemExit('Missing heartbeat, lost output or exception')
    print('Verified eMMC geometry, both checksums and %d serial heartbeats' % len(times))


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('log', type=Path)
    cli.add_argument('--port', help='Read this CDC device into a new log')
    cli.add_argument('--seconds', type=int, default=15)
    cli.add_argument('--check', nargs=3, type=int, metavar=('SECTORS','CKSUM1','CKSUM8'))
    args = cli.parse_args()
    if args.seconds < 1 or not (args.port or args.check):
        cli.error('Specify --port or --check and a positive time')
    if args.port:
        capture(args.port, args.log, args.seconds)
    if args.check:
        validate(args.log.read_text(errors='replace'), args.check)
