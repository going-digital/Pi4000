# SPDX-License-Identifier: MIT
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from blitter000 import check_photos, expected_dma, timing_photo, timing_raster


class Blitter(unittest.TestCase):
    def test_timing_bars(self):
        from PIL import Image
        photo = Image.new('RGB', (1024, 768))
        guest = Image.new('RGB', (800, 572))
        white = (255, 255, 255)
        expected = []
        for planes in range(7):
            y = 100 + 90 * planes
            for k in range(20):
                x = 80 + 40 * k
                photo.paste(white, (x, y, x + 20, y + 2))
            for j in range(15):
                top = y + 5 * (j + 1)
                row = 76 + 64 * planes + 4 * j
                start = j % 3
                end = start + 9 + planes
                expected.append([start, end])
                photo.paste(white, (80 + start*10, top, 80 + end*10, top + 2))
                guest.paste(white, (88 + start*8, row, 88 + end*8, row + 1))
        with TemporaryDirectory() as folder:
            path = Path(folder) / 'timing.png'
            photo.save(path)
            self.assertEqual(timing_photo(path), expected)
            photo.paste((0, 0, 0), (80, 100, 100, 102))
            photo.save(path)
            with self.assertRaises(ValueError):
                timing_photo(path)
        self.assertEqual(timing_raster(guest), expected)
        for x in (88, 100):
            broken = guest.copy()
            broken.putpixel((x, 76), (0, 0, 0))
            with self.assertRaises(ValueError):
                timing_raster(broken)

    def test_interrupt_timing_gate(self):
        check_photos({'irqtim0': dict(end_delta_cck=[0]*105)})
        for values in ([0]*104, [0]*104+[None], [0]*104+[1]):
            with self.assertRaises(ValueError):
                check_photos({'irqtim0': dict(end_delta_cck=values)})

    def test_channel_counts(self):
        self.assertEqual(expected_dma('bbusy0'),{})
        self.assertEqual(expected_dma('bbusy9f'),{'0074':590,'0000':590})
        self.assertEqual(expected_dma('irqtim3'),{'0070':315,'0000':315})

    def test_line_channels(self):
        self.assertEqual(expected_dma('bbusy9l'),{})
        self.assertEqual(expected_dma('bbusy13l'),{'0072':210})
        self.assertEqual(expected_dma('bbusy7l'),{'0072':210,'0070':210,'0000':210})

    def test_reject_previous_bltint6_pattern(self):
        row = dict(match=False,observed=['R','R','GR','G','G'])
        with self.assertRaises(ValueError):
            check_photos({'bltint6':row})
        with self.assertRaises(ValueError):
            check_photos({'bltint5':row})
        check_photos({'bltint6':dict(match=True)})
