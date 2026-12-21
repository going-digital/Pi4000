"""Paired Mac host measurements for validated region exits."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import statistics
import subprocess
import tempfile

import host060
import pressure060
import workloads060

MODES = ('dispatch', 'chain', 'direct')


def validate(mode, p):
    if (not 0 < p['publish'] <= p['dispatch'] or not p['attempts']
            or not p['ns'] or not p['code_bytes'] or p['displaced'] > p['publish']):
        raise ValueError('invalid translation counters')
    probes = sum(p[k] for k in ('primary', 'secondary', 'overflow', 'misses', 'blocked'))
    if probes != (p['attempts'] if mode == 'chain' else 0):
        raise ValueError('unaccounted exits')
    if mode == 'chain' and not p['primary']:
        raise ValueError('no chain hits')


def run(args, case, disk, mode, name, verify=False):
    out = args.out/name
    profile = args.out/(name+'.json')
    env = dict(os.environ, M68060_PROFILE=str(profile),
               M68060_BLOCKS='verify' if verify else '1', M68060_LINK=mode)
    env.pop('M68060_EDGES', None)
    if verify:
        env['M68060_EDGES'] = str(args.out/(name+'.csv'))
    env.pop('M68060_PAYLOAD', None)
    env['M68060_BOOTS'] = '1'
    frames = 1200
    if case == 'doom':
        env['M68060_PAYLOAD'] = str(disk.parent/'payload')
        frames = 59000
    out.mkdir()
    with (out/'host.log').open('wb') as log, (out/'reports').open('wb') as data:
        subprocess.run([args.host, 'suite', args.rom, out/'frame.ppm', str(frames), disk],
                       timeout=180, stdout=data, stderr=log, env=env, check=True)
    files = host060.parse((out/'reports').read_bytes())
    if case == 'doom':
        errors = pressure060.analyze(files, 1, 8, False)['errors']
        pressure060.snapshot(files.get('board', ''))
    else:
        screen = hashlib.sha256((out/'frame.ppm').read_bytes()).hexdigest()
        errors = workloads060.verify(case, files, screen, frames)
    if errors:
        raise ValueError(errors)
    p = json.loads(profile.read_text())
    validate(mode, p)
    for file in ('frame.ppm', 'reports'):
        p[file] = hashlib.sha256((out/file).read_bytes()).hexdigest()
    return p


def compare(runs):
    for key in ('cycles', 'frames', 'attempts', 'frame.ppm', 'reports'):
        if len({p[key] for samples in runs.values() for p in samples}) != 1:
            raise ValueError('paired runs disagree on '+key)
    return {k: statistics.median(p['ns'] for p in samples)/1e6 for k, samples in runs.items()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('host', 'rom', 'system', 'libs', 'bench', 'out'):
        parser.add_argument(name, type=Path)
    parser.add_argument('--repeat', type=int, default=3)
    parser.add_argument('--cases', nargs='+', choices=('sysinfo', 'aibb', 'doom'),
                        default=['sysinfo', 'aibb', 'doom'])
    args = parser.parse_args()
    if args.repeat < 1:
        parser.error('expected a positive repeat count')
    args.out.mkdir()
    results = {}
    for case in args.cases:
        # ADF metadata changes between builds. Give every mode the same bytes.
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            root = work/'boot'
            root.mkdir()
            config = argparse.Namespace(**vars(args), case=case, stress=False,
                                        control=False, rounds=1, tics=8)
            if case == 'doom':
                pressure060.prepare(config, root, work)
            else:
                workloads060.stage(config, root)
            disk = workloads060.make_disk(work, root)
            checked = run(args, case, disk, 'chain', case+'-checked', True)
            runs = {k: [] for k in MODES}
            for i in range(args.repeat):
                offset = i % len(MODES)
                for mode in MODES[offset:]+MODES[:offset]:
                    runs[mode].append(run(args, case, disk, mode, f'{case}-{i}-{mode}'))
        medians = compare(runs)
        results[case] = dict(checked=checked, runs=runs, median_ms=medians)
        (args.out/'summary.json').write_text(json.dumps(results, indent=2))
        print(case, medians, flush=True)


if __name__ == '__main__':
    main()
