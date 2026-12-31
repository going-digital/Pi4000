# SPDX-License-Identifier: MPL-2.0
"""Construct exact register chains with one injectable division per trace."""
from fractions import Fraction
from random import Random

rng = Random(68060)
for i in range(64):
    regs = list(map(Fraction, [1, 2, 3, 4, 5, 0.25, 2, 4]))
    words = []
    for step in range(16):
        while True:
            dst = rng.randrange(5)
            if step == i % 16:
                src, op, value = 6, 0x20, regs[dst]/2
            else:
                a = regs[dst]
                src, op, value = rng.choice([
                    (5, 0x22, a+regs[5]), (5, 0x28, a-regs[5]),
                    (7, 0x23, a*4), (7, 0x20, a/4), (7, 4, Fraction(2))])
            if value and float(value) == value:
                break
        regs[dst] = value
        words.append(hex(src << 10 | dst << 7 | op))
    print(f'CHAIN(spec_{i}, {", ".join(words)})')
