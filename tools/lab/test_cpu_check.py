#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Offline checks with synthetic inputs only."""
import hashlib
import struct
import unittest

from bench import validate
from cpu_check import check
from cpu_files import short_demo, PROBES


class CpuTrial(unittest.TestCase):
    def test_lump(self):
        demo = bytes([109]) + bytes(8) + bytes([1, 0, 0, 0]) + bytes(4*2134) + b'\x80'
        wad = struct.pack('<4sII', b'IWAD', 1, 12) + struct.pack('<II8s', 28, len(demo), b'DEMO3') + demo
        self.assertEqual(short_demo(wad), (28, hashlib.sha256(demo).digest()))
        for bad in (wad[:-1], wad[:-1]+b'\0', wad.replace(b'DEMO3', b'DEMO2')):
            with self.assertRaises(ValueError):
                short_demo(bad)

    def test_timedemo(self):
        text = 'Error: timed 70 gametics in 490 realtics (5 fps)'
        self.assertEqual(validate('quick', 20, text)['fps'], 5)
        for bad in (text.replace('70', '2134'), text.replace('490', '0'), 'missing'):
            with self.assertRaises(ValueError):
                validate('quick', 20, bad)

    def test_probes(self):
        text = ('TheA1200Info 1.0\nCPU 68060\nMMU translation  on  TC $00008000\n'
                + ''.join(name+' 0\n' for name in (*PROBES, 'child')))
        validate('probes', 0, text)
        check(text, 'mmu')
        for bad in (text.replace('child 0', 'child 20'), text.replace('on  TC', 'off  TC'),
                    text.replace('CheckReady 0', '')):
            with self.assertRaises(ValueError):
                check(bad, 'mmu')


if __name__ == '__main__':
    unittest.main()
