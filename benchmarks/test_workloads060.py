"""Negative checks for false passes in the Mac workload runner."""
import unittest
import tempfile
from pathlib import Path

import apps060
from test_pressure060 import sample
from unittest.mock import patch

import workloads060 as workloads


class Workloads(unittest.TestCase):
    def setUp(self):
        self.files = dict(started='yes', patchrc='0', detectrc='0', isprc='0', againrc='0', wb='0',
                          before='PCR=04300000 AttnFlags=0000000F CPUlib=00000000 MMUlib=00000000',
                          after='PCR=04300001 AttnFlags=000080FF CPUlib=002F0002 MMUlib=002F000C',
                          info='TC $00008000')
        info = patch.object(workloads.host060, 'check_info', side_effect=lambda *_: [])
        info.start()
        self.addCleanup(info.stop)

    def test_stress_progress(self):
        line = 'boot cycles=100 irq=6 frames=8 wakes=5 jit=42 pc=0803e106\n'
        self.assertEqual(len(workloads.check_progress(line*2, 2, 8)), 2)
        for bad in ('', 'cycles=99', 'irq=4', 'frames=7', 'wakes=0', 'jit=0'):
            other = ''
            if bad:
                key = bad.split('=')[0]
                other = ' '.join(bad if word.startswith(key+'=') else word for word in line.split())
            with self.assertRaises(ValueError, msg=bad):
                workloads.check_progress(line+other, 2, 8)

    def test_incomplete_boot(self):
        with patch.object(workloads.host060, 'evaluate', side_effect=lambda *_: []):
            self.files.update(memory='0', traps='0', vectors='0')
            self.assertFalse(workloads.verify('soak', self.files, workloads.DESKTOP))
            for key in list(self.files):
                damaged = self.files.copy()
                del damaged[key]
                self.assertTrue(workloads.verify('soak', damaged, workloads.DESKTOP), key)
            self.files['before'] = self.files['after']
            self.assertIn('reset identity', workloads.verify('soak', self.files, workloads.DESKTOP))

    def test_launch(self):
        for case, screen in workloads.SCREENS.items():
            self.assertFalse(workloads.verify(case, self.files, screen))
            self.assertTrue(workloads.verify(case, self.files, 'wrong'))

    def test_timedemo(self):
        self.files.update(fetch='0', apprc='20', timed='Error: timed 2134 gametics in 321 realtics')
        self.assertFalse(workloads.verify('doom', self.files, ''))
        self.files['timed'] = 'Error: no files found'
        self.assertTrue(workloads.verify('doom', self.files, ''))

    def test_app_reports(self):
        self.files.update(pre=sample(), post=sample())
        for name, fields in {
            'mycpu': dict(apprc='0', identity='MyCpu060 V1.7 68060MC PCR = $04300001 TC = $00008000'),
            'phxass': dict(build0='0', build1='0', run0='0', run1='5'),
            'amigae': dict(apprc='0', runrc='0', output='sum=8390656'),
            'whdload': dict(apprc='0', whdresult='007ff800'),
            'dopus': dict(apprc='0', sample=apps060.TEXT.encode().hex()),
            'lha': dict(packrc='0', testrc='0', extractrc='0', sample=apps060.TEXT.encode().hex()),
            'unrar': dict(apprc='0', sample=apps060.TEXT.encode().hex()),
            'sox': dict(apprc='0', reverse=apps060.AUDIO[::-1].hex()),
        }.items():
            self.assertFalse(workloads.verify(name, self.files | fields, ''))
            for key in fields:
                self.assertTrue(workloads.verify(name, self.files | fields | {key: 'bad'}, ''), key)
        for data in ('', 'not hex', '00'):
            self.assertTrue(workloads.verify('pov', dict(self.files, apprc='0', fetch='0',
                                                         **{'image-tga': data}), ''))

    def test_app_meter(self):
        with self.assertRaises(ValueError):
            apps060.dopus_cleanup(b'wrong build')
        files = dict(self.files, apprc='0', whdresult='007ff800', pre=sample(), post=sample(2))
        self.assertIn('library counts changed', workloads.verify('whdload', files, ''))
        files['post'] = sample().replace('0000ffff', '8000ffff')
        self.assertIn('signal mask changed', workloads.verify('whdload', files, ''))
        files.update(pre=sample().replace('000000c8', '000100c8'), post=sample())
        self.assertIn('unexpected Fast RAM use', workloads.verify('whdload', files, ''))
        del files['post']
        with self.assertRaises(ValueError):
            workloads.verify('whdload', files, '')

    def test_demo(self):
        for demo, checkpoints in apps060.DEMOS.items():
            for frame, screen in checkpoints.items():
                self.assertEqual(len(screen), 64)
                self.assertFalse(workloads.verify(demo, self.files, screen, frame))
                self.assertTrue(workloads.verify(demo, self.files, screen, frame+1))
                self.assertTrue(workloads.verify(demo, self.files, 'wrong', frame))
                self.assertTrue(workloads.verify(demo, dict(self.files, apprc='0'), screen, frame))

    def test_archive_integrity(self):
        with tempfile.TemporaryDirectory() as tmp:
            for entry in [*apps060.CORPUS.values(), apps060.IXEMUL]:
                archive = Path(tmp)/Path(entry[0]).name
                archive.write_bytes(b'incomplete')
                with self.assertRaises(ValueError):
                    apps060.extract(Path(tmp), entry, fetch=True)
                self.assertEqual(archive.read_bytes(), b'incomplete')

    def test_tools(self):
        self.files.update(fpurc='0', muscanrc='0', fpu='FPU : 68060',
                          muscan='68060 MMU detected. 0x1000 bytes 0x08000000 - 0x08FFFFFF CopyBack')
        self.assertFalse(workloads.verify('tools', self.files, ''))
        self.files['fpurc'] = '20'
        self.assertTrue(workloads.verify('tools', self.files, ''))


if __name__ == '__main__':
    unittest.main()
