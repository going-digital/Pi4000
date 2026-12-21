from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import hashlib
import amiga060
import exec060
import cpu060
import host060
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

    def test_host_records(self):
        record = b'\x02finish\n0\n\x03'
        self.assertEqual(host060.parse(record), {'finish': '0'})
        for bad in (record[:-1], record*2, b'bad'+record, record[:-1]+record):
            with self.assertRaises(ValueError):
                host060.parse(bad)

    def test_host_completion(self):
        files = dict(before=self.bare, after=self.active, started='yes', finish='0',
                     patch='SetPatch', patchrc='0', detectrc='0', isprc='0', againrc='0',
                     refrc='0', reference=(host060.ROOT/'tests/reference060-copperline.txt').read_text())
        label = '68040/060-FPU'
        summary = '68060 '+label+' 68060-MMU'
        files.update({'cpu-before': '68040', 'cpu-after': summary, 'cpu-afterrc': '0',
                      'stock-summary': summary, 'stock-summaryrc': '0', 'postid': self.active})
        for key in ('stock', 'current'):
            files.update({key+'-type': label, key+'-typerc': '0',
                          key+'-check81rc': '5', key+'-check82rc': '5'})
        files.update({name.lower()+'rc': '0' for name in host060.PROBES})
        self.assertEqual(host060.evaluate('fixed', files), [])
        for key in ('finish', 'patchrc', '060rc', 'vectorsrc', 'cpu-after', 'refrc'):
            self.assertTrue(host060.evaluate('fixed', {k: v for k, v in files.items() if k != key}))
        for word in ('00008000', 'AAAAAAAB'):
            bad = dict(files, reference=files['reference'].replace(word, '00000000'))
            self.assertTrue(host060.evaluate('fixed', bad))

    def test_fpu_report(self):
        active = self.active.replace('80CF', '80FF')
        fields = {'after': active, 'postid': active, 'stock-type': '68882',
                  'stock-summary': 'System: 68060 68882', 'stock-summaryrc': '0',
                  'current-type': '68040/060-FPU', 'cpu-afterrc': '0',
                  'cpu-after': 'System: 68060 68040/060-FPU'}
        for key in ('stock', 'current'):
            for suffix in ('-typerc', '-check81rc', '-check82rc'):
                fields[key+suffix] = '0'
        self.assertEqual(host060.check_identity(fields), [])
        for key, bad in [('postid', self.active), ('current-type', '68882'),
                         ('current-check82rc', '5'), ('cpu-after', fields['stock-summary'])]:
            self.assertTrue(host060.check_identity({**fields, key: bad}))

    def test_unknown_cpu(self):
        with tempfile.TemporaryDirectory() as tmp:
            original = Path(tmp)/'CPU'
            output = Path(tmp)/'CPU060'
            original.write_bytes(b'unknown')
            with self.assertRaises(ValueError):
                cpu060.prepare(original, output)
            self.assertFalse(output.exists())

    def test_strict(self):
        files = dict(before=self.bare, after=self.active, finish='0', patchrc='0',
                     detectrc='0', isprc='0', openrc='0', pkgrc='0', againrc='0', switchrc='0', runrc='0', childrc='0')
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

    def test_fixed(self):
        files = dict(before=self.bare, after=self.active, finish='0', patchrc='0',
                     detectrc='0', isprc='0', againrc='0')
        for case in mmu.PACKAGES:
            self.assertTrue(mmu.evaluate(case, files))
            self.assertTrue(mmu.evaluate(case, dict(files, pkgrc='20')))
            self.assertEqual(mmu.evaluate(case, dict(files, pkgrc='0')), [])
            self.assertIn('CheckPackage', mmu.scripts(case)[0])
        for case in ('fixed', 'fixed-loader'):
            self.assertEqual(mmu.evaluate(case, files), [])
            self.assertTrue(mmu.evaluate(case, dict(files, againrc='20')))
            self.assertTrue(mmu.evaluate(case, dict(files, after=self.active.replace('002F', '002E'))))
        self.assertTrue(mmu.evaluate('fixed-switch', dict(files, switchrc='22')))
        self.assertTrue(mmu.evaluate('fixed-switch', files))
        self.assertEqual(mmu.evaluate('fixed-switch', dict(files, switchrc='0')), [])
        pair = dict(files, runrc='0', childrc='0', switchrc='0')
        self.assertEqual(mmu.evaluate('fixed-pair', pair), [])
        for key in ('runrc', 'childrc', 'switchrc'):
            self.assertTrue(mmu.evaluate('fixed-pair', dict(pair, **{key: '22'})))
            self.assertTrue(mmu.evaluate('fixed-pair', {k: v for k, v in pair.items() if k != key}))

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


class LocalPreparation(unittest.TestCase):
    def test_rom_guards(self):
        self.assertEqual(exec060.checksum(bytes.fromhex('ffffffff00000001') + bytes(524280)), 1)
        with tempfile.TemporaryDirectory() as tmp:
            source, out = Path(tmp)/'original', Path(tmp)/'adapted'
            source.write_bytes(bytes(524288))
            with self.assertRaises(ValueError):
                exec060.prepare(source, out)
            self.assertFalse(out.exists())
            with self.assertRaises(FileExistsError):
                exec060.prepare(source, source)
            self.assertEqual(source.read_bytes(), bytes(524288))

    def test_guards(self):
        with tempfile.TemporaryDirectory() as tmp:
            libs = Path(tmp)
            out = libs/'out'
            original = bytes(0x3ea) + bytes.fromhex('08c10001') + bytes(32)
            cpu = libs/amiga060.CPU
            cpu.write_bytes(original)
            (libs/amiga060.MMU).write_bytes(b'mmu')
            with self.assertRaises(ValueError):
                amiga060.prepare(libs, out)
            self.assertFalse(out.exists())
            # Only synthetic data in the public test suite.
            expected = original[:0x3eb] + bytes([1]) + original[0x3ec:]
            hashes = {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in libs.iterdir()}
            with patch.object(amiga060, 'ORIGINAL', hashes), patch.object(
                    amiga060, 'ADAPTED', hashlib.sha256(expected).hexdigest()):
                amiga060.prepare(libs, libs/'stock', stock=True)
                self.assertEqual((libs/'stock'/amiga060.CPU).read_bytes(), original)
                amiga060.prepare(libs, out)
                self.assertEqual(cpu.read_bytes(), original)
                self.assertEqual((out/amiga060.CPU).read_bytes(), expected)
                self.assertEqual((out/amiga060.MMU).read_bytes(), b'mmu')
                with self.assertRaises(FileExistsError):
                    amiga060.prepare(libs, out)
                with self.assertRaises(ValueError):
                    amiga060.prepare(out, libs/'double')


if __name__ == '__main__':
    unittest.main()
