# SPDX-License-Identifier: MIT
import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import Mock, patch

import interactive
import run_cm5
import utilities
from bench import JOBS


class UtilityTests(unittest.TestCase):
    def test_table(self):
        self.assertEqual(JOBS[11:], utilities.APPS)
        self.assertEqual(JOBS[7:11], ('sysinfo', 'aibb', 'probes', 'quick'))

    def test_only_selected_files(self):
        with patch('utilities.archive', return_value='test'), \
             patch('utilities.subprocess.check_output', return_value=b'dummy'):
            files = {}
            utilities.stage(files, None, ['xsysinfo'])
            self.assertEqual(set(files), {'P4Lab/xSysInfo', 'Libs/identify.library'})
            utilities.stage(files, None, utilities.APPS)
            self.assertIn('P4Lab/StoneBench', files)
            script = files['P4Lab/RunSpeed'].decode()
            self.assertIn('RAM:Fonts/xen/8', script)
            self.assertIn('RAM:MUI/Libs/muimaster.library', script)
            self.assertEqual(script.splitlines()[-1], 'SYS:P4Lab/SysSpeed')

    def test_report_chunks(self):
        c = Mock()
        c.request.side_effect = [(0, 0, b'x'*1024), (0, 0, b'end')]
        with TemporaryDirectory() as folder:
            self.assertEqual(interactive.stone_report(c, Path(folder)), 1027)
            self.assertTrue((Path(folder)/'StoneBench.txt').read_bytes().endswith(b'end'))
            self.assertEqual(c.request.call_args.args[1], 1024)

    def test_utility_selection(self):
        with patch.object(sys, 'argv', ['run_cm5', '--host', 'test', '--country', 'GB',
                                       '--output', 'test', '--ram512', '--app-cache', 'files',
                                       '--apps-only', *utilities.APPS]), \
             patch.object(run_cm5, 'execute', return_value=True) as execute:
            with self.assertRaises(SystemExit) as result:
                run_cm5.main()
        self.assertEqual(result.exception.code, 0)
        args = execute.call_args.args[0]
        self.assertTrue(args.ram512 and args.hybrid)
        self.assertEqual(list(run_cm5.schedule(args, None, {})), [])

    @patch('interactive.time.sleep')
    def test_input(self, sleep):
        c = Mock()
        interactive.command(c, 'amiga 0x10')
        self.assertEqual([call.kwargs['buttons'] for call in c.event.call_args_list],
                         [0x67, 0x10, 0x90, 0xe7])
        c.reset_mock()
        interactive.command(c, 'drag 30 40 2')
        self.assertEqual(c.event.call_args_list[1].args, (2, 30, 40, 2))
        self.assertEqual(c.event.call_args.args, (2,))
