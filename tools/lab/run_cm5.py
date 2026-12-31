#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build, sign, deploy, run a CM5 suite and verify return to recovery."""

import argparse
import hashlib
import json
import os
import re
import socket
import subprocess
import time
from pathlib import Path

from bench import BATCH, TIMEOUT, run_job, save, state
from controller import ACTIONS, CONTROL, Controller
from deploy import upload
from nacl.signing import SigningKey
from summary import render
from soak import audit, audit_controls

ROOT = Path(__file__).resolve().parents[2]


def build(country, dest, platform=False, nvme_check=False, cpu_profile="off", corpus=False, adf=None,
          *, regression=False, pixels=False):
    env = dict(
        os.environ,
        PI='5',
        PI4000_LAB='ON',
        CM5_IO_FAN='ON',
        CM5_NVME='ON' if platform else 'OFF',
        CM5_NVME_WRITES='OFF',
        CM5_NVME_CHECK='ON' if nvme_check else 'OFF',
        CM5_WIFI='ON',
        CM5_WIFI_COUNTRY=country,
        CM5_PERF='ON',
        CM5_USB_SERIAL='ON',
        CM5_STORAGE_RO='ON',
        CM5_JOBS='ON',
        CM5_SCENES='ON' if regression else 'OFF',
        P4_REGRESSION='1' if regression else '0',
        CM5_CPU_PROFILE=cpu_profile,
        CM5_HYBRID_ADF=str(adf.resolve()) if adf else '',
        CM5_HYBRID_CORPUS='ON' if corpus else 'OFF',
        CM5_060_HYBRID='ON' if cpu_profile == 'hybrid' else 'OFF',
        CM5_68060='ON' if cpu_profile in ('hybrid', '060', 'peak', 'flat', 'shadow', 'mmu') else 'OFF',
        CM5_FAST_FP='OFF',
        CM5_LAB_ROLE='trial',
        CM5_DEPLOY='OFF',
    )
    if regression:
        env.update(CM5_PIXEL_PROFILE='ON' if pixels else 'OFF', CM5_ORBIT_PROFILE='OFF',
                   CM5_RELAXED_FP64='ON', EMU68_CHAIN='OFF')
    if corpus:
        env.update(P4_FP_REGISTERS='0', P4_FAULT060='0')
    env.setdefault('CMAKE_POLICY_VERSION_MINIMUM', '3.5')
    with (dest / 'build.log').open('w') as log:
        subprocess.run(
            ['bash', 'scripts/build-kernel.sh'],
            cwd=ROOT,
            env=env,
            check=True,
            stdout=log,
            stderr=subprocess.STDOUT,
        )
    return (ROOT / 'work/build/Emu68-pi5.img').read_bytes()


def connect(key, host, expected, previous=None, timeout=150):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        c = Controller(key, host)
        try:
            c.sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 0)
            target = c.address
            c.discover()
            if c.address != target:
                raise ValueError('Unexpected responder')
            if c.session != previous:
                if not expected(c.model):
                    raise RuntimeError('Unexpected image: ' + c.model)
                c.stats()
                return c
        except OSError:
            pass
        except BaseException:
            c.sock.close()
            raise
        c.sock.close()
        time.sleep(1)
    raise TimeoutError('No authenticated response from expected boot')


def recovery(model):
    return model.startswith('BCM2712/recovery/') and model.endswith('+deploy1')


def check_jobs(c):
    deadline = time.monotonic() + 45
    while time.monotonic() < deadline:
        phase, _, _, _ = state(c)
        if phase == 1:
            return
        time.sleep(0.5)
    raise TimeoutError('Guest did not start the BenchBoot worker')


def report(dest, data):
    save(dest / 'results.json', data)
    lines = [
        '# CM5 Wi-Fi benchmark run',
        '',
        'Trial image `' + data.get('trial', 'unavailable') + '`',
        '',
        '| Job | Outcome | Guest ms | Peak °C | Result | Evidence |',
        '|---|---|---:|---:|---|---|',
    ]
    if 'regression' in data:
        notes = ['Guest FCMP and input checks passed. [Guest report](guest.txt)']
        if (dest / 'scenes').is_dir():
            verdict = data.get('doors', {}).get('verdict', 'capture only, review required')
            notes.append('Silkcut opening doors — ' + verdict)
        lines[4:4] = [*notes, '']
    controls = [dict(data[k], folder=k) for k in ('speed', 'tone') if k in data]
    for row in controls + data['jobs']:
        folder = row['folder']
        detail = row.get('error', 'Returned')
        if 'fps' in row:
            detail = f'{row["fps"]} fps ({row["realtics"]} realtics)'
        if 'median_ms' in row:
            detail = ', '.join(f'{k} {v:g} ms' for k, v in row['median_ms'].items())
        if row['name'] == 'tone' and row['passed']:
            detail = f'Peak {row["peak"]}, {row["rate"]} Hz'
        evidence = ' '.join(
            f'[{label}]({folder}/{path})'
            for label, path in [
                ('Image', 'screen.png'),
                ('Audio', 'audio.wav'),
                ('Guest', 'guest.txt'),
                ('Telemetry', 'telemetry.jsonl'),
            ]
            if (dest / folder / path).is_file()
        )
        for cap in row.get('captures', [])[1:]:
            prefix = f'{folder}/{cap["path"]}'
            evidence += (
                f' [{cap["at_seconds"]:.0f}s]({prefix}/screen.png) [Audio]({prefix}/audio.wav)'
            )
        lines.append(
            f'| {row["name"]} | {"Pass" if row["passed"] else "Fail"} | '
            f'{row.get("guest_ms", "–")} | {row.get("peak_mc", 0) / 1000:.1f} | '
            f'{detail} | {evidence} |'
        )
    lines += [
        '',
        (
            'CPU timings are medians of three samples. '
            'ADoom uses the demo3 guest timing result. Guest ms include loading and exit. Capturing media can affect performance.'
        ),
        '',
        'Recovery verified' if data.get('recovered') else 'Recovery unconfirmed',
    ]
    for k in ('error', 'recovery_error'):
        if k in data:
            lines.extend(['', data[k]])
    (dest / 'report.md').write_text('\n'.join(lines) + '\n')
    if 'finished' in data:
        render(dest, data)


def schedule(args, c, data):
    if getattr(args, 'platform', False):
        from platform_check import trials

        yield from trials(c, args.output, data)
        return
    if not getattr(args, 'soak', False):
        yield from args.jobs * args.repeat
        return
    start = c.stats()['ms']
    data['start_ms'] = start
    if getattr(args, 'thermal_short', False):
        data['thermal_short'] = True
        args.repeat = 3
        yield from BATCH * args.repeat
        data['soak_ms'] = (c.stats()['ms'] - start) & 0xFFFFFFFF
        return
    cycles = 0
    while True:
        yield from BATCH
        cycles += 1
        elapsed = (c.stats()['ms'] - start) & 0xFFFFFFFF
        if elapsed >= 0x80000000:
            raise RuntimeError('Board clock reset')
        minimum = 14400000 if getattr(args, 'thermal', False) else 7200000
        if cycles >= 6 and elapsed >= minimum:
            break
    data['soak_ms'] = elapsed
    args.repeat = cycles + 1
    yield from BATCH


def hybrid_probe(c, dest, data, phase, *, repeat_checks=False):
    from cpu_check import check, stats
    print('Checking Hybrid', phase, flush=True)
    data[phase] = {}
    if phase == 'initial' or repeat_checks:
        folder = dest / ('initial' if phase == 'initial' else 'post-app')
        data[phase]['probes'] = run_job(c, 'probes', folder)
        check((folder / 'guest.txt').read_text(), 'hybrid')
    data[phase]['cpu'] = stats(c)
    if any(data[phase]['cpu'][k] for k in ('dispatches', 'bad_exits')):
        raise RuntimeError('Unexpected mapped execution or invalid exit')
    report(dest, data)


def execute(args):
    dest = args.output
    dest.mkdir(parents=True, exist_ok=False)
    data = {'jobs': [], 'passed': False, 'started': time.time()}
    c = None
    trial = False
    hybrid = getattr(args, "hybrid", False)
    regression = getattr(args, "regression", False)
    single = (hybrid and not args.soak and not args.interactive
              and args.repeat == 1 and tuple(args.jobs) == tuple(BATCH))
    try:
        if args.signing_key.stat().st_mode & 0o077:
            raise ValueError('Signing key must be private')
        signer = SigningKey(args.signing_key.read_bytes())
        print('Building trial', flush=True)
        if regression:
            image = build(args.country, dest, cpu_profile='hybrid', corpus=True,
                          regression=True, pixels=args.jobs == ['speed'])
        elif hybrid:
            image = build(args.country, dest, cpu_profile='hybrid', corpus=True)
        elif getattr(args, 'platform', False) or getattr(args, 'thermal', False):
            image = build(args.country, dest, True)
        else:
            image = build(args.country, dest)
        suffix = b'hybrid1' if hybrid else b'jobs2'
        model = re.search(rb'BCM2712/trial/[0-9a-f]+\+' + suffix + rb'\x00', image)
        if not model:
            raise ValueError('Missing trial worker identification')
        data['trial'] = model[0][:-1].decode()
        data['sha256'] = hashlib.sha256(image).hexdigest()
        c = connect(args.key, args.host, recovery, timeout=15)
        data['recovery'] = c.model
        old = c.session
        print('Deploying', data['trial'], flush=True)
        start = time.monotonic()
        upload(c, image, signer)
        data['upload_seconds'] = round(time.monotonic() - start, 2)
        print('Requesting one-shot boot', flush=True)
        trial = True
        if c.request(CONTROL, ACTIONS['trial']) is None:
            raise RuntimeError('Trial boot request rejected')
        c.sock.close()
        c = None
        c = connect(args.key, args.host, lambda m: m == data['trial'], old)
        check_jobs(c)
        if regression:
            from remote_input import probe
            data['regression'] = probe(c, dest)
            report(dest, data)
        elif hybrid and args.jobs:
            hybrid_probe(c, dest, data, 'initial')
            for control in ('speed', 'tone'):
                data[control] = run_job(c, control, dest / control)
                report(dest, data)
        for name in schedule(args, c, data):
            folder = f'{len(data["jobs"]) + 1:03}-{name}'
            print('Running', folder, flush=True)
            try:
                if regression and name == 'speed':
                    row = run_job(c, name, dest / folder)
                    if set(row.get('median_ms', {})) != {'zoom0', 'zoom20'}:
                        raise ValueError('Expected both fixed pixel grids')
                elif regression:
                    from scenes import download
                    row = run_job(c, name, dest / folder, scenes=True)
                    download(c, dest / 'scenes')
                    if args.doors:
                        from visual import doors
                        data['doors'] = doors(*args.doors, dest / 'scenes')
                        if data['doors']['verdict'] != 'match':
                            raise ValueError('Review Silkcut opening doors in results.json')
                elif getattr(args, 'thermal', False):
                    data['thermal'] = True
                    row = run_job(c, name, dest / folder, thermal=True)
                else:
                    row = run_job(c, name, dest / folder)
            finally:
                result = dest / folder / 'result.json'
                if result.exists():
                    data['jobs'].append(dict(folder=folder, **json.loads(result.read_text())))
                    report(dest, data)
            print('Passed', row.get('fps', row.get('median_ms', name)), flush=True)
        if getattr(args, 'interactive', False):
            import interactive
            for app in getattr(args, 'apps_only', None) or ('aibb', 'sysinfo'):
                data[app] = interactive.run(c, app, dest / app)
                report(dest, data)
        if hybrid:
            hybrid_probe(c, dest, data, 'closing', repeat_checks=single)
    except BaseException as exc:
        data['error'] = str(exc) or type(exc).__name__
        raise
    finally:
        if trial:
            print('Checking return to recovery', flush=True)
            try:
                if c and c.model == data['trial']:
                    try:
                        c.request(CONTROL, ACTIONS['reboot'])
                    except (OSError, ValueError):
                        pass
                # Discovery alone never renews a stranded trial lease.
                deadline = time.monotonic() + 210
                while time.monotonic() < deadline:
                    r = Controller(args.key, args.host)
                    try:
                        r.sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 0)
                        r.discover()
                        if r.model == data['recovery'] and r.session != old:
                            data['final'] = r.stats()
                            time.sleep(1)
                            if r.stats()['frames'] != data['final']['frames']:
                                data['recovered'] = True
                                break
                    except OSError:
                        pass
                    finally:
                        r.sock.close()
                    time.sleep(2)
                if not data.get('recovered'):
                    raise TimeoutError('Recovery not verified')
            except (ValueError, RuntimeError, OSError) as exc:
                data['recovery_error'] = str(exc)
        if c:
            c.sock.close()
        data['passed'] = bool(
            data.get('recovered')
            and 'error' not in data
            and (data['jobs'] or getattr(args, 'apps_only', None))
            and len(data['jobs']) == len(args.jobs) * args.repeat
            and all(job['passed'] for job in data['jobs'])
        )
        if data['passed'] and (single or getattr(args, 'soak', False)):
            data['passed'] = False
            report(dest, data)
            try:
                if single:
                    audit_controls(dest, data)
                audit(dest, data, single=single)
            except (KeyError, ValueError, OSError, RuntimeError) as exc:
                kind = 'Batch' if single else 'Soak'
                data['error'] = f'{kind} evidence failure: {exc}'
            else:
                data['passed'] = True
        data['finished'] = time.time()
        report(dest, data)
        print(dest / 'report.html', flush=True)
    return data['passed']


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--host', required=True)
    p.add_argument('--country', required=True)
    p.add_argument('--key', type=Path, default=Path.home() / '.config/pi4000/cm5.key')
    p.add_argument('--signing-key', type=Path, default=Path.home() / '.config/pi4000/cm5-sign.seed')
    p.add_argument('--output', type=Path, required=True)
    p.add_argument(
        '--soak',
        action='store_true',
        help='Six or more full batches over two hours, then one regression batch',
    )
    p.add_argument(
        '--platform',
        action='store_true',
        help='Fan, read-only NVMe and PAL/NTSC guest timing checks',
    )
    p.add_argument('--repeat', type=int)
    p.add_argument('--jobs', nargs='+', choices=TIMEOUT)
    length = p.add_mutually_exclusive_group()
    length.add_argument('--thermal-short', action='store_true',
                        help='Three full batches with PWM and NVMe reads (about an hour)')
    length.add_argument('--thermal', action='store_true',
                   help='Four-hour PWM soak with continuous paired NVMe reads, then regression')
    p.add_argument('--hybrid', action='store_true', help='Full 68060 Hybrid corpus with CPU controls')
    p.add_argument('--interactive', action='store_true',
                   help='Drive AIBB and SysInfo from stdin after the single Hybrid pass')
    p.add_argument('--apps-only', nargs='+', choices=('aibb', 'sysinfo'),
                   help='Run only the named interactive applications in Hybrid mode')
    p.add_argument('--regression', action='store_true',
                   help='Guest FP/input checks then Silkcut capture, or --jobs speed for fixed pixel grids')
    p.add_argument('--doors', nargs=2, type=Path, metavar=('CLEAN', 'BROKEN'),
                   help='Require a match against reviewed Silkcut scene sheets')
    args = p.parse_args()
    if args.doors and (not args.regression or args.jobs == ['speed']):
        p.error('--doors needs the Silkcut regression')
    if args.regression:
        if (args.jobs not in (None, ['silk'], ['speed']) or args.apps_only or args.interactive
                or args.soak or args.repeat not in (None, 1)):
            p.error('--regression runs one fixed noninteractive trial')
        args.hybrid = True
        args.jobs = args.jobs or ['silk']
    if args.apps_only:
        if args.jobs or len(set(args.apps_only)) != len(args.apps_only):
            p.error('Choose individual apps once without --jobs')
        args.hybrid = args.interactive = True
    if args.interactive and (not args.hybrid or args.soak or args.repeat not in (None, 1)):
        p.error('--interactive requires a single Hybrid pass')
    if args.hybrid and (args.platform or args.thermal or args.thermal_short or
                        (not args.regression and set(args.jobs or ()) & {'quick', 'probes', 'speed', 'tone'})):
        p.error('Hybrid runs its own CPU controls and uses full demo3')
    if args.thermal_short:
        args.thermal = True
    if args.thermal:
        args.soak = True
    if args.platform:
        if args.soak or args.jobs or args.repeat is not None:
            p.error('--platform schedules its own jobs')
        args.jobs = ['tone'] * 3
    if args.soak and (args.jobs or args.repeat is not None):
        p.error('--soak selects the complete corpus and repetition count')
    if args.repeat is None:
        args.repeat = 7 if args.soak else 1
    args.jobs = list(BATCH) if args.soak or (args.hybrid and not args.jobs) else args.jobs or ['speed', 'tone', 'doom']
    if args.apps_only:
        args.jobs = []
    if not 1 <= args.repeat <= 100 or not re.fullmatch('[A-Z]{2}', args.country):
        p.error('Expected 1–100 repetitions and a two-letter uppercase country code')
    raise SystemExit(0 if execute(args) else 1)


if __name__ == '__main__':
    main()
