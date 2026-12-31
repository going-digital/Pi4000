#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""WP133. Only for a reserved, initially zero, pre-partition fixture."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import struct

from nacl.signing import SigningKey
from controller import fan_healthy, CONTROL, ACTIONS
from deploy import upload
from run_cm5 import build, check_jobs, connect, recovery

PLATFORM = 11
ZERO = hashlib.sha256(bytes(1 << 20)).hexdigest()
SCAN, WRITE, VERIFY, RESTORE = range(4, 8)


def pattern(seed):
    data = bytearray(1 << 20)
    for i in range(len(data)):
        x = ((i ^ seed) * 0x9e3779b1) & 0xffffffff
        x = ((x ^ (x >> 16)) * 0x85ebca6b) & 0xffffffff
        data[i] = (x ^ (x >> 13)) >> 24
    return hashlib.sha256(data).hexdigest()


def save(path, run):
    tmp = path.with_suffix('.tmp')
    with tmp.open('w') as f:
        json.dump(run, f, indent=2)
        f.flush()
        os.fsync(f.fileno())
    tmp.replace(path)


def probe(c, action, run, path):
    stats = c.stats()
    if not fan_healthy(stats) or stats['temp_mc'] >= 75000 or stats['throttle']:
        raise RuntimeError('Check fan, temperature and supply')
    seed = run['seed']
    reply = c.request(PLATFORM, action, seed)
    if not reply or reply[:2] != (action, seed) or len(reply[2]) != 128:
        raise RuntimeError('Invalid fixture response')
    data = reply[2]
    op, size, shift, rc, bad, written, us, error = struct.unpack_from('!8I', data)
    guard, before, after = (data[i:i+32].hex() for i in (32, 64, 96))
    row = dict(action=op, sectors=size, shift=shift, rc=rc, mismatch=bad,
               written=written, us=us, error=error, guard=guard, before=before,
               after=after, temp_mc=stats['temp_mc'], boot=c.session)
    run['results'].append(row)
    print(row, flush=True)
    save(path, run)
    expected = run['pattern']
    target = {WRITE: expected, RESTORE: ZERO}.get(action)
    if (op != action or size != run['sectors'] or shift != 9 or rc or error
            or bad != 0xffffffff or written != (2048 if target else 0)
            or guard != run.get('guard', guard) or guard == '0'*64
            or before != (expected if action in (VERIFY, RESTORE) else ZERO)
            or after != (target or '0'*64)):
        raise RuntimeError('Integrity check failed. Inspect results before proceeding.')
    run['guard'] = guard
    save(path, run)


def restart(c, key, host, action, expected):
    old = c.session
    try:
        if c.request(CONTROL, ACTIONS[action]) is None:
            raise RuntimeError('Boot command refused')
    finally:
        c.sock.close()
    print('Waiting for', action, flush=True)
    return connect(key, host, expected, old, timeout=180)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--host', required=True)
    parser.add_argument('--country', required=True)
    parser.add_argument('--sectors', required=True, type=int)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--key', type=Path, default=Path.home()/'.config/pi4000/cm5.key')
    parser.add_argument('--reserved-zero-gap', action='store_true', required=True,
                        help='Authorize only LBA 4096 through 6143 on this SSD')
    parser.add_argument('--restore-only', action='store_true')
    args = parser.parse_args()
    signing = args.key.with_name('cm5-sign.seed')
    if any(p.stat().st_mode & 0o077 for p in (args.key, signing)):
        raise PermissionError('Private key permissions required')
    path = args.output / 'results.json'
    if args.restore_only:
        run = json.loads(path.read_text())
        if not run.get('guard') or args.sectors != run['sectors']:
            raise ValueError('Missing baseline or different capacity')
    else:
        args.output.mkdir(parents=True)
        seed = secrets.randbelow(0xffffffff) + 1
        run = dict(seed=seed, sectors=args.sectors, pattern=pattern(seed), results=[])
    run['complete'] = False
    save(path, run)
    image = build(args.country, args.output, platform=True, nvme_check=True)
    model = re.search(rb'BCM2712/trial/[0-9a-f]+\+gap1\x00', image)[0][:-1].decode()
    run.update(model=model, image=hashlib.sha256(image).hexdigest())
    save(path, run)
    c = connect(args.key, args.host, recovery, timeout=30)
    upload(c, image, SigningKey(signing.read_bytes()))
    phases = [(VERIFY, RESTORE), (SCAN,)]
    if not args.restore_only:
        phases.insert(0, (SCAN, WRITE))
    for phase in phases:
        c = restart(c, args.key, args.host, 'trial', lambda m: m == model)
        try:
            check_jobs(c)
            for action in phase:
                probe(c, action, run, path)
        finally:
            c = restart(c, args.key, args.host, 'reboot', recovery)
            print(c.model, flush=True)
    c.sock.close()
    run['complete'] = True
    save(path, run)


if __name__ == '__main__':
    main()
