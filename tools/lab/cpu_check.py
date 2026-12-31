#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Short CM5 CPU trials. Keep the locally supplied MMULib and demo data private."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import struct
import time

from nacl.signing import SigningKey
from bench import run_job, save, state
from controller import ACTIONS, CONTROL
from cpu_files import PROBES
from fault060 import check as fault_check
from deploy import upload
from run_cm5 import build, check_jobs, connect, recovery

COUNTERS = 'dispatches instructions blocks translations faults exceptions bad_exits'.split()


def persistent(c):
    reply = c.request(12, 0, 148)
    if not reply:
        raise RuntimeError('No WP148 counters')
    return dict(zip(('segments', 'resident_blocks', 'loads', 'branches', 'wrong_pc', 'stores',
                     'arm_reads', 'arm_writes', 'fills', 'aborts', 'upgrades'),
                    struct.unpack('!11I', reply[2])))


def stats(c, mode=0):
    reply = c.request(12, mode)
    if not reply:
        raise RuntimeError('CPU monitor refused request')
    active, *values = struct.unpack('!8I', reply[2])
    if mode and active != mode:
        raise RuntimeError('CPU mode mismatch')
    return dict(mode=active, **dict(zip(COUNTERS, values)))


def check(text, profile):
    model = '68040' if profile == '040' else '68060'
    if not re.search(r'^CPU\s+' + model + r'\b', text, re.M):
        raise ValueError('Incorrect CPU')
    if profile == 'mmu':
        if not re.search(r'MMU translation\s+on\s+TC \$00008000', text):
            raise ValueError('Translation missing')
        names = (*PROBES, 'child')
    elif profile in ('flat', 'hybrid'):
        if not re.search(r'MMU translation\s+off\s+TC \$0000[0-7][0-9A-Fa-f]{3}\b', text):
            raise ValueError('Expected disabled 060 translation')
        names = (*PROBES, 'child')
        if profile == 'hybrid':
            names += ('CheckHybrid',)
    else:
        if not re.search(r'MMU translation\s+off\s+TC \$00000000', text):
            raise ValueError('Unexpected MMU')
        names = ('CheckCore',) if profile == '060' else ('CheckCore', 'CheckWide')
    for name in names:
        if not re.search('^' + name + r' +0\s*$', text, re.M):
            raise ValueError('Probe failed or missing: ' + name)


def counter_hz(text):
    """Check a validated Speed report for stale E-clock results."""
    hz = {int(line.split()[0], 16) for line in text.splitlines()[1:]}
    if len(hz) != 1 or min(hz) < 1000000:
        raise ValueError('Missing or inconsistent ARM counter frequency')
    return hz.pop()


def check_faults(text):
    marker = 'Fault060/1'
    prefix, sep, rc = text.partition('FaultRC ')
    if not sep or rc.strip() != '0' or marker not in prefix:
        raise ValueError('Missing or refused protected-write probe')
    sizes, errors = fault_check(prefix[prefix.index(marker):])
    if errors:
        raise ValueError(', '.join(errors))
    return sizes


def run(args, image):
    dest = args.output
    profile = args.profile
    trial = "shadow" if args.shadow else profile
    tag = re.search(rb'BCM2712/trial/[0-9a-f]+\+cpu-' + trial.encode() + rb'\x00', image)
    if not tag:
        raise ValueError('Wrong CPU trial')
    model = tag[0][:-1].decode()
    log = dict(trial=model, image=hashlib.sha256(image).hexdigest(), jobs=[], passed=False)
    if profile != 'mmu':
        log['rounds'] = args.rounds
        log['speed_timer'] = 'CNTVCT_EL0'
    if args.fp_registers:
        log['benchmark'] = 'fpreg'
    if profile in ('flat', 'hybrid'):
        log['qualification'] = 'No guest page protection. TC.E unavailable from boot. Standard ISP.'
    if profile == 'peak':
        log['qualification'] = 'Identity 060 with native wide MUL/DIV. No ISP cost. Lab only.'
    path = dest/'results.json'
    save(path, log)
    signing = args.key.with_name('cm5-sign.seed')
    if any(p.stat().st_mode & 0o077 for p in (args.key, signing)):
        raise PermissionError('Private key permissions required')
    c = connect(args.key, args.host, recovery, timeout=30)
    upload(c, image, SigningKey(signing.read_bytes()))
    old = c.session
    if c.request(CONTROL, ACTIONS['trial']) is None:
        raise RuntimeError('Trial refused')
    c.sock.close()
    c = connect(args.key, args.host, lambda s: s == model, old, timeout=180)
    try:
        def job(name, mode=0):
            folder = dest / f'{len(log["jobs"])+1:02}-{mode}-{name}'
            print(folder.name, flush=True)
            before = stats(c, mode)
            initial = persistent(c) if profile == "mmu" else {}
            if args.shadow:
                from shadow import counters
                start = counters(c)
            row = run_job(c, name, folder)
            after = stats(c)
            counts = {k: (after[k] - before[k]) & 0xffffffff for k in COUNTERS}
            if initial:
                end_counts = persistent(c)
                counts.update({k: (end_counts[k]-initial[k]) & 0xffffffff for k in initial})
            result = dict(name=name, mode=after['mode'], counts=counts,
                          guest_ms=row['guest_ms'], peak_mc=row['peak_mc'],
                          median_ms=row.get('median_ms'), fps=row.get('fps'))
            if args.shadow:
                end = counters(c)
                result['mmu_events'] = {k: (end[k]-v) & 0xffffffff for k, v in start.items()}
            if name == 'speed' and profile != 'mmu':
                report = (folder/'guest.txt').read_text()
                if report.splitlines()[0] != ('fpreg' if args.fp_registers else 'speed'):
                    raise ValueError('Wrong speed payload')
                result['counter_hz'] = counter_hz(report)
            if name == 'quick':
                result['realtics'] = row['realtics']
            log['jobs'].append(result)
            save(path, log)
            print(result, flush=True)
            if name == 'probes':
                text = (folder/'guest.txt').read_text()
                check(text, profile)
                if args.faults:
                    result['fault_sizes'] = check_faults(text)
                    save(path, log)
            if (after['mode'] != before['mode'] or counts['bad_exits']
                    or bool(counts['dispatches']) != (profile == 'mmu')
                    or counts.get('wrong_pc')
                    or (mode >= 6 and name == 'speed' and
                        counts['resident_blocks'] <= counts['segments'])
                    or (mode >= 6 and name == 'quick' and
                        (not counts['resident_blocks'] or not counts['loads'] or
                         sum(counts[k] for k in ('resident_blocks', 'loads', 'branches', 'stores')) <= counts['segments']))
                    or (mode >= 7 and name == 'quick' and not counts['stores'])
                    or (mode == 8 and name == 'quick' and
                        (not counts['arm_reads'] or not counts['arm_writes'] or
                         not counts['upgrades'] or counts['upgrades'] > counts['aborts'] or
                         counts['arm_reads'] != counts['loads'] or counts['arm_writes'] != counts['stores']))
                    or (mode == 1 and counts['blocks'])):
                raise RuntimeError('Unexpected MMU counters')
        check_jobs(c)
        if args.shadow:
            from shadow import decode
            reply = c.request(12, 0, 145)
            if not reply:
                raise RuntimeError('No WP145 report')
            (dest/'shadow.bin').write_bytes(reply[2])
            log['shadow'] = decode(reply[2])
            save(path, log)
            print(log['shadow'], flush=True)
        job('probes', 5 if args.shadow else 0)
        if profile != 'mmu':
            for _ in range(args.rounds):
                job('speed')
                if profile != '060' and not args.fp_registers:
                    job('quick')
            if profile == '060':
                log['skipped'] = 'ADoom requires the vector 61 support package'
            job('probes')
        modes = [7, 8] if args.compare else [1, 2, 3, 4, 5, 6, 7, 8]
        if args.faults:
            modes = [5 if args.shadow else 8]
        for mode in (modes if profile == 'mmu' else []):
            job('speed', mode)
            job('quick', mode)
        if profile == 'mmu' and not args.faults:
            for mode in (8, 7):
                job('speed', mode)
            print('Warm guest reset', flush=True)
            if c.request(CONTROL, ACTIONS['guest-reset']) is None:
                raise RuntimeError('Reset refused')
            deadline = time.monotonic()+20
            while state(c)[0] == 4:
                if time.monotonic() >= deadline:
                    raise TimeoutError('Reset not observed')
                time.sleep(.25)
            check_jobs(c)
            job('probes', 8)
            job('speed', 8)
            job('quick', 8)
        log['tested'] = True
    finally:
        print('Returning to recovery', flush=True)
        old = c.session
        try:
            c.request(CONTROL, ACTIONS['reboot'])
        except OSError:
            pass
        c.sock.close()
        c = connect(args.key, args.host, recovery, old, timeout=210)
        log['recovery'] = c.model
        log['final'] = c.stats()
        c.sock.close()
        log['passed'] = log.get('tested', False)
        save(path, log)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--host', required=True)
    parser.add_argument('--country', required=True)
    parser.add_argument('--profile', choices=['040', '060', 'peak', 'flat', 'hybrid', 'mmu'], required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--key', type=Path, default=Path.home()/'.config/pi4000/cm5.key')
    parser.add_argument('--rounds', type=int, choices=range(1, 4), default=1,
                        help='Repeat identity benchmarks up to three times on one boot')
    parser.add_argument('--shadow', action='store_true',
                        help='WP145 boot-time scratch page experiment and protected-write trial')
    parser.add_argument('--compare', action='store_true',
                        help='Compare WP147 and ARM shadow accesses, then repeat after warm reset')
    parser.add_argument('--faults', action='store_true',
                        help='Run five protected writes on an idle MMU trial, probes and one timing pair')
    parser.add_argument('--fp-registers', action='store_true',
                        help='Run Hybrid FP shadow timings instead of Speed and ADoom')
    args = parser.parse_args()
    if args.fp_registers and args.profile != 'hybrid':
        parser.error('--fp-registers requires --profile hybrid')
    os.environ['P4_FP_REGISTERS'] = '1' if args.fp_registers else '0'
    if args.shadow:
        if args.profile != 'mmu' or args.compare:
            parser.error('--shadow requires --profile mmu without --compare')
        args.faults = True
    if args.rounds != 1 and args.profile == 'mmu':
        parser.error('--rounds is only for identity trials')
    if args.faults and (args.profile != 'mmu' or args.compare):
        parser.error('--faults requires --profile mmu without --compare')
    os.environ['P4_FAULT060'] = '1' if args.faults else '0'
    if args.compare and args.profile != 'mmu':
        parser.error('--compare requires --profile mmu')
    args.output.mkdir(parents=True)
    run(args, build(args.country, args.output, cpu_profile="shadow" if args.shadow else args.profile))
