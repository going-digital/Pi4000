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
# Use a long index scaled by four, then a full-format word displacement.
OPS['index', 32] = [0x7201, 0x2030, 0x1c00]
OPS['full', 32] = [0x7202, 0x2030, 0x1d20, 0xfffc]
MEM = {'load', 'post', 'disp', 'store', 'index', 'full'}
OPS['swap', 32] = [0x4840]
OPS['ext', 8] = [0x49c0]
OPS['ext', 16] = [0x48c0]
for name, op in [('fadd', 0x22), ('fsub', 0x28), ('fmul', 0x23), ('fdiv', 0x20)]:
    OPS[name, 64] = [0xf200, 0x9000, 0xf200, 0x0400 | op]


SHIFTS = ('asr', 'asl', 'lsr', 'lsl', 'roxr', 'roxl', 'ror', 'rol')
for width, sz in [(8, 0), (16, 64), (32, 128)]:
    for typ, op in enumerate(SHIFTS):
        for count in (1, 3, 8):
            OPS[op+str(count), width] = [0xe000 | ((count & 7)<<9) | ((typ&1)<<8)
                                         | sz | ((typ>>1)<<3)]
for op, code in [('bfchg', 0xeac0), ('bfclr', 0xecc0), ('bfset', 0xeec0), ('bftst', 0xe8c0)]:
    for offset, length in [(0, 32), (5, 11), (29, 7)]:
        OPS[f'{op}_{offset}_{length}', 32] = [code, offset<<6 | (length&31)]
for op, code, ext in [('mulu', 0x4c3c, 0), ('muls', 0x4c3c, 0x800),
                      ('divu', 0x4c7c, 0), ('divs', 0x4c7c, 0x800)]:
    OPS[op, 32] = [code, ext, 0, 7]

# Append cases to keep the earlier replay IDs stable.
for width, sz in [(8, 0), (16, 64), (32, 128)]:
    for typ, op in enumerate(SHIFTS):
        for count in (2, 4, 5, 6, 7):
            OPS[op+str(count), width] = [0xe000 | count<<9 | (typ&1)<<8 | sz | (typ>>1)<<3]
for op, code in [('bfchg', 0xeac0), ('bfclr', 0xecc0), ('bfset', 0xeec0), ('bftst', 0xe8c0)]:
    for offset, length in [(0, 1), (31, 1), (31, 2), (31, 32), (1, 31), (7, 26)]:
        OPS[f'{op}_{offset}_{length}', 32] = [code, offset<<6 | (length&31)]
for op in ('mulu', 'muls', 'divu', 'divs'):
    for d in (1, 2, 0x7fffffff, 0x80000000, 0xffff, 0xfffffffe, MASK):
        if op == 'divs' and d == MASK:
            continue  # INT_MIN / -1 has undefined N and Z
        OPS[f'{op}_{d}', 32] = OPS[op, 32][:2]+[d >> 16, d & 65535]
for displacement in (1, 2, 3):
    name = f'odd{displacement}'
    OPS[name, 32] = [0x2028, displacement]
    MEM.add(name)
# Fixed generation seed keeps a failing sequence ID portable.
chains = {}
rng = random.Random(68060)
pool = [key for key in OPS if key[0] not in MEM and key[1] != 64 and len(OPS[key]) <= 2]
for i in range(144):
    name = f'chain{i}'
    chains[name] = rng.choices(pool, k=4)
    OPS[name, 32] = [word for key in chains[name] for word in OPS[key]]
# WP22. Register operands use the low half of the FP0 replay field for D1.
EA_LOADS = set()
DYNAMIC = {'addx', 'subx', 'btst', 'bchg', 'bclr', 'bset'}
for width, sz, move in [(8, 0, 0x1000), (16, 64, 0x3000), (32, 128, 0x2000)]:
    for typ, op in enumerate(SHIFTS):
        DYNAMIC.add(op+'reg')
        OPS[op+'reg', width] = [0xe220 | (typ&1)<<8 | sz | (typ>>1)<<3]
    OPS['addx', width] = [0xd101 | sz]
    OPS['subx', width] = [0x9101 | sz]
    for offset in range(9):
        name = 'ea'+str(offset)
        OPS[name, width] = [move | 0x28, offset]
        EA_LOADS.add(name)
    OPS['predec', width] = [0x41e8, 4, move | 0x20]
    OPS['advance', width] = [move | 0x18]
    EA_LOADS.update(('predec', 'advance'))
    for scale in range(4):
        for full in (False, True):
            name = ('full' if full else 'brief')+str(scale)
            ext = 0x1800 | scale<<9
            OPS[name, width] = [0x7201, move | 0x30, ext | (0x120 if full else 0)]
            if full:
                OPS[name, width].append(0)
            EA_LOADS.add(name)
MEM.update(EA_LOADS)
for i, name in enumerate(('btst', 'bchg', 'bclr', 'bset')):
    OPS[name, 32] = [0x0300 | i<<6]
for cond in range(16):
    OPS['scc'+str(cond), 8] = [0x50c0 | cond<<8]
# WP34. Append to preserve replay IDs. D0 is both source and destination
# for extraction/insertion. D1 supplies the offset, width or both.
FIELDS = ('bftst', 'bfextu', 'bfchg', 'bfexts', 'bfclr', 'bfffo', 'bfset', 'bfins')
for kind, operation in enumerate(FIELDS):
    for mode, ext in [('offset', 0x849), ('width', 0x761), ('both', 0x861)]:
        name = operation+'_'+mode
        OPS[name, 32] = [0xe8c0 | kind << 8, ext]
        DYNAMIC.add(name)
for name, mask in [('movem_pair', 0x101), ('movem_base', 0x901)]:
    OPS[name, 32] = [0x4cd8, mask]  # (A0)+ into D0/A0 or D0/A0/A3
    MEM.add(name)
# WP46. Keep old IDs and seed streams stable. Each sequence reads D1
# throughout, with a flag-dependent last instruction exposing stale CCR.
mixed = [key for key in OPS if key[0] in DYNAMIC]
rng = random.Random(46060)
for i in range(96):
    name = f'mixed{i}'
    sequence = [rng.choice(mixed), *rng.choices(pool + mixed, k=5),
                ('scc'+str(i % 16), 8), (('addx', 'subx')[i // 16 % 2], 32)]
    chains[name] = sequence
    DYNAMIC.add(name)
    OPS[name, 32] = [word for key in sequence for word in OPS[key]]
KEYS = tuple(OPS)


def integer(name, width, value, flags, d1=0):
    modulus = 1 << width
    sign = modulus // 2
    a = value % modulus
    b = sign + 1
    signed = a if a < sign else a - modulus
    extend = (flags >> 4) & 1
    if name in chains:
        for op, size in chains[name]:
            value, flags = integer(op, size, value, flags, d1)
        return value, flags
    if name.startswith('scc'):
        cond = int(name[3:])
        n, z, v, c = (bool(flags & bit) for bit in (8, 4, 2, 1))
        positive = (True, not (c or z), not c, not z, not v, not n, n == v, not z and n == v)
        return (value & ~255) | (255 if positive[cond//2] != bool(cond&1) else 0), flags
    if name in ('btst', 'bchg', 'bclr', 'bset'):
        bit = 1 << (d1 & 31)
        out = {'btst': a, 'bchg': a ^ bit, 'bclr': a & ~bit, 'bset': a | bit}[name]
        return out, (flags & ~4) | (0 if a & bit else 4)
    if name in ('addx', 'subx'):
        right = d1 % modulus
        delta = right + extend
        signed_delta = (right if right < sign else right - modulus) + extend
        raw = a + delta if name == 'addx' else a - delta
        exact = signed + signed_delta if name == 'addx' else signed - signed_delta
        out = raw % modulus
        status = 17 * int(raw != out) | 2 * int(not -sign <= exact < sign)
        return value - a + out, status | (8 if out & sign else 0 if out else flags & 4)
    if name.startswith('movem_'):
        return value ^ MASK, flags, 8 if name == 'movem_pair' else 12
    if name.startswith('bf') and name in DYNAMIC:
        op, mode = name.split('_')
        offset = 29 if mode == 'width' else d1
        length = 9 if mode == 'offset' else (d1 & 31) or 32
        shift = 64 - (offset & 31) - length
        ones = (1 << length) - 1
        field = ((a << 32 | a) >> shift) & ones
        if op == 'bfins':
            field = a & ones
        if op in ('bfextu', 'bfexts'):
            out = field - (1 << length) if op == 'bfexts' and field >> (length-1) else field
        elif op == 'bfffo':
            out = offset + length - field.bit_length()
        else:
            mask = ones << shift
            mask = (mask | mask >> 32) & MASK
            insert = field << shift
            out = {'bfchg': a ^ mask, 'bfclr': a & ~mask, 'bfset': a | mask,
                   'bftst': a, 'bfins': (a & ~mask) | insert | insert >> 32}[op]
        return out & MASK, (flags & 16) | (8 if field >> (length-1) else 0 if field else 4)
    if name in EA_LOADS:
        size = width//8
        image = struct.pack('>III', value ^ MASK, value ^ 0x80000000, value ^ MASK)
        update = 4-size if name == 'predec' else size if name == 'advance' else 0
        offset = (int(name[2:]) if name.startswith('ea') else
                  1 << int(name[-1]) if name.startswith(('brief', 'full')) else
                  update if name == 'predec' else 0)
        out = int.from_bytes(image[offset:offset+size], 'big')
        return value-a+out, (flags & 16) | (8 if out & sign else 4 if not out else 0), update
    if name.startswith('odd'):
        image = struct.pack('>II', a ^ MASK, a ^ 0x80000000)
        out = struct.unpack_from('>I', image, int(name[-1]))[0]
        return out, (flags & 16) | (8 if out & sign else 4 if not out else 0), 0
    if name in MEM:
        if name in ('index', 'full'):
            name = 'disp'
        out = {'load': a ^ MASK, 'post': a ^ MASK, 'disp': a ^ 0x80000000, 'store': a}[name]
        return out, (flags & 16) | (8 if out & sign else 4 if not out else 0), 4 if name == 'post' else 0
    if name == 'ext':
        return signed & MASK, (flags & 16) | (8 if signed < 0 else 4 if not signed else 0)
    if name.startswith(SHIFTS):
        op = name[:-3] if name.endswith('reg') else name[:-1]
        count = d1 & 63 if name.endswith('reg') else int(name[-1])
        carry = extend if op.startswith('rox') else 0
        raw, overflow = a, 0
        for _ in range(count):
            left = op.endswith('l')
            carry = (raw >> (width-1)) if left else (raw & 1)
            low = extend if op.startswith('rox') else carry if op.startswith('ro') else 0
            if op == 'asr':
                low = int(bool(raw & sign))
            new = ((raw << 1 | low) % modulus) if left else ((raw >> 1) | low*sign)
            overflow |= int(op == 'asl' and bool((raw ^ new) & sign))
            if op not in ('rol', 'ror'):
                extend = carry
            raw = new
        status = (extend << 4) | (overflow << 1) | carry
    elif name.startswith('bf'):
        op, start, length = name.split('_')
        field = [1 << (31 - (i % 32)) for i in range(int(start), int(start)+int(length))]
        mask = sum(field)
        out = {'bfchg': a ^ mask, 'bfset': a | mask, 'bfclr': a & ~mask, 'bftst': a}[op]
        return out, (flags & 16) | (8 if a & field[0] else 0 if a & mask else 4)
    elif name[:4] in ('mulu', 'muls', 'divu', 'divs'):
        name, _, imm = name.partition('_')
        d = int(imm or 7)
        if name.endswith('s') and d >= sign:
            d -= modulus
        n = signed if name.endswith('s') else a
        raw = n*d if name.startswith('mul') else (abs(n)//abs(d))*(-1 if (n < 0) != (d < 0) else 1)
        overflow = not (-sign <= raw < sign if name.endswith('s') else 0 <= raw < modulus)
        status = (flags & 16) | (int(overflow) << 1)
    elif name in ('add', 'sub', 'cmp', 'neg', 'negx'):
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
    if math.isinf(a) or math.isinf(b):
        result = {'fadd': lambda: a+b, 'fsub': lambda: a-b,
                  'fmul': lambda: a*b, 'fdiv': lambda: a/b}[name]()
        return bits(result), (bits(result)>>63)<<27 | (0x2000000 if math.isinf(result) else 0x4000000)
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
                pairs += [(math.inf, -1.), (-math.inf, 2.), (1., math.inf), (-1., math.inf)]
                if name != 'fdiv':
                    pairs += [(0., 0.), (-0., 0.), (0., -0.), (-0., -0.)]
                for _ in range(count):
                    pairs.append((operand(rng), operand(rng)))
                # Exercise ties and their neighbours at several binades.
                if name in ('fadd', 'fsub'):
                    for power in (-900, -52, 0, 52, 900):
                        for sign in (-1, 1):
                            a = math.ldexp(sign, power)
                            half = math.ulp(a)/2
                            for b in (math.nextafter(half, 0), half, math.nextafter(half, math.inf)):
                                pairs.extend([(a, b), (a, -b)])
                for x, y in pairs:
                    yield (idx, 0x80 | mode << 4, 0, bits(x), bits(y)), floating(name, mode, x, y)
        else:
            sign = 1 << (width - 1)
            edges = [0, 1, 2, sign-2, sign-1, sign, sign+1, sign*2-2, sign*2-1, MASK]
            if name in DYNAMIC:
                operands = edges if name in ('addx', 'subx') else range(64)
                for i, d1 in enumerate(operands):
                    for flags in range(32):
                        a = edges[(i + flags) % len(edges)]
                        yield (idx, a, flags, d1, 0), integer(name, width, a, flags, d1)
            for a in edges:
                for flags in range(32):
                    yield (idx, a, flags, 0, 0), integer(name, width, a, flags)
            for _ in range(count):
                a, flags = rng.getrandbits(32), rng.randrange(32)
                d1 = rng.getrandbits(32) if name in DYNAMIC else 0
                yield (idx, a, flags, d1, 0), integer(name, width, a, flags, d1)


def reproducer(args):
    """An independent sequence is enough to replay a corpus mismatch."""
    idx, value, flags, x, y = args
    name, width = KEYS[idx]
    if width == 64:
        a, b = struct.unpack('>dd', struct.pack('>QQ', x, y))
        expected = floating(name, (value >> 4) & 3, a, b)
    else:
        expected = integer(name, width, value, flags, x)
    return args, expected


def reduce_failure(args, runner):
    # First discard every other case. For integers, greedily remove input
    # bits, retaining only candidates which still fail.
    case = reproducer(args)
    if runner([case]) == [case[1]]:
        return None
    if KEYS[args[0]][1] == 64:
        # Keep exponents and signs in the domain of the rational oracle.
        fields = [(3, 52), (4, 52)]
    else:
        fields = [(2, 5), (1, 32), (3, 32)]
    for field, bits in fields:
        for bit in reversed(range(bits)):
            if args[field] & (1 << bit):
                trial = list(args)
                trial[field] ^= 1 << bit
                case = reproducer(tuple(trial))
                if runner([case]) != [case[1]]:
                    args = case[0]
    return args


def compare(label, cases, runner):
    actual = runner(cases)
    if len(actual) != len(cases):
        raise SystemExit(f'{label} returned {len(actual)} of {len(cases)} results')
    failures = {}
    for (args, expected), got in zip(cases, actual):
        if got != expected:
            key = KEYS[args[0]]
            if key not in failures:
                print(label, key, 'inputs', *(hex(v) for v in args[1:]),
                      'expected', *map(hex, expected), 'got', *map(hex, got))
                reduced = reduce_failure(args, runner)
                if reduced is None:
                    print('Mismatch depends on earlier cases. Replay the full seed.')
                else:
                    print('Replay with --case', *map(hex, reduced), 'words',
                          *(f'{word:04x}' for word in OPS[key]))
            failures[key] = failures.get(key, 0) + 1
    print(f'{label} {len(cases)-sum(failures.values())}/{len(cases)} passed', end='')
    print(f' {failures}' if failures else '')
    return not failures


def native(path, cases):
    data = ''.join(' '.join(f'{v:x}' for v in args)+'\n' for args, _ in cases)
    proc = subprocess.run([path, '--differential'], input=data, text=True, stdout=subprocess.PIPE, check=True)
    return [tuple(int(x, 16) for x in row.split()) for row in proc.stdout.splitlines()]


def musashi(cases):
    """Run the common integer subset on machine68k's Musashi 68040."""
    import machine68k
    machine = machine68k.Machine(machine68k.CPUType.M68040, 64)
    cpu, mem = machine.cpu, machine.mem
    start, scratch = 0x1000, 0x2000
    previous = None
    results = []
    try:
        for (idx, value, flags, x, _), _expected in cases:
            name, width = KEYS[idx]
            if width == 64:
                raise ValueError('Musashi comparison requires integer cases')
            words = OPS[KEYS[idx]]
            if previous != idx:
                mem.w_block(start, struct.pack(f'>{len(words)}H', *words))
                previous = idx
            cpu.w_sr(0x2700 | flags)
            cpu.w_pc(start)
            cpu.w_reg(0, value)
            cpu.w_reg(1, x & MASK)
            if name in MEM:
                cpu.w_reg(8, scratch)
                mem.w_block(scratch, struct.pack('>III', value ^ MASK, value ^ 0x80000000, value ^ MASK))
            end = start + len(words)*2
            for _ in words:
                cpu.execute(1)
                if cpu.r_pc() == end:
                    break
                if not start < cpu.r_pc() < end:
                    raise RuntimeError(f'Musashi {name} left code at {cpu.r_pc():08x}')
            else:
                raise RuntimeError(f'Musashi {name} stalled')
            state = cpu.r_reg(0), cpu.r_sr() & 31
            if name in MEM:
                state += (cpu.r_reg(8)-scratch,)
            results.append(state)
    finally:
        machine.cleanup()
    return results


def copperline(app, rom, cases):
    # Fit code, results and Workbench in the 16 MiB guest. The
    # 4-byte aligned hunk is rebuilt independently for each batch.
    return [result for i in range(0, len(cases), 190000)
            for result in copper_batch(app, rom, cases[i:i+190000])]


def copper_batch(app, rom, cases):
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
                if KEYS[idx][0] in DYNAMIC:
                    lines.append(f' move.l #${x:08x},d1')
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
    cli.add_argument('--case', nargs=5, type=lambda s: int(s, 0),
                     metavar=('ID', 'D0', 'CCR', 'D1_OR_FP0', 'FP1'), help='replay a single reported case')
    cli.add_argument('--musashi', action='store_true', help='compare integer cases against machine68k (68040)')
    cli.add_argument('--fp-only', action='store_true')
    cli.add_argument('--seed', type=int, default=68060)
    cli.add_argument('--rom', type=Path, help='also run Copperline with this local Kickstart ROM')
    cli.add_argument('--app', type=Path,
                     default=Path('/Applications/Copperline.app/Contents/MacOS/copperline'))
    args = cli.parse_args()
    if args.generate:
        for i, words in enumerate(OPS.values()):
            name, width = KEYS[i]
            kind = 'FP' if width == 64 else 'MEM' if name in MEM else 'REG'
            prefix = 'mmu_diff' if kind == 'MEM' else 'diff'
            print(f'OP({prefix}_{i}, {kind},', ', '.join(map(hex, words))+')')
    elif args.native or args.rom or args.musashi:
        cases = [reproducer(tuple(args.case))] if args.case else list(corpus(args.seed, 512))
        if args.fp_only:
            cases = [case for case in cases if KEYS[case[0][0]][1]==64]
            if not cases:
                cli.error('case is outside the floating-point corpus')
        print(f'Differential seed={args.seed}, {len({case[0][0] for case in cases})} instruction sequences')
        ok = True
        if args.native:
            ok &= compare('Emu68', cases, lambda batch: native(args.native, batch))
        if args.rom:
            ok &= compare('Copperline', cases, lambda batch: copperline(args.app, args.rom, batch))
        if args.musashi:
            shared = [case for case in cases if KEYS[case[0][0]][1] != 64]
            if not shared:
                cli.error('Musashi requires integer cases')
            ok &= compare('Musashi', shared, musashi)
        sys.exit(not ok)
    else:
        cli.error('choose a runner')
