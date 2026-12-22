# SPDX-License-Identifier: MIT
import unittest
from paula000 import measure


class Capture(unittest.TestCase):
    def test_comparison(self):
        log='samples=2 cck=148'
        data=bytes(range(8))
        self.assertIsNone(measure(data,log,data)['first_difference'])
        self.assertEqual(measure(data,log,data[:7]+bytes(1))['first_difference'],1)
        for pcm,info,ref in ((bytes(8),log,data),(data,log,data[:4]),
                             (data,'samples=2 cck=310',data)):
            with self.assertRaises(ValueError):
                measure(pcm,info,ref)
