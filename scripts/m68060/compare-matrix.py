# SPDX-License-Identifier: MPL-2.0
"""Replay the common integer subset on machine68k's Musashi 68040."""
import argparse
from collections import Counter
import os
import struct
from pathlib import Path
import subprocess
import sys
import tempfile


def memory_decimal(op):
    return op & 0xf1f8 in (0x8148, 0x8188)


def compare(path, common):
    import machine68k
    machine = machine68k.Machine(machine68k.CPUType.M68040, 256)
    cpu, mem = machine.cpu, machine.mem
    counts = Counter()
    differences = Counter()
    try:
        with path.open() as records:
            for line in records:
                row = [int(s, 16) for s in line.split()]
                op, trial, sr, ignore, vector = row[:5]
                if common and memory_decimal(op):
                    counts['excluded memory PACK/UNPK'] += 1
                    continue
                cpu.w_sr(sr)
                cpu.w_pc(0x10000)
                for i, value in enumerate(row[5:21]):
                    cpu.w_reg(i, value)
                for i in range(21, 35, 2):
                    mem.w32(row[i], row[i+1])
                if vector:
                    mem.w32(vector*4, 0x18000)
                cpu.execute(1)
                pc, flags = row[35:37]
                at, size, value, ret = row[53:]
                sp = cpu.r_reg(15)
                got = mem.r16(sp) if vector else cpu.r_sr()
                errors = []
                if cpu.r_pc() != pc:
                    errors.append('pc')
                if (flags ^ got) & ~ignore:
                    errors.append('flags')
                if vector and mem.r32(sp+2) != ret:
                    errors.append('return')
                for i, expected in enumerate(row[37:53]):
                    if cpu.r_reg(i) != expected:
                        errors.append(f'r{i}')
                if size and mem.r32(at) >> (32-size*8) != value:
                    errors.append('memory')
                if errors and counts['failed'] < 10:
                    print(f'{op:04x} trial {trial}', errors, hex(flags), hex(got))
                if errors:
                    differences['memory PACK/UNPK' if memory_decimal(op) else 'other'] += 1
                counts['failed' if errors else 'passed'] += 1
    finally:
        machine.cleanup()
    print(dict(counts))
    if differences:
        print("Differences", dict(differences))
    expected = Counter(passed=28088)
    if common:
        expected = Counter({'passed': 27576, 'excluded memory PACK/UNPK': 512})
    if counts != expected:
        raise SystemExit(1)


def copperline(path, app, rom):
    """Cross-check word order where Copperline shares the operand semantics."""
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]/'benchmarks'))
    from cm5_trace060 import debugger, read, require
    work = path.parent
    config = work/'cpu.toml'
    config.touch()
    source, binary = work/'cases.s', work/'Decimal'
    lines = [' section run,code', 'start: bra.w begin', ' dc.l finished-start,results-start',
             'begin: lea results,a6']
    expected = []
    with path.open() as records:
        for line in records:
            row = [int(s, 16) for s in line.split()]
            op, trial = row[:2]
            src, dst = op & 7, (op >> 9) & 7
            if not memory_decimal(op) or 7 in (src, dst):
                continue
            # Copperline adds PACK adjustments after packing. Use zero
            # for PACK and all four adjustments for UNPK. Reserve a
            # separate result pointer even if A6 is an operand.
            pack = bool(op & 64)
            if pack and trial:
                continue
            end = 'srcend' if src == dst else 'dstend'
            input_word = row[28] >> (16 if pack else 24)
            adj = row[22] & 65535
            insize, outsize = ('w', 'b') if pack else ('b', 'w')
            lines += [' move.l a6,d2', f' lea srcend,a{src}', f' lea {end},a{dst}',
                      f' move.{insize} #${input_word:x},-{2 if pack else 1}(a{src})',
                      f' dc.w ${op:04x},${adj:04x}', ' moveq #0,d0',
                      f' move.{outsize} (a{dst}),d0', ' movea.l d2,a6', ' move.w d0,(a6)+']
            expected.append((op, trial, row[55]))
    lines += ['finished: moveq #0,d0', ' rts', ' ds.l 2', 'srcend: ds.l 2',
              'dstend: ds.l 1', f'results: ds.w {len(expected)}', '']
    source.write_text('\n'.join(lines))
    subprocess.run(['vasmm68k_mot', '-quiet', '-m68060', '-Fhunkexe', '-o', binary, source],
                   cwd=work, check=True)
    command = [app.resolve(), '-c', config, '--model', 'A1200', '--cpu', '68060',
               '--fpu', '--no-jit', '--noaudio', '--accelerator', '16M',
               '--run', binary, rom.resolve()]
    with debugger(command, work) as rpc:
        require(rpc('run_until', seconds=10)['reason'] == 'loadseg', 'missing hunk')
        base = rpc('segments.list')['current'][0]['start']
        stop, output = struct.unpack('>II', read(rpc, base + 4, 8))
        require(rpc('run_until', pc=base+stop)['pc'] == base+stop, 'guest stalled')
        data = read(rpc, base+output, 2*len(expected))
    require(len(expected) == 245, 'incomplete decimal coverage')
    for (op, trial, value), (got,) in zip(expected, struct.iter_unpack('>H', data), strict=True):
        require(got == value, f'{op:04x} trial {trial} expected {value:x} got {got:x}')
    print(f'Copperline matched {len(expected)} memory PACK/UNPK results')


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('host', type=Path)
    modes = cli.add_mutually_exclusive_group()
    modes.add_argument('--common', action='store_true', help='exclude the disputed memory PACK/UNPK forms')
    modes.add_argument('--copperline', nargs=2, type=Path, metavar=('APP', 'ROM'))
    args = cli.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        replay = Path(tmp)/'matrix.txt'
        subprocess.run([args.host, 'blocks'], env=dict(os.environ, M68060_REPLAY=str(replay)), check=True)
        if args.copperline:
            copperline(replay, *args.copperline)
        else:
            compare(replay, args.common)
