# SPDX-License-Identifier: MIT
"""Build a reproducible 68k comparison oracle without using the JIT."""
import math
import random
import struct

SEED = 0x68060203
COUNT = 512


def cases():
    rng = random.Random(SEED)
    edges = [0., -0., 1., -1., math.inf, -math.inf, math.nan,
             2.**-1074, -2.**-1074, 2.**-1022, math.nextafter(1., 2.)]
    pairs = [(a, b) for a in edges for b in edges]
    while len(pairs) < COUNT:
        a, b = (math.ldexp(rng.uniform(-1, 1), rng.randrange(-990, 1024))
                for _ in range(2))
        pairs.append((a, rng.choice([b, a, math.nextafter(a, b), -a])))
    return pairs


def expected(a, b):
    outcome = 8 if math.isnan(a) or math.isnan(b) else 1 if a == b else 4 if a < b else 2
    negative = outcome == 4 or (outcome == 1 and math.copysign(1., a) < 0)
    cc = 1 if outcome == 8 else (4 if outcome == 1 else 0) | (8 if negative else 0)
    return cc, sum(1 << cond for cond in range(32) if cond & outcome)


def program():
    # FBcc.w displacement 6 skips the four-byte BCLR on the taken edge.
    # Start with all bits set, clearing only the fallthrough bits.
    lines = [' section compare,code', ' movem.l d2-d7/a2,-(sp)',
             ' fmovem.x fp2-fp3,-(sp)', ' fmove.l fpcr,d6', ' fmove.l fpsr,d5',
             ' moveq #0,d0', ' fmove.l d0,fpcr', ' lea pairs(pc),a2',
             f' move.w #{COUNT-1},d7', 'again:', ' fmove.d (a2)+,fp1',
             ' fmove.d (a2)+,fp2', ' moveq #-1,d2', ' moveq #0,d3']
    for cond in range(32):
        lines += [' fmove.x fp2,fp3', ' fcmp.x fp3,fp1']
        if cond % 3 == 1:
            lines += [' addq.l #1,d3']
        lines += [f' dc.w ${0xf280+cond:04x},6', f' bclr #{cond},d2']
        if not cond:
            lines += [' fmove.l fpsr,d4', ' rol.l #8,d4', ' andi.l #15,d4']
    lines += [' moveq #11,d0', ' cmp.l (a2)+,d4', ' bne fail',
              ' moveq #12,d0', ' cmp.l (a2)+,d2', ' bne fail',
              ' moveq #13,d0', ' cmpi.l #11,d3', ' bne fail',
              ' dbra d7,again', ' moveq #0,d0', ' bra done', 'fail:',
              ' lsl.l #8,d0', ' add.l d0,d0', ' or.l d7,d0', 'done:', ' fmove.l d6,fpcr',
              ' fmove.l d5,fpsr', ' fmovem.x (sp)+,fp2-fp3',
              ' movem.l (sp)+,d2-d7/a2', ' rts', 'pairs:']
    for a, b in cases():
        words = struct.unpack('>4I', struct.pack('>dd', a, b))
        lines.append(' dc.l ' + ','.join(f'${n:08x}' for n in (*words, *expected(a, b))))
    return '\n'.join(lines) + '\n'
