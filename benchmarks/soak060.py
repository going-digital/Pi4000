"""Continuous Mac AmigaDOS benchmark soak. Requires a private extracted Bench tree."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile

import host060
import pressure060
import suite
import workloads060

DATA = dict(doom='doom1.wad', silk='SilkCut.dat', ocean='OceanMachine.dat',
            star='Starstruck-Final.dat', rift='RiftData.bin')


def names(job):
    if job == "santa":
        return ("Santa",)
    return suite.COMMANDS[job].split()[0], DATA[job]


def prepare(args, work):
    root = work/'boot'
    root.mkdir()
    args.case = 'doom'
    args.stress = False
    workloads060.stage(args, root)
    workloads060.doom_wad(args, root)
    (root/'App').unlink()
    for cmd in ('Avail', 'Delete'):
        shutil.copy(args.system/'C'/cmd, root/'C')

    def assemble(name, source):
        subprocess.run(['vasmm68k_mot', '-quiet', '-m68000', '-Fhunkexe', '-o', root/'C'/name,
                        host060.ROOT/'tests'/source], cwd=work, check=True)

    assemble('Meter', 'cm5_meter.s')
    assemble('Child', 'cm5_child.s')
    manifest = {}
    with (work/'payload').open('wb') as payload:
        for job in args.jobs:
            table = bytearray()
            for name in names(job):
                src = args.santa if job == "santa" else args.bench/job/name
                size = src.stat().st_size
                if not size or payload.tell()+size > 128<<20:
                    raise ValueError('invalid corpus size')
                table.extend(struct.pack('>II32s', payload.tell(), size, ('RAM:'+name).encode()))
                manifest[name] = dict(size=size, sha256=suite.digest(src))
                with src.open('rb') as f:
                    shutil.copyfileobj(f, payload)
            (work/'table.bin').write_bytes(table+bytes(8))
            assemble('Get'+job, 'cm5_fetch.s')
    (args.out/'manifest.json').write_text(json.dumps(manifest, indent=2))
    startup = root/'S/Startup-Sequence'
    prefix = startup.read_text().split(workloads060.DOOM_LAUNCH, 1)[0]
    prefix = prefix.replace('C:Probe\nEcho >RAM:fetch $RC\nRAM:Report fetch\n', '')
    child = '' if args.shared_cli else 'C:Child '
    lines = [prefix, 'FailAt 255', 'C:Meter initial']
    if args.signal_probe or args.signal_pressure:
        assemble('Claim', 'cm5_claim.s')
    if args.signal_pressure:
        # Two free bits, matching the shared shell before Rift in cycle 5.
        lines.extend(['C:Claim']*14)
        lines.append('C:Meter constrained')
    if args.signal_probe:
        for i in range(1, 20):
            lines += [child+'C:Claim', f'Echo >RAM:r-{i} $RC', f'RAM:Report r-{i}', f'C:Meter m-{i}']
        lines.append('C:Probe Quit')
        startup.write_text('\n'.join(lines)+'\n')
        return workloads060.make_disk(work, root)
    for i in range(1, args.rounds+1):
        for job in args.jobs:
            tag = f'{job}-{i}'
            guarded = job in suite.CLEANUP and not (args.original or args.shared_cli)
            launch = child+('C:Guard ' if guarded else '')
            lines += [f'C:Meter pre-{tag}', 'C:Avail >NIL: FLUSH', f'C:Get{job}',
                      'If WARN', f'C:Meter failed-{tag}', 'C:Probe Quit', 'EndIf',
                      f'C:Meter start-{tag}']
            if job == 'doom':
                lines += ['Echo >RAM:PB-Doom.err pending',
                          launch+'RAM:ADoom1.4.1 >NIL: '+workloads060.DOOM_ARGS,
                          f'C:Meter end-{tag}', f'C:Type >RAM:rc-{tag} RAM:PB-Doom.err']
            else:
                command = 'Santa' if job == 'santa' else suite.COMMANDS[job]
                lines += [launch+'RAM:'+command+' >NIL:', f'Echo >RAM:rc-{tag} $RC',
                          f'C:Meter end-{tag}']
            lines += [f'RAM:Report rc-{tag}', f'C:Delete RAM:rc-{tag} QUIET',
                      *[f'C:Delete RAM:{name} QUIET' for name in names(job)],
                      'C:Avail >NIL: FLUSH', f'C:Meter clean-{tag}']
    lines += ['C:Meter final', 'C:Probe Quit']
    startup.write_text('\n'.join(lines)+'\n')
    return workloads060.make_disk(work, root)


def check_job(job, result, frames):
    if frames < 3000:
        raise ValueError(f'{job} ended after only {frames} frames')
    if job == 'doom':
        if (not suite.doom_score(result) or 'pending' in result or 'dbuffer' in result.lower()
                or result.count('Error:') > 1):
            raise ValueError('invalid full timedemo '+repr(result))
    elif result != '0':
        raise ValueError(f'{job} returned {result!r} after {frames} frames')


def check_signals(files, shared):
    initial = pressure060.snapshot(files['initial'])['signals']
    free = 32-initial.bit_count()
    if not 0 < free < 19:
        raise ValueError('unexpected initial signal mask')
    for i in range(1, 20):
        mask = pressure060.snapshot(files[f'm-{i}'])['signals']
        taken = min(free, i) if shared else 0
        if (mask & initial != initial or mask.bit_count() != initial.bit_count()+taken
                or files[f'r-{i}'] != ('20' if shared and i > free else '5')):
            raise ValueError('unexpected signal count or child status at launch '+str(i))
    print('19 signal allocations checked', 'shared shell' if shared else 'isolated shells')


def analyze(out, jobs, rounds, shared=False, original=False):
    files = host060.parse((out/'reports').read_bytes())
    log = (out/'host.log').read_text()
    points = [(int(f), int(c)) for f, c in re.findall(r'^report frame=(\d+) cycles=(\d+)$', log, re.M)]
    if len(points) != len(files) or any(f2 < f1 or c2 <= c1 for (f1, c1), (f2, c2)
                                          in zip(points, points[1:])):
        raise ValueError('missing, reordered or restarted telemetry')
    timing = dict(zip(files, points))
    errors = workloads060.verify('batch', files, None)
    if errors:
        raise ValueError(errors)
    initial = pressure060.snapshot(files['initial'])
    if not 120 << 20 < initial['fast'] < 128 << 20:
        raise ValueError('expanded Fast RAM missing')
    expected = ['initial']
    if 'constrained' in files:
        initial = pressure060.snapshot(files['constrained'])
        if initial['signals'] != 0xfffcffff:
            raise ValueError('signal pressure precondition missing')
        expected.append('constrained')
    rows = []
    by_job = {}
    leaks = []
    for i in range(1, rounds+1):
        for job in jobs:
            tag = f'{job}-{i}'
            phases = ('pre', 'start', 'end', 'rc', 'clean')
            expected.extend(f'{phase}-{tag}' for phase in phases)
            if f'clean-{tag}' not in files:
                raise ValueError('incomplete job '+tag)
            row = {key: pressure060.snapshot(files[f'{key}-{tag}']) for key in phases if key != 'rc'}
            start, c0 = timing['start-'+tag]
            end, c1 = timing['end-'+tag]
            result = files['rc-'+tag]
            check_job(job, result, end-start)
            if not shared and row['clean']['signals'] != initial['signals']:
                raise ValueError('launcher signal leak after '+tag)
            base = by_job.setdefault(job, row['clean'])
            if not (original or shared):
                # Only ADoom incurs a one-time first-launch cost. Catch even
                # a single lost port on a one-round demo run.
                if job != 'doom' and row['clean']['fast'] < row['pre']['fast']:
                    leaks.append(f'{tag} lost Fast RAM during the demo')
                leaks.extend(pressure060.resource_errors(tag, row, base))
            rows.append(dict(job=tag, start_frame=start, frames=end-start, cycles=c1-c0,
                             realtics=suite.doom_score(result) if job == 'doom' else None,
                             change=pressure060.delta(base, row['clean']),
                             opens_change=pressure060.delta(base['opens'], row['clean']['opens']),
                             **row))
    expected.append('final')
    if list(files)[list(files).index('initial'):] != expected:
        raise ValueError('incorrect job sequence or missing completion')
    final = pressure060.snapshot(files['final'])
    if not re.search(r'^cycles=\d+ irq=\d+ frames=\d+ pc=', log, re.M):
        raise ValueError('missing host exit')
    summary = dict(initial=initial, final=final, frames=timing['final'][0],
                   cycles=timing['final'][1], jobs=rows)
    (out/'summary.json').write_text(json.dumps(summary, indent=2))
    if leaks:
        raise ValueError(leaks)
    print(len(rows), 'completed jobs in', summary['frames'], 'frames')
    return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('host', 'rom', 'system', 'libs', 'bench', 'out'):
        parser.add_argument(name, type=Path)
    parser.add_argument('--rounds', type=int, default=7)
    parser.add_argument('--jobs', nargs='+', choices=suite.BATCH, default=suite.BATCH)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--signal-pressure', action='store_true', help='run Rift and ADoom with two free parent signals')
    mode.add_argument('--signal-probe', action='store_true', help='replace applications with 19 signal claims')
    parser.add_argument('--original', action='store_true', help='run without guest cleanup fixes')
    parser.add_argument('--shared-cli', action='store_true', help='diagnose guest signal leaks in the parent shell')
    parser.add_argument('--analyze', action='store_true', help='recheck a completed output directory')
    args = parser.parse_args()
    if not 1 <= args.rounds <= 7 or len(set(args.jobs)) != len(args.jobs):
        parser.error('use 1 to 7 rounds and distinct jobs')
    if args.signal_probe:
        args.jobs = ['doom']
    if args.signal_pressure:
        args.jobs = ['rift', 'doom']
        args.rounds = 1
    if args.analyze:
        return verify(args)
    args.out.mkdir()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        disk = prepare(args, work)
        env = dict(os.environ, M68060_PAYLOAD=str(work/'payload'), M68060_BOOTS='1',
                   M68060_FAST_MB='128', M68060_BLOCKS='1')
        frames = 3000 if args.signal_probe else 3000+120000*len(args.jobs)*args.rounds
        with (args.out/'host.log').open('wb') as log, (args.out/'reports').open('wb') as data:
            subprocess.run([args.host, 'suite', args.rom, args.out/'frame.ppm', str(frames), disk],
                           timeout=frames//10, env=env, stdout=data, stderr=log, check=True)
    verify(args)


def verify(args):
    if args.signal_probe:
        files = host060.parse((args.out/'reports').read_bytes())
        errors = workloads060.verify('batch', files, None)
        if errors:
            raise ValueError(errors)
        check_signals(files, args.shared_cli)
    else:
        analyze(args.out, args.jobs, args.rounds, args.shared_cli, args.original)


if __name__ == '__main__':
    main()
