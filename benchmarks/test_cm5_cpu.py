import unittest
import cm5_cpu
import cm5_mmulib as mmu


class Markers(unittest.TestCase):
    def test_capture(self):
        core = 'BENCH pb-start-core-1\r\nBENCH pb-end-core-1\r\n'
        probe = core.replace('core', '060')
        cm5_cpu.check('Common', core)
        cm5_cpu.check('Classic', core + probe)
        cm5_cpu.check('Handlers', core.replace('core', 'isp'))
        cm5_cpu.check('Detection', core.replace('core', 'detect'))
        cm5_cpu.check('Exceptions', core.replace('core', 'traps'))
        cm5_cpu.check('DisabledFPU', core.replace('core', 'dfp'))
        for bad in [core, core*2+probe, probe+core, core+probe.replace('end', 'fail'), '']:
            with self.assertRaises(ValueError):
                cm5_cpu.check('Classic', bad)


class Integration(unittest.TestCase):
    bare = 'PCR=04300100 AttnFlags=0000804F CPUlib=00000000 MMUlib=00000000'
    active = 'PCR=04300100 AttnFlags=000080CF CPUlib=002F0002 MMUlib=002F000C'

    def test_strict(self):
        files = dict(before=self.bare, after=self.active, finish='0', patchrc='0',
                     detectrc='0', isprc='0', openrc='0')
        for case in mmu.CPU_CASES:
            self.assertEqual(mmu.evaluate(case, files), [])
            for key in ('after', 'finish', 'patchrc', 'detectrc', 'isprc'):
                self.assertTrue(mmu.evaluate(case, {k: v for k, v in files.items() if k != key}))
            for bad in (self.bare, self.active.replace('80CF', '804F'),
                        self.active.replace('0430', '0440'), self.active.replace('0100', '0102'),
                        self.active.replace('002F0002', '00000000'), self.active + 'x'):
                self.assertTrue(mmu.evaluate(case, dict(files, after=bad)))
            self.assertTrue(mmu.evaluate(case, dict(files, reboot='yes')))
            self.assertTrue(mmu.evaluate(case, dict(files, isprc='21')))

    def test_controls(self):
        files = dict(before=self.bare, after=self.bare, finish='0', patchrc='0',
                     detectrc='21', traprc='0', openrc='0')
        self.assertEqual(mmu.evaluate('baseline', files), [])
        self.assertEqual(mmu.evaluate('traps', files), [])
        self.assertTrue(mmu.evaluate('traps', dict(files, traprc='36')))
        self.assertTrue(mmu.evaluate('baseline', dict(files, detectrc='0')))
        self.assertTrue(mmu.evaluate('mmu', files))
        files['after'] = self.bare.replace('MMUlib=00000000', 'MMUlib=002F000C')
        self.assertEqual(mmu.evaluate('mmu', files), [])
        self.assertTrue(mmu.evaluate('mmu', dict(files, openrc='20')))


if __name__ == '__main__':
    unittest.main()
