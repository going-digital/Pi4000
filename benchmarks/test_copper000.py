# SPDX-License-Identifier: MIT
import unittest

from copper000 import compare, landmarks


def moves(v,positions):
    return [dict(vpos=str(v),hpos=str(h),op='D3',data='0180') for h in positions]


class Copper(unittest.TestCase):
    def test_contended_pulses(self):
        expected = dict(order='RYC',widths=[122,156,209])
        self.assertTrue(compare(expected,dict(order='RYC',widths=[112,144,192])))
        self.assertFalse(compare(expected,dict(order='RYC',widths=[96,128,160])))
        self.assertFalse(compare(expected,dict(order='RCY',widths=[112,144,192])))

    def test_skip_spacing(self):
        positions = list(range(72,169,16))
        rows = moves(98,positions)
        self.assertEqual(landmarks('copskip2',rows),positions)
        rows[1]['hpos'] = '86'
        with self.assertRaisesRegex(ValueError,'positions'):
            landmarks('copskip2',rows)

    def test_wrapped_blit(self):
        self.assertEqual(landmarks('waitblt5',moves(280,[8])),[280])
        with self.assertRaisesRegex(ValueError,'post-wrap'):
            landmarks('waitblt5',moves(260,[168]))
