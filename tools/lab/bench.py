#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run named AmigaDOS jobs on a paired CM5 trial and save evidence."""

import argparse
import json
import statistics
import struct
import sys
import time
import wave
from pathlib import Path

from controller import fan_healthy, REPORT, Controller
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'benchmarks'))
from suite import BATCH, doom_score

JOBS = ('speed', 'tone', 'doom', 'silk', 'ocean', 'star', 'rift', 'sysinfo', 'aibb', 'probes', 'quick')
MEASURES = ('integer', 'branch', 'fp', 'mixed', 'register')
FP_MEASURES = ('plain', 'wide1', 'wide16', 'clear1', 'clear16')
TIMEOUT = {
    'probes': 45,
    'quick': 90,
    'speed': 45,
    'tone': 30,
    'doom': 240,
    'silk': 600,
    'ocean': 600,
    'star': 900,
    'rift': 900,
}
JOB = 10


def decode_meter(data):
    if len(data) != 72:
        raise ValueError('Incomplete guest memory snapshot')
    fields = ('chip', 'chip_largest', 'fast', 'fast_largest', 'signals', 'asl')
    result = {}
    for phase, values in zip(('pre', 'clean', 'post'), struct.iter_unpack('!6I', data)):
        sample = dict(zip(fields, values))
        sample['free_signals'] = 32 - sample['signals'].bit_count()
        if not (0 < values[1] <= values[0] and 0 < values[3] <= values[2]):
            raise ValueError('Invalid guest memory sample')
        result[phase] = sample
    return result


def check_duration(row):
    if row['name'] not in BATCH:
        return
    frames = (row['after']['frames'] - row['before']['frames']) & 0xFFFFFFFF
    if frames >= 0x80000000:
        raise RuntimeError('Guest frame counter reset')
    if row['name'] == 'silk':
        # Both truncated and complete playbacks can exit with status zero.
        # The final release still has scenes and music past five minutes.
        if row.get('guest_ms', 0) < 300000 or frames < 14500:
            raise RuntimeError('Silkcut returned before the closing sequence')
        if not any(cap.get('at_seconds', 0) >= 300 and not cap.get('uniform', True)
                   and cap.get('peak', 0) > 0 for cap in row.get('captures', [])):
            raise RuntimeError('Missing late Silkcut picture and audio')
    if row['name'] != 'doom' and (row.get('guest_ms', 0) < 60000 or frames < 3000):
        raise RuntimeError('Suspiciously short demo return')


def state(c, name=None, result_row=None):
    reply = c.request(JOB, JOBS.index(name) + 1 if name else 0)
    if reply is None:
        raise RuntimeError('Guest worker busy')
    word, ms, payload = reply
    phase, job, result = word >> 24, (word >> 16) & 255, word & 65535
    if phase == 4 and result_row is not None and payload:
        result_row['guest_ms'] = struct.unpack_from('!I', payload)[0]
        if len(payload) != 4 or getattr(c, 'model', '').endswith('+jobs2'):
            result_row['memory'] = decode_meter(payload[4:])
    if phase == 5:
        raise RuntimeError(f'BenchBoot RAM staging failed at step {result}')
    if phase > 4 or job > len(JOBS):
        raise RuntimeError('Invalid job state')
    return phase, job, result, ms


def validate(name, rc, text):
    if name == 'quick':
        from cpu_files import TICS
        import re
        result = re.search(r'timed (\d+) gametics in (\d+) realtics', text)
        if not result or int(result[1]) != TICS or not int(result[2]) or rc not in (0, 20):
            raise ValueError('Invalid short timedemo')
        return {'gametics': TICS, 'realtics': int(result[2]), 'fps': round(TICS*35/int(result[2]), 2)}
    if name == 'probes' and ('TheA1200Info' not in text or 'CheckCore 0' not in text.splitlines()):
        raise ValueError('Incomplete guest probes')
    if name == 'doom':
        ticks = doom_score(text)
        if not ticks or rc not in (0, 20):
            raise ValueError('Missing or invalid ADoom demo3 result')
        return {'realtics': ticks, 'fps': round(2134 * 35 / ticks, 2)}
    if rc:
        raise RuntimeError(f'{name} returned {rc}')
    if name == 'speed':
        if text.startswith(('orbit\n', 'pixel\n')):
            from orbit import decode
            return decode(text)
        lines = text.splitlines()
        if len(lines) != 4 or lines[0] not in ('speed', 'fpreg'):
            raise ValueError('Missing speed report')
        data = [[int(v, 16) for v in line.split()] for line in lines[1:]]
        if any(len(row) != 6 or min(row) <= 0 for row in data):
            raise ValueError('Bad timer values')
        measures = FP_MEASURES if lines[0] == 'fpreg' else MEASURES
        samples = [dict(zip(measures, [1000 * t / r[0] for t in r[1:]])) for r in data]
        return {
            'samples_ms': samples,
            'median_ms': {k: round(statistics.median(s[k] for s in samples), 4) for k in measures},
        }
    if name == 'tone' and text != 'tone\nactive\n':
        raise ValueError('Missing Paula activation report')
    return {}


def save(path, value):
    temp = path.with_suffix('.tmp')
    temp.write_text(json.dumps(value, indent=2) + '\n')
    temp.replace(path)


def capture(c, folder, row):

    row['audio_sha256'] = c.capture(folder / 'audio.wav', 24000)
    with wave.open(str(folder / 'audio.wav')) as f:
        row['rate'] = f.getframerate()
        row['peak'] = max(abs(x[0]) for x in struct.iter_unpack('<h', f.readframes(24000)))
    row['screen_sha256'] = c.capture(folder / 'screen.ppm')
    with Image.open(folder / 'screen.ppm') as image:
        row['uniform'] = image.getcolors(1) is not None
        image.resize((image.width, image.height * 2), Image.Resampling.NEAREST).save(
            folder / 'screen.png'
        )


def run_job(c, name, folder, thermal=False, scenes=False):
    folder.mkdir()
    row = {'name': name, 'passed': False, 'captures': []}
    try:
        before = row['before'] = c.stats()
        if before['temp_mc'] is None or before['temp_mc'] >= 80000 or before['throttle'] & 15:
            raise RuntimeError('Unsafe or unavailable board health')
        _, _, _, start = state(c, name)
        if scenes:
            from scenes import arm
            row['scene_first_frame'] = arm(c)
        next_capture = 0.2 if name == 'tone' else 8

        def sample(elapsed):
            nonlocal next_capture
            index = len(row['captures'])
            target = folder if not index else folder / f'capture-{index:02}'
            target.mkdir(exist_ok=True)
            evidence = {'at_seconds': elapsed, 'path': str(target.relative_to(folder))}
            capture(c, target, evidence)
            row['captures'].append(evidence)
            row['peak'] = max(evidence['peak'], row.get('peak', 0))
            row['rate'] = evidence['rate']
            next_capture = elapsed + (25 if index == 0 else 60)
            if name == 'silk':
                # Record the mountain transition and the closing effects.
                for checkpoint in (180, 315):
                    if elapsed < checkpoint:
                        next_capture = min(next_capture, checkpoint)
                        break
            save(folder / 'progress.json', row)

        deadline = time.monotonic() + TIMEOUT.get(name, 300)
        with (folder / 'telemetry.jsonl').open('w') as log:
            while True:
                phase, job, rc, ms = state(c, result_row=row)
                elapsed = ((ms - start) & 0xFFFFFFFF) / 1000
                stat = c.stats()
                if thermal:
                    from platform_check import platform
                    diag = platform(c, 8)
                    if (diag['fault'] or diag['error'] or diag['stage'] != 10
                            or not diag['consistent'] or not fan_healthy(stat)
                            or diag['pairs'] != getattr(c, 'thermal_pairs', 256) + 16):
                        raise RuntimeError(f'Cooling or NVMe failure: {diag}')
                    c.thermal_pairs = diag['pairs']
                    stat.update(duty=diag['duty'], pairs=diag['pairs'])
                if 'fan_drive' in stat and not fan_healthy(stat):
                    raise RuntimeError('Cooling fault during job')
                print(json.dumps(dict(phase=phase, **stat)), file=log, flush=True)
                row['peak_mc'] = max(stat['temp_mc'] or 0, row.get('peak_mc', 0))
                if stat['temp_mc'] is None or row['peak_mc'] >= 80000 or stat['throttle'] & 15:
                    raise RuntimeError('Temperature or throttling limit reached')
                if job != JOBS.index(name) + 1 or phase not in (2, 3, 4):
                    raise RuntimeError('Unexpected guest state')
                if time.monotonic() >= deadline:
                    raise TimeoutError(name + ' completion timeout')
                if phase == 4:
                    row['rc'] = rc
                    row['observed_seconds'] = elapsed
                    reply = c.request(REPORT)
                    text = reply[2].decode('latin1') if reply else ''
                    (folder / 'guest.txt').write_text(text)
                    row.update(validate(name, rc, text))
                    if not row['captures']:
                        sample(elapsed)
                    if name == 'tone' and not row['peak']:
                        raise RuntimeError('Silent tone')
                    row['after'] = c.stats()
                    if (row['after']['temp_mc'] or 80000) >= 80000 or row['after']['throttle'] & 15:
                        raise RuntimeError('Final health check failed')
                    if row['after']['frames'] == before['frames']:
                        raise RuntimeError('No frame progress')
                    check_duration(row)
                    row['passed'] = True
                    return row
                if phase == 3 and elapsed >= next_capture:
                    sample(elapsed)
                time.sleep(0.1 if elapsed < 2 else 1)
    except BaseException as exc:
        row['error'] = str(exc) or type(exc).__name__
        raise
    finally:
        save(folder / 'result.json', row)
        (folder / 'progress.json').unlink(missing_ok=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--key', type=Path, required=True)
    p.add_argument('--host', required=True)
    sub = p.add_subparsers(dest='op', required=True)
    sub.add_parser('status')
    sub.add_parser('start').add_argument('name', choices=JOBS)
    run = sub.add_parser('run')
    run.add_argument('name', choices=TIMEOUT)
    run.add_argument('out', type=Path)
    args = p.parse_args()
    c = Controller(args.key, args.host)
    try:
        target = c.address
        c.discover()
        if c.address != target or not c.model.endswith(('+jobs1', '+jobs2')):
            p.error('Expected a single CM5 benchmark trial')
        if args.op == 'run':
            print(json.dumps(run_job(c, args.name, args.out), indent=2))
        else:
            phase, job, rc, ms = state(c, getattr(args, 'name', None))
            print(
                json.dumps(
                    {
                        'phase': ['boot', 'ready', 'queued', 'running', 'done'][phase],
                        'job': JOBS[job - 1] if job else None,
                        'rc': rc,
                        'ms': ms,
                    }
                )
            )
    finally:
        c.sock.close()


if __name__ == '__main__':
    main()
