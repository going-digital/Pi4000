# SPDX-License-Identifier: MIT
"""Embed the locally prepared write-protected disk in a private lab image."""
import hashlib
from pathlib import Path
import sys

if __name__ == '__main__':
    data = Path(sys.argv[1]).read_bytes()
    retro = sys.argv[3:4] == ['ON']
    if retro:
        name = 'RetroBench32 1.22 or 1.19'
        expected = {
            'ed7aec7a012e87ea06eebc93ebd8c0866beec9a42791a597fd7619fde3147777',
            '2e98a733b77e7cf39277508554bbc3e108b707caece197facebcc3116d96ae50',
        }
    else:
        name = 'state.adf from benchmarks/suite.py'
        expected = {'6eb968f6b97f22ed49322d99f7b142242fea458f82fcb91eff40ba52e6b4d703'}
    if len(data) != 901120 or hashlib.sha256(data).hexdigest() not in expected:
        raise SystemExit('Expected the write-protected ' + name)
    with Path(sys.argv[2]).open('w') as f:
        f.write('static const uint8_t demo_disk[] = {\n')
        for i in range(0, len(data), 64):
            f.write(','.join(map(str, data[i:i+64])) + ',\n')
        f.write('};\n')
