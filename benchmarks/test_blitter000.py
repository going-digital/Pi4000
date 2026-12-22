# SPDX-License-Identifier: MIT
import unittest

from blitter000 import check_photos, expected_dma


class Blitter(unittest.TestCase):
    def test_channel_counts(self):
        self.assertEqual(expected_dma('bbusy0'),{})
        self.assertEqual(expected_dma('bbusy9f'),{'0074':590,'0000':590})
        self.assertEqual(expected_dma('irqtim3'),{'0070':315,'0000':315})

    def test_line_channels(self):
        self.assertEqual(expected_dma('bbusy9l'),{})
        self.assertEqual(expected_dma('bbusy13l'),{'0072':210})
        self.assertEqual(expected_dma('bbusy7l'),{'0072':210,'0070':210,'0000':210})

    def test_strict_and_new_differences(self):
        row = dict(match=False,observed=['R','R','GR','G','G'])
        with self.assertRaises(ValueError):
            check_photos({'bltint6':row},True)
        with self.assertRaises(ValueError):
            check_photos({'bltint5':row},False)
        row['observed'] = ['R']*5
        with self.assertRaises(ValueError):
            check_photos({'bltint6':row},False)
        check_photos({'bltint6':dict(match=True)},True)
