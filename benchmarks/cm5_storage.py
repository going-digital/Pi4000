#!/usr/bin/env python3
"""Prepare and check the two-boot AmigaDOS DH0 test and repeated benchmarks."""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

import suite

TESTS = Path(__file__).resolve().parents[1] / 'tests'
PREFIX = 'SYS:PBTrial'
START = ['start-write-1', 'end-write-1', 'start-compare-1', 'end-compare-1']
COLD = ['start-cold-1', 'end-cold-1', 'end-delete-1']


def prepare(target, cycles):
    if target.name != 'PBTrial' or target.exists():
        raise ValueError('Specify a new directory named PBTrial')
    target.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=target.parent) as tmp:
        kit = Path(tmp) / 'PBTrial'
        kit.mkdir()
        for program, flags in [('DosWrite', []), ('DosCheck', ['-DVERIFY=1'])]:
            subprocess.run(['vasmm68k_mot', '-quiet', '-m68000', '-Fhunkexe', *flags,
                            '-o', kit / program, TESTS / 'cm5_dos.s'], check=True)
        subprocess.run(['vasmm68k_mot', '-quiet', '-m68000', '-Fhunkexe',
                        '-o', kit / 'Child', TESTS / 'cm5_child.s'], check=True)
        subprocess.run(['vasmm68k_mot', '-quiet', '-m68000', '-Fhunkexe',
                        '-o', kit / 'Guard', TESTS / 'cm5_guard.s'], check=True)
        subprocess.run(['vasmm68k_mot', '-quiet', '-m68000', '-Fhunkexe', '-DBOARD=1',
                        '-o', kit / 'Meter', TESTS / 'cm5_meter.s'], check=True)
        for phase in ('Write', 'Verify'):
            shutil.copyfile(TESTS / 'amigados' / phase, kit / phase)
        steps = ['FailAt 10']
        for i in range(1, cycles + 1):
            job = ''
            for name in suite.BATCH:
                tag = f'{name}-{i}'
                job += (f'{PREFIX}/Meter >{PREFIX}/pre-{tag}.txt\n'
                        'C:Avail >NIL: FLUSH\n'
                        f'{PREFIX}/Meter >{PREFIX}/clean-{tag}.txt\n')
                launcher = f'{PREFIX}/Child'
                if name in suite.CLEANUP:
                    launcher += f' {PREFIX}/Guard'
                job += suite.guest_script([name], 1, output=PREFIX, first=i, launcher=launcher)
                job += f'{PREFIX}/Meter >{PREFIX}/post-{tag}.txt\n'
            (kit / f'Loop{i}').write_text(job, encoding='ascii')
            steps += [f'Echo >{PREFIX}/pb-start-loop-{i} start',
                      f'Execute {PREFIX}/Loop{i}', f'Echo >{PREFIX}/pb-end-loop-{i} done']
        steps.append(f'Echo >{PREFIX}/pb-end-suite-1 done')
        (kit / 'Soak').write_text('\n'.join(steps) + '\n', encoding='ascii')
        kit.rename(target)


def markers(text):
    return re.findall(r'BENCH pb-([a-z0-9-]+)\s*$', text, re.M)


def check(write, cold, cycles, min_seconds):
    if not 1 <= cycles or min_seconds < 0:
        raise ValueError('Invalid cycle count or duration')
    if 'Exception with vector' in write + cold:
        raise ValueError('CPU exception in capture')
    if markers(write) != START:
        raise ValueError('Incomplete write or comparison')
    return check_soak(cold, cycles, min_seconds, cold_boot=True)


def check_soak(cold, cycles, min_seconds, *, cold_boot=False):
    """Check uninterrupted application cycles, optionally following the storage tests."""
    if cycles < 1 or min_seconds < 0:
        raise ValueError('Invalid cycle count or duration')
    if 'Exception with vector' in cold:
        raise ValueError('CPU exception in capture')
    expected = COLD.copy() if cold_boot else []
    for i in range(1, cycles + 1):
        expected.append(f'start-loop-{i}')
        for job in suite.BATCH:
            expected.extend([f'start-{job}-{i}', f'end-{job}-{i}'])
        expected.append(f'end-loop-{i}')
    expected.append('end-suite-1')
    if markers(cold) != expected:
        raise ValueError('Missing, failed, duplicate or out-of-order cold check or workload')
    start = cold.index('BENCH pb-start-loop-1')
    end = cold.index(f'BENCH pb-start-loop-{cycles}')
    ms = sum(map(int, re.findall(r'CM5 ms=(\d+) ', cold[start:end])))
    if ms < 1000 * min_seconds:
        raise ValueError('Insufficient soak time before final regression')
    # Exclude wrapper markers so suite.py can check each job independently.
    batch = ''.join(line for line in cold.splitlines(keepends=True)
                    if 'BENCH pb-' not in line or any(f'-{j}-' in line for j in suite.BATCH))
    rows = list(suite.parse(batch.splitlines(), 0))
    if len(rows) != len(suite.BATCH) * cycles or any(
            r['board'] != 'CM5' or r['status'] != 'returned' or not r['samples']
            or not r['frames_per_s'] for r in rows):
        raise ValueError('Missing CM5 samples or frames')
    # A failed screen allocation can return success in under three seconds.
    # This floor is deliberately conservative for the pinned demo releases.
    for row in rows:
        if row['workload'] != 'doom' and row['seconds'] < 60:
            raise ValueError(f"Suspicious short return from {row['workload']} run {row['run']}")
    return ms, batch


def memory(target, cycles):
    from pressure060 import snapshot, delta
    for i in range(1, cycles+1):
        for name in suite.BATCH:
            tag = f'{name}-{i}'
            row = {phase: snapshot((target/f'{phase}-{tag}.txt').read_text(encoding='latin1'))
                   for phase in ('pre', 'clean', 'post')}
            row['after_flush'] = delta(row['pre'], row['clean'])
            row['after_job'] = delta(row['clean'], row['post'])
            row['opens_change'] = delta(row['clean']['opens'], row['post']['opens'])
            yield dict(job=tag, **row)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cycles', type=int, default=7, help='Includes final regression')
    commands = parser.add_subparsers(dest='action', required=True)
    prep = commands.add_parser('prepare')
    prep.add_argument('target', type=Path)
    samples = commands.add_parser('memory')
    samples.add_argument('target', type=Path)
    verify = commands.add_parser('check')
    verify.add_argument('write', type=Path)
    soak = commands.add_parser('soak', help='Check an application-only PBTrial/Soak log')
    for command in (verify, soak):
        command.add_argument('cold', type=Path, metavar='capture')
        command.add_argument('batch', type=Path)
        command.add_argument('--min-seconds', type=int, default=7200)
    args = parser.parse_args()
    if args.cycles < 1:
        parser.error('Specify at least one cycle')
    try:
        if args.action == 'prepare':
            prepare(args.target, args.cycles)
        elif args.action == 'memory':
            for sample in memory(args.target, args.cycles):
                print(json.dumps(sample))
        else:
            capture = args.cold.read_text(errors='replace')
            if args.action == 'check':
                ms, batch = check(args.write.read_text(errors='replace'), capture,
                                  args.cycles, args.min_seconds)
                print('Cold comparison and deletion passed.')
            else:
                ms, batch = check_soak(capture, args.cycles, args.min_seconds)
            with args.batch.open('x') as output:
                output.write(batch)
            print(f'Soak {ms/1000:.1f} s before final cycle.')
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.error(str(error))


if __name__ == '__main__':
    main()
