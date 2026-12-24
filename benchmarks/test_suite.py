"""Offline tests. Run with python3 -B benchmarks/test_suite.py."""
import csv
import io
from contextlib import redirect_stdout, redirect_stderr
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest

import suite
import copperline
import cm5_storage as storage


def sample(board='CM4', ms=1000, mips=100):
    fields = dict.fromkeys(suite.FIELDS, 1)
    fields.update(ms=ms, frames=50, display_us=12000, mips=mips)
    return board + ' ' + ' '.join(f'{k}={v}' for k, v in fields.items()) + '\n'


class Tests(unittest.TestCase):
    def test_storage(self):
        def mark(tag):
            return f'BENCH pb-{tag}\n'

        write = ''.join(map(mark, storage.START))
        cold = ''.join(map(mark, storage.COLD))
        for i in (1, 2):
            cold += mark(f'start-loop-{i}')
            for job in suite.BATCH:
                cold += mark(f'start-{job}-{i}') + sample('CM5') * 60 + mark(f'end-{job}-{i}')
            cold += mark(f'end-loop-{i}')
        cold += mark('end-suite-1')
        ms, filtered = storage.check(write, cold, 2, 300)
        application = cold[cold.index(mark('start-loop-1')):]
        self.assertEqual(storage.check_soak(application, 2, 300), (ms, filtered))
        for bad in (cold, application.replace('pb-end-doom-1', 'pb-fail-doom-1'),
                    application + 'Exception with vector', application[:-20]):
            with self.assertRaises(ValueError):
                storage.check_soak(bad, 2, 0)
        with self.assertRaises(ValueError):
            storage.check(write, application, 2, 0)
        self.assertEqual(ms, 300000)
        self.assertEqual(len(list(suite.parse(filtered.splitlines(), 0))), 10)
        for bad in (cold.replace('end-cold', 'fail-cold'), cold.replace('end-star', 'fail-star'),
                    cold.replace(sample('CM5') * 60, '', 1), cold.replace(sample('CM5') * 60, sample('CM5')), cold + mark('end-suite-1'),
                    cold.replace('frames=50', 'frames=0'), cold + 'Exception with vector'):
            with self.assertRaises(ValueError):
                storage.check(write, bad, 2, 0)
        with self.assertRaises(ValueError):
            storage.check(write, cold, 2, 301)
        with self.assertRaises(ValueError):
            storage.check('', cold, 2, 0)

    def test_storage_output(self):
        script = suite.guest_script(suite.BATCH, 1, output=storage.PREFIX, first=7)
        self.assertIn('CD SYS:Bench/doom', script)
        self.assertIn('SYS:PBTrial/doom-7.txt', script)
        self.assertNotIn('>SYS:Bench/', script)
        self.assertNotIn('-1.txt', script)

    def test_archive_rejects_changes(self):
        with TemporaryDirectory() as tmp:
            path = Path(tmp) / 'SysInfo.lha'
            path.write_bytes(b'invalid')
            with self.assertRaises(ValueError):
                suite.archive(path.parent, 'sysinfo', True)

    def test_script(self):
        script = suite.guest_script(suite.BATCH, 3)
        for event in ('start', 'end', 'fail'):
            self.assertEqual(script.count('pb-' + event), 15)
        self.assertIn('doom-3.txt', script)
        self.assertNotIn('WHDLoad', script)

    def test_doom_capture(self):
        command = suite.guest_script(['doom'], 1)
        self.assertIn('-screenmode 0x00021000 -forcedemo', command)
        self.assertIn('Type >SYS:Bench/doom-1.txt RAM:PB-Doom.err', command)
        self.assertNotIn('-nodraw', command)
        self.assertNotIn('-noblit', command)
        with TemporaryDirectory() as tmp:
            p = Path(tmp)/'ADoom'
            p.write_bytes(b'wrong release')
            with self.assertRaises(ValueError):
                suite.capture_doom_errors(p)
            self.assertEqual(p.read_bytes(), b'wrong release')
        score = 'Error: timed 2134 gametics in 1067 realtics (70.0 fps)\r\n'
        self.assertEqual(suite.doom_score(score), 1067)
        for bad in (score + score, 'pending', score.replace('1067','0'), score.replace('2134','10')):
            self.assertIsNone(suite.doom_score(bad))

    def test_copperline(self):
        script = suite.guest_script(suite.BATCH, 1)
        markers = []
        for name in suite.BATCH:
            event = 'fail' if name in ('star', 'doom') else 'end'
            markers.extend([f'pb-start-{name}-1',f'pb-{event}-{name}-1'])
        with TemporaryDirectory() as tmp:
            out = Path(tmp)
            self.assertEqual(copperline.validate('flow',script,markers,out)['launches'], 5)
            with self.assertRaises(ValueError):
                copperline.validate('flow',script,markers[:-1],out)
            with self.assertRaises(ValueError):
                copperline.validate('flow',script,markers + markers,out)
            script = suite.guest_script(['doom'], 1)
            actual = ['pb-start-doom-1','pb-end-doom-1']
            (out/'doom-1.txt').write_text('Error: timed 2134 gametics in 1067 realtics')
            (out/'doom-1.log').write_text('Playing demo demo3.lmp.\nResolution: 320 x 200\n'
                                          'Screen Mode $00021000\nTotal number of frames = 2155\n')
            result = copperline.validate('doom',script,actual,out)
            self.assertEqual(result['copperline_only'][0]['fps'], 70)
            with self.assertRaises(ValueError):
                copperline.validate('doom',script,actual[:1],out)
            with self.assertRaises(ValueError):
                copperline.validate('doom',script+' -nodraw',actual,out)
            (out/'doom-1.txt').write_text('pending')
            with self.assertRaises(ValueError):
                copperline.validate('doom',script,actual,out)

    def test_autoboot_copy(self):
        with TemporaryDirectory() as tmp:
            src, root = Path(tmp)/'system', Path(tmp)/'stage'
            (src/'S').mkdir(parents=True)
            (src/'S/Startup-Sequence').write_text('Execute S:User-Startup')
            (src/'S/User-Startup').write_bytes(b'echo original')
            (root/'Bench').mkdir(parents=True)
            (root/'Bench/run-doom').touch()
            suite.autoboot(src, root, 'doom')
            hook = (root/'BenchBoot/S/User-Startup').read_text()
            self.assertIn('If NOT EXISTS SYS:Bench/started', hook)
            self.assertIn('Execute SYS:Bench/run-doom', hook)
            self.assertEqual((src/'S/User-Startup').read_bytes(), b'echo original')

    def test_boundaries(self):
        for board in ['CM4', 'CM5']:
            lines = [sample(board), 'BENCH pb-start-rift-1', sample(board), sample(board),
                     sample(board, 2000, 250), 'BENCH pb-end-rift-1', sample(board),
                     'BENCH pb-start-star-2', 'BENCH pb-fail-star-2',
                     'BENCH pb-start-doom-2', sample(board)]
            a,b,c = suite.parse(lines, 1)
            self.assertEqual((a['board'],a['samples'],a['mips']), (board,2,200))
            self.assertEqual(a['display_ms_per_s'], 8)
            self.assertEqual((b['status'], c['status']), ('failed','incomplete'))
        self.assertEqual(next(suite.parse([sample()],0,'state-1'))['status'], 'manual')
        with self.assertRaises(ValueError):
            list(suite.parse([sample(), sample('CM5')],0,'state-1'))

    def test_batch(self):
        import re
        tags = re.findall(r'pb-start-([a-z]+-[0-9]+)', suite.guest_script(suite.BATCH, 3))
        for board in ('CM4','CM5'):
            with TemporaryDirectory() as tmp:
                log = Path(tmp)/'serial'
                log.write_text(''.join(f'BENCH pb-start-{t}\n' + sample(board)*3 +
                                       f'BENCH pb-end-{t}\n' for t in tags))
                args = SimpleNamespace(log=log, build='ref', results=None, manual=None,
                                       skip=1, expect_batch=3)
                with redirect_stdout(io.StringIO()) as out:
                    self.assertIsNone(suite.report(args))
                rows = list(csv.DictReader(io.StringIO(out.getvalue())))
                self.assertEqual(len(rows), 15)
                self.assertTrue(all(r['board']==board and r['samples']=='2' for r in rows))

    def test_report(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            args = SimpleNamespace(log=root/'serial', build='ref', results=root,
                                   manual=None, skip=0, expect_batch=1)
            args.log.write_text('BENCH pb-start-doom-1\n'+sample()+'BENCH pb-end-doom-1\n')
            (root/'doom-1.txt').write_text('timed 2134 gametics in 1067 realtics (70.0 fps)')
            with redirect_stdout(io.StringIO()) as out, redirect_stderr(io.StringIO()):
                self.assertEqual(suite.report(args), 1)  # missing four demos
            self.assertEqual(next(csv.DictReader(io.StringIO(out.getvalue())))['doom_fps'], '70.0')
            args.expect_batch = None
            with redirect_stdout(io.StringIO()):
                self.assertIsNone(suite.report(args))
                (root/'doom-1.txt').write_text('error')
                self.assertEqual(suite.report(args), 1)


if __name__ == '__main__':
    unittest.main()
