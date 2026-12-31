#!/usr/bin/env python3
"""Run the AmigaDOS CPU and MMULib matrix on the Apple silicon Emu68 host."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

import cm5_mmulib as suite
import exec060
import fault060
import reference060
import thea_info

PROBES = ('Core', '060', 'DFP', 'Round', 'Vectors')
CASES = suite.CPU_CASES
CONTROLS = (suite.BARE + ('mmu',) +
            tuple('adapted-' + name for name in CASES) +
            tuple('early-' + name for name in suite.FIXED))
ROOT = Path(__file__).resolve().parents[1]
FIXTURE = reference060.parse((ROOT/'tests/reference060-copperline.txt').read_text())


def instrument(path, case, fault_probe=False):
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
                if fault_probe:
                    lines += ['SYS:Fault060 >RAM:fault060', 'Echo >RAM:faultrc $RC',
                              'RAM:Report faultrc', 'RAM:Report fault060']
                lines += ['SYS:Reference060 >RAM:reference', 'Echo >RAM:refrc $RC',
                          'RAM:Report refrc', 'RAM:Report reference']
        lines.append(line)
        if line == 'C:CPU >RAM:cpu-after':
            lines += ['C:TheA1200Info >RAM:info', 'Echo >RAM:inforc $RC',
                      'RAM:Report inforc', 'RAM:Report info',
                      'SYS:CPUTrial/CheckID >RAM:postid', 'RAM:Report postid']
        match = re.search(r'>RAM:(\S+)', line)
        if match and match[1] not in ('after', 'patch'):
            key = match[1]
            lines.append('RAM:Report '+key)
            if key == 'detectrc':
                lines.append('RAM:Report after')
            elif key == 'patchrc':
                lines.append('RAM:Report patch')
    path.write_text('\n'.join(lines)+'\n')


def prepare(root, case, system, libs, stock, fault_probe=False):
    suite.stage(root, case, system, libs, stock=stock)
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
    thea_info.build(root/'C/TheA1200Info')
    if case == 'fixed':
        reference060.build(root/'Reference060')
        if fault_probe:
            subprocess.run(['vasmm68k_mot', '-quiet', '-m68060', '-DFAULT060',
                            '-Fhunkexe', '-o', root/'Fault060', 'tests/cm5_reference.s'],
                           cwd=ROOT, check=True)
    subprocess.run(['vasmm68k_mot', '-quiet', '-m68060', '-Fhunkexe', '-o',
                    root/'C/Report', ROOT/'tests/cm5_hostreport.s'], check=True)
    for path in (root/'S/Startup-Sequence', root/'CPUTrial/WhileOpen', root/'CPUTrial/FloatAsync'):
        if path.exists():
            instrument(path, case, fault_probe)


def parse(data):
    files = {}
    while data:
        match = re.match(rb'\x02([a-z0-9-]+)\n([^\x02\x03]*)\x03', data)
        if not match or match[1].decode() in files:
            raise ValueError('invalid or duplicate report')
        files[match[1].decode()] = match[2].decode('latin1').strip()
        data = data[match.end():]
    return files


def check_info(files, stock):
    """Compare guest output to CheckID, Reference060 and the unmodified CPU."""
    errors = []
    text = files.get('info', '')
    if files.get('inforc') != '0' or not text:
        return ['missing or failed TheA1200Info']
    state = suite.snapshot(files.get('after', ''))
    if files.get('after') != files.get('postid'):
        errors.append('CPU or library state changed')
    if stock and '68882' not in files.get('cpu-after', '').split():
        errors.append('stock CPU compatibility report')
    flags = state['AttnFlags']
    def enabled(bit):
        return 'on' if flags & bit else 'off'
    expected = ['Host Apple silicon Mac', 'FPU Integrated 68060',
                'CPU 68060 Rev 0 PCR $%08X' % state['PCR'],
                'Exec AttnFlags $%08X' % flags,
                'Exec support 68881 '+enabled(16)+' 68882 '+enabled(32)]
    for label, key in [('68060.library', 'CPUlib'), ('mmu.library', 'MMUlib')]:
        value = state[key]
        expected.append(label+' '+(f'{value >> 16}.{value & 65535}' if value else 'not loaded'))
    lines = [' '.join(line.split()) for line in text.splitlines()]
    if any(line not in lines for line in expected):
        errors.append('TheA1200Info identity or library mismatch')
    if not re.search(r'^JIT translations +[1-9]\d*$', text, re.M):
        errors.append('invalid translation count')
    if 'reference' in files:
        values = reference060.parse(files['reference'])
        for key in ('TC', 'CACR'):
            if f"{key} ${values[key]:08X}" not in text:
                errors.append(key+' mismatch')
    return errors


def evaluate(case, files, hybrid=False):
    errors = suite.evaluate(case, files)
    if files.get('started') != 'yes':
        errors.append('missing start marker')
    if not files.get('cpu-before') or not files.get('cpu-after'):
        errors.append('missing CPU output')
    if case != 'traps' and not files.get('patch'):
        errors.append('missing SetPatch log')
    if hybrid:
        if not re.search(r'MMU translation\s+off\s+TC \$0000[0-7][0-9A-Fa-f]{3}\b', files.get('info', '')):
            errors.append('hybrid translation active or missing report')
        if case == 'fixed' and files.get('hybridrc') != '0':
            errors.append('CheckHybrid')
    elif case not in suite.BARE and '68060-MMU' not in files.get('cpu-after', ''):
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
        if bool(values['TC'] & 0x8000) == hybrid:
            errors.append('unexpected TC enable bit')
        for key in reference060.FIELDS[3:]:
            expected = 0 if hybrid and key == 'FSIN.format' else FIXTURE[key]
            if expected != values[key]:
                errors.append(key)
    return errors


def configuration(name):
    if name in CASES:
        return name, 'original', True
    if name.startswith('adapted-'):
        return name.removeprefix('adapted-'), 'deferred', True
    return name.removeprefix('early-'), 'early', False


def compare_boot(files, other, out):
    """Compare the same read-only disk with and without native regions."""
    if files != other:
        raise ValueError('single-step guest report mismatch')
    if (out/'frame.ppm').read_bytes() != (out/'single.ppm').read_bytes():
        raise ValueError('single-step framebuffer mismatch')
    log = (out/'host.log').read_text()
    stats = re.search(r'^regions=(\d+) links=(\d+) rebuilt=(\d+)$', log, re.M)
    if not stats or not int(stats[2]):
        raise ValueError('no native links executed')
    def counters(text):
        timing = re.search(r'^wakes=\d+\ncycles=\d+ irq=\d+ frames=900 pc=[0-9a-f]+$', text, re.M)
        if not timing:
            raise ValueError('missing scheduler counters')
        return timing[0]
    if counters(log) != counters((out/'single.log').read_text()):
        raise ValueError('single-step scheduler mismatch')
    return dict(zip(('regions', 'links', 'rebuilt'), map(int, stats.groups())))


def run(args, name):
    case, profile, stock = configuration(name)
    out = args.out/name
    out.mkdir()
    result = dict(rom_profile=profile, defer_fpu=profile == 'deferred', adapted_library=case in suite.FIXED and not stock)
    try:
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            root = work/'boot'
            root.mkdir()
            rom = work/'exec.rom'
            result["rom_sha256"] = exec060.stage(args.rom, rom, profile)
            prepare(root, case, args.system, args.libs, stock, args.fault_probe)
            if args.hybrid and case == 'fixed':
                subprocess.run(['vasmm68k_mot', '-quiet', '-m68060', '-Fhunkexe', '-o',
                                root/'CheckHybrid', ROOT/'tests/cm5_hybrid.s'], check=True)
                subprocess.run(['vasmm68k_mot', '-quiet', '-m68060', '-DHYBRID', '-Fhunkexe',
                                '-o', root/'CPUTrial/CheckVectors', ROOT/'tests/cm5_vectors.s'],
                               check=True)
                path = root/'S/Startup-Sequence'
                lines = path.read_text().splitlines()
                i = next(i for i, line in enumerate(lines) if '>RAM:finish' in line)
                lines[i:i] = ['SYS:CheckHybrid', 'Echo >RAM:hybridrc $RC', 'RAM:Report hybridrc']
                path.write_text('\n'.join(lines)+'\n')
            disk = work/'test.adf'
            cmd = ['xdftool', disk, 'create', '+', 'format', 'Test', 'ffs', '+', 'boot', 'install']
            for item in sorted(root.iterdir()):
                cmd += ['+', 'write', item]
            subprocess.run(cmd, check=True, cwd=work)
            env = os.environ.copy()
            if args.verify_blocks:
                env['M68060_BLOCKS'] = 'verify'
            with (out/'host.log').open('wb') as log:
                proc = subprocess.run([args.host, 'suite', rom, out/'frame.ppm', '900', disk],
                                      timeout=180, stdout=subprocess.PIPE, stderr=log, env=env)
            result['returncode'] = proc.returncode
            result['files'] = parse(proc.stdout)
            errors = evaluate(case, result['files'], args.hybrid)
            errors.extend(check_info(result['files'], stock))
            if args.fault_probe:
                if result['files'].get('faultrc') != '0':
                    errors.append('Fault060 failed or unavailable')
                else:
                    _, faults = fault060.check(result['files'].get('fault060', ''))
                    errors.extend(faults)
            if proc.returncode:
                errors.append('host exit '+str(proc.returncode))
            if args.verify_blocks and not errors:
                env.pop('M68060_BLOCKS')
                env.pop('M68060_LINK', None)
                with (out/'single.log').open('wb') as log:
                    single = subprocess.check_output(
                        [args.host, 'suite', rom, out/'single.ppm', '900', disk],
                        timeout=180, stderr=log, env=env)
                result['blocks'] = compare_boot(result['files'], parse(single), out)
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
    selection = cli.add_mutually_exclusive_group()
    selection.add_argument('--regressions', action='store_true',
                           help='include the legacy adapted ROM and library controls')
    selection.add_argument('--fault-probe', action='store_true',
                           help='run the stock fixed boot with the Fault060 supervisor probe')
    selection.add_argument('--hybrid', action='store_true',
                           help='test the no-MMU 060 hybrid with stock libraries and direct FSIN')
    selection.add_argument('--case', choices=CASES+CONTROLS, action='append')
    cli.add_argument('--verify-blocks', action='store_true',
                     help='verify linked regions and compare a second single-step boot')
    cli.add_argument('--jobs', type=int, default=2, choices=range(1, 9))
    args = cli.parse_args()
    args.out.mkdir(parents=True)
    defaults = CASES+CONTROLS if args.regressions else CASES
    if args.hybrid:
        defaults = ['fixed', 'fixed-pair']
    names = ['fixed'] if args.fault_probe else list(dict.fromkeys(args.case or defaults))
    with ThreadPoolExecutor(args.jobs) as pool:
        results = dict(zip(names, pool.map(lambda name: run(args, name), names)))
    (args.out/'results.json').write_text(json.dumps(results, indent=2)+'\n')
    raise SystemExit(int(any(row['failures'] for row in results.values())))
