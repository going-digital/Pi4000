"""Negative checks for false passes in the Mac workload runner."""
import unittest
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

    def test_tools(self):
        self.files.update(fpurc='0', muscanrc='0', fpu='FPU : 68060',
                          muscan='68060 MMU detected. 0x1000 bytes 0x08000000 - 0x08FFFFFF CopyBack')
        self.assertFalse(workloads.verify('tools', self.files, ''))
        self.files['fpurc'] = '20'
        self.assertTrue(workloads.verify('tools', self.files, ''))


if __name__ == '__main__':
    unittest.main()
