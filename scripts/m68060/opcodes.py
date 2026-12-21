# SPDX-License-Identifier: MPL-2.0
"""Audit primary decode and fetch lengths. A primary may need extension checks."""
from collections import Counter
from pathlib import Path
import sys

try:
    import capstone as cs
except ImportError:
    cs = None


def classify(op, words):
    if op >> 12 == 10:
        return 'line-A'
    if op >= 0xf000:
        if 0xf200 <= op < 0xf380:
            return 'FPU/extension'
        if op & 0xff18 == 0xf400:
            return 'illegal'
        if (op & 0xff00 == 0xf400 or op & 0xffe0 == 0xf500 or op & 0xffb8 == 0xf588):
            return 'cache/MMU'
        if 0xf600 <= op < 0xf628:
            return 'MOVE16'
        return 'line-F/illegal'
    if 0x1000 <= op < 0x4000:
        src, dst = op & 63, (op >> 6 & 7)*8 + (op >> 9 & 7)
        if src >= 61 or dst >= 58 or (op < 0x2000 and (src//8 == 1 or dst//8 == 1)):
            assert words == 1
            return 'illegal'
    if not words or op == 0x4afc or op & 0xf100 == 0x7100:
        return 'illegal'
    if (op & 0xf138 == 0x0108 or op in (0xcfc, 0xefc) or
            op & 0xffc0 in (0xc0, 0x2c0, 0x4c0)):
        return 'ISP'
    if (op in (0x7c, 0x27c, 0xa7c, 0x4e70, 0x4e72, 0x4e73, 0x4e7a, 0x4e7b)
            or op & 0xfff0 == 0x4e60 or op & 0xffc0 in (0x40c0, 0x46c0)
            or op & 0xff00 == 0xe00 and op & 0xc0 != 0xc0):
        return 'privileged'
    if op & 0xff80 == 0x4c00 or op & 0xffc0 in (0xac0, 0xcc0, 0xec0):
        return 'width/alignment'
    return 'integer'


data = Path(sys.argv[1]).read_bytes()
assert len(data) == 5*65536
classes = Counter(classify(op, data[op]) for op in range(65536))
print('65536 primary words, five extension patterns', dict(classes))
if not cs:
    print('Skipping independent disassembly (optional Python capstone)')
    sys.exit()
decoder = cs.Cs(cs.CS_ARCH_M68K, cs.CS_MODE_BIG_ENDIAN | cs.CS_MODE_M68K_060)
checked = 0
# Capstone accepts other coprocessor IDs and rejects some 060-specific
# forms. Check F-line separately in decode.c. FFFF is a reserved full EA.
for i, pattern in enumerate((0, 0x133, 0x122, 0x8000)):
    suffix = pattern.to_bytes(2, 'big')*15
    for op in range(0xf000):
        insn = next(decoder.disasm_lite(op.to_bytes(2, 'big')+suffix, 0, 1), None)
        if not insn or insn[2] == 'dc.w':
            continue
        size = insn[1]
        # Capstone 5 consumes a spurious word for predecrement SBCD
        # and treats the immediate byte in dynamic BTST as a long.
        if op & 0xf1f8 == 0x8108:
            size = 2
        if op & 0xf1ff == 0x013c:
            size = 4
        assert data[i*65536+op]*2 == size, (hex(op), hex(pattern), insn)
        checked += 1
print(f'{checked} independent integer length comparisons passed (Capstone {cs.__version__})')
