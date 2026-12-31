# SPDX-License-Identifier: MIT
"""Prove that the comparator rejects each failure type using disposable copies."""
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory

runner, source = sys.argv[1:]
original = Path(source).read_bytes()
# First NOP record. Each block starts with a little-endian size and magic.
state = struct.pack('<I', 0x01234567)
final = original.index(state, original.index(state)+4)+4
transactions = original.index(struct.pack('<I', 0x456789AB), final)+4
# 8 D, 7 A, USP, SSP, SR and PC precede the two prefetch words.
with TemporaryDirectory() as tmp:
    path = Path(tmp)/'negative.json.bin'
    for field, offset in [('state', final), ('queue', final+19*4),
                          ('clocks', transactions), ('bus', transactions+8+1+4)]:
        data = bytearray(original)
        data[offset] ^= 1
        path.write_bytes(data)
        proc = subprocess.run([runner, path], capture_output=True, text=True)
        header, row = proc.stdout.splitlines()
        counts = dict(zip(header.split(','), row.split(',')))
        if proc.returncode != 1 or counts['failed'] != '1' or counts[field] != '1':
            raise SystemExit(f'{field} negative control failed: {proc.stdout} {proc.stderr}')
    path.write_bytes(original[:-1])
    if subprocess.run([runner, path], capture_output=True).returncode != 2:
        raise SystemExit('truncated corpus accepted')
print('Five comparator negative controls passed')
