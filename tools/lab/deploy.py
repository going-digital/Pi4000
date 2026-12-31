#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Sign and encrypt a CM5 trial image. Upload never reboots the board."""
import argparse
import hashlib
import hmac
import os
from pathlib import Path
import secrets
import socket
import struct
import time

from nacl.bindings import crypto_aead_xchacha20poly1305_ietf_encrypt
from nacl.signing import SigningKey

from controller import Controller

SIZE = 8 * 1024 * 1024 - 512
UPLOAD = 9


def exclusive(path, data):
    with os.fdopen(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), 'wb') as f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())


def ticket(image, signer):
    if (not 64 <= len(image) <= SIZE or image[56:60] != b'ARM\x64'
            or b'BCM2712/trial/' not in image or b'BCM2712/recovery/' in image):
        raise ValueError('Expected a CM5 managed trial kernel below the slot limit')
    digest = hashlib.sha256(image.ljust(SIZE, b'\0')).digest()
    msg = b'P4CM5V01' + struct.pack('!I', len(image)) + digest
    return msg + signer.sign(msg).signature


def envelope(header, key, data):
    nonce = secrets.token_bytes(24)
    enc = crypto_aead_xchacha20poly1305_ietf_encrypt(data, header, nonce, key)
    return nonce + enc[-16:] + enc[:-16]


def upload(c, image, signer):
    manifest = ticket(image, signer)
    subkey = hmac.digest(c.key, b'P4/CM5/upload/v1', 'sha256')

    def send(action, offset, block):
        def payload(header):
            data = block
            if action == 1:
                data += signer.sign(header + block).signature
            return envelope(header, subkey, data)
        if c.request(UPLOAD, action, offset, payload=payload) is None:
            raise RuntimeError('Deployment service busy')

    start = time.monotonic()
    send(1, 0, manifest)
    for pos in range(0, len(image), 1024):
        if pos and not pos % (1024 * 1024):
            print(f'{pos // 1048576} MiB acknowledged', flush=True)
        send(2, pos, image[pos:pos+1024])
    send(3, len(image), b'')
    print(f'{len(image)} bytes verified in {time.monotonic()-start:.1f}s')
    print('Padded SHA-256', manifest[12:44].hex())


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--signing-key', required=True, type=Path)
    sub = p.add_subparsers(dest='action', required=True)
    sub.add_parser('keygen')
    init = sub.add_parser('prepare')
    init.add_argument('directory', type=Path)
    init.add_argument('image', type=Path)
    send = sub.add_parser('upload')
    send.add_argument('--host', required=True)
    send.add_argument('--key', required=True, type=Path)
    send.add_argument('image', type=Path)
    args = p.parse_args()
    if args.action == 'keygen':
        return exclusive(args.signing_key, bytes(SigningKey.generate()))
    if args.signing_key.stat().st_mode & 0o077:
        p.error('Signing key must be private to the current user')
    signer = SigningKey(args.signing_key.read_bytes())
    image = args.image.read_bytes()
    if args.action == 'prepare':
        meta = ticket(image, signer)
        exclusive(args.directory/'wp118.img', image.ljust(SIZE, b'\0') + meta.ljust(512, b'\0'))
        exclusive(args.directory/'p4sign.pub', bytes(signer.verify_key))
        return
    c = Controller(args.key, args.host)
    try:
        c.sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 0)
        target = c.address
        c.discover()
        if target != c.address or not (c.model.startswith('BCM2712/recovery/')
                                       and c.model.endswith('+deploy1')):
            p.error('Expected a paired recovery kernel with deployment enabled')
        upload(c, image, signer)
    finally:
        c.sock.close()


if __name__ == '__main__':
    main()
