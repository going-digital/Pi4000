#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Mac tests for the trial worker, RAM overlay and host failure handling."""

import ctypes as ct
import json
import secrets
import subprocess
import tempfile
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

import bench
import run_cm5
from controller import HEADER, Controller

root = Path(__file__).resolve().parents[2]


def reject(op):
    try:
        op()
    except (RuntimeError, ValueError):
        return
    raise AssertionError('Expected rejection')


def protocol(tmp):
    stub = tmp / 'stubs.c'
    stub.write_text(
        'unsigned bm_wlan_ms(void){return 14;} void lab_contact(void) {} int lab_control(unsigned op){return 0;}'
    )
    lib = tmp / 'worker.so'
    subprocess.run(
        [
            'cc',
            '-shared',
            '-fPIC',
            '-O2',
            '-DCM5_MANAGED_LAB',
            '-DCM5_JOBS',
            '-o',
            lib,
            'machine/arm/lab.c',
            'machine/arm/bm_crypto.c',
            stub,
        ],
        cwd=root,
        check=True,
    )
    a = ct.CDLL(str(lib))
    c = Controller.__new__(Controller)
    c.key = secrets.token_bytes(32)
    a.lab_init(c.key, ct.c_uint64(99), b'worker')
    out = ct.create_string_buffer(1082)

    def packet(seq, name=0, op=10):
        q = c.sign(HEADER.pack(b'P4L1', op, 0, 99, seq, name, 0))
        n = a.lab_packet(q, len(q), out, 0)
        if n:
            reply = out.raw[:n]
            assert reply == c.sign(reply[:-32])
            return HEADER.unpack_from(reply)

    assert not packet(1, 1, 9)
    assert packet(1, 1)[2] == 1
    assert not a.lab_job_take()
    assert packet(2, 10)[2] == 2
    ack = packet(3, 3)
    assert ack[5] == 0x2030000 and packet(3, 3) == ack
    assert a.lab_job_take() == 3 and not a.lab_job_take()
    assert packet(4, 1)[2] == 1
    assert packet(5)[5] == 0x3030000
    a.lab_job_done(20)
    assert packet(6)[5] == 0x4030014
    assert packet(7, 2)[5] == 0x2020000
    a.lab_jobs_reset()
    assert not a.lab_job_take()
    a.lab_staged(-10)
    assert packet(8)[5] == 0x500000A


def failure(tmp):
    # A failed guest job must still request recovery and preserve evidence.
    class Fake:
        session = 111
        model = 'BCM2712/recovery/test+deploy1'
        address = ('127.0.0.1', 40768)
        sock = SimpleNamespace(close=lambda: None, setsockopt=lambda *args: None)

        def request(self, *args):
            calls.append(args)
            return (0, 0, b'')

        def discover(self):
            self.session = 333

        def stats(self):
            return {'frames': next(frames)}

    calls = []
    frames = iter([20, 30])
    recovery = Fake()
    trial = Fake()
    trial.session = 222
    trial.model = 'BCM2712/trial/abc+jobs2'
    key = tmp / 'sign'
    key.write_bytes(secrets.token_bytes(32))
    key.chmod(0o600)
    out = tmp / 'results'
    args = SimpleNamespace(
        key=key,
        signing_key=key,
        output=out,
        host='127.0.0.1',
        country='GB',
        repeat=1,
        jobs=['tone'],
    )
    with (
        patch.object(run_cm5, 'build', return_value=trial.model.encode() + b'\0'),
        patch.object(run_cm5, 'connect', side_effect=[recovery, trial]),
        patch.object(run_cm5, 'upload'),
        patch.object(run_cm5, 'check_jobs'),
        patch.object(run_cm5, 'Controller', return_value=Fake()),
        patch.object(run_cm5, 'run_job', side_effect=RuntimeError('guest failed')),
    ):
        reject(lambda: run_cm5.execute(args))
    data = json.loads((out / 'results.json').read_text())
    assert data['recovered'] and not data['passed'] and data['error'] == 'guest failed'
    assert 'guest failed' in (out / 'report.html').read_text()
    assert calls == [(8, 3), (8, 2)]


with tempfile.TemporaryDirectory() as d:
    tmp = Path(d)
    subprocess.run(
        ['cc', '-Wall', '-Werror', '-std=c11', 'tests/cm5_overlay.c', '-o', tmp / 'cache'],
        cwd=root,
        check=True,
    )
    subprocess.run([tmp / 'cache'], check=True)
    protocol(tmp)
    failure(tmp)
    good = 'Error: timed 2134 gametics in 1538 realtics'
    assert bench.validate('doom', 20, good)['fps'] == 48.56
    reject(lambda: bench.validate('doom', 20, good + '\n' + good))
    reject(lambda: bench.validate('doom', 0, 'pending'))
    reject(lambda: bench.validate('speed', 0, 'speed\n'))
    reject(lambda: bench.validate('tone', 20, 'tone\nactive\n'))
    print('Trial job state, overlay, guest parsing and failure recovery passed')
