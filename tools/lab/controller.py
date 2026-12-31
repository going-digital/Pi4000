#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Pi4000 authenticated developer test controller. One controller per board."""
import argparse
import hashlib
import hmac
import json
import os
from pathlib import Path
import secrets
import socket
import struct
import time
import wave

HELLO, STATUS, PICTURE, SOUND, FETCH, INPUT, REPORT = range(1, 8)
CONTROL = 8
ACTIONS = {'guest-reset': 1, 'reboot': 2, 'trial': 3}
HEADER = struct.Struct('!4sBBQIII')
PORT = 40768


def fan_healthy(stat):
    """The tach window precedes the new command. Legacy agents always spin."""
    if 'fan_drive' not in stat:
        return bool(stat['fan_edges'])
    return (not stat['fan_fault'] and 0 <= stat['fan_drive'] <= 100
            and 0 <= stat['fan_duty'] <= 100 and stat['fan_ms'] > 0
            and (stat['fan_drive'] == 0 or stat['fan_edges'] > 0))


def keygen(path):
    with os.fdopen(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), 'wb') as f:
        f.write(secrets.token_bytes(32))


class Controller:
    def __init__(self, key, host, port=PORT):
        self.key = Path(key).read_bytes()
        if len(self.key) != 32 or not any(self.key):
            raise ValueError('Expected a nonzero 32-byte device key')
        self.address = (socket.gethostbyname(host), port)
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
        self.session = 0
        self.seq = secrets.randbits(32)

    def sign(self, packet):
        return packet + hmac.digest(self.key, packet, 'sha256')

    def request(self, op, a=0, b=0, *, payload=None):
        if op != HELLO and not self.session:
            raise RuntimeError('Discover the board first')
        seq = (self.seq + 1) & 0xffffffff
        header = HEADER.pack(b'P4L1', op, 0, self.session, seq, a, b)
        packet = self.sign(header + (payload(header) if payload else b''))
        # Trial selection and final commit each read back the full eMMC slot.
        delays = (.15, .3, .6, 1, 2)
        if (getattr(self, 'model', '') or '').endswith(('+retro32', '+hybrid1', '+state1', '+jobs2', '+gap1', '+cpu-040', '+cpu-060', '+cpu-peak', '+cpu-flat', '+cpu-hybrid', '+cpu-shadow', '+cpu-mmu')):
            delays += (3, 4, 5)
        if (op == CONTROL and a == ACTIONS['trial']) or (op == 9 and a == 3):
            delays = (5, 5, 5)
        for delay in delays:
            self.sock.sendto(packet, self.address)
            deadline = time.monotonic() + delay
            while time.monotonic() < deadline:
                self.sock.settimeout(max(.001, deadline - time.monotonic()))
                try:
                    msg, src = self.sock.recvfrom(2048)
                except socket.timeout:
                    break
                if op != HELLO and src != self.address:
                    continue
                if len(msg) < HEADER.size + 32 or not hmac.compare_digest(msg, self.sign(msg[:-32])):
                    continue
                magic, cmd, rc, session, ack, x, y = HEADER.unpack_from(msg)
                if magic != b'P4L1' or cmd != op | 128 or ack != seq:
                    continue
                if op == HELLO:
                    self.address, self.session, self.seq = src, session, x
                elif session != self.session:
                    continue
                else:
                    self.seq = seq
                if rc == 1:
                    return None
                if rc:
                    raise ValueError(f'Device rejected command {op} with status {rc}')
                return x, y, msg[HEADER.size:-32]
        raise TimeoutError(f'No authenticated reply for {op} from {self.address}')

    def discover(self):
        self.session = 0
        self.seq = secrets.randbits(32)
        self.model = self.request(HELLO)[2].decode('ascii')
        return dict(target=self.address[0], model=self.model)

    def display(self):
        data = self.request(STATUS, 201)[2]
        if len(data) != 24:
            raise RuntimeError("Display status unavailable on this kernel")
        mode, edid, fb, depth, pitch, frames = struct.unpack("!6I", data)
        return dict(firmware=[mode >> 16, mode & 65535],
                    edid_header={0: None, 1: True, 2: False}[edid],
                    framebuffer=[fb >> 16, fb & 65535],
                    depth=depth, pitch=pitch, frames_copied=frames)

    def stats(self):
        fields = 'ms frames samples jit temp_mc throttle inputs pending fan_edges fan_ms'.split()
        data = self.request(STATUS, 200)[2]
        row = dict(zip(fields, struct.unpack('!10I', data[:40])))
        if len(data) != 40:
            control, = struct.unpack('!I', data[40:])
            row.update(fan_drive=control & 255, fan_duty=(control >> 8) & 255,
                       fan_fault=control >> 16)
        if row['temp_mc'] == 0xffffffff:
            row['temp_mc'] = None
        row['time'] = time.time()
        return row

    def wait(self, op, a=0, b=0, timeout=10):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            reply = self.request(op, a, b)
            if reply is not None:
                return reply
            time.sleep(.01)
        raise TimeoutError(f'Operation {op} remained busy')

    def capture(self, path, samples=0):
        kind = SOUND if samples else PICTURE
        self.wait(kind, samples)
        data = bytearray()
        while True:
            size, fmt, part = self.wait(FETCH, kind, len(data))
            if not part or size > 800 * 286 * 3 or len(data) + len(part) > size:
                raise ValueError('Invalid capture length')
            data.extend(part)
            if len(data) == size:
                break
        if samples:
            if size != 4 * samples or not fmt:
                raise ValueError('Invalid PCM format')
            with wave.open(str(path), 'wb') as wav:
                wav.setparams((2, 2, fmt, 0, 'NONE', ''))
                wav.writeframes(data)
        else:
            w, h = fmt >> 16, fmt & 65535
            if size != w*h*3:
                raise ValueError('Invalid RGB dimensions')
            Path(path).write_bytes(f'P6\n{w} {h}\n255\n'.encode() + data)
        return hashlib.sha256(data).hexdigest()

    def event(self, kind, x=0, y=0, buttons=0):
        if not (-128 <= x <= 127 and -128 <= y <= 127):
            raise ValueError('Axis outside signed byte range')
        self.wait(INPUT, kind << 24 | (x & 255) << 8 | (y & 255), buttons)

    def type_line(self, command):
        # Unshifted Amiga key codes for a prepared AmigaDOS CLI.
        chars = {' ': 0x40, '\n': 0x44, '.': 0x39, '/': 0x3a, '-': 0x0b}
        for base, row in [(1, '1234567890'), (16, 'qwertyuiop'), (32, 'asdfghjkl'), (49, 'zxcvbnm')]:
            chars.update({key: base+i for i, key in enumerate(row)})
        codes = [chars[c] for c in command.lower() + '\n']
        for code in codes:
            self.event(1, buttons=code)
            self.event(1, buttons=code | 128)

    def run(self, plan, folder):
        folder.mkdir(parents=True, exist_ok=False)
        results = []
        for i, job in enumerate(plan):
            dest = folder / f'{i:03}'
            dest.mkdir()
            row = dict(job=job, target=self.address[0], build=self.model, passed=False)
            results.append(row)
            try:
                self.request(REPORT)  # consume any old completion
                row['before'] = self.stats()
                self.type_line(job['command'])
                deadline = time.monotonic() + job.get('timeout', 120)
                with (dest/'telemetry.jsonl').open('w') as log:
                    while True:
                        stat = self.stats()
                        print(json.dumps(stat), file=log, flush=True)
                        if stat['temp_mc'] is not None and stat['temp_mc'] >= job.get('limit_mc', 80000):
                            raise RuntimeError('Temperature limit reached. Stop workload locally.')
                        reply = self.request(REPORT)
                        if reply is not None:
                            report = reply[2]
                            (dest/'report.bin').write_bytes(report)
                            if report.split(b'\n', 1)[0] == job['report'].encode('ascii'):
                                break
                        if time.monotonic() >= deadline:
                            raise TimeoutError('Missing guest completion')
                        time.sleep(.1)
                row['after'] = self.stats()
                row['report'] = report.decode('latin1')
                row['frame_sha256'] = self.capture(dest/'frame.ppm')
                if job.get('samples'):
                    row['pcm_sha256'] = self.capture(dest/'sound.wav', job['samples'])
                if job['expect'] not in row['report'].split('\n', 1)[-1]:
                    raise RuntimeError('Unexpected guest result')
                if job['report'] == 'speed':
                    rows = row['report'].splitlines()[1:]
                    ticks = [[int(v, 16) for v in line.split()] for line in rows]
                    if len(ticks) != 3 or any(len(r) != 6 or min(r) <= 0 for r in ticks):
                        raise ValueError('Malformed timing report')
                    row['timings_ms'] = [dict(zip(('integer','branch','fp','mixed','register'),
                                           [1000 * v / r[0] for v in r[1:]])) for r in ticks]
                row['passed'] = True
            finally:
                (folder/'results.json').write_text(json.dumps(results, indent=2) + '\n')
        return results


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--key', type=Path, required=True)
    p.add_argument('--host', default='127.0.0.1')
    p.add_argument('--port', type=int, default=PORT)
    sub = p.add_subparsers(dest='action', required=True)
    for name in ('keygen', 'discover', 'status', 'display'):
        sub.add_parser(name)
    for name in ACTIONS:
        sub.add_parser(name)
    for name in ('screen', 'audio'):
        sub.add_parser(name).add_argument('path', type=Path)
    sub.add_parser('watch').add_argument('seconds', type=int)
    sub.add_parser('key').add_argument('raw', type=lambda s: int(s, 0))
    for name in ('mouse', 'joy'):
        sub.add_parser(name).add_argument('values', nargs=3, type=int)
    run = sub.add_parser('run')
    run.add_argument('plan', type=Path)
    run.add_argument('folder', type=Path)
    args = p.parse_args()
    if args.action == 'keygen':
        return keygen(args.key)
    c = Controller(args.key, args.host, args.port)
    if args.action in ACTIONS:
        import ipaddress
        addr = ipaddress.ip_address(c.address[0])
        if addr.is_multicast or addr.is_unspecified or str(addr).endswith('.255'):
            p.error('Use a single board address for reset commands')
    print(json.dumps(c.discover()))
    if args.action in ACTIONS:
        if c.request(CONTROL, ACTIONS[args.action]) is None:
            raise RuntimeError('Controller busy')
        print(json.dumps(dict(accepted=args.action)))
    if args.action == 'watch':
        for _ in range(args.seconds):
            print(json.dumps(c.stats()), flush=True)
            time.sleep(1)
    if args.action == 'display':
        print(json.dumps(c.display()))
    if args.action == 'status':
        print(json.dumps(c.stats()))
    if args.action in ('screen', 'audio'):
        print(c.capture(args.path, 48000 if args.action == 'audio' else 0))
    if args.action == 'key':
        c.event(1, buttons=args.raw)
    if args.action in ('mouse', 'joy'):
        c.event(2 if args.action == 'mouse' else 3, *args.values)
    if args.action == 'run':
        print(json.dumps(c.run(json.loads(args.plan.read_text()), args.folder)))


if __name__ == '__main__':
    main()
