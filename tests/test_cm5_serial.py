"""Regression tests for the USB serial capture checker."""
from pathlib import Path
from runpy import run_path
import unittest

validate = run_path(str(Path(__file__).parents[1]/'scripts/cm5-serial.py'))['validate']
log = """[IO] init=0 sectors=61071360
[IO] read=1 rc=0 cksum=3779140968
[IO] read=8 rc=0 cksum=3960467336
[CDC] start=0
[IO] Pi4000 CM5 seconds=1 dropped=0
[IO] Pi4000 CM5 seconds=2 dropped=0
[IO] Pi4000 CM5 seconds=3 dropped=0
"""
reference = 61071360, 3779140968, 3960467336


class SerialTest(unittest.TestCase):
    def test_capture(self):
        validate(log, reference)

    def test_invalid(self):
        for bad in (log+log, log.replace('seconds=2', 'seconds=5'),
                    log.replace('read=8 rc=0', 'read=8 rc=-1'),
                    log.replace('dropped=0', 'dropped=1'),
                    log+'Exception with vector 0200'):
            with self.assertRaises(SystemExit):
                validate(bad, reference)
        with self.assertRaises(SystemExit):
            validate(log, (61071360, 0, 3960467336))


if __name__ == '__main__':
    unittest.main()
