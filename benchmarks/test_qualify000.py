# SPDX-License-Identifier: MIT
"""Synthetic controls for the capture comparator. No machine data required."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

import qualify000


class CaptureTest(unittest.TestCase):
    def test_comparison(self):
        rows = ('op,address,data,vpos,hpos\n'
                'ACK,,0003,0,14\n'
                'W,dff09c,0020,0,98\n'
                'R,dff006,0005,256,5\n')
        with TemporaryDirectory() as tmp:
            host, reference = Path(tmp)/'host.csv', Path(tmp)/'reference.csv'
            host.write_text(rows + 'R,07029c,51cb,256,7\n')
            reference.write_text(rows)
            self.assertEqual(qualify000.compare(host, reference), 3)
            for bad in (rows.replace('256,5', '256,6'),
                        rows.replace('0005', '0004'),
                        rows.partition('R,dff006')[0],
                        rows + 'ACK,,0003,260,14\n'):
                with self.subTest(reference=bad), self.assertRaises(ValueError):
                    reference.write_text(bad)
                    qualify000.compare(host, reference)
