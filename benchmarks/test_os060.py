"""Negative controls for the Mac Workbench boot matrix."""
from pathlib import Path
from types import SimpleNamespace
import unittest

import os060
import regress060


def report(version, after):
    before = os060.LEGACY if version in os060.OLD else os060.BARE
    patch = f'SetPatch (V{os060.PATCH[version]}) has been installed'
    if version == '39':
        patch += ' ROMUpdate 44.26'
    fields = dict(before=before, patchrc='0', patch=patch, after=after, wb='0')
    return ''.join(f'\x02{k}\n{v}\x03' for k, v in fields.items()).encode()


class BootTests(unittest.TestCase):
    def test_repeat(self):
        boot = report('32', os060.MMU)
        os060.validate(boot+b'\x04'+boot, '32', True)
        for bad in (boot, boot.replace(b'wb\n0', b'wb\n5')+b'\x04'+boot,
                    boot+b'\x04'+report('32', os060.BARE),
                    boot+b'\x04'+report('314', os060.MMU)):
            with self.assertRaises(ValueError):
                os060.validate(bad, '32', True)

    def test_restart(self):
        boot = report('39', os060.LEGACY)
        partial = b'\x02before\n'+os060.LEGACY.encode()+b'\x03\x05'
        complete = boot+b'\x04'+boot
        os060.validate(partial+complete, '39', False)
        for bad in (complete, partial*2+complete, partial+complete.replace(b'44.26', b'44.25')):
            with self.assertRaises(ValueError):
                os060.validate(bad, '39', False)

    def test_unknown_rom(self):
        with self.assertRaises(ValueError):
            os060.adapt204(bytes(524288))

    def test_integration(self):
        args = SimpleNamespace(out=Path('out'), level='standard', os_config=Path('local.json'))
        _, command, _ = next(stage for stage in regress060.plan(args) if stage[0] == 'os060')
        self.assertEqual(command[-3:], [Path('out/build/host'), args.os_config, Path('out/os060')])
        self.assertNotIn('--adapt-204', command)
