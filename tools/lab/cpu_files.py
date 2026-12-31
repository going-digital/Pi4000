# SPDX-License-Identifier: MIT
"""Create the private CPU trial overlay. Never distribute generated images."""
import hashlib
import os
from pathlib import Path
import struct
import subprocess

ROOT = Path(__file__).resolve().parents[2]
TICS = 70
PROBES = ('CheckCore', 'CheckReady', 'Check060', 'CheckVectors', 'CheckTraps',
          'CheckDFP', 'CheckRound', 'CheckISP', 'CheckSwitch', 'CheckPersist')


def short_demo(wad):
    magic, count, directory = struct.unpack_from('<4sII', wad)
    if magic != b'IWAD' or directory + count * 16 > len(wad):
        raise ValueError('Invalid IWAD directory')
    for index in range(count):
        start, size, name = struct.unpack_from('<II8s', wad, directory + index * 16)
        if name.rstrip(b'\0') != b'DEMO3':
            continue
        data = wad[start:start+size]
        if (len(data) != 13 + 2134*4 + 1 or data[0] != 109 or data[-1] != 128
                or data[9:13] != b'\x01\0\0\0' or 128 in data[13:-1:4]):
            raise ValueError('Expected single-player shareware Doom 1.9 demo3')
        return start, hashlib.sha256(data).digest()
    raise ValueError('Missing demo3')


def stage(files, profile, tmp):
    hybrid = profile == 'hybrid'
    flat = profile in ('flat', 'hybrid')
    if flat:
        profile = 'mmu'
    if profile == 'mmu':
        for name in ('68060.library', 'mmu.library'):
            files['Libs/' + name] = (Path(os.environ['P4_LIBS']) / name).read_bytes()
    checks = ['FailAt 255', 'SYS:P4Lab/Info >RAM:PB-Doom.err']
    for name, src, model, flags in [
        ('Info', 'tools/thea1200info/TheA1200Info.s', '68060', []),
        ('CheckCore', 'tests/cm5_core.s', '68040', []),
        ('CheckWide', 'tests/cm5_wide.s', '68040', []),
        ('CheckReady', 'tests/cm5_detect.s', '68060', ['-DREQUIRELIB']),
        ('Check060', 'tests/cm5_060.s', '68060', []),
        ('CheckVectors', 'tests/cm5_vectors.s', '68060', ['-DHYBRID'] if hybrid else []),
        ('CheckTraps', 'tests/cm5_traps.s', '68060', ['-DHYBRID'] if hybrid else []),
        ('CheckHybrid', 'tests/cm5_hybrid.s', '68060', []),
        ('CheckDFP', 'tests/cm5_dfp.s', '68060', []),
        ('CheckRound', 'tests/cm5_round.s', '68060', []),
        ('CheckISP', 'tests/cm5_isp.s', '68060', []),
        ('CheckPersist', 'tests/cm5_persist.s', '68060', ['-DIDENTITY'] if flat else []),
        ('FPChild', 'tests/cm5_fpswitch.s', '68060', ['-DCHILD']),
        ('CheckSwitch', 'tests/cm5_fpswitch.s', '68060', []),
    ]:
        if name == 'CheckHybrid' and not hybrid:
            continue
        if name == 'CheckWide':
            if profile not in ('040', 'peak'):
                continue
        elif profile != 'mmu' and name not in ('Info', 'CheckCore'):
            continue
        path = Path(tmp) / name
        subprocess.run(['vasmm68k_mot', '-quiet', '-Fhunkexe', '-m'+model,
                        *flags, '-o', path, ROOT/src], check=True)
        files['P4Lab/' + name] = path.read_bytes()
        if name == 'Info':
            continue
        if name == 'FPChild':
            files['P4Lab/Parallel'] = (
                b'FailAt 255\nSYS:P4Lab/FPChild\nEcho >RAM:FPResult child=$RC\n')
            checks.extend(['Delete >NIL: RAM:FPResult QUIET', 'Run >NIL: Execute SYS:P4Lab/Parallel'])
            continue
        checks += ['SYS:P4Lab/' + name + ' >NIL:', 'Echo >>RAM:PB-Doom.err ' + name + '=$RC']
    if hybrid and os.environ.get('P4_REGRESSION') == '1':
        from fcmp_cases import program
        source = Path(tmp) / 'compare.s'
        source.write_text(program())
        for name, src in [('CheckFCMP', source), ('CheckInput', ROOT/'tests/cm5_remote_input.s')]:
            path = Path(tmp) / name
            subprocess.run(['vasmm68k_mot', '-quiet', '-Fhunkexe', '-m68060',
                            '-o', path, src], check=True)
            files['P4Lab/' + name] = path.read_bytes()
            checks += ['SYS:P4Lab/' + name + ' >NIL:', 'Echo >>RAM:PB-Doom.err ' + name + '=$RC']
    if profile == 'mmu':
        checks += ['C:Wait 1', 'Type RAM:FPResult >>RAM:PB-Doom.err']
        if os.environ.get('P4_FAULT060') == '1':
            path = Path(tmp) / 'Fault060'
            subprocess.run(['vasmm68k_mot', '-quiet', '-Fhunkexe', '-m68060',
                            '-DFAULT060', '-o', path, 'tests/cm5_reference.s'],
                           cwd=ROOT, check=True)
            files['P4Lab/Fault060'] = path.read_bytes()
            checks += ['SYS:P4Lab/Fault060 >>RAM:PB-Doom.err',
                       'Echo >>RAM:PB-Doom.err FaultRC=$RC']
    files['P4Lab/Checks'] = ('\n'.join(checks) + '\n').encode('ascii')
