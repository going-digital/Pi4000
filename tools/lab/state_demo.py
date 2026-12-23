#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Capture State of the Art on a private Hybrid trial. Inspect the final card manually."""
import argparse
import hashlib
from pathlib import Path
import re
import time

from bench import capture, save
from controller import ACTIONS, CONTROL
from run_cm5 import SigningKey, build, check_ram512, connect, recovery, upload


def observe(c, dest, result):
    start = time.monotonic()
    due = 0
    while True:
        stat = c.stats()
        elapsed = time.monotonic() - start
        result['stats'].append(stat)
        if not 0 < (stat['temp_mc'] or 0) < 80000 or stat['throttle'] & 15:
            raise RuntimeError('Unsafe or missing board telemetry')
        if elapsed >= due:
            folder = dest / f'frame-{int(elapsed):03}'
            folder.mkdir()
            item = dict(path=folder.name, seconds=round(elapsed, 2))
            capture(c, folder, item)
            result['captures'].append(item)
            print(folder.name, stat['frames'], stat['temp_mc'], item['peak'], flush=True)
            due = elapsed + (5 if elapsed > 190 else 15)
        save(dest / 'results.json', result)
        if elapsed >= 255:
            break
        time.sleep(1)


def execute(args):
    dest = args.output
    dest.mkdir(parents=True)
    if any(p.stat().st_mode & 0o077 for p in (args.key, args.signing_key)):
        raise ValueError('Private key permissions required')
    image = build(args.country, dest, cpu_profile='hybrid', corpus=True, adf=args.adf, ram512=args.ram512)
    model = re.search(rb'BCM2712/trial/[0-9a-f]+\+state1\x00', image)
    if not model:
        raise RuntimeError('Unexpected trial image')
    result = dict(trial=model[0][:-1].decode(), sha256=hashlib.sha256(image).hexdigest(),
                  stats=[], captures=[], recovered=False)
    c = connect(args.key, args.host, recovery, timeout=45)
    previous = c.session
    upload(c, image, SigningKey(args.signing_key.read_bytes()))
    if c.request(CONTROL, ACTIONS['trial']) is None:
        raise RuntimeError('Trial refused')
    c.sock.close()
    c = connect(args.key, args.host, lambda m: m == result['trial'], previous, timeout=180)
    try:
        if args.ram512:
            result['ram512'] = check_ram512(c.request(12, 0, 160)[2])
        observe(c, dest, result)
    finally:
        previous = c.session
        try:
            c.request(CONTROL, ACTIONS['reboot'])
        except OSError:
            pass
        c.sock.close()
        r = connect(args.key, args.host, recovery, previous, timeout=210)
        result['final'] = r.stats()
        r.sock.close()
        result['recovered'] = True
        save(dest / 'results.json', result)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--host', required=True)
    parser.add_argument('--country', required=True)
    parser.add_argument('--adf', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--key', type=Path, default=Path.home()/'.config/pi4000/cm5.key')
    parser.add_argument('--signing-key', type=Path, default=Path.home()/'.config/pi4000/cm5-sign.seed')
    parser.add_argument('--ram512', action='store_true')
    execute(parser.parse_args())
