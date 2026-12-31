#!/usr/bin/env python3
"""Run isolated Copperline 060 boots using locally supplied AmigaOS and MMULib."""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

import amiga060
import cm5_cpu
import exec060

PAIR = ('bare-pair', 'fixed-pair')
PACKAGES = {'pkg-'+name.lower(): name for name in
            ('CASPAIR', 'BOUNDS', 'MATH', 'DECIMAL', 'TINY', 'RANGE', 'UNDERFLOW', 'DISABLED',
             'FRACTION', 'SIGNED', 'PAYLOAD', 'RESUME')}
FIXED = ('fixed', 'fixed-loader', 'fixed-switch', 'fixed-pair') + tuple(PACKAGES)
SWITCH = ('bare-switch', 'fixed-switch') + PAIR
CASES = ('baseline', 'traps', 'mmu', 'cpu', 'setpatch', 'loader')
CPU_CASES = ('cpu', 'setpatch', 'loader') + FIXED
BARE = ('baseline', 'traps', 'bare-switch', 'bare-pair')
FIELDS = ('PCR', 'AttnFlags', 'CPUlib', 'MMUlib')


def snapshot(text):
    values = re.fullmatch(' '.join(k + '=([0-9A-F]{8})' for k in FIELDS), text.strip())
    if not values:
        raise ValueError('invalid CheckID report')
    return dict(zip(FIELDS, (int(x, 16) for x in values.groups())))


def evaluate(case, files):
    failures = []
    for key in ('before', 'after'):
        try:
            state = snapshot(files.get(key, ''))
        except ValueError:
            failures.append('missing or invalid ' + key)
            continue
        if state['PCR'] >> 16 != 0x0430 or state['PCR'] & 2:
            failures.append(key + ' PCR or FPU')
        if key == 'before' and (state['CPUlib'] or state['MMUlib']):
            failures.append('libraries already loaded')
        if key == 'after':
            if case not in CPU_CASES:
                # Exec can report a 040 before the CPU library is loaded.
                flags = state['AttnFlags']
                expected = '0' if flags & 0x80 else '21'
                if not flags & 0x40 or files.get('detectrc') != expected:
                    failures.append('inconsistent Exec flags or detection status')
            if case in CPU_CASES:
                if state['AttnFlags'] & 0xc0 != 0xc0:
                    failures.append('Exec CPU/FPU flags')
                if not state['CPUlib']:
                    failures.append('68060.library absent')
            if case not in BARE and not state['MMUlib']:
                failures.append('mmu.library absent')
            if case in BARE and (state['CPUlib'] or state['MMUlib']):
                failures.append('unexpected CPU support')
            if case in FIXED and (state['CPUlib'], state['MMUlib']) != (0x002f0002, 0x002f000c):
                failures.append('unexpected resident library versions')
    checks = ['finish']
    if case in PACKAGES:
        checks.append('pkgrc')
    if case in FIXED:
        checks.append('againrc')
    if case in SWITCH:
        checks.append('switchrc')
    if case in PAIR:
        checks.extend(['runrc', 'childrc'])
    if case != 'traps':
        checks.append('patchrc')
    if case in ('mmu', 'cpu'):
        checks.append('openrc')
    if case in CPU_CASES:
        checks.extend(['detectrc', 'isprc'])
    if case == 'traps':
        checks.append('traprc')
    for key in checks:
        if files.get(key, '').strip() != '0':
            failures.append(key + ' ' + files.get(key, 'missing').strip())
    if 'reboot' in files:
        failures.append('restarted')
    return failures


def scripts(case):
    lines = ['FailAt 255', 'If EXISTS SYS:started', ' Echo >SYS:reboot yes',
             ' Quit 20', 'EndIf', 'Echo >SYS:started yes',
             'SYS:CPUTrial/CheckID >SYS:before', 'C:CPU >SYS:cpu-before']
    report = ['SYS:CPUTrial/CheckID >SYS:after', 'Echo >SYS:detectrc $RC',
              'C:CPU >SYS:cpu-after']
    if case == 'traps':
        lines += ['SYS:CPUTrial/CheckTraps', 'Echo >SYS:traprc $RC']
    else:
        lines += ['C:SetPatch >SYS:patch', 'Echo >SYS:patchrc $RC']
    if case in CPU_CASES:
        # Only test completion under OS handlers if Exec advertises the 060 and FPU.
        report = ['SYS:CPUTrial/CheckReady >SYS:after', 'If NOT WARN', ' Echo >SYS:detectrc 0',
                  ' SYS:CPUTrial/CheckISP', ' Echo >SYS:isprc $RC']
        if case in FIXED:
            report += [' SYS:CPUTrial/CheckISP', ' Echo >SYS:againrc $RC']
        if case in PACKAGES:
            report += [' SYS:CPUTrial/CheckPackage', ' Echo >SYS:pkgrc $RC']
        report += ['Else', ' Echo >SYS:detectrc failed']
        if case in FIXED:
            report.append(' Quit 20')
        report += ['EndIf', 'C:CPU >SYS:cpu-after']
    if case in PAIR:
        report += ['C:MakeDir RAM:T', 'C:Assign T: RAM:T',
                   'Run >NIL: Execute SYS:CPUTrial/FloatAsync', 'Echo >SYS:runrc $RC']
    if case in SWITCH:
        report += ['SYS:CPUTrial/CheckSwitch', 'Echo >SYS:switchrc $RC']
    nested = []
    if case in ('mmu', 'cpu'):
        # Prevent SetPatch from loading either library before the isolated open.
        lines += ['C:Assign LIBS: SYS:Extra ADD', 'If WARN', ' Quit 20', 'EndIf',
                  'SYS:CPUTrial/Open' + case.upper(), 'Echo >SYS:openrc $RC']
        nested = ['FailAt 255'] + report
    else:
        lines += report
    lines.append('Echo >SYS:finish 0')
    return '\n'.join(lines) + '\n', '\n'.join(nested) + '\n'


def stage(root, case, system, libs, *, stock=True):
    for folder in ('C', 'L', 'Libs', 'Devs'):
        shutil.copytree(system/folder, root/folder, symlinks=True)
    if any(p.is_symlink() for p in root.rglob('*')):
        raise ValueError('use a standalone Workbench directory without symlinks')
    if any(p.name.lower() in ('mmu.library', '680x0.library', '68040.library',
                              '68060.library') for p in (root/'Libs').iterdir()):
        raise ValueError('use a clean system without CPU libraries')
    kit = root/'CPUTrial'
    cm5_cpu.prepare(kit)
    if case in PACKAGES:
        subprocess.run(['vasmm68k_mot', '-quiet', '-m68060', '-Fhunkexe',
                        '-D'+PACKAGES[case], '-o', kit/'CheckPackage',
                        cm5_cpu.TESTS/'cm5_package.s'], check=True)
    if case in SWITCH:
        subprocess.run(['vasmm68k_mot', '-quiet', '-m68060', '-Fhunkexe',
                        '-o', kit/'CheckSwitch', cm5_cpu.TESTS/'cm5_fpswitch.s'], check=True)
    if case in PAIR:
        subprocess.run(['vasmm68k_mot', '-quiet', '-m68060', '-Fhunkexe', '-DCHILD',
                        '-o', kit/'FPChild', cm5_cpu.TESTS/'cm5_fpswitch.s'], check=True)
        (kit/'FloatAsync').write_text('FailAt 255\nSYS:CPUTrial/FPChild\nEcho >SYS:childrc $RC\n')
    if case in CPU_CASES:
        dest = root/('Extra' if case == 'cpu' else 'Libs')
        dest.mkdir(exist_ok=True)
        amiga060.prepare(libs, root/'Local060', case in ('loader', 'fixed-loader'),
                         stock=stock or case not in FIXED)
        for path in (root/'Local060').iterdir():
            path.rename(dest/path.name)
        (root/'Local060').rmdir()
    elif case == 'mmu':
        (root/'Extra').mkdir()
        shutil.copyfile(libs/'mmu.library', root/'Extra/mmu.library')
    if case in CPU_CASES:
        subprocess.run(['vasmm68k_mot', '-quiet', '-m68060', '-Fhunkexe',
                        '-DREQUIRELIB', '-o', kit/'CheckReady',
                        cm5_cpu.TESTS/'cm5_detect.s'], check=True)
    if case in ('cpu', 'mmu'):
        subprocess.run(['vasmm68k_mot', '-quiet', '-m68060', '-Fhunkexe',
                        '-DOPEN'+case.upper(), '-o', kit/('Open'+case.upper()),
                        cm5_cpu.TESTS/'cm5_open.s'], check=True)
    startup, nested = scripts(case)
    (root/'S').mkdir()
    (root/'S/Startup-Sequence').write_text(startup)
    (kit/'WhileOpen').write_text(nested)


def disk(args, case, work, extra=None, *, stock=True):
    root = work/'boot'
    root.mkdir()
    stage(root, case, args.system, args.libs, stock=stock)
    if extra:
        extra(root)
    hdf = work/'test.hdf'
    tool = ['xdftool', str(hdf)]
    cmd = tool + ['create', 'size=8Mi', '+', 'format', 'Test', 'ffs']
    for path in sorted(root.iterdir()):
        cmd.extend(['+', 'write', str(path)])
    subprocess.run(cmd, cwd=work, check=True)
    conf = work/'test.toml'
    conf.write_text('[ide]\nmaster = ' + json.dumps(str(hdf)) + '\n')
    return tool, [args.app, '-c', conf, '--model', 'A1200', '--cpu', '68060',
                  '--fpu', '--no-jit', '--accelerator', '16M', '--noaudio']


def run(args, case, work, out):
    tool, command = disk(args, case, work, stock=not args.exec060)
    rom = work/'kick.rom'
    profile = 'early' if args.exec060 else 'original'
    digest = exec060.stage(args.rom, rom, profile)
    with (out/'copperline.log').open('w') as log:
        subprocess.run(command + ['--screenshot-after', str(args.seconds), out/'frame.png', rom],
                       cwd=work, check=True, timeout=180, stdout=log, stderr=subprocess.STDOUT)
    files = results(tool)
    failures = evaluate(case, files)
    report = dict(files=files, failures=failures, exec060=args.exec060,
                  rom_profile=profile, rom_sha256=digest,
                  adapted_library=args.exec060 and case in FIXED)
    (out/'result.json').write_text(json.dumps(report, indent=2)+'\n')
    print(case, ', '.join(failures) or 'passed', flush=True)
    return not failures


def results(tool):
    listing = subprocess.check_output(tool+['list']).decode('latin1')
    files = {}
    for key in ('before', 'after', 'cpu-before', 'cpu-after', 'patch', 'finish', 'runrc', 'childrc',
                'pkgrc', 'detectrc', 'isprc', 'againrc', 'switchrc', 'traprc', 'openrc', 'patchrc', 'reboot'):
        if re.search(r'^ +'+key+r'\s', listing, re.M):
            files[key] = subprocess.check_output(tool+['type', key]).decode('latin1').strip()
    return files


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    for field in ('rom', 'system', 'libs', 'out'):
        cli.add_argument(field, type=Path)
    cli.add_argument('--app', default='/Applications/Copperline.app/Contents/MacOS/copperline')
    cli.add_argument('--seconds', type=int, default=15)
    cli.add_argument('--exec060', action='store_true', help='use the early regression ROM and adapt the CPU library for fixed and package cases')
    selection = cli.add_mutually_exclusive_group()
    selection.add_argument('--packages', action='store_true', help='run all isolated support probes')
    selection.add_argument('--case', choices=CASES+FIXED+('bare-switch', 'bare-pair'), action='append')
    args = cli.parse_args()
    args.out = args.out.resolve()
    args.out.mkdir(parents=True)
    passed = True
    defaults = CASES if args.exec060 else CPU_CASES
    for case in (PACKAGES if args.packages else args.case or defaults):
        out = args.out/case
        out.mkdir()
        with tempfile.TemporaryDirectory() as tmp:
            passed &= run(args, case, Path(tmp), out)
    raise SystemExit(0 if passed else 1)
