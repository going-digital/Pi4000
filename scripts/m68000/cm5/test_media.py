#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Round-trip the CM5 loader without distributing a ROM or disk."""
from pathlib import Path
import os
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import zlib

from media import pack, MODELS


def fault_rom():
    # A word read from address 1 invokes vector 3, which sets COLOR00 red.
    rom = bytearray(524288)
    rom[:16] = struct.pack('>IIII', 0x7f000, 0xf80100, 0, 0xf80120)
    rom[0x100:0x108] = bytes.fromhex('30390000000160fe')
    rom[0x120:0x12a] = bytes.fromhex('33fc0f0000dff18060fe')
    return bytes(rom)


def check(host, buf, model=None):
    with TemporaryDirectory() as tmp:
        media = Path(tmp)/'stock.bin'
        frame = Path(tmp)/'probe.ppm'
        media.write_bytes(buf)
        tool = Path(__file__).with_name('media.py')
        verify = subprocess.run([sys.executable, '-B', tool, '--verify', media],
                                stderr=subprocess.PIPE, text=True, timeout=10)
        if verify.returncode != (2 if model is None else 0):
            raise ValueError(f'wrong staging result for {model}: {verify.stderr}')
        result = subprocess.run([host, '--stock', media, frame, '1'], stderr=subprocess.PIPE,
                                text=True, timeout=10)
        if model is None:
            if result.returncode != 2 or frame.exists():
                raise ValueError('malformed media was not rejected')
            return
        if result.returncode or frame.read_bytes().split(b'\n', 3)[3][:3] != bytes.fromhex('ff0000'):
            raise ValueError(f'{model}: address error probe failed: {result.stderr}')
        if f'denise={8373 if model >= 2 else 8362}' not in result.stderr:
            raise ValueError(f'wrong Denise on {model}')


def copy_test(host):
    with TemporaryDirectory() as tmp:
        root = Path(tmp)
        rom, disk, output, frame, audio = (root / name for name in
            ('test.rom','input.adf','output.adf','picture.ppm','sound.raw'))
        rom.write_bytes(fault_rom())
        disk.write_bytes(bytes(range(256))*3520)
        cmd = [host,'--save-adf',output,rom,frame,'2',disk]
        run = subprocess.run(cmd, env=dict(os.environ,A500_PCM=str(audio)),
                             capture_output=True,check=True)
        if output.read_bytes()!=disk.read_bytes() or not audio.stat().st_size:
            raise ValueError('media export failed')
        samples = int(run.stderr.split(b'samples=')[1].split()[0])
        if audio.stat().st_size!=samples*4:
            raise ValueError('incomplete stereo capture')
        output.write_bytes(b'keep')
        frame.unlink()
        if subprocess.run(cmd,capture_output=True).returncode!=2 or output.read_bytes()!=b'keep':
            raise ValueError('overwrote an existing disk')


if __name__ == '__main__':
    copy_test(sys.argv[1])
    for i, name in enumerate(MODELS):
        check(sys.argv[1], pack(name, fault_rom(), ntsc=i%2, slow=i<4, expanded=i>=4), i)
    media = pack('a500', fault_rom())
    for bad in (media[:20], media[:-1], media+b'x', media[:-1]+b'x'):
        check(sys.argv[1], bad)
    # Invalid combinations must also fail with an internally correct checksum.
    for offset, value in [(8, 7), (9, 2), (11, 1), (12, 1), (16, 1)]:
        bad = bytearray(media)
        bad[offset] = value
        struct.pack_into('<I', bad, 20, zlib.crc32(bad[:20]+bad[24:]))
        check(sys.argv[1], bad)
