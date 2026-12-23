# SPDX-License-Identifier: MIT
"""Embed the locally prepared State of the Art disk in a private lab image."""
import hashlib
from pathlib import Path
import sys

if __name__ == '__main__':
    data = Path(sys.argv[1]).read_bytes()
    if len(data) != 901120 or hashlib.sha256(data).hexdigest() != (
        '6eb968f6b97f22ed49322d99f7b142242fea458f82fcb91eff40ba52e6b4d703'
    ):
        raise SystemExit('Expected the write-protected state.adf from benchmarks/suite.py')
    with Path(sys.argv[2]).open('w') as f:
        f.write('static const uint8_t demo_disk[] = {\n')
        for i in range(0, len(data), 64):
            f.write(','.join(map(str, data[i:i+64])) + ',\n')
        f.write('};\n')
