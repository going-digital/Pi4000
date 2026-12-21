"""Offline checks for continuous workload verification."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

import soak060
from test_pressure060 import sample


class Soak(unittest.TestCase):
    def test_scores(self):
        line = 'Error: timed 2134 gametics in 19640 realtics'
        soak060.check_job('doom', line, 29000)
        for bad in ('pending', '0', line.replace('2134', '8'), line+'\n'+line,
                    "Can't allocate dbuffer information"):
            with self.assertRaises(ValueError):
                soak060.check_job('doom', bad, 29000)
        for result, frames in [('0', 100), ('20', 10000), ('', 10000)]:
            with self.assertRaises(ValueError):
                soak060.check_job('rift', result, frames)

    @patch('workloads060.verify', return_value=[])
    def test_rollover_and_order(self, verify):
        with TemporaryDirectory() as tmp:
            out = Path(tmp)
            ram = sample().replace('000000c8', '07e00000')
            names = ['initial', 'pre-rift-1', 'start-rift-1', 'end-rift-1',
                     'rc-rift-1', 'clean-rift-1', 'final']
            log = ''.join(f'report frame={f} cycles={71051*f}\n'
                          for f in (55000, 58000, 59000, 79000, 79001, 79100, 79110))
            (out/'host.log').write_text(log+'cycles=5620794610 irq=1 frames=79110 pc=08000000\n')

            def reports(keys):
                (out/'reports').write_bytes(''.join(
                    '\x02'+key+'\n'+('0' if key.startswith('rc-') else ram)+'\x03'
                    for key in keys).encode())
            reports(names)
            result = soak060.analyze(out, ['rift'], 1)
            self.assertEqual(result['jobs'][0]['frames'], 20000)
            self.assertGreater(result['cycles'], 2**32)
            for bad in [names[:-1], names[:2]+names[2:4][::-1]+names[4:], names+names]:
                reports(bad)
                with self.assertRaises(ValueError):
                    soak060.analyze(out, ['rift'], 1)
            reports(names)
            (out/'host.log').write_text(log+'report frame=20 cycles=1\n')
            with self.assertRaises(ValueError):
                soak060.analyze(out, ['rift'], 1)


if __name__ == '__main__':
    unittest.main()
