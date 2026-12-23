# SPDX-License-Identifier: MIT
"""Offline checks for the single-pass Hybrid lab."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

import interactive
import run_cm5


class HybridTests(unittest.TestCase):
    def test_ram512(self):
        def encode(values):
            return struct.pack('!10I', *(m << 20 for m in values))

        values = [16, 198, 214, 32, 246, 128, 376, 398, 414, 64]
        self.assertEqual(run_cm5.check_ram512(encode(values))['ram_size'], 198 << 20)
        with self.assertRaises(ValueError):
            run_cm5.check_ram512(bytes(39))
        for i, invalid in [(1, 199), (3, 34), (4, 244), (5, 132), (6, 399),
                           (7, 416), (8, 512), (9, 66)]:
            case = values.copy()
            case[i] = invalid
            with self.assertRaises(ValueError):
                run_cm5.check_ram512(encode(case))

    def test_one_pass(self):
        with patch.object(sys, 'argv', ['run_cm5', '--host', 'test', '--country', 'GB',
                                       '--output', 'test', '--hybrid', '--interactive']), \
             patch.object(run_cm5, 'execute', return_value=True) as execute:
            with self.assertRaises(SystemExit) as result:
                run_cm5.main()
        self.assertEqual(result.exception.code, 0)
        args = execute.call_args.args[0]
        self.assertEqual(list(run_cm5.schedule(args, None, {})),
                         ['doom', 'silk', 'ocean', 'star', 'rift'])

    @patch('interactive.time.sleep')
    def test_mouse(self, sleep):
        c = Mock()
        interactive.command(c, 'click 460 -240 2')
        calls = c.event.call_args_list
        moves = [call.args[1:] for call in calls[:-2]]
        self.assertEqual([sum(axis) for axis in zip(*moves)], [460, -240])
        self.assertTrue(all(-128 <= v <= 127 for xy in moves for v in xy))
        self.assertEqual(calls[-2].kwargs, {'buttons': 2})
        self.assertEqual(calls[-1].args, (2,))
        for invalid in ('move 5000 0', 'key 128', 'click 1 2 3'):
            with self.assertRaises(ValueError):
                interactive.command(c, invalid)

    def test_disk_identity(self):
        with tempfile.TemporaryDirectory() as path:
            disk = Path(path) / 'wrong.adf'
            disk.write_bytes(bytes(901120))
            target = disk.with_suffix('.h')
            result = subprocess.run([sys.executable, Path(__file__).with_name('embed_adf.py'),
                                     disk, target], capture_output=True)
            self.assertIn(b'Expected the write-protected', result.stderr)
            self.assertNotEqual(result.returncode, 0)
            self.assertFalse(target.exists())

    def test_detached_app(self):
        c = Mock()
        c.stats.return_value = {'temp_mc': 45000, 'throttle': 0}
        ready = (4, 9, 0, 0)
        with tempfile.TemporaryDirectory() as folder, \
             patch('interactive.state', return_value=ready), \
             patch('interactive.time.monotonic', side_effect=[0, 6, 6, 7]), \
             patch('interactive.snapshot', return_value={'file': 'screen-000.png'}), \
             patch('interactive.select.select', return_value=([1], [], [])), \
             patch('interactive.sys.stdin') as stream:
            stream.readline.return_value = 'done\n'
            result = interactive.run(c, 'aibb', Path(folder) / 'aibb')
        self.assertTrue(result['passed'] and result['detached'])
        self.assertEqual(len(result['captures']), 1)
