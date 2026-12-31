#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise the WP133 host gates without a controller or real disk."""
import struct
from pathlib import Path
from tempfile import TemporaryDirectory
from nvme_check import ZERO, SCAN, WRITE, VERIFY, RESTORE, pattern, probe


class Board:
    session = 1
    guard = b'g' * 32
    capacity = 10000
    contents = ZERO

    def stats(self):
        return dict(fan_edges=1, temp_mc=40000, throttle=0)

    def request(self, op, action, seed):
        before = bytes.fromhex(self.contents)
        after = {WRITE: run['pattern'], RESTORE: ZERO}.get(action)
        header = struct.pack('!8I', action, self.capacity, 9, 0, 0xffffffff,
                             2048 if after else 0, 42, 0)
        if after:
            self.contents = after
        return action, seed, header + self.guard + before + (bytes.fromhex(after) if after else bytes(32))


with TemporaryDirectory() as tmp:
    path = Path(tmp) / 'results.json'
    run = dict(seed=123456, sectors=10000, results=[], pattern=pattern(123456))
    c = Board()
    probe(c, SCAN, run, path)
    probe(c, WRITE, run, path)
    c.session += 1
    for field, value in [('capacity', 10001), ('guard', bytes(32)),
                         ('guard', b'x' * 32), ('contents', ZERO)]:
        old = getattr(c, field)
        setattr(c, field, value)
        try:
            probe(c, VERIFY, run, path)
        except RuntimeError:
            pass
        else:
            raise AssertionError('Accepted changed ' + field)
        setattr(c, field, old)
    probe(c, VERIFY, run, path)
    probe(c, RESTORE, run, path)
    c.session += 1
    probe(c, SCAN, run, path)
    print('Host capacity, guard and persistence checks passed')
