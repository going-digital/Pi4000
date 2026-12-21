#!/usr/bin/env python3
"""Run the AmigaDOS CPU and MMULib matrix on the Apple silicon Emu68 host."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

import cm5_mmulib as suite
import exec060
import reference060

PROBES = ('Core', '060', 'DFP', 'Round', 'Vectors')
CASES = suite.CASES + ('bare-switch', 'bare-pair') + suite.FIXED
# Retain the original paired adaptations as controls for the stock library runs.
CONTROLS = tuple('early-' + name for name in suite.FIXED)
ROOT = Path(__file__).resolve().parents[1]
FIXTURE = reference060.parse((ROOT/'tests/reference060-copperline.txt').read_text())


def instrument(path, case):
    """Route the existing scripts to RAM. Preserve $RC until Echo has read it."""
    lines = []
    if path.name == 'Startup-Sequence':
        lines = ['C:Copy C:Report RAM:Report', 'C:MakeDir RAM:T', 'C:Assign T: RAM:T']
    for line in path.read_text().replace('>SYS:', '>RAM:').replace('EXISTS SYS:started',
                                                                  'EXISTS RAM:started').splitlines():
        if line in ('C:MakeDir RAM:T', 'C:Assign T: RAM:T'):
            continue
        if '>RAM:finish' in line and case in ('baseline', 'fixed'):
            for probe in PROBES:
                key = probe.lower()+'rc'
                lines += ['SYS:CPUTrial/Check'+probe, 'Echo >RAM:'+key+' $RC', 'RAM:Report '+key]
            if case == 'fixed':
                lines += ['SYS:Reference060 >RAM:reference', 'Echo >RAM:refrc $RC',
                          'RAM:Report refrc', 'RAM:Report reference']
        lines.append(line)
        match = re.search(r'>RAM:(\S+)', line)
        if match and match[1] not in ('after', 'patch'):
            key = match[1]
            lines.append('RAM:Report '+key)
            if key == 'detectrc':
                lines.append('RAM:Report after')
            elif key == 'patchrc':
                lines.append('RAM:Report patch')
    path.write_text('\n'.join(lines)+'\n')


def prepare(root, case, system, libs, deferred):
    suite.stage(root, case, system, libs, stock=deferred)
    # Keep the floppy small. Only prune the newly staged temporary copy.
    keep = {'C': 'CPU Assign MakeDir SetPatch Copy Execute',
            'Libs': '68060.library mmu.library 680x0.library icon.library workbench.library',
            'Devs': '', 'L': ''}
    for folder, names in keep.items():
        for item in (root/folder).iterdir():
            if item.name not in names.split():
                if item.is_dir():
                    shutil.rmtree(item)
                else:
                    item.unlink()
    if case == 'fixed':
        reference060.build(root/'Reference060')
    subprocess.run(['vasmm68k_mot', '-quiet', '-m68060', '-Fhunkexe', '-o',
                    root/'C/Report', ROOT/'tests/cm5_hostreport.s'], check=True)
    for path in (root/'S/Startup-Sequence', root/'CPUTrial/WhileOpen', root/'CPUTrial/FloatAsync'):
        if path.exists():
            instrument(path, case)


def parse(data):
    files = {}
    while data:
        match = re.match(rb'\x02([a-z0-9-]+)\n([^\x02\x03]*)\x03', data)
        if not match or match[1].decode() in files:
            raise ValueError('invalid or duplicate report')
        files[match[1].decode()] = match[2].decode('latin1').strip()
        data = data[match.end():]
    return files


def evaluate(case, files):
    errors = suite.evaluate(case, files)
    if files.get('started') != 'yes':
        errors.append('missing start marker')
    if not files.get('cpu-before') or not files.get('cpu-after'):
        errors.append('missing CPU output')
    if case != 'traps' and not files.get('patch'):
        errors.append('missing SetPatch log')
    if case not in suite.BARE and '68060-MMU' not in files.get('cpu-after', ''):
        errors.append('MMU translation not reported')
    if case in ('baseline', 'fixed'):
        for probe in PROBES:
            if files.get(probe.lower()+'rc') != '0':
                errors.append('Check'+probe)
    if case in suite.CPU_CASES and 'after' in files:
        state = suite.snapshot(files['after'])
        if (state['CPUlib'], state['MMUlib']) != (0x002f0002, 0x002f000c):
            errors.append('incorrect resident versions')
    if case == 'fixed':
        if files.get('refrc') != '0':
            errors.append('Reference060')
        values = reference060.parse(files.get('reference', ''))
        if not values['TC'] & 0x8000:
            errors.append('TC disabled')
        for key in reference060.FIELDS[3:]:
            if FIXTURE[key] != values[key]:
                errors.append(key)
    return errors


def run(args, name):
    case = name.removeprefix('early-')
    deferred = name == case and case in suite.CPU_CASES
    out = args.out/name
    out.mkdir()
    result = dict(defer_fpu=deferred, adapted_library=case in suite.FIXED and not deferred)
    try:
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            root = work/'boot'
            root.mkdir()
            rom = work/'exec.rom'
            exec060.prepare(args.rom, rom, defer_fpu=deferred)
            prepare(root, case, args.system, args.libs, deferred)
            disk = work/'test.adf'
            cmd = ['xdftool', disk, 'create', '+', 'format', 'Test', 'ffs', '+', 'boot', 'install']
            for item in sorted(root.iterdir()):
                cmd += ['+', 'write', item]
            subprocess.run(cmd, check=True, cwd=work)
            with (out/'host.log').open('wb') as log:
                proc = subprocess.run([args.host, 'suite', rom, out/'frame.ppm', '900', disk],
                                      timeout=180, stdout=subprocess.PIPE, stderr=log)
            result['returncode'] = proc.returncode
            result['files'] = parse(proc.stdout)
            errors = evaluate(case, result['files'])
            if proc.returncode:
                errors.append('host exit '+str(proc.returncode))
    except (ValueError, OSError, subprocess.SubprocessError) as exc:
        errors = [str(exc)]
    result['failures'] = errors
    (out/'result.json').write_text(json.dumps(result, indent=2)+'\n')
    print(name, ', '.join(errors) or 'passed', flush=True)
    return result


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    for field in ('host', 'rom', 'system', 'libs', 'out'):
        cli.add_argument(field, type=lambda x: Path(x).resolve())
    cli.add_argument('--case', choices=CASES+CONTROLS, action='append')
    cli.add_argument('--jobs', type=int, default=2, choices=range(1, 9))
    args = cli.parse_args()
    args.out.mkdir(parents=True)
    names = list(dict.fromkeys(args.case or CASES+CONTROLS))
    with ThreadPoolExecutor(args.jobs) as pool:
        results = dict(zip(names, pool.map(lambda name: run(args, name), names)))
    (args.out/'results.json').write_text(json.dumps(results, indent=2)+'\n')
    raise SystemExit(int(any(row['failures'] for row in results.values())))
