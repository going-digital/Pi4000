# SPDX-License-Identifier: MIT
"""Offline checks for the single-pass Hybrid lab."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

import interactive
import run_cm5


class HybridTests(unittest.TestCase):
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

    def test_closing_probes(self):
        data = {}
        with tempfile.TemporaryDirectory() as tmp, patch('run_cm5.report'), \
             patch('cpu_check.stats', return_value=dict(dispatches=0, bad_exits=0)), \
             patch('cpu_check.check') as check, patch('run_cm5.run_job') as job:
            dest = Path(tmp)
            c = Mock()
            run_cm5.hybrid_probe(c, dest, data, 'closing')
            job.assert_not_called()
            folder = dest / 'post-app'
            folder.mkdir()
            (folder / 'guest.txt').write_text('saved probe report')
            run_cm5.hybrid_probe(c, dest, data, 'closing', repeat_checks=True)
            job.assert_called_once_with(c, 'probes', folder)
            check.assert_called_once_with('saved probe report', 'hybrid')
            self.assertIn('probes', data['closing'])
            check.side_effect = ValueError('bad CPU')
            with self.assertRaises(ValueError):
                run_cm5.hybrid_probe(c, dest, data, 'closing', repeat_checks=True)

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
            for args in ([], ['ON']):
                result = subprocess.run([sys.executable, Path(__file__).with_name('embed_adf.py'),
                                         disk, target, *args], capture_output=True)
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
