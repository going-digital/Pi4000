#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Independent FS-UAE A1200 boot checks for disposable folder and FFS volumes."""
import argparse
from pathlib import Path
import secrets
import shutil
import subprocess
import tempfile
import time


def volume(work, name, hardfile, files):
    root = work/name
    root.mkdir()
    for key, value in files.items():
        path = root/key
        path.parent.mkdir(exist_ok=True)
        if isinstance(value, Path):
            shutil.copyfile(value, path)
        else:
            path.write_text(value)
    if not hardfile:
        return root
    image = work/(name+'.hdf')
    command = ['xdftool', image, 'create', 'size=8Mi', '+', 'format', name, 'ffs']
    for entry in root.iterdir():
        command.extend(['+', 'write', entry])
    subprocess.run(command, cwd=work, check=True)
    return image


def check(args, mode):
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        token = secrets.token_hex(16)
        startup = 'FailAt 1\nC:SetPatch QUIET\nC:LoadWB\nC:Type >SYS:Proof '
        files = {'C/'+name: args.system/'C'/name for name in ('Type', 'LoadWB', 'SetPatch')}
        files['S/Startup-Sequence'] = startup + ('DH1:' if mode == 'mixed' else 'SYS:')+'Token\n'
        if mode != 'mixed':
            files['Token'] = token
        boot = volume(work, 'Boot', mode == 'hdf', files)
        config = work/'boot.fs-uae'
        lines = ['[fs-uae]', 'amiga_model = A1200', 'fullscreen = 0',
                 'kickstart_file = '+str(args.rom.resolve()), 'hard_drive_0 = '+str(boot)]
        if mode == 'mixed':
            lines.append('hard_drive_1 = '+str(volume(work, 'Data', True, {'Token': token})))
        config.write_text('\n'.join(lines)+'\n')
        with (args.out/(mode+'.log')).open('wb') as log:
            proc = subprocess.Popen([args.fsuae, config], cwd=work, stdout=log, stderr=log)
            try:
                for _ in range(60):
                    if proc.poll() is not None:
                        raise RuntimeError(f'{mode}: FS-UAE exited early')
                    if boot.is_dir() and (boot/'Proof').exists():
                        break
                    if boot.is_file() and boot.read_bytes().count(token.encode()) > 1:
                        break
                    time.sleep(0.5)
                time.sleep(1)
            finally:
                if proc.poll() is None:
                    proc.terminate()
                    proc.wait(timeout=10)
        proof = ((boot/'Proof').read_bytes() if boot.is_dir() else
                 subprocess.check_output(['xdftool', boot, 'type', 'Proof']))
        if proof.strip() != token.encode():
            raise ValueError(f'{mode}: guest copy mismatch')
        print(mode, 'pass', flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('fsuae', 'rom', 'system', 'out'):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    args.out.mkdir(parents=True)
    for mode in ('folder', 'hdf', 'mixed'):
        check(args, mode)
