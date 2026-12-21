#!/usr/bin/env python3
"""Prepare private, paired, read-only 040 and 060 Workbench test boots."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

import amiga060
import cm5_cpu
import exec060
import thea_info
from cm5_trace060 import debugger

ROOT = cm5_cpu.TESTS.parent


def disk(args, model, dest, work):
    rom = dest/'kick.rom'
    adf = dest/'system.adf'
    r = work/'Workbench'
    for name in 'S L C Libs Devs WBStartup T Prefs System'.split():
        (r/name).mkdir(parents=True)
    for name in ['Disk.info', 'C/LoadWB', 'C/SetPatch', 'C/CPU', 'C/Execute',
                 'C/Assign', 'C/MakeDir', 'C/Version', 'C/Dir', 'C/Type', 'C/Avail']:
        shutil.copyfile(args.system/name, r/name)
    for f in (args.system/'Libs').glob('*.library'):
        if f.name.lower() not in ('680x0.library', '68040.library', '68060.library', 'mmu.library'):
            shutil.copyfile(f, r/'Libs'/f.name)
    (r/'Prefs/Env-Archive').mkdir()
    kit = r/'CPUTrial'
    cm5_cpu.prepare(kit)
    thea_info.build(r/'C/TheA1200Info')
    checks = ['CheckCore']
    profile = args.regression_rom if model == '68060' else 'original'
    exec060.stage(args.rom, rom, profile)
    if model == '68060':
        amiga060.prepare(args.libs, work/'libs', stock=True)
        for f in (work/'libs').iterdir():
            shutil.copyfile(f, r/'Libs'/f.name)
        subprocess.run(['vasmm68k_mot', '-quiet', '-m68060', '-Fhunkexe',
                        '-o', kit/'CheckSwitch', cm5_cpu.TESTS/'cm5_fpswitch.s'], check=True)
        subprocess.run(['vasmm68k_mot', '-quiet', '-m68060', '-Fhunkexe',
                        '-DREQUIRELIB', '-o', kit/'CheckReady',
                        cm5_cpu.TESTS/'cm5_detect.s'], check=True)
        checks += ['CheckReady', 'CheckISP', 'CheckSwitch', 'CheckRound']
    lines = ['FailAt 5', 'C:SetPatch QUIET', 'C:MakeDir RAM:T RAM:ENV',
             'C:Assign T: RAM:T', 'C:Assign ENV: RAM:ENV',
             'C:Assign ENVARC: SYS:Prefs/Env-Archive', 'FailAt 5']
    lines += ['SYS:CPUTrial/'+check for check in checks]
    # A named final LoadSeg, reachable only after all probes and LoadWB succeed.
    shutil.copyfile(r/'C/Avail', r/'C/BootPassed')
    (r/'S/Startup-Sequence').write_text('\n'.join(lines+[
        'C:LoadWB', 'C:BootPassed >NIL:', 'EndCLI >NIL:', '']))
    cmd = ['xdftool', adf, 'create', 'type=adf', '+', 'format', 'Workbench',
           'ffs', '+', 'boot', 'install']
    for f in sorted(r.iterdir()):
        cmd += ['+', 'write', f]
    subprocess.run(cmd, check=True, cwd=work)
    if adf.stat().st_size != 901120:
        raise ValueError('Expected DD image')
    if args.copperline:
        conf = work/'test.toml'
        conf.write_text('[floppy.df0]\npath = '+json.dumps(str(adf))+'\nwrite_protected = true\n')
        command = [args.copperline, '-c', conf, '--model', 'A1200', '--cpu', model,
                   '--fpu', '--no-jit', '--accelerator', '16M', '--noaudio',
                   '--floppy-speed', '0', rom]
        with debugger(command, work) as rpc:
            rpc('break.add', kind='loadseg', name='BootPassed')
            stop = rpc('run_until', seconds=45)
            # Copperline's time targets are absolute, including after LoadSeg.
            desktop = rpc('run_until', frame=stop['frame'] + 750)
            rpc('capture.screenshot', path=str(dest/'desktop.png'))
            if desktop['reason'] != 'target':
                raise RuntimeError(f'{model} desktop interrupted: {desktop}')
            if stop['reason'] != 'loadseg' or 'bootpassed' not in stop['detail'].lower():
                raise RuntimeError(f'{model} failed to reach BootPassed: {stop}')
    if args.usbboot:
        subprocess.run(['bash', ROOT/'scripts/cm5-ram-test.sh', args.usbboot, args.dtb,
                        dest/'usb', rom, adf], check=True,
                       env=dict(os.environ, CM5_FAST_FP='OFF',
                                CM5_68060='ON' if model == '68060' else 'OFF'))
    hashes = {str(f.relative_to(dest)): hashlib.sha256(f.read_bytes()).hexdigest()
              for f in sorted(dest.rglob('*')) if f.is_file()}
    return dict(cpu=model, rom_profile=profile, checks=checks, stock_060=model == '68060',
                copperline_passed=bool(args.copperline), sha256=hashes)


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    for name in ('rom', 'system', 'libs', 'output'):
        cli.add_argument(name, type=Path)
    cli.add_argument('--copperline', type=Path, help='Copperline executable for boot checks')
    cli.add_argument('--regression-rom', choices=['deferred'], default='original',
                     help='use the former 060 task-switch ROM for comparison')
    cli.add_argument('--stock-060', action='store_true', help='retained for compatibility, now the default')
    cli.add_argument('--usbboot', type=Path)
    cli.add_argument('--dtb', type=Path)
    args = cli.parse_args()
    if bool(args.usbboot) != bool(args.dtb):
        cli.error('supply both --usbboot and --dtb')
    output = args.output.resolve()
    if ROOT in output.parents or output == ROOT:
        cli.error('choose a private output directory outside this repository')
    output.mkdir(mode=0o700)
    results = []
    for cpu in ('68040', '68060'):
        folder = output/cpu
        folder.mkdir()
        with tempfile.TemporaryDirectory() as tmp:
            results.append(disk(args, cpu, folder, Path(tmp).resolve()))
    (output/'manifest.json').write_text(json.dumps(results, indent=2)+'\n')
