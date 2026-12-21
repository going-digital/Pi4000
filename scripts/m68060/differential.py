#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Deterministic 68k oracle, native runner and optional interpreter comparison."""
import argparse
from fractions import Fraction
import math
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
MASK = 0xffffffff
# The same instruction bytes go to both translators. Expected state below
# comes from integer arithmetic and exact rational operations.
OPS = {}
for width, sz in [(8, 0), (16, 0x40), (32, 0x80)]:
    for name, base in [('or', 0), ('and', 0x200), ('sub', 0x400),
                       ('add', 0x600), ('xor', 0xa00), ('cmp', 0xc00),
                       ('negx', 0x4000), ('neg', 0x4400), ('not', 0x4600),
                       ('tst', 0x4a00)]:
        imm = {8: [0x81], 16: [0x8001], 32: [0x8000, 1]}[width]
        OPS[name, width] = [base | sz] + (imm if base < 0x4000 else [])
# Native A0 points at three longwords. Verify both data and address writeback.
OPS['load', 32] = [0x2010]                   # MOVE.L (A0),D0
OPS['post', 32] = [0x2018]                   # MOVE.L (A0)+,D0
OPS['disp', 32] = [0x2028, 4]                # MOVE.L 4(A0),D0
OPS['store', 32] = [0x2140, 8, 0x7000, 0x2028, 8]   # write then read back
MEM = {'load', 'post', 'disp', 'store'}
OPS['swap', 32] = [0x4840]
OPS['ext', 8] = [0x49c0]
OPS['ext', 16] = [0x48c0]
for name, op in [('fadd', 0x22), ('fsub', 0x28), ('fmul', 0x23), ('fdiv', 0x20)]:
    OPS[name, 64] = [0xf200, 0x9000, 0xf200, 0x0400 | op]


KEYS = tuple(OPS)


def integer(name, width, value, flags):
    modulus = 1 << width
    sign = modulus // 2
    a = value % modulus
    b = sign + 1
    signed = a if a < sign else a - modulus
    extend = (flags >> 4) & 1
    if name in MEM:
        out = {'load': a ^ MASK, 'post': a ^ MASK, 'disp': a ^ 0x80000000, 'store': a}[name]
        return out, (flags & 16) | (8 if out & sign else 4 if not out else 0), 4 if name == 'post' else 0
    if name == 'ext':
        return signed & MASK, (flags & 16) | (8 if signed < 0 else 4 if not signed else 0)
    if name in ('add', 'sub', 'cmp', 'neg', 'negx'):
        if name == 'add':
            raw, exact = a + b, signed + (b - modulus)
        elif name in ('sub', 'cmp'):
            raw, exact = a - b, signed - (b - modulus)
        else:
            borrow = extend if name == 'negx' else 0
            raw, exact = -a - borrow, -signed - borrow
        carry = int(not 0 <= raw < modulus)
        overflow = int(not -sign <= exact < sign)
        status = (flags & 16 if name == 'cmp' else carry << 4) | overflow << 1 | carry
    else:
        raw = {'tst': a, 'not': ~a, 'or': a | b, 'and': a & b,
               'xor': a ^ b, 'swap': a << 16 | a >> 16}[name]
        status = flags & 16
    out = raw % modulus
    if out & sign:
        status |= 8
    if not out and (name != 'negx' or flags & 4):
        status |= 4
    return (value if name == 'cmp' else value - a + out), status


def bits(value):
    return int.from_bytes(struct.pack('>d', value), 'big')


def floating(name, mode, a, b):
    x, y = Fraction(a), Fraction(b)
    if name == 'fdiv' and not b:
        # Nonzero finite dividend, masked divide by signed zero.
        neg = (bits(a) ^ bits(b)) >> 63
        return (neg << 63) | bits(math.inf), (neg << 27) | 0x02000410
    exact = {'fadd': lambda: x+y, 'fsub': lambda: x-y,
             'fmul': lambda: x*y, 'fdiv': lambda: x/y}[name]()
    rounded = float(exact)
    if not exact:
        # Equal signed zeroes retain their sign. Cancellation rounds to
        # negative zero only toward minus infinity.
        negative = mode == 2
        if name in ('fmul', 'fdiv'):
            negative = (bits(a) ^ bits(b)) >> 63
        elif not a and not b and ((bits(a) == bits(b)) == (name == 'fadd')):
            negative = bits(a) >> 63
        rounded = -0.0 if negative else 0.0
    elif rounded != exact and mode:
        up = mode == 3 or (mode == 1 and exact < 0)
        if (rounded < exact) == up:
            rounded = math.nextafter(rounded, math.inf if up else -math.inf)
    result = bits(rounded)
    status = (result >> 63) << 27 | (int(not rounded) << 26)
    return result, status | (0x208 if rounded != exact else 0)


def operand(rng):
    # Bound the exponents so intermediate and rounded results stay normal.
    return math.ldexp(rng.choice([-1, 1]) * (1+rng.random()), rng.randrange(-200, 201))


def corpus(seed, count):
    rng = random.Random(seed)
    for idx, (name, width) in enumerate(OPS):
        if width == 64:
            for mode in range(4):
                pairs = [(1., 2.**-53), (1., 1.), (-1., 1.), (1., 3.), (-1., 3.),
                         (1. + 2.**-52, 1. - 2.**-52), (2.**-80, 2.**80)]
                pairs += [(-0., -2.), (0., -1.), (1., -0.), (-1., 0.),
                          (2.**-500, 2.**500), (2.**500, -2.**-500)]
                if name != 'fdiv':
                    pairs += [(0., 0.), (-0., 0.), (0., -0.), (-0., -0.)]
                for _ in range(count):
                    pairs.append((operand(rng), operand(rng)))
                for x, y in pairs:
                    yield (idx, 0x80 | mode << 4, 0, bits(x), bits(y)), floating(name, mode, x, y)
        else:
            sign = 1 << (width - 1)
            for a in [0, 1, 2, sign-2, sign-1, sign, sign+1, sign*2-2, sign*2-1, MASK]:
                for flags in range(32):
                    yield (idx, a, flags, 0, 0), integer(name, width, a, flags)
            for _ in range(count):
                a, flags = rng.getrandbits(32), rng.randrange(32)
                yield (idx, a, flags, 0, 0), integer(name, width, a, flags)


def compare(label, cases, actual):
    if len(actual) != len(cases):
        raise SystemExit(f'{label} returned {len(actual)} of {len(cases)} results')
    failures = {}
    for (args, expected), got in zip(cases, actual):
        if got != expected:
            key = KEYS[args[0]]
            if key not in failures:
                print(label, key, 'inputs', *(hex(v) for v in args[1:]),
                      'expected', *map(hex, expected), 'got', *map(hex, got))
            failures[key] = failures.get(key, 0) + 1
    print(f'{label} {len(cases)-sum(failures.values())}/{len(cases)} passed', end='')
    print(f' {failures}' if failures else '')
    return not failures


def native(path, cases):
    data = ''.join(' '.join(f'{v:x}' for v in args)+'\n' for args, _ in cases)
    proc = subprocess.run([path, '--differential'], input=data, text=True, stdout=subprocess.PIPE, check=True)
    return [tuple(int(x, 16) for x in row.split()) for row in proc.stdout.splitlines()]


def copperline(app, rom, cases):
    """Run identical opcode words in a disposable AmigaDOS hunk."""
    sys.path.insert(0, str(ROOT/'benchmarks'))
    from cm5_trace060 import debugger, read, require
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        source, binary = work/'cases.s', work/'DiffCPU'
        config = work/'cpu.toml'
        config.touch()
        lines = [' section run,code', 'start: bra.w begin', ' dc.l finished-start,results-start',
                 'begin: lea results,a1', ' lea scratch,a2']
        size = 0
        for (idx, value, flags, x, y), _ in cases:
            lines.append(f' move.l #${value:08x},d0')
            memory = KEYS[idx][0] in MEM
            if memory:
                lines += [' movea.l a2,a0', f' move.l #${value ^ MASK:08x},(a0)',
                          f' move.l #${value ^ 0x80000000:08x},4(a0)',
                          f' move.l #${value ^ MASK:08x},8(a0)']
            if KEYS[idx][1] == 64:
                lines += [' fmove.l d0,fpcr', ' moveq #0,d1', ' fmove.l d1,fpsr',
                          ' dc.w $f23c,$5400', f' dc.l ${x >> 32:08x},${x & MASK:08x}',
                          ' dc.w $f23c,$5480', f' dc.l ${y >> 32:08x},${y & MASK:08x}']
            else:
                lines.append(f' move.w #{flags},ccr')
            lines.append(' dc.w '+','.join(f'${w:04x}' for w in OPS[KEYS[idx]]))
            if KEYS[idx][1] == 64:
                lines += [' fmove.l fpsr,(a1)+', ' fmove.d fp0,(a1)+']
                size += 12
            else:
                lines += [' move.w ccr,(a1)+', ' move.l d0,(a1)+']
                size += 6
                if memory:
                    lines += [' suba.l a2,a0', ' move.l a0,(a1)+']
                    size += 4
        lines += ['finished: moveq #0,d0', ' rts', f'results: ds.b {size}', 'scratch: ds.l 3', '']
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
            data = b''.join(read(rpc, base+output+i, min(size-i, 8192)) for i in range(0, size, 8192))
        offset = 0
        actual = []
        for (idx, _, _, x, y), _ in cases:
            fmt = '>IQ' if KEYS[idx][1] == 64 else '>HI'
            flags, value = struct.unpack_from(fmt, data, offset)
            offset += struct.calcsize(fmt)
            if KEYS[idx][0] in MEM:
                actual.append((value, flags, struct.unpack_from('>I', data, offset)[0]))
                offset += 4
            else:
                actual.append((value, flags))
        return actual


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--generate', action='store_true')
    cli.add_argument('--native', type=Path)
    cli.add_argument('--seed', type=int, default=68060)
    cli.add_argument('--rom', type=Path, help='also run Copperline with this local Kickstart ROM')
    cli.add_argument('--app', type=Path,
                     default=Path('/Applications/Copperline.app/Contents/MacOS/copperline'))
    args = cli.parse_args()
    if args.generate:
        for i, words in enumerate(OPS.values()):
            name, width = KEYS[i]
            kind = 'FP' if width == 64 else 'MEM' if name in MEM else 'REG'
            print(f'OP(diff_{i}, {kind},', ', '.join(map(hex, words))+')')
    elif args.native or args.rom:
        cases = list(corpus(args.seed, 512))
        print(f'Differential seed={args.seed}, {len(OPS)} instruction sequences')
        ok = True
        if args.native:
            ok &= compare('Emu68', cases, native(args.native, cases))
        if args.rom:
            ok &= compare('Copperline', cases, copperline(args.app, args.rom, cases))
        sys.exit(not ok)
    else:
        cli.error('choose a runner')
