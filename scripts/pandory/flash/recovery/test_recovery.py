# SPDX-License-Identifier: MPL-2.0
import hashlib
import os
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch
import zlib

import inspect_backup as ib
import pages


def tables():
    data = bytearray(65536)
    for i in range(4):
        pos = i*16384
        struct.pack_into('<II8sIII', data, pos, 0, 0x100, b'softw411', 4, i, 4)
        for j, (name, start, size) in enumerate(ib.EXPECTED):
            struct.pack_into('<4I16s16s', data, pos+32+j*128, 0, start, 0, size, b'', name)
        seal(data, pos)
    return data


def seal(data, pos):
    struct.pack_into('<I', data, pos, zlib.crc32(data[pos+4:pos+16384]))


def trace(files):
    result = bytearray(pages.HEADER.pack(b'TA12P001', bytes.fromhex(ib.ID), 58, 64, 2048, 64))
    boot0, boot1, tail = files
    combined = boot1+tail
    for block in range(58):
        for page in range(64):
            bad = int(block == 9)
            result.extend(pages.META.pack(block, page, bad, int(page == 1), int(page == 1)*2))
            chunk = b''
            if block == 0:
                chunk = boot0[page*1024:(page+1)*1024]
            if block >= 8 and not bad:
                offset = ((block-8-int(block > 9))*64+page)*2048
                chunk = combined[offset:offset+2048]
            result.extend(chunk.ljust(2048, b'\xff') + bytes(64))
    return result


class Recovery(unittest.TestCase):
    def test_probe(self):
        reply = 'AWUSBFEX soc=00001728(H6) 00000001 ver=0001 44 08 scratchpad=00020000 00000000 00000000'
        def run(command, **kwargs):
            self.assertEqual(command, ['sunxi-fel', 'version'])
            return reply
        ib.fel(run)
        for output in ('', reply.replace('1728', '1823'), reply+'\n'+reply):
            with self.assertRaises(ValueError):
                ib.fel(lambda *a, **kw: output)

    def test_reserved(self):
        data = tables()
        ib.reserved(data)
        ib.reserved(data.ljust(16*ib.MiB, b'\xff'))
        for pos in (0, 8, 8192, 65535):
            bad = data.copy()
            bad[pos] ^= 1
            with self.assertRaises(ValueError):
                ib.reserved(bad)
        for pos in (20, 24, 36, 64):
            bad = data.copy()
            bad[pos] ^= 1
            seal(bad, 0)
            with self.assertRaises(ValueError):
                ib.reserved(bad)
        for i in range(4):
            data[16384*i+36] ^= 1
            seal(data, i*16384)
        with self.assertRaises(ValueError):
            ib.reserved(data)

    def test_pages(self):
        names = ('Boot0.bin', 'Boot1.bin', 'NandInfo.bin')
        if 'FLASH_RUN' in os.environ:
            files = [(Path(os.environ['FLASH_RUN'])/name).read_bytes() for name in names]
            hashes = ib.HASHES.copy()
        else:
            files = [bytes([i])*n for i, n in enumerate((49152, 1261568, 32768), 1)]
            hashes = {k: hashlib.sha256(v).hexdigest() for k, v in zip(names, files)}
        data = trace(files)
        with tempfile.TemporaryDirectory() as tmp, patch.dict(pages.HASHES, hashes):
            a, b = Path(tmp)/'a', Path(tmp)/'b'
            a.write_bytes(data)
            b.write_bytes(data)
            pages.compare(a, b)
            with self.assertRaises(ValueError):
                pages.compare(a, a)
            h = pages.HEADER.size
            for pos in (8, h, h+4, h+5, h+8, h+8+2048, h+8+512*2120, h+8+1207*2120):
                bad = data.copy()
                bad[pos] ^= 2
                a.write_bytes(bad)
                b.write_bytes(bad if pos != h+8+2048 else data)
                with self.assertRaises(ValueError, msg=str(pos)):
                    pages.compare(a, b)
            a.write_bytes(data[:-1])
            with self.assertRaises(ValueError):
                pages.compare(a, b)


if __name__ == '__main__':
    unittest.main()
