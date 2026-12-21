#!/usr/bin/env python3
"""Build, collect and compare Reference060/1 captures."""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path

import cm5_mmulib as suite
import exec060

FIELDS = """PCR CACR TC PLPAR.offset_delta ADD.result ADD.ccr BFEXTU MULS
FDIV.fpsr FDIV.exponent FDIV.hi FDIV.lo FINT FSAVE.header
TRAP.format TRAP.pc_delta MOVEP.format MOVEP.pc_delta FSIN.format FSIN.pc_delta""".split()


def parse(text):
    lines = text.splitlines()
    if (len(lines) != len(FIELDS)+1 or lines[0] != 'Reference060/1' or
            any(not re.fullmatch('[0-9a-fA-F]{8}', line) for line in lines[1:])):
        raise ValueError('invalid or truncated Reference060/1 report')
    return dict(zip(FIELDS, (int(line, 16) for line in lines[1:])))


def build(path):
    if path.exists():
        raise FileExistsError(path)
    subprocess.run(['vasmm68k_mot', '-quiet', '-m68060', '-Fhunkexe', '-o', path,
                    suite.cm5_cpu.TESTS/'cm5_reference.s'], check=True)


def stage(root):
    build(root/'Reference060')
    with (root/'S/Startup-Sequence').open('a') as script:
        script.write('SYS:Reference060 >SYS:capture\nEcho >SYS:refrc $RC\n')


def collect(args, work):
    tool, command = suite.disk(args, 'fixed', work, stage)
    rom = work/'adapted.rom'
    exec060.prepare(args.rom, rom)
    subprocess.run(command + ['--screenshot-after', '18', work/'frame.png', rom],
                   cwd=work, check=True, timeout=150)
    failures = suite.evaluate('fixed', suite.results(tool))
    if failures or subprocess.check_output(tool+['type', 'refrc']).strip() != b'0':
        raise RuntimeError(f'Reference boot failed {failures}')
    text = subprocess.check_output(tool+['type', 'capture']).decode('ascii').rstrip('\r\n') + '\n'
    parse(text)
    with args.out.open('x') as output:
        output.write(text)


def compare(left, right, strict):
    failed = False
    for field in FIELDS:
        if left[field] != right[field]:
            env = field in ('PCR', 'CACR', 'TC')
            print(field, f'{left[field]:08X}', f'{right[field]:08X}',
                  'configuration' if env else 'mismatch')
            failed |= strict or not env
    return failed


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    sub = cli.add_subparsers(dest='action', required=True)
    sub.add_parser('build').add_argument('out', type=Path)
    boot = sub.add_parser('copperline')
    for arg in ('rom','system','libs','out'):
        boot.add_argument(arg, type=Path)
    boot.add_argument('--app', required=True, type=lambda x: Path(x).resolve())
    diff = sub.add_parser('compare')
    diff.add_argument('left', type=Path)
    diff.add_argument('right', type=Path)
    diff.add_argument('--strict', action='store_true')
    sub.add_parser('show').add_argument('file', type=Path)
    args = cli.parse_args()
    if args.action == 'build':
        build(args.out)
    elif args.action == 'copperline':
        with tempfile.TemporaryDirectory() as tmp:
            collect(args, Path(tmp))
    elif args.action == 'show':
        for field, value in parse(args.file.read_text()).items():
            print(field, f'{value:08X}')
    else:
        raise SystemExit(compare(parse(args.left.read_text()), parse(args.right.read_text()), args.strict))
