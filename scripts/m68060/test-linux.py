#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Compare a RAM-only ARM64 Linux boot against the native Apple silicon harness."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def verify(text, mac, linux):
    lines = text.splitlines()
    if not lines or lines[-1] != 'SM06 PASS':
        raise ValueError('missing VM success marker')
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
    out.mkdir(parents=True)
    with tempfile.TemporaryDirectory() as tmp:
        mac = Path(tmp)
        for target, directory in [('darwin', mac), ('linux', out)]:
            subprocess.run(['bash', 'scripts/m68060/build-host.sh', directory], check=True,
                           env=dict(os.environ, EMU_HOST_TARGET=target))
        subprocess.run(['bash', 'scripts/m68060/linux-image.sh', out], check=True)
        log = out/'serial.log'
        subprocess.run([os.getenv('VFKIT', 'vfkit'), '--cpus', '1', '--memory', '512',
                        '--kernel', kernel, '--initrd', out/'initramfs', '--kernel-cmdline',
                        'console=hvc0 quiet panic=-1', '--device', f'virtio-serial,logFilePath={log}'],
                       check=True, timeout=120)
        verify(log.read_text(), mac, out)


if __name__ == '__main__':
    main()
