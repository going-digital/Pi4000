# SPDX-License-Identifier: MPL-2.0
"""Count generated A64 instructions on the native harness's normal orbit path."""
from collections import Counter
from pathlib import Path
import re
import struct
import sys

from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM


def analyse(path):
    # Inspect the actual generated code. Only unconditional branches are
    # taken in a nonzero, normal, interrupt-free, continuing iteration.
    text = Path(path).read_text().split('_orbit:\n', 1)[1].split('_orbit_base:', 1)[0]
    words = re.findall(r'^\s*\.long (0x[0-9a-fA-F]+)', text, re.M)
    code = b''.join(struct.pack('<I', int(w, 16)) for w in words)
    decoder = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    decoder.detail = True
    ops = {op.address: op for op in decoder.disasm(code, 0)}
    # The harness uses D0 and a limit of 48. Locate CMP W19,#47.
    first = code.find(struct.pack('<I', 0x7100be7f))
    if first not in ops:
        raise ValueError('Missing compact orbit loop')
    pc = first
    counts = Counter()
    seen = set()
    passes = 0
    guarding = False
    while pc not in seen:
        seen.add(pc)
        op = ops[pc]
        m = op.mnemonic
        if op.bytes == ops[first].bytes:
            passes += 1
        if m in ('fmul', 'zip1'):
            guarding = False
        if guarding:
            category = 'validation'
        elif m in ('fmul', 'fmadd', 'fadd', 'fsub', 'fcmp', 'fcvt', 'fcvtn', 'fcvtl'):
            category = 'arithmetic'
        elif m in ('fmov', 'mov', 'umov', 'dup', 'zip1'):
            category = 'transfers'
        else:
            category = 'control'
        counts[category] += 1
        if m == 'cbnz':
            guarding = True  # IRQ/throttle poll immediately precedes input tests
        pc = op.operands[0].imm if m == 'b' else pc + 4
    if pc != first or not counts['arithmetic'] or not counts['validation']:
        raise ValueError('Unrecognised orbit control flow')
    counts['total'] = len(seen)
    return {key: counts[key]/passes for key in
            ('validation', 'arithmetic', 'transfers', 'control', 'total')}


if __name__ == '__main__':
    for name in sys.argv[1:]:
        print(name, analyse(name))
