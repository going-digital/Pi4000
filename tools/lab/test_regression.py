# SPDX-License-Identifier: MIT
"""Offline checks for WP202–204. No private ROM, controller key or demo required."""
import math
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

from PIL import Image

import fcmp_cases
import remote_input
import run_cm5
import scenes
import visual
from cpu_files import PROBES


class Regression(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def test_predicates(self):
        # EQ, GT, LT and unordered each select a different set of 16 branches.
        for a, b, cc, word in [(0., -0., 4, 0xaaaaaaaa), (-0., 0., 12, 0xaaaaaaaa),
                               (math.inf, 1, 0, 0xcccccccc), (-2, -1, 8, 0xf0f0f0f0),
                               (math.nan, 0, 1, 0xff00ff00)]:
            self.assertEqual(fcmp_cases.expected(a, b), (cc, word))
        self.assertEqual(len(fcmp_cases.cases()), 512)
        source = fcmp_cases.program()
        self.assertEqual(source, fcmp_cases.program())
        self.assertEqual(source.count(' fcmp.x'), 32)
        self.assertEqual(source.count(' addq.l'), 11)

    def test_assemble(self):
        source = self.root/'fcmp.s'
        source.write_text(fcmp_cases.program())
        for path in [source, Path(__file__).resolve().parents[2]/'tests/cm5_remote_input.s']:
            subprocess.run(['vasmm68k_mot', '-quiet', '-m68060', '-Fhunkexe',
                            '-o', self.root/path.stem, path], check=True)

    def test_probe_results(self):
        text = ('CPU 68060\nMMU translation off TC $00000210\n'
                + ''.join(name + ' 0\n' for name in (*PROBES, 'CheckHybrid', 'child')))
        for suffix in ('', 'CheckFCMP 0\nCheckInput 22\n',
                       'CheckFCMP 0\nCheckInput 0\nCheckInput 0\n'):
            with self.assertRaises(ValueError):
                remote_input.verify(text+suffix)
        remote_input.verify(text+'CheckFCMP 0\nCheckInput 0\n')

    def test_injection(self):
        events = []
        with patch('remote_input.time.sleep'):
            remote_input.inject(Mock(), events)
        self.assertEqual([e[3] for e in events if e[0] == 1], [0x60, 0xe0])
        self.assertEqual([e[3] for e in events if e[0] == 2], [1, 2, 0])
        self.assertEqual([sum(e[i] for e in events if e[0] == 2) for i in (1, 2)], [0, 0])
        self.assertEqual([e[1:] for e in events if e[0] == 3],
                         [(0,3,0), (3,0,1), (1,0,0), (0,1,0), (0,0,0)])

    def test_cleanup(self):
        c = Mock()
        c.stats.return_value = dict(temp_mc=81000)
        with patch('remote_input.state'), self.assertRaises(RuntimeError):
            remote_input.probe(c, self.root)
        self.assertEqual([a.args for a in c.event.call_args_list],
                         [(1,0,0,224), (2,0,0,0), (3,0,0,0)])

    def test_old_firmware(self):
        c = Mock()
        c.wait.return_value = (205, 1999, b'')
        with self.assertRaises(ValueError):
            scenes.arm(c)

    def test_frames(self):
        ref, trial = self.root/'ref', self.root/'trial'
        ref.mkdir()
        trial.mkdir()
        im = Image.new('RGB', (96, 64))
        im.save(ref/'screen-000.png')
        im.save(trial/'screen-001.png')
        self.assertEqual(visual.compare(ref, trial, 0)[0]['verdict'], 'missing')
        self.assertEqual(visual.compare(ref, trial, 1)[0]['verdict'], 'exact')
        im.paste('white', (0,0,16,16))
        im.save(trial/'screen-001.png')
        self.assertEqual(visual.compare(ref, trial, 1)[0]['verdict'], 'review')

    def test_doors(self):
        def series(shift, panel):
            frames = []
            for i in range(140):
                tile = Image.new('L', (160,60), 15*(i-shift)%256)
                if 103 <= i-shift <= 105:
                    for x in range(0,63,2):
                        tile.paste(panel, (x,24,x+1,60))
                        tile.paste(panel+50, (x+1,24,x+2,60))
                frames.append(tile)
            return frames
        good, bad = series(0, 10), series(0, 200)
        for frames, verdict in [(series(2,10), 'match'), (series(-1,200), 'defect'),
                                ([good[0]]*140, 'review')]:
            with patch('visual.tiles', side_effect=[good, bad, frames]):
                self.assertEqual(visual.doors(None, None, None)['verdict'], verdict)

        flat = series(0, 10)
        flat[104].paste(80, (0,24,66,60))
        with patch('visual.tiles', side_effect=[good, bad, flat]):
            self.assertTrue(visual.doors(None, None, None)['lost_wall'])

    def test_cli(self):
        for extra, job in [([], 'silk'), (['--jobs','speed'], 'speed')]:
            argv = ['run_cm5', '--host', 'test', '--country', 'GB', '--output', 'out',
                    '--regression', *extra]
            with patch.object(sys, 'argv', argv), patch('run_cm5.execute', return_value=True) as run:
                with self.assertRaises(SystemExit) as result:
                    run_cm5.main()
                self.assertEqual(result.exception.code, 0)
                args = run.call_args.args[0]
                self.assertTrue(args.hybrid and args.regression)
                self.assertEqual(args.jobs, [job])


if __name__ == '__main__':
    unittest.main()
