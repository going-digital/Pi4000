#!/usr/bin/env python3
"""Replay a staged Pi4000 AmigaDOS launcher on a disposable Copperline hardfile."""
import argparse
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile

import suite


def validate(job, launcher, markers, out):
    """Check exact markers. Only the non-synthetic Doom run produces a score."""
    starts = re.findall(r'pb-start-([a-z]+-\d+)', launcher)
    if not starts or len(set(starts)) != len(starts):
        raise ValueError('missing or duplicate launch commands')
    if job == 'flow':
        rounds, extra = divmod(len(starts), len(suite.BATCH))
        order = [f'{name}-{i}' for i in range(1, rounds+1) for name in suite.BATCH]
        if extra or starts != order:
            raise ValueError('batch order mismatch')
    elif starts != [f'{job}-{i+1}' for i in range(len(starts))]:
        raise ValueError('unexpected job sequence')
    if job not in ('flow', 'doom'):
        if 'pb-start-' + starts[0] not in markers or any(m.startswith('pb-fail-') for m in markers):
            raise ValueError('missing start or guest failure')
        return {'status': 'manual review', 'markers': markers}
    expected = []
    for name in starts:
        # The synthetic Doom command produces no score and must fail the guest check.
        failure = job == 'flow' and name.split('-')[0] in ('star', 'doom')
        expected.extend(['pb-start-' + name, ('pb-fail-' if failure else 'pb-end-') + name])
    if sorted(markers) != sorted(expected):
        raise ValueError(f'incomplete or unexpected {job} markers. Inspect markers.txt and frame.png')
    result = {'status': 'passed', 'job': job, 'launches': len(starts)}
    if job == 'doom':
        scores = []
        for name in starts:
            ticks = suite.doom_score((out / (name + '.txt')).read_text(errors='replace'))
            log = (out / (name + '.log')).read_text(errors='replace')
            frames = re.search(r'Total number of frames\s*=\s*(\d+)', log)
            if (not ticks or '-nodraw' in launcher.lower() or '-noblit' in launcher.lower()
                    or 'Resolution: 320 x 200' not in log or 'Playing demo demo3.lmp' not in log
                    or 'Screen Mode $00021000' not in log or not frames or not int(frames[1])):
                raise ValueError('missing or invalid rendered demo3 score')
            scores.append({'frames': int(frames[1]), 'gametics': 2134, 'realtics': ticks, 'fps': round(35 * 2134 / ticks, 2)})
        result['copperline_only'] = scores
    return result


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('job', choices=['flow','doom','state','silk','ocean','star','rift','sysinfo','aibb','turrican'])
    cli.add_argument('--boot', type=Path, help='fresh BenchBoot from suite.py prepare --system')
    cli.add_argument('--rom', type=Path, required=True)
    cli.add_argument('--out', type=Path, required=True, help='new directory for results')
    cli.add_argument('--seconds', type=int, default=None, help='emulated seconds per capture')
    cli.add_argument('--mhz', type=int)
    cli.add_argument('--app', default='/Applications/Copperline.app/Contents/MacOS/copperline')
    cli.add_argument('--av', action='store_true', help='capture the demo with audio and analyse every frame')
    cli.add_argument('--adf', type=Path, help='State of the Art floppy image')
    args = cli.parse_args()
    if args.av and args.job not in ('state','silk','ocean','star','rift'):
        cli.error('--av requires a demo')
    if args.job == 'state' and not (args.av and args.adf and args.adf.is_file()):
        cli.error('state requires --av and --adf')
    if args.av:
        import avcheck
    if not args.boot and args.job != 'state':
        cli.error('--boot is required for hardfile runs')
    source = args.boot.resolve() if args.boot else None
    out = args.out.resolve()
    if (source and out.is_relative_to(source)) or not args.rom.is_file():
        cli.error('check the ROM path and choose an output outside BenchBoot')
    if args.mhz is None:
        args.mhz = 80 if args.av and args.job == 'rift' else 100
    if not 1 <= args.mhz <= 100 or (args.seconds is not None and args.seconds <= 0):
        cli.error('use 1 to 100 MHz and a positive capture interval')
    if args.job != 'state' and not (source / 'Bench/batch').is_file():
        cli.error('expected BenchBoot from suite.py prepare --system')
    out.mkdir(parents=True)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        if args.job == 'state':
            conf = work/'amiga.toml'
            conf.write_text('[floppy.df0]\npath = ' + json.dumps(str(args.adf.resolve())) +
                            '\nwrite_protected = true\n')
            seconds = args.seconds or 380
            avcheck.capture([args.app, '-c', str(conf), '--model', 'A500OCS', '--video', 'PAL',
                             str(args.rom.resolve())], out, seconds*50, max(900, seconds*8))
            report = avcheck.analyse(out, 'state', [])
            print(report['status'])
            if report['status'] == 'invalid capture':
                raise SystemExit(1)
            return
        root = work / 'boot'
        if work.is_relative_to(source):
            cli.error('choose a boot folder outside the temporary directory')
        shutil.copytree(source, root, symlinks=True)
        if any(f.is_symlink() for f in root.rglob('*')):
            cli.error('use a self-contained boot folder')
        bench = root / 'Bench'
        if (bench/'started').exists() or list(bench.glob('pb-*')) or list(bench.glob('doom-*.txt')):
            cli.error('use a freshly staged copy')
        # Only edit files in the temporary copy. Short FFS filenames are required.
        for folder in bench.iterdir():
            if folder.is_dir() and (args.job == 'flow' or folder.name != args.job):
                shutil.rmtree(folder)
        for folder in (bench/'ocean', bench/'ocean/Bonus'):
            (folder/"Ocean Machine's Project Plan.jpg").unlink(missing_ok=True)
        job = args.job
        script = 'batch' if job == 'flow' else 'run-' + job
        hook = next((p for p in root.iterdir() if p.name.lower() == 's'), root/'s')
        user = next((p for p in hook.iterdir() if p.name.lower() == 'user-startup'), hook/'user-startup')
        data, count = re.subn(rb'Execute SYS:Bench/(?:batch|run-[a-z]+)',
                              ('Execute SYS:Bench/' + script).encode(), user.read_bytes())
        if count != 1 or not (bench/script).is_file():
            cli.error('missing launcher or one-shot User-Startup hook')
        user.write_bytes(data)
        if job == 'flow':
            # Two-instruction Amiga programs return 0 or 10. No real benchmark scores.
            for name, exe in [('doom','ADoom1.4.1'),('silk','SilkCut.exe'),('star','Starstruck-Final.exe'),
                              ('rift','Rift.exe'),('ocean','OceanMachine.exe')]:
                (bench/name).mkdir()
                code = 0x700a4e75 if name == 'star' else 0x70004e75
                (bench/name/exe).write_bytes(struct.pack('>10I',1011,0,1,0,0,1,1001,1,code,1010))
        launcher = (bench/script).read_text()
        runs = launcher.count('pb-start-doom-')
        seconds = args.seconds or (240 * runs if job == 'doom' else 60)
        if args.av:
            if launcher.count('pb-start-') != 1:
                cli.error('stage a single pass with --repeat 1')
            seconds = args.seconds or 540
        shutil.copy(bench/script, out/'launcher.txt')
        hdf = work/'test.hdf'
        cmd = ['xdftool', str(hdf), 'create', 'size=64Mi', '+', 'format', 'Test', 'ffs']
        for path in sorted(root.iterdir()):
            cmd.extend(['+', 'write', str(path)])
        subprocess.run(cmd, check=True, cwd=work)
        conf = work/'amiga.toml'
        conf.write_text('[ide]\nmaster = ' + json.dumps(str(hdf)) + '\n')
        cpu = '68040' if args.av and job == 'rift' else '68030'
        command = [args.app, '-c', str(conf), '--model','A1200','--cpu',cpu,
                   '--cpu-clock',str(args.mhz),'--fpu','--no-jit','--video','PAL',
                   '--chip','2M','--accelerator','128M']
        if args.av:
            avcheck.capture(command+[str(args.rom.resolve())], out, seconds*50, max(900, seconds*8))
        else:
            with (out/'copperline.log').open('w') as log:
                subprocess.run(command+['--noaudio','--screenshot-after',str(seconds),
                                        str(out/'frame.png'),str(args.rom.resolve())],
                               check=True, cwd=work, stdout=log, stderr=subprocess.STDOUT,
                               timeout=max(900, seconds * 5))
        listing = subprocess.check_output(['xdftool',str(hdf),'list']).decode('latin1')
        markers = re.findall(r'^\s*(pb-(?:start|end|fail)-[a-z]+-\d+)\s', listing, re.M)
        (out/'markers.txt').write_text('\n'.join(sorted(markers))+'\n')
        for f in re.findall(r'^\s*(doom-\d+\.(?:txt|log))\s', listing, re.M):
            (out/f).write_bytes(subprocess.check_output(['xdftool',str(hdf),'type','Bench/'+f]))
        if args.av:
            result = avcheck.analyse(out, job, sorted(markers))
            result.update(cpu=cpu)
        else:
            result = validate(job, launcher, markers, out)
        result.update(mhz=args.mhz, emulated_seconds=seconds,
                      emulator=subprocess.check_output([args.app, '--version'],
                                                       stderr=subprocess.STDOUT, text=True).strip())
        print(result['status'] if args.av else json.dumps(result, indent=2))
        (out/'result.json').write_text(json.dumps(result, indent=2)+'\n')
        if args.av and result['status'] != 'returned':
            raise SystemExit(1)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, subprocess.SubprocessError) as exc:
        raise SystemExit(str(exc))
