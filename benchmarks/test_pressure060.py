"""Offline checks for the Mac and CM5 measurement paths."""
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import cm5_storage
import jit060
import pressure060 as meter


def sample(count=1, largest=80):
    fields = [100, largest, 200, 150, 1, count, 2, 3, 4, 5, 6, 7, 65535]
    return ' '.join(f'{v:08x}' for v in fields)+f' asl.library={count:08x}'


class Measurements(unittest.TestCase):
    def test_snapshot(self):
        self.assertEqual(meter.snapshot(sample())['chip_outside_largest'], 20)
        for bad in ('', sample(1, 101), sample()+' asl.library=00000001',
                    sample()[:-1], sample().split(' asl')[0], sample()[:-1]+'2'):
            with self.assertRaises(ValueError):
                meter.snapshot(bad)

    @patch('workloads060.verify', return_value=[])
    def test_rounds(self, verify):
        files = {f'{key}-{i}': sample(i, 80-i)
                 for key in ('clean', 'pre', 'post') for i in (1, 2)}
        files['err-1'] = files['err-2'] = 'Error: timed 8 gametics in 11 realtics (25 fps)'
        report = meter.analyze(files, 2, 8, False)
        self.assertFalse(report['errors'])
        last = report['rounds'][-1]
        self.assertEqual(last['since_first']['chip_max'], -1)
        self.assertEqual(last['opens_since_first'], {'asl.library': 1})
        for value in ('pending', "Can't allocate dbuffer information", '0',
                      files['err-1']+'\n'+files['err-1']):
            files['err-2'] = value
            self.assertTrue(meter.analyze(files, 2, 8, False)['errors'])

    def test_retained_resources(self):
        base = meter.snapshot(sample())
        row = dict(pre=base, clean=base.copy())
        self.assertFalse(meter.resource_errors('doom-2', row, base))
        row['clean'] = dict(meter.snapshot(sample(2)), fast=base['fast']-40)
        errors = meter.resource_errors('doom-2', row, base)
        self.assertEqual(len(errors), 2)
        self.assertIn('40 Fast bytes', errors[0])
        self.assertIn('ASL', errors[1])

    @patch('cm5_storage.subprocess.run')
    def test_launcher(self, assemble):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)/'PBTrial'
            cm5_storage.prepare(root, 7)
            self.assertIn('-DBOARD=1', assemble.call_args.args[0])
            paths = set()
            for i in range(1, 8):
                script = (root/f'Loop{i}').read_text()
                self.assertEqual(script.count('SYS:PBTrial/Child '), 5)
                self.assertIn(f'Child >SYS:PBTrial/doom-{i}.log SYS:PBTrial/Guard ADoom1.4.1 ', script)
                self.assertIn('Guard ADoom1.4.1 -waddir SYS:Bench/doom/ -native', script)
                self.assertEqual(script.count('SYS:PBTrial/Guard '), 4)
                self.assertIn('Child SYS:PBTrial/Guard Rift.exe', script)
                self.assertIn('Child Starstruck-Final.exe', script)
                for name in cm5_storage.suite.BATCH:
                    tag = f'{name}-{i}'
                    markers = (f'pre-{tag}.txt', f'clean-{tag}.txt', f'pb-start-{tag} ',
                               f'pb-end-{tag} ', f'post-{tag}.txt')
                    positions = [script.index(x) for x in markers]
                    self.assertEqual(positions, sorted(positions))
                    paths.update(m for m in markers if m.endswith('.txt'))
            self.assertEqual(len(paths), 105)

    def test_board(self):
        with tempfile.TemporaryDirectory() as tmp:
            for name in cm5_storage.suite.BATCH:
                for phase in ('pre', 'clean', 'post'):
                    path = Path(tmp)/f'{phase}-{name}-1.txt'
                    path.write_text(sample(2 if phase == 'post' else 1))
            rows = list(cm5_storage.memory(Path(tmp), 1))
            self.assertEqual(rows[-1]['opens_change'], {'asl.library': 1})
            with self.assertRaises(FileNotFoundError):
                list(cm5_storage.memory(Path(tmp), 2))

    def test_profile(self):
        p = dict(dispatch=4, publish=2, attempts=4, primary=2, secondary=1,
                 overflow=0, misses=1, blocked=0, ns=30, code_bytes=50, displaced=1,
                 cycles=3, frames=2, reports='ok')
        p['frame.ppm'] = 'ok'
        jit060.validate('chain', p)
        with self.assertRaises(ValueError):
            jit060.validate('chain', dict(p, misses=2))
        with self.assertRaises(ValueError):
            jit060.compare({'chain': [p], 'direct': [dict(p, reports='bad')]})


if __name__ == '__main__':
    unittest.main()
