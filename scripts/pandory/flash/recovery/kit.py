#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Build an offline private verification kit. No USB or target commands."""
from contextlib import redirect_stdout
from pathlib import Path
import argparse
import hashlib
import os
import shutil
import subprocess
import tempfile
import zipfile

import inspect_backup as ib
import verify

HERE = Path(__file__).resolve().parent
SOURCES = ('README.md', 'STAGES.md', 'inspect_backup.py', 'pages.py', 'replay_dram.py',
           'test_recovery.py', 'dram.c', 'h6.h', 'nfc.c', 'test_h6.c', 'ram.sh', 'init.c')
BOOT = ('Boot0.bin', 'Boot1.bin', 'NandInfo.bin', 'Boot.sha256', 'Nand.sha256',
        'Inventory.txt', 'Layout.sha256', *ib.analyse.LAYOUT)
LOGICAL = ('nanda.img.000000', 'nandb.img.000000', 'Inventory.txt', 'SHA256SUMS',
           'Sizes.tsv', 'LIMITED')


def copy(src, dst, names):
    dst.mkdir(parents=True, exist_ok=True)
    for name in names:
        f = src/name
        ib.require(not f.is_symlink() and f.is_file(), 'Invalid input '+name)
        shutil.copyfile(f, dst/name)


def sha(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def build(root, boot, logical):
    b, l = root/'boot', root/'logical'
    copy(boot, b, BOOT)
    copy(logical, l, LOGICAL)
    copy(HERE, root/'source/recovery', SOURCES)
    copy(HERE.parent, root/'source', ('analyse.py', 'verify.py'))
    shutil.copyfile(HERE/'STAGES.md', root/'READ-ME.md')
    with (root/'Evidence.txt').open('x') as log, redirect_stdout(log):
        verify.check(l)  # LIMITED is intentional. Verification errors raise.
        ib.audit(b, l)
    params = root/'Boot0-parameters.bin'
    params.write_bytes((b/'Boot0.bin').read_bytes()[56:56+108])
    # The host model has no USB or physical memory backend.
    subprocess.run(['clang', '-arch', 'arm64', '-arch', 'x86_64', '-std=c11', '-O2',
                    '-Wall', '-Wextra', '-Werror', 'dram.c', 'nfc.c', 'test_h6.c',
                    '-o', str(root/'Simulate')], cwd=HERE, check=True)
    subprocess.run(['bash', str(HERE/'ram.sh'), str(root/'ram')], check=True)
    shutil.rmtree(root/'ram/root')  # private newly built staging tree
    files = sorted(p for p in root.rglob('*') if p.is_file())
    manifest = root/'SHA256SUMS'
    manifest.write_text(''.join(f'{sha(p)}  {p.relative_to(root)}\n' for p in files))
    launcher = root/'Verify.command'
    launcher.write_text("""#!/bin/sh
set -eu
export PATH=/usr/bin:/bin
cd "$(dirname "$0")"
echo 'Offline checks only. No console access.'
echo '""" + sha(manifest) + """  SHA256SUMS' | shasum -a 256 -c -
shasum -a 256 -c SHA256SUMS
./Simulate Boot0-parameters.bin
echo 'Kit integrity and simulations passed. Recovery unproven. Keep NAND read-only.'
""")
    launcher.chmod(0o700)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('boot', type=Path)
    ap.add_argument('logical', type=Path)
    ap.add_argument('output', type=Path)
    args = ap.parse_args()
    os.umask(0o077)
    dest = args.output.resolve()
    ib.require(not dest.exists(), 'Choose a new output filename')
    with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
        root = Path(tmp)/'THEA1200-Recovery'
        build(root, args.boot.resolve(), args.logical.resolve())
        subprocess.run([str(root/'Verify.command')], check=True)
        archive = Path(tmp)/'private.zip'
        with zipfile.ZipFile(archive, 'x', zipfile.ZIP_DEFLATED, compresslevel=3) as z:
            for path in sorted(root.rglob('*')):
                if path.is_file():
                    z.write(path, path.relative_to(root.parent))
        with zipfile.ZipFile(archive) as z:
            ib.require(z.testzip() is None, 'Archive CRC failure')
        os.link(archive, dest)
        print(sha(dest), dest.name, sep='  ')


if __name__ == '__main__':
    main()
