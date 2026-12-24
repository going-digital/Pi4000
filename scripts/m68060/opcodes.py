# SPDX-License-Identifier: MPL-2.0
"""Audit primary decode and fetch lengths. A primary may need extension checks."""
from collections import Counter
import csv
import hashlib
import json
import os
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
        if op & 0xffd8 == 0xf548:
            return 'illegal'  # 040 PTEST
        return 'line-F/illegal'
    if 0x1000 <= op < 0x4000:
        src, dst = op & 63, (op >> 6 & 7)*8 + (op >> 9 & 7)
        if src >= 61 or dst >= 58 or (op < 0x2000 and (src//8 == 1 or dst//8 == 1)):
            assert words == 1
            return 'illegal'
    if not words or op == 0x4afc or op & 0xf100 == 0x7100:
        return 'illegal'
    ea = op & 63
    if (op & 0xf138 == 0x0108 or op in (0xcfc, 0xefc) or
            (op & 0xffc0 in (0xc0, 0x2c0, 0x4c0) and
             (16 <= ea < 24 or 40 <= ea <= 59))):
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
patterns = (0, 0x133, 0x122, 0x8000, 0xffff)
other = Path(sys.argv[2]).read_bytes()
assert len(other) == len(data)
verified = Counter()
names = {}
if not cs:
    print('Skipping independent disassembly (optional Python capstone)')
else:
    decoder = cs.Cs(cs.CS_ARCH_M68K, cs.CS_MODE_BIG_ENDIAN | cs.CS_MODE_M68K_060)
    checked = 0
    # Capstone accepts other coprocessor IDs and rejects some 060-specific
    # forms. Check F-line separately in decode.c. FFFF is a reserved full EA.
    for i, pattern in enumerate(patterns[:-1]):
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
            verified[op] += 1
            names.setdefault(op, insn[2])
            checked += 1
    print(f'{checked} independent integer length comparisons passed (Capstone {cs.__version__})')


def integer_fixture(op):
    line, ea, size = op >> 12, op & 63, (op >> 6) & 3
    data = ea < 8 or 16 <= ea <= 60
    memory = 16 <= ea <= 57
    if line == 5:
        return memory or ea < 8 or (ea < 16 and size in (1, 2))
    if line == 14:
        return size != 3 or (op < 0xe800 and memory)
    if line in (8, 9, 11, 12, 13):
        if size != 3 and op & 256:
            return memory or (line == 11 and ea < 8)
        return data or (ea < 16 and size != 0 and line in (9, 11, 13))
    return False


def audit(folder):
    """Distinguish primary decode from actual execution evidence."""
    folder.mkdir(parents=True, exist_ok=True)
    totals = Counter()
    differences = Counter()
    digest = 2166136261
    matrix = []
    with (folder/'opcodes.csv').open('w', newline='') as fp:
        writer = csv.writer(fp)
        writer.writerow(['primary', 'class060', 'sample_mnemonic', 'words040', 'words060',
                         'length_diff', 'independent_lengths', 'dispatch060', 'execution_test'])
        for op in range(65536):
            kind = classify(op, data[op])
            a, b = other[op::65536], data[op::65536]
            route = {'line-A': 'vector 10', 'ISP': 'vector 61',
                     'privileged': 'user vector 8', 'cache/MMU': 'user vector 8',
                     'width/alignment': 'conditional vector 61', 'FPU/extension': 'extension/state',
                     'line-F/illegal': 'unresolved F-line', 'illegal': 'illegal candidate'}.get(kind, '')
            move = 0x1000 <= op < 0x4000
            if move and kind == 'illegal':
                route = 'vector 4'
            if a != b:
                differences[kind] += 1
            totals['length_differences'] += a != b
            totals['independently_checked_primaries'] += bool(verified[op])
            fixture = 'not tracked per word'
            if move:
                fixture = 'MOVE'
            elif op >> 12 == 6 or op & 0xf0f8 == 0x50c8 or op & 0xf100 == 0x7000:
                fixture = 'Bcc/BSR' if op >> 12 == 6 else 'DBcc' if op >> 12 == 5 else 'MOVEQ'
            elif (kind in ('line-A', 'ISP') or op & 0xffd8 == 0xf548 or
                  op & 0xffe0 == 0xf500 or op & 0xffb8 == 0xf588 or
                  op in (0x4afc, 0x4e72, 0x4e7a, 0x4e7b)):
                fixture = 'exception entry'
                if kind == 'illegal':
                    route = 'vector 4'
            elif integer_fixture(op):
                fixture = 'integer execution'
                digest = ((digest ^ op) * 16777619) & 0xffffffff
            elif op & 0xf8f8 == 0xe8c0:
                fixture = 'register bitfield'
            elif kind in ('integer', 'illegal', 'line-F/illegal', 'privileged', 'cache/MMU'):
                vector = {'integer': 0, 'illegal': 4, 'line-F/illegal': 11,
                          'privileged': 8, 'cache/MMU': 8}[kind]
                fixture = 'extended integer' if not vector else 'exception matrix'
                matrix.append((op, vector))
                if vector:
                    route = f'vector {vector}'
            totals[fixture] += 1
            writer.writerow([f'{op:04x}', kind, names.get(op, ''), ' '.join(map(str, a)),
                             ' '.join(map(str, b)), int(a != b), verified[op], route,
                             fixture])
    assert Counter(v for op, v in matrix) == {0: 7022, 4: 7470, 8: 442, 11: 3352}
    # Pin primary membership and vector assignments, so a decoder
    # change cannot silently swap two cases with the same totals.
    cases = ''.join(f'{{0x{op:04x},{v}}},\n' for op, v in matrix)
    assert hashlib.sha256(cases.encode()).hexdigest() == '8066106b8d585409625a3c31d5ecfc0d5dcb378434ccc850fc2b0e613a40b60b'
    (folder/'matrix.inc').write_text(cases)
    assert totals['integer execution'] == 23464 and digest == 0x01467a6d
    assert totals['register bitfield'] == 64
    assert totals['exception entry'] == 4506
    assert sum(totals[key] for key in ('MOVEQ', 'Bcc/BSR', 'DBcc'))*32 == 200704
    summary = dict(length_differences_by_class=differences, patterns=[f'{p:04x}' for p in patterns], classes=classes,
                   capstone=cs.__version__ if cs else None, comparisons=sum(verified.values()),
                   **totals)
    (folder/'summary.json').write_text(json.dumps(summary, indent=2)+'\n')
    print(dict(totals))


audit(Path(os.environ.get('M68060_AUDIT') or Path(sys.argv[1]).parent))
