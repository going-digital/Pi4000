#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Provision an empty Pi4000 data volume from a trusted local terminal."""
import argparse
import getpass
import hashlib
import os
from pathlib import Path
import secrets
import sys


def profile(ssid, password):
    if not 1 <= len(ssid) <= 32 or b'\0' in ssid or not 8 <= len(password) <= 63:
        raise ValueError('Check SSID and WPA2 passphrase lengths')
    pmk = hashlib.pbkdf2_hmac('sha1', password, ssid, 4096, 32)
    data = b'P5W1\x01\x01' + ssid.ljust(33, b'\0') + pmk + bytes(65*3)
    return data + hashlib.sha256(data).digest()


def create(path, data):
    with os.fdopen(os.open(path, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600), 'wb') as f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())
    if path.read_bytes() != data:
        raise IOError(f'Verification failed for {path}')


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('volume', type=Path)
    p.add_argument('--key', type=Path, required=True)
    args = p.parse_args()
    cfg = args.volume/'amiga/dat/cm5wifi.bin'
    remote = args.volume/'p4lab.key'
    if not sys.stdin.isatty() or not args.volume.is_mount() or not cfg.parent.is_dir():
        p.error('Use a local terminal and the mounted Pi4000 data volume')
    if any(f.exists() for f in (args.key, cfg, remote)):
        p.error('Refusing to overwrite existing credentials')
    if args.key.parent.resolve().is_relative_to(args.volume.resolve()):
        p.error('Keep the controller copy on the Mac')
    ssid = input('Network name: ').encode()
    profile_data = profile(ssid, getpass.getpass('Wi-Fi password (hidden): ').encode())
    key = secrets.token_bytes(32)
    create(args.key, key)
    create(cfg, profile_data)
    create(remote, key)
    print('Profile and controller key verified. No passphrase saved.')


if __name__ == '__main__':
    main()
