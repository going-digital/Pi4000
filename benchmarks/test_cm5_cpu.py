import unittest
import cm5_cpu


class Markers(unittest.TestCase):
    def test_capture(self):
        core = 'BENCH pb-start-core-1\r\nBENCH pb-end-core-1\r\n'
        probe = core.replace('core', '060')
        cm5_cpu.check('Common', core)
        cm5_cpu.check('Classic', core + probe)
        cm5_cpu.check('Handlers', core.replace('core', 'isp'))
        for bad in [core, core*2+probe, probe+core, core+probe.replace('end', 'fail'), '']:
            with self.assertRaises(ValueError):
                cm5_cpu.check('Classic', bad)


if __name__ == '__main__':
    unittest.main()
