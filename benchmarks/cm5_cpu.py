#!/usr/bin/env python3
"""Build disposable CPU probes, compare arithmetic on Copperline, check CM5 logs."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

TESTS = Path(__file__).resolve().parents[1] / 'tests'
PROGRAMS = {'core': ('CheckCore', '68040'), '060': ('Check060', '68060'),
            'isp': ('CheckISP', '68060'), 'detect': ('CheckID', '68060'),
            'traps': ('CheckTraps', '68060'), 'dfp': ('CheckDFP', '68060'),
            'round': ('CheckRound', '68060'), 'vectors': ('CheckVectors', '68060')}
GROUPS = {'Common': ['core'], 'Classic': ['core', '060'], 'Handlers': ['isp'],
          'Detection': ['detect'], 'Exceptions': ['traps'], 'DisabledFPU': ['dfp'],
          'Rounding': ['round'], 'Vectors': ['vectors']}


def prepare(out):
    if out.exists() or out.name != 'CPUTrial':
        raise ValueError('Choose a new directory named CPUTrial')
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        kit = Path(tmp) / 'CPUTrial'
        kit.mkdir()
        for job, (name, model) in PROGRAMS.items():
            subprocess.run(['vasmm68k_mot', '-quiet', '-m'+model, '-Fhunkexe',
                            '-o', kit/name, TESTS/f'cm5_{job}.s'], check=True)
        for group, jobs in GROUPS.items():
            lines = ['FailAt 10', 'CD SYS:CPUTrial']
            for job in jobs:
                lines += [f'Echo >pb-start-{job}-1 start', 'FailAt 255',
                          'SYS:CPUTrial/'+PROGRAMS[job][0], 'If WARN',
                          f'  Echo >pb-fail-{job}-1 failed', '  Quit 20', 'EndIf',
                          'FailAt 10', f'Echo >pb-end-{job}-1 ok']
            (kit/group).write_text('\n'.join(lines+['CD SYS:', '']), encoding='ascii')
        kit.rename(out)


def check(group, text):
    expected = [(event, job) for job in GROUPS[group] for event in ('start', 'end')]
    actual = re.findall(r'BENCH pb-(start|end|fail)-([a-z0-9]+)-1\s*$', text, re.M)
    if actual != expected:
        raise ValueError(f'{group} expected {expected}, got {actual}')


def reference(app, rom, strict):
    with tempfile.TemporaryDirectory() as tmp:
        kit = Path(tmp)/'CPUTrial'
        prepare(kit)
        config = Path(tmp)/'cpu.toml'
        config.write_text('# isolated CPU regression\n')
        jobs = [('68040', 'CheckCore'), ('68060', 'CheckCore')]
        if strict:
            jobs.append(('68060', 'Check060'))
        for model, program in jobs:
            result = subprocess.run([app, '-c', config, '--model', 'A1200', '--cpu', model,
                                     '--fpu', '--no-jit', '--noaudio', '--accelerator', '16M',
                                     '--run', kit/program, '--exit-on-return', '--screenshot-after',
                                     '20', Path(tmp)/'timeout.png', rom.resolve()],
                                    cwd=tmp, timeout=120)
            print(f'Copperline {model} {program} RC={result.returncode}', flush=True)
            result.check_returncode()


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    commands = cli.add_subparsers(required=True, dest='command')
    commands.add_parser('prepare').add_argument('out', type=Path)
    verify = commands.add_parser('check')
    verify.add_argument('group', choices=GROUPS)
    verify.add_argument('log', type=Path)
    copper = commands.add_parser('reference')
    copper.add_argument('rom', type=Path)
    copper.add_argument('--app', default='/Applications/Copperline.app/Contents/MacOS/copperline')
    copper.add_argument('--strict', action='store_true', help='also require the 12-byte frame probe')
    args = cli.parse_args()
    if args.command == 'prepare':
        prepare(args.out)
    elif args.command == 'reference':
        reference(args.app, args.rom, args.strict)
    else:
        check(args.group, args.log.read_text(errors='replace'))
        print(args.group, 'guest markers passed')
