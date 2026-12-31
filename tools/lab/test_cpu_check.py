#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Offline checks with synthetic inputs only."""
import hashlib
import struct
import unittest

from bench import validate
from cpu_check import check, check_faults, counter_hz, persistent
from cpu_files import short_demo, PROBES


class CpuTrial(unittest.TestCase):
    def test_persistent(self):
        class Monitor:
            def request(self, *args):
                self.requested = args
                return (0, 0, struct.pack('!11I', 3, 8, 2, 4, 0, 9, 2, 9, 6, 1, 1))
        monitor = Monitor()
        self.assertEqual(persistent(monitor), dict(segments=3, resident_blocks=8,
                                                   loads=2, branches=4, wrong_pc=0, stores=9,
                                                   arm_reads=2, arm_writes=9, fills=6, aborts=1, upgrades=1))
        self.assertEqual(monitor.requested, (12, 0, 148))

    def test_lump(self):
        demo = bytes([109]) + bytes(8) + bytes([1, 0, 0, 0]) + bytes(4*2134) + b'\x80'
        wad = struct.pack('<4sII', b'IWAD', 1, 12) + struct.pack('<II8s', 28, len(demo), b'DEMO3') + demo
        self.assertEqual(short_demo(wad), (28, hashlib.sha256(demo).digest()))
        for bad in (wad[:-1], wad[:-1]+b'\0', wad.replace(b'DEMO3', b'DEMO2')):
            with self.assertRaises(ValueError):
                short_demo(bad)

    def test_timedemo(self):
        text = 'Error: timed 70 gametics in 490 realtics (5 fps)'
        self.assertEqual(validate('quick', 20, text)['fps'], 5)
        for bad in (text.replace('70', '2134'), text.replace('490', '0'), 'missing'):
            with self.assertRaises(ValueError):
                validate('quick', 20, bad)

    def test_protected_writes(self):
        sizes = (1, 2, 0, 2, 0)
        frames = ''.join(f'00004008\n00000000\n00000000\n{0x810088 | (n << 21):08X}\n'
                         for n in sizes)
        text = 'probes\nFault060/1\n' + frames + 'FaultRC 0\n'
        self.assertEqual(check_faults(text), sizes)
        for bad in (text.replace('4008', '400C'), text.replace('FaultRC 0', 'FaultRC 20'),
                    text.replace('00000000', '00000002'), text.replace('810088', '810080')):
            with self.assertRaises(ValueError):
                check_faults(bad)

    def test_orbit(self):
        text = 'orbit\n0337f980\n'
        for row in ('15d44 a1f 3771b7b4', '26121 703 a8bea3fd', '30000 0 0'):
            text += (row + ' 100 200 300 400 5 0 6 0 0\n') * 3
        result = validate('speed', 0, text)
        self.assertEqual(result['timer_hz'], 54000000)
        self.assertEqual([r['tests'] for r in result['orbit'][::3]], [92003, 157732, 196608])
        for bad in (text[:-5], text.replace('3771b7b4', '3771b7b5'),
                    text.replace('a1f', 'a1e'), text.replace(' 200 ', ' 0 ')):
            with self.assertRaises(ValueError):
                validate('speed', 0, bad)

    def test_phase_ring(self):
        from pixel_phases import decode
        # Rotate across both the end of the ring and a 32-bit PMU wrap.
        data = bytearray(8192)
        for i in range(256):
            slot = (250+i) % 256
            stamps = [(100*i+j-207) & 0xffffffff for j in (0, 10, 15, 75, 80, 82)]
            struct.pack_into('!6I', data, slot*32+4, *stamps)
        struct.pack_into('!I', data, 0, 249)
        self.assertEqual(list(decode(data)), [[10, 5, 60, 5, 2, 18]] * 255)
        struct.pack_into('!I', data, 8, 0)
        self.assertEqual(len(list(decode(data))), 254)
        with self.assertRaises(ValueError):
            list(decode(data[:-1]))
        struct.pack_into('!I', data, 0, 256)
        with self.assertRaises(ValueError):
            list(decode(data))

    def test_bounded_profile(self):
        from live_mandel import bounded
        rows = [dict(zoom=z, cycles=6144000, instructions=12288000,
                     branches=3072000, misses=1, l1i_refills=2, ms=z,
                     runs=int(z == 120), dispatch=3) for z in range(0, 661, 5)]
        result = bounded(rows)
        self.assertEqual(result['frames'], 107)
        self.assertEqual(result['software_runs'], 1)
        self.assertEqual(result['ms'], 385)
        self.assertEqual(result['cycles_per_update'], 2)
        for bad in (rows[:-3], rows+rows, rows+[dict(rows[24])]):
            with self.assertRaises(ValueError):
                bounded(bad)
        rows[24]['cycles'] = 0
        with self.assertRaises(ValueError):
            bounded(rows)

    def test_deep_scales(self):
        from live_mandel import decode, RECORD, single, single_significand
        # Captured FP5 values before and after the scale and then the
        # factor leave the normal binary32 range.
        probes = {229: '0x1.6479c8p-127', 230: '0x1.effdf6p-128', 242: '0x1.97f92ap-134'}
        data = bytearray()
        factor = 1.
        for i in range(243):
            scale = single_significand(single(.01)*factor)
            if i in probes:
                self.assertEqual(scale, float.fromhex(probes[i]))
            bits = struct.unpack('!II', struct.pack('!d', scale))
            data.extend(RECORD.pack(i+1, *bits, 0, 54000, 200, *([0]*178)))
            for _ in range(5):
                factor = single_significand(factor*single(.93))
        self.assertEqual(list(decode(data))[-1]['zoom'], 1210)
        struct.pack_into('!d', data, 230*RECORD.size+4, single(float.fromhex(probes[230])))
        with self.assertRaises(ValueError):
            list(decode(data))

    def test_live_mandel(self):
        from live_mandel import decode, RECORD, single, capture
        import struct
        hi, lo = struct.unpack('!2I', struct.pack('!d', single(.01)))
        row = [1, hi, lo, 0xffffffff, 53999, 200, 2, 1, 1, 4, 1, 0, 0, 0, 0, 0]
        row += [2]+[0]*83+[1]+[0]*83
        packet = RECORD.pack(*row)

        class Fake:
            def request(self, op, a, b):
                assert op == 12 and b == 178
                return 0, 0, packet if a == 0 else packet[:4]

        frame, = decode(capture(Fake()))
        self.assertEqual(frame['ms'], 1.)
        self.assertEqual(frame['entry_-28'], 2)

        class CounterProbe:
            def request(self, op, a, b):
                assert op == 12 and b == 180
                return 0, 0, packet + struct.pack('!5I', 99, 88, 77, 66, 55) if a == 0 else packet[:4]

        extended = capture(CounterProbe(), pmu=True)
        counter, = decode(extended, pmu=True)
        self.assertEqual(counter['cycles'], 99)
        self.assertEqual(counter['l1i_refills'], 55)
        self.assertEqual(counter['request_-28'], 1)
        with self.assertRaises(ValueError):
            list(decode(extended[:-4], pmu=True))
        for index in (0, 1, 5, 6, 7, 8, 9, 10, 16, 100):
            bad = row.copy()
            bad[index] = 0
            with self.assertRaises(ValueError):
                list(decode(RECORD.pack(*bad)))
        with self.assertRaises(ValueError):
            list(decode(packet[:-1]))

    def test_pixel(self):
        text = 'pixel\n0337f980\n'
        for row in ('f4eee bbb5 292108b4', '29cd2c 28b2 79eaa72f'):
            text += (row + ' 100 200 300 400 5 0 6 4 0 3 7 1 1 0 1\n') * 3
        result = validate('speed', 0, text)
        self.assertEqual([r['tests'] for r in result['orbit'][::3]], [1051299, 2749918])
        for bad in (text[:-5], text.replace('292108b4', '292108b5'),
                    text.replace('3 7 ', '3 19 '), text.replace('3 7 ', '2 7 ')):
            with self.assertRaises(ValueError):
                validate('speed', 0, bad)

    def test_fp_registers(self):
        report = 'fpreg\n' + '0337f980 10 20 30 40 50\n' * 3
        fields = validate('speed', 0, report)['median_ms']
        self.assertEqual(list(fields), ['plain', 'wide1', 'wide16', 'clear1', 'clear16'])
        self.assertEqual(counter_hz(report), 54000000)
        with self.assertRaises(ValueError):
            validate('speed', 0, report.replace('fpreg', 'wrong'))

    def test_counter(self):
        text = 'speed\n' + '0337f980 10 20 30 40 50\n' * 3
        self.assertEqual(counter_hz(text), 54000000)
        for bad in ('speed', text.replace('0337f980', '000ad303'),
                    text.replace('0337f980', '0337f981', 1)):
            with self.assertRaises(ValueError):
                counter_hz(bad)

    def test_identity(self):
        core = 'TheA1200Info 1.0\nCPU 68060\nMMU translation  off  TC $00000000\nCheckCore 0\n'
        check(core, '060')
        for profile, model in [('040', '68040'), ('peak', '68060')]:
            text = core.replace('68060', model) + 'CheckWide 0\n'
            check(text, profile)
            for bad in (text.replace('CheckWide 0', 'CheckWide 20'),
                        text.replace('CheckWide 0', ''), text.replace('off  TC', 'on  TC'),
                        text.replace(model, '68020')):
                with self.assertRaises(ValueError):
                    check(bad, profile)

    def test_probes(self):
        text = ('TheA1200Info 1.0\nCPU 68060\nMMU translation  on  TC $00008000\n'
                + ''.join(name+' 0\n' for name in (*PROBES, 'child')))
        validate('probes', 0, text)
        check(text, 'mmu')
        flat = text.replace('on  TC $00008000', 'off  TC $00000210')
        check(flat, 'flat')
        hybrid = flat + 'CheckHybrid 0\n'
        check(hybrid, 'hybrid')
        for bad in (flat, text, hybrid.replace('CheckHybrid 0', 'CheckHybrid 20'),
                    hybrid.replace('off  TC $00000210', 'on  TC $00008000')):
            with self.assertRaises(ValueError):
                check(bad, 'hybrid')
        for bad in (text, flat.replace('0210', '8210'), flat.replace('CheckISP 0', 'CheckISP 20')):
            with self.assertRaises(ValueError):
                check(bad, 'flat')
        with self.assertRaises(ValueError):
            check(flat, 'mmu')
        for bad in (text.replace('child 0', 'child 20'), text.replace('on  TC', 'off  TC'),
                    text.replace('CheckPersist 0', 'CheckPersist 20'),
                    text.replace('CheckReady 0', '')):
            with self.assertRaises(ValueError):
                check(bad, 'mmu')


if __name__ == '__main__':
    unittest.main()
