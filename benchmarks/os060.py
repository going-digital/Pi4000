#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Exercise specific Kickstart and Workbench releases on the native Mac host."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

import amiga060
import host060
import workloads060

ROOT = Path(__file__).resolve().parents[1]
VERSIONS = {'13': (34, 5), '204': (37, 175), '30': (39, 106),
            '31': (40, 68), '314': (46, 143), '32': (47, 96)}
PATCH = {'31': '40.16', '39': '44.13', '314': '45.15', '32': '47.4'}
OLD = {'13', '204', '204x', '30', '31', '39'}
A500_PLUS = 'd0b70e8a1772614b897f92c33cb299bed3fc8e3de488fc12f67f97fc2486eb79'
LEGACY = 'PCR=04300002 AttnFlags=0000000F CPUlib=00000000 MMUlib=00000000'
BARE = 'PCR=04300000 AttnFlags=0000000F CPUlib=00000000 MMUlib=00000000'
MMU = 'PCR=04300001 AttnFlags=000080FF CPUlib=002F0002 MMUlib=002F000C'


def digest(data):
    return hashlib.sha256(data).hexdigest()


def adapt204(data):
    if digest(data) != A500_PLUS:
        raise ValueError('adaptation requires the exact A500+ 37.175 ROM')
    # On this Exec, do not select FPU task switching from AFF_68040 alone.
    copy = bytearray(data)
    copy[0x5ed] = 0x10
    copy[-24:-20] = bytes(4)
    total = sum(struct.unpack('>131072I', copy)) % 0xffffffff
    struct.pack_into('>I', copy, len(copy)-24, 0xffffffff-total)
    return bytes(copy)


def validate(data, version, mmu):
    initial = LEGACY if version in OLD else BARE
    if version == '39':
        first, data = data.split(b'\x05')
        if host060.parse(first) != {'before': initial}:
            raise ValueError('unexpected state before ROM update')
    boots = data.split(b'\x04')
    if len(boots) != 2:
        raise ValueError('expected cold and warm boot')
    for raw in boots:
        report = host060.parse(raw)
        if (report['before'] != initial or report['after'] != (MMU if mmu else initial)
                or report['patchrc'] != '0' or report['wb'] != '0'
                or f'SetPatch (V{PATCH[version]}) has been installed' not in report['patch']):
            raise ValueError(f'bad CPU, SetPatch or LoadWB report: {report}')
        if version == '39' and 'ROMUpdate 44.26' not in report['patch']:
            raise ValueError('missing OS 3.9 ROM update')


def disk(work, system, version, libs):
    root = work/'boot'
    for directory in ('C', 'S', 'L', 'Devs', 'Libs'):
        (root/directory).mkdir(parents=True)
    items = ['C/LoadWB', 'C/MakeDir', 'C/Assign', 'C/SetPatch']
    if version != '31':
        items.extend(f'Libs/{lib}.library' for lib in ('workbench', 'icon', 'diskfont', 'asl'))
    if version == '39':
        items.append('Devs/AmigaOS ROM Update')
    for item in items:
        shutil.copyfile(system/item, root/item)
    if libs:
        amiga060.prepare(libs, work/'modules')
        for file in (work/'modules').iterdir():
            shutil.copyfile(file, root/'Libs'/file.name)
    for name, source in [('Report', 'hostreport'), ('CheckID', 'detect')]:
        subprocess.run(['vasmm68k_mot', '-quiet', '-m68060', '-Fhunkexe',
                        '-o', root/'C'/name, ROOT/f'tests/cm5_{source}.s'], check=True)
    (root/'S/Startup-Sequence').write_text("""FailAt 255
C:MakeDir RAM:T RAM:ENV
C:Assign T: RAM:T
C:Assign ENV: RAM:ENV
C:CheckID >RAM:before
C:Report before
C:SetPatch >RAM:patch
Echo >RAM:patchrc $RC
C:Report patchrc
C:Report patch
C:CheckID >RAM:after
C:Report after
C:LoadWB
Echo >RAM:wb $RC
C:Report wb
EndCLI >NIL:
""")
    return workloads060.make_disk(work, root)


def run(host, out, case, version, rom, expected, system=None, libs=None):
    env = {k: v for k, v in os.environ.items() if not k.startswith('M68060_')}
    env['M68060_BLOCKS'] = '1'
    if version in OLD:
        env['M68060_DFP'] = '1'
    frame = out/(case+'.ppm')
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        image = work/'kick.rom'
        image.write_bytes(rom)
        command = [host, 'rom', image, frame, '620']
        if system:
            env['M68060_BOOTS'] = '2'
            if version == '39':
                env['M68060_ROMUPDATE'] = '1'
            command = [host, 'suite', image, frame, '1200', disk(work, system, version, libs)]
        result = subprocess.run(command, env=env, capture_output=True, timeout=240)
    (out/(case+'.log')).write_bytes(result.stderr)
    row = dict(case=case, rom_sha256=digest(rom), dfp=version in OLD)
    if (version == '204' and digest(rom) == A500_PLUS and result.returncode == 2 and
            result.stderr.startswith(b'guest RESET at 00f80cd8 opcode 4e70\n')):
        return dict(row, status='known-reset')
    result.check_returncode()
    if system:
        (out/(case+'.reports')).write_bytes(result.stdout)
        validate(result.stdout, version, bool(libs))
        row.update(boots=2, setpatch=PATCH[version], mmulib=bool(libs))
    actual = digest(frame.read_bytes())
    if actual != expected.get(case):
        raise ValueError(f'{case}: unexpected frame {actual}')
    return dict(row, status='pass', frame_sha256=actual)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('host', 'config', 'out'):
        parser.add_argument(name, type=Path)
    parser.add_argument('--adapt-204', action='store_true')
    args = parser.parse_args()
    cfg = json.loads(args.config.read_text())
    expected = json.loads(Path(__file__).with_name('os060-frames.json').read_text())
    roms = {}
    for key, version in VERSIONS.items():
        data = Path(cfg['roms'][key]).read_bytes()
        if struct.unpack_from('>HH', data, 12) != version:
            raise ValueError(f'wrong ROM for {key}, expected {version}')
        roms[key] = data
    roms['aros'] = b''.join((ROOT/'image/roms'/name).read_bytes()
                            for name in ('aros-ext.bin', 'aros-rom.bin'))
    if args.adapt_204:
        roms['204x'] = adapt204(roms['204'])
    args.out.mkdir(parents=True)
    results = []

    def check(case, version, rom, **options):
        row = run(args.host.resolve(), args.out, case, version, rom, expected, **options)
        results.append(row)
        (args.out/'results.json').write_text(json.dumps(results, indent=2)+'\n')
        print(case, row['status'], flush=True)

    for key, rom in roms.items():
        check('kick-'+key, key, rom)
    for key in PATCH:
        for mmu in ([False, True] if key in ('314', '32') else [False]):
            check('wb-'+key+('-mmu' if mmu else ''), key, roms['31' if key == '39' else key],
                  system=Path(cfg['systems'][key]), libs=Path(cfg['libs']) if mmu else None)


if __name__ == '__main__':
    main()
