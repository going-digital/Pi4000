"""Repeated warm boots and application checks on the Apple silicon host."""
import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import shutil
import subprocess
import tempfile

import apps060
import host060
import meter060
import suite

APPS = {'sysinfo': 'sysinfo/SysInfo/SysInfo', 'aibb': 'aibb/aibb', 'doom': 'doom/ADoom1.4.1'}


DOOM_LAUNCH = 'C:Guard >RAM:log SYS:App '
DOOM_ARGS = ('-waddir RAM: -native -screenmode 0x00021000 -forcedemo '
             '-width 320 -height 200 -nosfx -timedemo demo3')


def doom_wad(args, root):
    wad = args.bench/'doom/doom1.wad'
    if (suite.digest(wad) != '1d7d43be501e67d927e415e0b8f3e29c3bf33075e859721816f652a526cac771'
            or suite.digest(root/'App') != '86d1e0c4a9e97bfdfd05717fc78170e8facbeb5f3578f97fdfde249106e5a461'):
        raise ValueError('expected the staged ADoom port and shareware WAD from suite.py')
    return wad


def stage(args, root):
    host060.prepare(root, 'fixed-pair', args.system, args.libs, True)
    startup = root/'S/Startup-Sequence'
    prefix, pair = startup.read_text().split('Run >NIL:', 1)
    lines = [prefix, 'C:MakeDir RAM:ENV', 'C:Assign ENV: RAM:ENV', 'Stack 100000']

    def check(command, key):
        lines.extend([command, 'Echo >RAM:'+key+' $RC', 'RAM:Report '+key])

    shutil.copy(args.system/'C/LoadWB', root/'C')
    check('C:LoadWB', 'wb')
    case = args.case
    if case in ('soak', 'doom', 'pov'):
        subprocess.run(['vasmm68k_mot', '-quiet', '-m68060', '-Fhunkexe',
                        *(['-DSTRESS'] if args.stress else []),
                        *(['-DFETCH'] if case != 'soak' else []),
                        *(['-DRENDER'] if case == 'pov' else []),
                        '-o', root/'C/Probe', host060.ROOT/'tests/cm5_workload.s'], check=True)
    if case == 'soak':
        check('C:Probe', 'memory')
        check('SYS:CPUTrial/CheckVectors', 'vectors')
        check('SYS:CPUTrial/CheckTraps', 'traps')
        lines.extend(['Run >NIL:'+pair, 'EndCLI >NIL:'])
    else:
        for item in (root/'CPUTrial').iterdir():
            if item.name not in ('CheckID', 'CheckReady', 'CheckISP'):
                item.unlink()
        if case in apps060.CORPUS:
            if case == 'dopus':
                for tool in ('System/RexxMast', 'Rexxc/RX', 'Rexxc/WaitForPort'):
                    shutil.copy(args.system/tool, root/'C')
                for lib in ('diskfont', 'asl', 'iffparse', 'rexxsyslib', 'mathieeedoubbas', 'mathieeedoubtrans'):
                    shutil.copy(args.system/'Libs'/(lib+'.library'), root/'Libs')
            if case in apps060.MEASURED:
                shutil.copy(args.system/'C/Avail', root/'C')
                subprocess.run(['vasmm68k_mot', '-quiet', '-m68000', '-Fhunkexe',
                                '-o', root/'C/Meter', host060.ROOT/'tests/cm5_meter.s'], check=True)
            if case in ('amigae', 'whdload'):
                shutil.copy(args.system/'C/Join', root/'C')
            if case in ('pov', 'sox'):
                for lib in ('diskfont', 'asl', 'iffparse', 'mathieeedoubbas', 'mathieeedoubtrans', 'datatypes'):
                    shutil.copy(args.system/'Libs'/(lib+'.library'), root/'Libs')
            if case in ('pov', 'lha', 'unrar', 'sox', 'whdload', 'dopus'):
                subprocess.run(['vasmm68k_mot', '-quiet', '-m68060', '-DHEX', '-Fhunkexe',
                                '-o', root/'C/Hex', host060.ROOT/'tests/cm5_hostreport.s'], check=True)
            apps060.stage(args, root, lines, check)
        elif case == 'tools':
            shutil.copy(args.libs/'680x0.library', root/'Libs')
            for tool in ('FPU', 'MuScan'):
                (root/'C'/tool).write_bytes(subprocess.check_output(
                    ['lha', 'pq', args.archive, 'MMULib/MuTools/'+tool]))
                key = tool.lower()
                check('C:'+tool+' >RAM:'+key, key+'rc')
                lines.append('RAM:Report '+key)
        else:
            shutil.copy(args.bench/APPS[case], root/'App')
            if case == 'doom':
                for lib in ('mathieeedoubbas', 'mathieeedoubtrans', 'mathtrans', 'asl', 'iffparse'):
                    shutil.copy(args.system/'Libs'/(lib+'.library'), root/'Libs')
                lines[0] = prefix.replace('C:SetPatch', 'C:Probe\nEcho >RAM:fetch $RC\nRAM:Report fetch\nC:SetPatch')
                shutil.copy(args.system/'C/Type', root/'C')
                lines.append('CD RAM:')
                subprocess.run(['vasmm68k_mot', '-quiet', '-m68000', '-Fhunkexe',
                                '-o', root/'C/Guard', host060.ROOT/'tests/cm5_guard.s'], check=True)
                check(DOOM_LAUNCH+DOOM_ARGS, 'apprc')
                lines += ['RAM:Report log', 'C:Type >RAM:timed RAM:PB-Doom.err', 'RAM:Report timed', 'C:Probe Quit']
            else:
                for lib in ('diskfont', 'asl', 'iffparse', 'mathieeedoubbas', 'mathieeedoubtrans'):
                    shutil.copy(args.system/'Libs'/(lib+'.library'), root/'Libs')
                check('SYS:App >RAM:log' + (' -c0 -f0 -m0' if case == 'aibb' else ''), 'apprc')
                lines.append('RAM:Report log')
    startup.write_text('\n'.join(lines)+'\n')


# Whole-frame hashes for the pinned apps on the stock test desktop.
DESKTOP = 'd20892cb08403e09d81850f1f89d709393f217c6205ad48be356a59324ceeea8'
SCREENS = {
    'sysinfo': 'd8092dbef95f47b3ead3c0da053bf52e74989fa360b713b4cf70cbe4cd591268',
    'aibb': 'ada9ed9111a01a2f87b1d4110a080844c7e168358ef858c94ee68d24096533bc',
}


def verify(case, files, screen, frames=None):
    errors = host060.evaluate('fixed-pair', files) if case == 'soak' else []
    errors.extend(host060.check_info(files, True))
    for key in ('patchrc', 'detectrc', 'isprc', 'againrc', 'wb'):
        if files.get(key) != '0':
            errors.append(key)
    if files.get('started') != 'yes' or 'reboot' in files:
        errors.append('startup')
    if files.get('before') != 'PCR=04300000 AttnFlags=0000000F CPUlib=00000000 MMUlib=00000000':
        errors.append('reset identity')
    if files.get('after') != 'PCR=04300001 AttnFlags=000080FF CPUlib=002F0002 MMUlib=002F000C':
        errors.append('resident identity')
    if 'TC $00008000' not in files.get('info', ''):
        errors.append('MMU translation')
    if case == 'soak':
        if screen != DESKTOP:
            errors.append('Workbench desktop '+screen)
        errors.extend(k for k in ('memory', 'vectors', 'traps') if files.get(k) != '0')
    elif case == 'tools':
        if files.get('fpurc') != '0' or 'FPU : 68060' not in files.get('fpu', ''):
            errors.append('FPU')
        scan = files.get('muscan', '')
        if files.get('muscanrc') != '0' or any(s not in scan for s in
                ('68060 MMU detected.', '0x1000 bytes', '0x08000000 - 0x08FFFFFF CopyBack')):
            errors.append('MuScan')
    elif case == 'batch':
        return errors
    elif case == 'pressure':
        if files.get('fetch') != '0':
            errors.append('fetch')
    elif case == 'doom':
        if files.get('fetch') != '0' or 'apprc' not in files or not suite.doom_score(files.get('timed', '')):
            errors.append('ADoom demo3')
    elif case in apps060.CORPUS:
        errors.extend(apps060.verify(case, files, screen, frames))
        if case in apps060.MEASURED:
            pre, post = [meter060.snapshot(files.get(key, '')) for key in ('pre', 'post')]
            if pre['signals'] != post['signals']:
                errors.append('signal mask changed')
            if meter060.delta(pre['opens'], post['opens']):
                errors.append('library counts changed')
            # Leave room for RAM: output files while catching a retained
            # 64 KiB copy buffer. A single launch cannot prove zero drift.
            if pre['fast']-post['fast'] >= 65536:
                errors.append('unexpected Fast RAM use')
    elif screen != SCREENS[case]:
        errors.append(case+' screen '+screen)
    return errors


def check_progress(log, boots, frames):
    pattern = r'^boot cycles=(\d+) irq=(\d+) frames=(\d+) wakes=(\d+) jit=(\d+) pc=([0-9a-f]{8})$'
    stats = []
    for cycles, irq, count, wakes, jit, pc in re.findall(pattern, log, re.M):
        row = dict(cycles=int(cycles), irq=int(irq), frames=int(count),
                   wakes=int(wakes), jit=int(jit), pc=pc)
        if (row['frames'] != frames or not 0 < row['wakes'] <= row['irq']
                or not row['jit'] or not row['cycles']
                or (stats and row['cycles'] != stats[0]['cycles'])):
            raise ValueError(f'boot {len(stats)+1} lost progress {row}')
        stats.append(row)
    if len(stats) != boots:
        raise ValueError('incomplete boot telemetry')
    return stats


def make_disk(work, root):
    disk = work/'test.adf'
    cmd = ['xdftool', disk, 'create', '+', 'format', 'Test', 'ffs', '+', 'boot', 'install']
    for item in sorted(root.iterdir()):
        cmd += ['+', 'write', item]
    subprocess.run(cmd, check=True, cwd=work)
    return disk


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ('host', 'rom', 'system', 'libs', 'out'):
        parser.add_argument(arg, type=Path)
    parser.add_argument('case', choices=['soak', 'tools', *APPS, *apps060.CORPUS])
    parser.add_argument('--fetch', action='store_true', help='download missing pinned inputs from Aminet or WHDLoad')
    parser.add_argument('--corpus', type=Path)
    parser.add_argument('--bench', type=Path)
    parser.add_argument('--archive', type=Path)
    parser.add_argument('--stress', action='store_true', help='test both RAM banks at four alignments per soak boot')
    parser.add_argument('--boots', type=int, default=1)
    parser.add_argument('--frames', type=int)
    args = parser.parse_args()
    if args.stress and args.case != 'soak':
        parser.error('--stress requires soak')
    if args.case in apps060.CORPUS and not args.corpus:
        parser.error('supply --corpus pointing to the application archives')
    if args.case in APPS and not args.bench:
        parser.error('supply --bench pointing to the staged Bench directory')
    if args.case == 'tools' and not args.archive:
        parser.error('supply --archive pointing to MMULib.lha')
    if not 1 <= args.boots <= 10000 or (args.boots > 1 and args.case != 'soak'):
        parser.error('use 1 to 10000 boots for soak and one for applications')
    maximum = 59000 if args.case == 'doom' else 10000
    if args.frames is None:
        args.frames = maximum if args.case == 'doom' else 1200
    if args.case in apps060.DEMOS and args.frames not in apps060.DEMOS[args.case]:
        parser.error(args.case+' requires a recorded --frames checkpoint '+str(tuple(apps060.DEMOS[args.case])))
    if not 1 <= args.frames <= maximum:
        parser.error(f'expected 1 to {maximum} frames')
    args.out.mkdir()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        root = work/'boot'
        root.mkdir()
        stage(args, root)
        disk = make_disk(work, root)
        env = dict(os.environ, M68060_BOOTS=str(args.boots))
        env.pop('M68060_PAYLOAD', None)
        if args.case == 'pov':
            env['M68060_PAYLOAD'] = str(work/'Renderer')
        if args.case == 'doom':
            env['M68060_PAYLOAD'] = str(doom_wad(args, root))
        with (args.out/'host.log').open('wb') as log, (args.out/'reports').open('wb') as data:
            subprocess.run([args.host, 'suite', args.rom, args.out/'frame.ppm', str(args.frames), disk],
                           timeout=max(180, args.frames//20)*args.boots, stdout=data, stderr=log, env=env, check=True)
    records = [host060.parse(b) for b in (args.out/'reports').read_bytes().split(b'\x04')]
    (args.out/'results.json').write_text(json.dumps(records, indent=2))
    if len(records) != args.boots:
        raise ValueError('incorrect boot count')
    screen = hashlib.sha256((args.out/'frame.ppm').read_bytes()).hexdigest()
    for index, files in enumerate(records, 1):
        errors = verify(args.case, files, screen, args.frames)
        if errors:
            raise ValueError(f'boot {index} failed {errors}')
    if args.stress:
        stats = check_progress((args.out/'host.log').read_text(), args.boots, args.frames)
        (args.out/'progress.json').write_text(json.dumps(stats, indent=2))
    print(args.case, len(records), 'passed', records[-1].get('timed', ''))


if __name__ == '__main__':
    main()
