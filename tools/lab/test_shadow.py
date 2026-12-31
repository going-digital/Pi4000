# SPDX-License-Identifier: MIT
import struct
import unittest

from shadow import decode


class Shadow(unittest.TestCase):
    def setUp(self):
        self.words = [0, 100000000, 262144, 512, 3076]
        for page in (1, 2):
            for run in (1, 100, 3):
                self.words.extend(page*run*n for n in (262144, 524288, 786432, 512, 1024))

    def test_medians(self):
        report = decode(struct.pack('!35I', *self.words))
        self.assertEqual(report['median_ns']['4096']['direct_read'], 30)
        self.assertEqual(report['median_ns']['8192']['atc_read'], 180)
        self.assertEqual(report['median_ns']['4096']['flush_refill'], 30)
        self.assertEqual(report['median_ns']['8192']['denied_store'], 120)

    def test_refuse(self):
        for index, value in ((0, 1), (0, 155), (1, 0), (2, 1024), (3, 0),
                             (4, 3075), (34, 0)):
            bad = self.words.copy()
            bad[index] = value
            with self.assertRaises(ValueError):
                decode(struct.pack('!35I', *bad))
        with self.assertRaises(ValueError):
            decode(bytes(139))

    def test_activity(self):
        from unittest.mock import Mock
        from shadow import counters
        c = Mock()
        c.request.return_value = (0, 0, struct.pack('!8I', *range(8)))
        result = counters(c)
        c.request.assert_called_once_with(12, 0, 146)
        self.assertEqual(result['d_fills'], 4)
        self.assertEqual(result['page_flushes'], 7)
        for reply in (None, (0, 0, bytes(31))):
            c.request.return_value = reply
            with self.assertRaises(ValueError):
                counters(c)
