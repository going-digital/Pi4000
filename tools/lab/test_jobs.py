#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Mac tests for the trial worker, RAM overlay and host failure handling."""

import ctypes as ct
import json
import secrets
import shutil
import subprocess
import tempfile
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

import bench
import run_cm5
import soak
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
        'volatile unsigned frf_cpu_ips; unsigned bm_wlan_ms(void){return 14;} void lab_contact(void) {} int lab_control(unsigned op){return 0;}'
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
    for value in [200, 100, 400, 300, 0xFFFF, 1] * 3 + [900]:
        a.lab_job_meter(value)
    a.lab_job_done(20)
    assert packet(6)[5] == 0x4030014
    pos = HEADER.size + 4
    assert out.raw[HEADER.size : pos] == bytes(4)
    payload = out.raw[pos : pos + 72]
    sample = bench.decode_meter(payload)
    assert sample['pre'] == sample['clean'] == sample['post']
    assert sample['post']['free_signals'] == 16 and sample['post']['asl'] == 1
    reject(lambda: bench.decode_meter(payload[:48]))
    reject(lambda: bench.decode_meter(bytes(72)))
    speed = ct.c_uint.in_dll(a, 'frf_cpu_ips')
    assert packet(7, 4)[5] == 0x2040000
    assert a.lab_job_take() == 4 and speed.value == 55000000
    a.lab_job_done(0)
    assert speed.value == 0
    speed.value = 20000000
    assert packet(8, 4)[5] == 0x2040000
    assert a.lab_job_take() == 4 and speed.value == 20000000
    a.lab_job_done(0)
    speed.value = 90000000
    assert packet(9, 4)[5] == 0x2040000
    assert a.lab_job_take() == 4 and speed.value == 55000000
    a.lab_jobs_reset()
    assert speed.value == 90000000
    assert not a.lab_job_take()
    assert packet(10, 2)[5] == 0x2020000
    a.lab_jobs_reset()
    assert not a.lab_job_take()
    a.lab_staged(-10)
    assert packet(11)[5] == 0x500000A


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


def soak_schedule():
    args = SimpleNamespace(soak=True, repeat=7)
    for duration, expected in [(1200000, 7), (1100000, 8)]:
        clock = iter(range(0, 10000000, duration))
        board = SimpleNamespace(stats=lambda: dict(ms=(0xFFFF0000 + next(clock)) & 0xFFFFFFFF))
        data = {}
        assert tuple(run_cm5.schedule(args, board, data)) == bench.BATCH * expected
        assert args.repeat == expected and data['soak_ms'] >= 7200000
    args.thermal = True
    args.thermal_short = True
    clock = iter([0xffff0000, (0xffff0000 + 3900000) & 0xffffffff])
    assert tuple(run_cm5.schedule(args, board, data)) == bench.BATCH * 3
    assert args.repeat == 3 and data['soak_ms'] == 3900000
    row = dict(name='rift', rc=0, guest_ms=2000, before=dict(frames=0), after=dict(frames=100))
    reject(lambda: bench.check_duration(row))
    row['guest_ms'] = 200000
    reject(lambda: bench.check_duration(row))
    row['after']['frames'] = 10000
    bench.check_duration(row)
    row.update(name='silk', guest_ms=171233, after=dict(frames=8547))
    reject(lambda: bench.check_duration(row))
    row.update(guest_ms=355928, after=dict(frames=17768))
    reject(lambda: bench.check_duration(row))
    row['captures'] = [dict(at_seconds=315, uniform=False, peak=600)]
    bench.check_duration(row)
    row['captures'][0]['peak'] = 0
    reject(lambda: bench.check_duration(row))


def evidence(tmp):
    frames = [dict(frames=n, temp_mc=42000, throttle=0) for n in (100, 10000)]
    caps = [dict(screen_sha256=h, seconds=t, uniform=False)
            for t, h in [(10, 'start'), (60, 'middle'), (250, soak.STATE_END)]]
    floppy = dict(recovered=True, stats=frames, captures=caps)
    with patch.object(soak, 'media', side_effect=lambda _, c: c['seconds'] == 60):
        assert soak.audit_state(tmp, floppy) == (3, 1, 3)
        idle = dict(fan_drive=0, fan_duty=0, fan_edges=0, fan_ms=1000, fan_fault=False)
        pwm = [dict(frame, **idle) for frame in frames]
        assert soak.audit_state(tmp, dict(floppy, stats=pwm)) == (3, 1, 3)
        for change in (dict(fan_fault=True), dict(fan_drive=40)):
            bad = [pwm[0], dict(pwm[1], **change)]
            reject(lambda: soak.audit_state(tmp, dict(floppy, stats=bad)))
        reject(lambda: soak.audit_state(tmp, dict(floppy, recovered=False)))
        reject(lambda: soak.audit_state(tmp, dict(floppy, captures=caps[:-1])))
        wrong = caps[:-1] + [dict(caps[-1], screen_sha256='blank')]
        reject(lambda: soak.audit_state(tmp, dict(floppy, captures=wrong)))
    with patch.object(soak, 'media', return_value=False):
        reject(lambda: soak.audit_state(tmp, floppy))

    data = dict(start_ms=0, soak_ms=7200000, recovered=True, jobs=[])
    for i, name in enumerate(bench.BATCH * 7):
        folder = tmp / f'{i + 1:03}-{name}'
        folder.mkdir()
        before = dict(ms=i * 360000, frames=i * 18000, temp_mc=43000, throttle=0, fan_edges=100)
        after = dict(before, ms=before['ms'] + 360000, frames=before['frames'] + 18000)
        text = 'Error: timed 2134 gametics in 1538 realtics' if name == 'doom' else ''
        job = dict(
            name=name,
            passed=True,
            guest_ms=360000,
            rc=0,
            before=before,
            after=after,
            captures=[dict(screen_sha256=h, uniform=False, peak=600, at_seconds=315) for h in ('sample', 'next')],
            memory=bench.decode_meter(bytes.fromhex('00000010' * 4 + '0000ffff00000000') * 3),
            **bench.validate(name, 0, text),
        )
        data['jobs'].append(dict(folder=folder.name, **job))
        (folder / 'guest.txt').write_text(text)
        (folder / 'result.json').write_text(json.dumps(job))
        (folder / 'telemetry.jsonl').write_text(
            json.dumps(dict(before, phase=3)) + '\n' + json.dumps(dict(after, phase=4))
        )
    with patch.object(soak, 'media', return_value=True):
        assert len(soak.audit(tmp, data)) == 35
        one = dict(recovered=True, jobs=data['jobs'][:len(bench.BATCH)])
        assert len(soak.audit(tmp, one, single=True)) == len(bench.BATCH)
        assert (tmp / 'batch.csv').is_file()
        reject(lambda: soak.audit(tmp, one, single=True, reference=tmp))
        # A two-minute Rift run clears the generic one-minute minimum.
        # Verify both batches before comparing, without trusting a CSV.
        baseline = tmp / 'baseline'
        baseline.mkdir()
        for job in one['jobs']:
            shutil.copytree(tmp / job['folder'], baseline / job['folder'])
        (baseline / 'results.json').write_text(json.dumps(dict(one, passed=True)))
        rows = soak.audit(tmp, one, single=True, reference=baseline)
        assert all(row['delta_seconds'] == 0 for row in rows)
        assert not (baseline / 'batch.csv').exists()
        last = one['jobs'][-1]
        assert last['name'] == 'rift'
        result = tmp / last['folder'] / 'result.json'
        saved = result.read_text()

        def change_time(ms):
            last['guest_ms'] = ms
            result.write_text(json.dumps(dict(json.loads(saved), guest_ms=ms)))

        change_time(324000)
        assert soak.audit(tmp, one, single=True, reference=baseline)[-1]['delta_seconds'] == -36
        change_time(120000)
        soak.audit(tmp, one, single=True)
        reject(lambda: soak.audit(tmp, one, single=True, reference=baseline))
        change_time(360000)
        (baseline / last['folder'] / 'result.json').write_text('{}')
        reject(lambda: soak.audit(tmp, one, single=True, reference=baseline))
        reject(lambda: soak.audit(tmp, one))
        reject(lambda: soak.audit(tmp, data, single=True))
        reject(lambda: soak.audit(tmp, dict(one, recovered=False), single=True))
        reject(lambda: soak.audit(tmp, dict(one, jobs=one['jobs'][:-1]), single=True))
        with patch.object(soak, 'media', return_value=False):
            reject(lambda: soak.audit(tmp, one, single=True))
        reject(lambda: soak.audit(tmp, dict(data, soak_ms=7199999)))
        reject(lambda: soak.audit(tmp, dict(data, recovered=False)))
        reject(lambda: soak.audit(tmp, dict(data, jobs=data['jobs'][:-1])))
        with patch.object(soak, 'media', return_value=False):
            reject(lambda: soak.audit(tmp, data))
        (tmp / '025-rift' / 'telemetry.jsonl').write_text('')
        reject(lambda: soak.audit(tmp, data))


with tempfile.TemporaryDirectory() as d:
    soak_schedule()
    tmp = Path(d)
    subprocess.run(
        ['cc', '-Wall', '-Werror', '-std=c11', 'tests/cm5_overlay.c', '-o', tmp / 'cache'],
        cwd=root,
        check=True,
    )
    subprocess.run([tmp / 'cache'], check=True)
    evidence(tmp)
    protocol(tmp)
    failure(tmp)
    good = 'Error: timed 2134 gametics in 1538 realtics'
    assert bench.validate('doom', 20, good)['fps'] == 48.56
    reject(lambda: bench.validate('doom', 20, good + '\n' + good))
    reject(lambda: bench.validate('doom', 0, 'pending'))
    reject(lambda: bench.validate('speed', 0, 'speed\n'))
    reject(lambda: bench.validate('tone', 20, 'tone\nactive\n'))
    print('Trial job state, overlay, guest parsing and failure recovery passed')
