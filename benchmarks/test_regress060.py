"""Report integrity and coverage checks for the Mac regression entry point."""
import json
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import regress060 as runner


class Regression(unittest.TestCase):
    def test_levels(self):
        args = SimpleNamespace(out=Path('out'), fetch=False, rom='r', system='s', libs='l',
                               archive='a', corpus='c', bench='b', soak_from=None)
        plans = []
        for level in runner.LEVELS:
            args.level = level
            names = [name for name, _, _ in runner.plan(args)]
            self.assertEqual(len(names), len(set(names)))
            plans.append(names)
        quick, standard, extended = plans
        self.assertEqual(quick, ['offline', 'native', 'host'])
        self.assertEqual(standard[:len(quick)], quick)
        self.assertEqual(extended, standard+['continuous'])
        self.assertTrue(set(runner.apps060.MEASURED) <= set(standard))
        self.assertIn('kublai-3500', standard)
        self.assertIn('pressure', standard)

    def test_change(self):
        old = dict(status='pass', frame_sha256='a', metrics=dict(x=20, y=0))
        new = dict(status='pass', frame_sha256='b', metrics=dict(x=22, y=3))
        runner.compare(new, old)
        self.assertEqual(new['change_percent'], {'x': 10})
        self.assertFalse(new['same_frame'])

    def test_native(self):
        log = '68040\nFADD x1  0.9 ns/op\n68060\nFADD x1  0.8 ns/op'
        result = runner.measure('native', Path('missing'), log)
        self.assertEqual(result['metrics'], {'68040 FADD x1 ns/op': .9, '68060 FADD x1 ns/op': .8})
        with self.assertRaises(ValueError):
            runner.measure('offline', Path('missing'), 'Ran 0 tests')

    def test_resource_summary(self):
        rows = [dict(clean=dict(fast=f, opens={'asl.library': i})) for i, f in enumerate([91, 82, 89])]
        summary = runner.resources(rows)
        self.assertEqual((summary['fast_min'], summary['fast_change'], summary['asl_peak']), (82, -2, 2))

    def test_recheck_rejects_changed_input(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root/'doom').mkdir()
            (root/'doom/ADoom1.4.1').write_bytes(b'unexpected')
            (root/'manifest.json').write_text(json.dumps({'ADoom1.4.1': {'sha256': 'other'}}))
            with self.assertRaisesRegex(ValueError, 'different soak input'):
                runner.import_soak(root, root/'copy', root)
            self.assertFalse((root/'copy').exists())

    def test_nonzero_is_retained(self):
        with TemporaryDirectory() as tmp:
            args = SimpleNamespace(out=Path(tmp)/'out', level='quick', baseline=None, rom=None,
                                   musashi=False, seed=1, soak_from=None)
            bad = ('bad', [*runner.PY, '-c', 'raise SystemExit(7)'], {})
            good = ('good', [*runner.PY, '-c', 'pass'], {})
            with patch.object(runner, 'plan', return_value=[bad, good]), patch('builtins.print'):
                self.assertEqual(runner.run(args), 1)
            result = json.loads((args.out/'report.json').read_text())
            self.assertEqual(result['status'], 'fail')
            self.assertEqual(result['results']['bad']['exit'], 7)
            self.assertEqual(result['results']['good']['status'], 'pass')


if __name__ == '__main__':
    unittest.main()
