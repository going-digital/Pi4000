#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Compare a RAM-only ARM64 Linux boot against the native Apple silicon harness."""
from pathlib import Path
import hashlib
import os
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def verify(text, mac, linux, boot=False):
    lines = text.splitlines()
    if not lines or lines[-1] != 'SM06 PASS':
        raise ValueError('missing VM success marker')
    if 'END io-test status=0' not in lines:
        raise ValueError('missing frontend test')
    if boot:
        for name, frames, samples in [('Kickstart', 310, 298074), ('Workbench', 1100, 1057683)]:
            if f'END {name} pixel match' not in lines:
                raise ValueError(f'{name} frame missing')
            stats = re.search(rf'Linux frames={frames} samples={samples} underruns=0 '
                              r'fastMiB=16 jitMiB=32 peakKiB=(\d+)', text)
            if not stats or not 0 < int(stats[1]) < 128*1024:
                raise ValueError(f'{name} audio or RSS regression')
            print(name, 'pixel match, peak KiB', stats[1])
    model = subprocess.check_output([mac/'host', 'model'], text=True).strip()
    if model not in lines or 'END model status=0' not in lines:
        raise ValueError('Linux CPU differs from macOS')
    if os.getenv('CM5_060_HYBRID') == 'ON':
        if model != '68060 Hybrid (no MMU)' or not boot:
            raise ValueError('Hybrid needs both private boot tests')
        result = subprocess.check_output([mac/'host', 'resident-test'], text=True).strip()
        if result not in lines or 'END resident-test status=0' not in lines:
            raise ValueError('Linux resident differential differs from macOS')
        print(result)
        print('Hybrid boot and frontend match, run strict separately for MMU fixtures')
        return
    for mode in ('ref', 'fault', 'direct', 'dispatch', 'chain'):
        begin, end = 'BEGIN ' + mode, f'END {mode} status=0'
        if lines.count(begin) != 1 or lines.count(end) != 1:
            raise ValueError(f'missing or duplicate {mode} run')
        section = lines[lines.index(begin)+1:lines.index(end)]
        if mode in ('ref', 'fault'):
            header = 'Reference060/1' if mode == 'ref' else 'Fault060/1'
            start = section.index(header)
            result = section[start:start+21]
            fixture = linux / (mode + '.bin')
            native = subprocess.check_output([mac/'host', mode, fixture], text=True)
            if len(result) != 21 or result != native.splitlines():
                raise ValueError(f'{mode} differs from Apple silicon')
            report = linux / (mode + '.txt')
            report.write_text('\n'.join(result)+'\n')
            args = (['benchmarks/reference060.py', 'compare', 'tests/reference060-copperline.txt']
                    if mode == 'ref' else ['benchmarks/fault060.py'])
            subprocess.run([sys.executable, '-B', *args, report], check=True)
        else:
            native = subprocess.check_output([mac/'host', 'blocks'], text=True,
                                             env=dict(os.environ, M68060_LINK=mode),
                                             stderr=subprocess.STDOUT)
            # stdout and stderr interleave differently on the serial console.
            if sorted(section) != sorted(native.splitlines()) or 'warm reset passed' not in section:
                raise ValueError(f'{mode} block regression differs from Apple silicon')
        print(mode, 'Linux and macOS match')


def main():
    if len(sys.argv) != 3:
        raise SystemExit('usage: test-linux.py ARM64-Image NEW-OUTPUT-DIRECTORY')
    kernel, out = (Path(arg).resolve() for arg in sys.argv[1:])
    os.chdir(ROOT)
    with kernel.open('rb') as f:
        if f.read(60)[56:] != b'ARMd':
            raise SystemExit('Supply an uncompressed ARM64 Linux Image')
    rom, adf = os.getenv('M68060_ROM'), os.getenv('M68060_ADF')
    if bool(rom) != bool(adf):
        raise SystemExit('Supply both M68060_ROM and M68060_ADF for the private boot regression')
    out.mkdir(parents=True)
    with tempfile.TemporaryDirectory() as tmp:
        mac = Path(tmp)
        for target, directory in [('darwin', mac), ('linux', out)]:
            subprocess.run(['bash', 'scripts/m68060/build-host.sh', directory], check=True,
                           env=dict(os.environ, EMU_HOST_TARGET=target))
        image = out
        args = []
        if rom:
            # Never leave the ROM, OS disk or private ramdisk in the public build directory.
            image = mac/'private'
            image.mkdir()
            for name in ('host', 'ref.bin'):
                (image/name).write_bytes((out/name).read_bytes())
            (image/'host').chmod(0o755)
            for filename, limit, disk, expected in [
                ('kick.ppm', '310', [], '71ec59638cb3593f002308aa3c15b02bf1eae96e5f1b6d8c02e76ce5a019f297'),
                ('wb.ppm', '1100', [adf], '8960596e29bcc8bce353e7cd85cf61219211be133185a4ca401e786055c6c1d4')
            ]:
                shot = mac/filename
                subprocess.run([mac/'host', 'rom', rom, shot, limit, *disk], check=True)
                if hashlib.sha256(shot.read_bytes()).hexdigest() != expected:
                    raise ValueError(f'{filename} differs from the Host060 reference')
            args.append(mac)
        subprocess.run(['bash', 'scripts/m68060/linux-image.sh', image, *args], check=True)
        if rom:
            (out/'fault.bin').write_bytes((image/'fault.bin').read_bytes())
        log = out/'serial.log'
        subprocess.run([os.getenv('VFKIT', 'vfkit'), '--cpus', '1', '--memory', '512',
                        '--kernel', kernel, '--initrd', image/'initramfs', '--kernel-cmdline',
                        'console=hvc0 quiet panic=-1', '--device', f'virtio-serial,logFilePath={log}'],
                       check=True, timeout=240 if rom else 120)
        verify(log.read_text(), mac, out, bool(rom))


if __name__ == '__main__':
    main()
