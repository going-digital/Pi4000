# SPDX-License-Identifier: MIT
"""Exercise USB log verification without hardware or guest media."""
import unittest
from timing import audit, within_limits


def records(clock=3546895, cycles=71051):
    hz = 54000000
    previous = 0
    rows = []
    for i in range(1, 101):
        due = cycles * i * hz // clock
        pcm = cycles * i * 48000 // clock
        rows.append([i, hz, due-100000, 500000, due, cycles, pcm-previous,
                     1, 0, 0, pcm % 5760, 5760, 48000, 1600])
        previous = pcm
    return rows


class Timing(unittest.TestCase):
    def test_pal_ntsc_and_ring_wrap(self):
        for clock, cycles in [(3546895, 71051), (3579545, 59500)]:
            self.assertTrue(within_limits(audit(records(clock, cycles), 100, clock)))

    def test_bad_records(self):
        for column, value in [(0, 27), (4, 123), (7, 2), (8, 1), (9, 1), (10, 5760)]:
            with self.subTest(column=column), self.assertRaises(ValueError):
                rows = records()
                rows[50][column] = value
                audit(rows, 100, 3546895)
        rows = records()
        rows[50][10] = rows[49][10]
        with self.assertRaisesRegex(ValueError, 'stalled'):
            audit(rows, 100, 3546895)
        with self.assertRaisesRegex(ValueError, 'expected'):
            audit(rows[:-1], 100, 3546895)

    def test_deadline_drift_and_dropped_samples(self):
        for column, delta in [(2, 100001), (10, 300), (13, 270), (6, -3)]:
            with self.subTest(column=column):
                rows = records()
                for row in rows[50:]:
                    row[column] += delta
                    row[10] %= 5760
                self.assertFalse(within_limits(audit(rows, 100, 3546895)))


if __name__ == '__main__':
    unittest.main()
