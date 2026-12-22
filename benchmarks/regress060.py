"""Run cumulative Apple silicon regressions and keep a report even on failure."""
import argparse
import json
import os
from pathlib import Path
import platform
import re
import shlex
import shutil
import statistics
import subprocess
import sys
import time

import apps060
import pressure060
import soak060
import suite
import workloads060

ROOT = Path(__file__).resolve().parents[1]
PY = [sys.executable, '-B']
LEVELS = ('quick', 'standard', 'extended')


def plan(a):
    yield 'offline', [*PY, '-m', 'unittest', 'discover', '-s', 'benchmarks'], {}
    yield 'native', ['bash', 'scripts/test-m68060.sh'], {}
    yield 'host', ['bash', 'scripts/m68060/test-host.sh'], {}
    if a.level == 'quick':
        return
    yield 'build', ['bash', 'scripts/m68060/build-host.sh', a.out/'build'], {}
    if getattr(a, 'os_config', None):
        yield 'os060', [*PY, 'benchmarks/os060.py', a.out/'build/host',
                        a.os_config, a.out/'os060'], {}
    common = [a.out/'build/host', a.rom, a.system, a.libs]
    verified = {'M68060_BLOCKS': 'verify'}
    for case in ['soak', 'tools', *workloads060.APPS, *apps060.CORPUS]:
        for frame in apps060.DEMOS.get(case, [None]):
            name = f'{case}-{frame}' if frame else case
            cmd = [*PY, 'benchmarks/workloads060.py', *common, a.out/name, case]
            if case == 'soak':
                cmd += ['--boots', '4', '--stress']
            elif case == 'tools':
                cmd += ['--archive', a.archive]
            elif case in workloads060.APPS:
                cmd += ['--bench', a.bench]
            else:
                cmd += ['--corpus', a.corpus]
                if a.fetch:
                    cmd.append('--fetch')
            if frame:
                cmd += ['--frames', str(frame)]
            yield name, cmd, verified
    yield 'pressure', [*PY, 'benchmarks/pressure060.py', *common, a.bench, a.out/'pressure'], {
        **verified, 'M68060_LINK': 'chain'}
    if a.level == 'extended':
        cmd = [*PY, 'benchmarks/soak060.py', *common, a.bench, a.out/'continuous']
        if a.soak_from:
            cmd.append('--analyze')
        yield 'continuous', cmd, {}


def import_soak(source, dest, bench):
    # Recheck raw telemetry, never trust a previous summary or edit its files.
    manifest = json.loads((source/'manifest.json').read_text())
    for job in suite.BATCH:
        for name in soak060.names(job):
            if manifest[name]['sha256'] != suite.digest(bench/job/name):
                raise ValueError('different soak input '+name)
    dest.mkdir()
    for item in ('host.log', 'manifest.json', 'reports'):
        shutil.copyfile(source/item, dest/item)


def resources(rows):
    clean = [r['clean'] for r in rows]
    return dict(cleanups=len(clean), fast_first=clean[0]['fast'], fast_last=clean[-1]['fast'],
                fast_min=min(r['fast'] for r in clean),
                fast_change=clean[-1]['fast']-clean[0]['fast'],
                asl_peak=max(r['opens'].get('asl.library', 0) for r in clean),
                opens_change=pressure060.delta(clean[0]['opens'], clean[-1]['opens']))


def measure(name, folder, log):
    data = {}
    if name == 'native':
        data['mpfr'] = 'MPFR edges' in log
        metrics = data['metrics'] = {}
        model = None
        for line in log.splitlines():
            if line in ('68040', '68060'):
                model = line
            match = re.match(r'(SWAP x16|FADD x16|FADD x1|Full data ATC) +([0-9.]+) (ns/\w+)', line)
            if match:
                op, value, units = match.groups()
                label = op if op == 'Full data ATC' else f'{model} {op}'
                metrics[f'{label} {units}'] = float(value)
        data['comparisons'] = re.findall(r'^(?:Emu68 |Musashi |MPFR |Nested FP, ).*passed.*$', log, re.M)
    if (folder/'frame.ppm').is_file():
        data['frame_sha256'] = suite.digest(folder/'frame.ppm')
    if name == 'os060':
        data['systems'] = {row['case']: row['status'] for row in
                           json.loads((folder/'results.json').read_text())}
    if name == 'build':
        data['host_sha256'] = suite.digest(folder/'host')
    if name == 'offline':
        count = re.search(r'Ran (\d+) tests?', log)
        if not count or not int(count[1]):
            raise ValueError('no offline tests ran')
        data['tests'] = int(count[1])
    if name == 'continuous':
        run = json.loads((folder/'summary.json').read_text())
        data['resources'] = resources(run['jobs'])
        data['metrics'] = dict(frames=run['frames'], doom_realtics=statistics.median(
            row['realtics'] for row in run['jobs'] if row['realtics'] is not None))
    if name == 'pressure':
        data['resources'] = resources(json.loads((folder/'pressure.json').read_text())['rounds'])
    if name in apps060.MEASURED:
        record = json.loads((folder/'results.json').read_text())[0]
        before, after = [pressure060.snapshot(record[k]) for k in ('pre', 'post')]
        data['session_delta'] = pressure060.delta(before, after)
        data['opens_change'] = pressure060.delta(before['opens'], after['opens'])
        data['outputs'] = {key: record[key] for key in
                           ('apprc', 'runrc', 'run0', 'run1', 'output', 'whdresult') if key in record}
        if 'sample' in record:
            data['outputs']['copied_bytes'] = len(bytes.fromhex(record['sample']))
    if name == 'doom':
        result = json.loads((folder/'results.json').read_text())[0]
        data['metrics'] = dict(realtics=suite.doom_score(result['timed']))
    return data


def compare(row, previous):
    if not previous or previous['status'] != 'pass' or row['status'] != 'pass':
        return
    row['change_percent'] = {
        k: round(100*(value/base-1), 3)
        for k, value in row.get('metrics', {}).items()
        if (base := previous.get('metrics', {}).get(k))}
    if 'frame_sha256' in row and 'frame_sha256' in previous:
        row['same_frame'] = row['frame_sha256'] == previous['frame_sha256']


def save(out, report):
    tmp = out/'pending.json'
    tmp.write_text(json.dumps(report, indent=2)+'\n')
    tmp.replace(out/'report.json')
    lines = [f"# {report['level'].title()} regression ({report['status']})", '',
             f"Git revision `{report['revision']}`" + (' with local edits' if report['dirty'] else ''),
             '', f"{report['platform']}, seed {report['seed']}", '']
    if report['baseline']:
        lines += [f"Compared with `{report['baseline']}`", '']
    if report['imported_soak']:
        lines += ['Continuous soak uses separately captured raw reports.', '']
    lines += ['| Stage | Result | Seconds | Frame vs baseline |',
              '|---|---|---:|---|']
    details = []
    for name, row in report['results'].items():
        frame = {True: 'same', False: 'changed'}.get(row.get('same_frame'), '')
        lines.append(f"| {name} | {row['status']} | {row.get('seconds', '')} | {frame} |")
        if 'systems' in row:
            details += ['## OS compatibility', '']
            details.extend(f'- {case} — {status}' for case, status in row['systems'].items())
            details.append('')
        if 'error' in row:
            details += [f"## {name} failure", '', '```', row['error'], '```', '',
                        'Reproduce from the repository root with a fresh output path.', '',
                        '```sh', row['command'], '```', '']
        if 'metrics' in row:
            details += [f'## {name} measurements', '', '| Metric | Value | Change |', '|---|---:|---:|']
            for key, value in row['metrics'].items():
                diff = row.get('change_percent', {}).get(key)
                change = '' if diff is None else f'{diff:+.3f}%'
                details.append(f'| {key} | {value} | {change} |')
            details.append('')
        if 'resources' in row:
            d = row['resources']
            details += [f"{name} had {d['cleanups']} cleanups, {d['fast_change']:+,} Fast bytes "
                        f"from first to last and a peak of {d['asl_peak']} ASL opens after cleanup.", '']
    (out/'report.md').write_text('\n'.join(lines+['']+details)+'\n')


def run(a):
    prior = json.loads(a.baseline.read_text()) if a.baseline else {}
    if prior and prior.get('status') != 'pass':
        raise ValueError('baseline must be a passing report')

    def git(*cmd):
        return subprocess.check_output(['git', *cmd], cwd=ROOT, text=True).strip()

    env = {k: v for k, v in os.environ.items() if not k.startswith('M68060_')}
    base = {'M68060_SEED': str(a.seed)}
    if a.musashi:
        base['M68060_MUSASHI'] = '1'
    report = dict(status='running', level=a.level, revision=git('rev-parse', 'HEAD'),
                  dirty=bool(git('status', '--porcelain', '--untracked-files=no')),
                  platform=platform.platform(), seed=a.seed, musashi=a.musashi,
                  baseline=prior.get('revision'), results={},
                  imported_soak=str(a.soak_from) if a.soak_from else None)
    if a.rom:
        report['rom_sha256'] = suite.digest(a.rom)
        if prior and prior.get('rom_sha256', report['rom_sha256']) != report['rom_sha256']:
            raise ValueError('different baseline ROM')
    report['python'] = platform.python_version()
    report['compiler'] = subprocess.check_output(['clang', '--version'], text=True).splitlines()[0]
    a.out.mkdir(parents=True)
    for name, cmd, flags in plan(a):
        flags = {**base, **flags}
        if name == 'native' and a.musashi and 'PYTHONPATH' in env:
            flags['PYTHONPATH'] = env['PYTHONPATH']
        cmd = list(map(str, cmd))
        command = shlex.join(['env', *[f'{k}={v}' for k, v in flags.items()], *cmd])
        row = report['results'][name] = dict(status='running', command=command)
        save(a.out, report)
        print(name, 'starting', flush=True)
        start = time.monotonic()
        log = a.out/(name+'.log')
        try:
            if name == 'continuous' and a.soak_from:
                import_soak(a.soak_from, a.out/name, a.bench)
            with log.open('w') as stream:
                result = subprocess.run(cmd, cwd=ROOT, env=env | flags, stdout=stream,
                                        stderr=subprocess.STDOUT)
            row['exit'] = result.returncode
            content = log.read_text(errors='replace')
            if result.returncode:
                raise ValueError(content[-900:] or 'see '+log.name)
            row.update(measure(name, a.out/name, content))
            row['status'] = 'pass'
            if name == 'continuous':
                row['source'] = 'rechecked' if a.soak_from else 'fresh'
            compare(row, prior.get('results', {}).get(name))
        except (OSError, KeyError, ValueError, IndexError) as error:
            row.update(status='fail', error=str(error))
        row['seconds'] = round(time.monotonic()-start, 3)
        print(name, row['status'], row['seconds'], flush=True)
        save(a.out, report)
        if name == 'build' and row['status'] != 'pass':
            break
    passed = all(r['status']=='pass' for r in report['results'].values())
    report['status'] = 'pass' if passed else 'fail'
    save(a.out, report)
    return 0 if passed else 1


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('level', choices=LEVELS)
    cli.add_argument('out', type=Path)
    inputs = ('rom', 'system', 'libs', 'archive', 'bench', 'corpus')
    for option in (*inputs, 'baseline', 'soak-from', 'os-config'):
        cli.add_argument('--'+option, type=Path)
    cli.add_argument('--seed', type=int, default=68060)
    cli.add_argument('--musashi', action='store_true')
    cli.add_argument('--fetch', action='store_true')
    a = cli.parse_args()
    if a.level != 'quick' and any(getattr(a, key) is None for key in inputs):
        cli.error('supply '+' '.join('--'+key for key in inputs))
    if a.os_config and a.level == 'quick':
        cli.error('--os-config requires standard or extended')
    if a.soak_from and a.level != 'extended':
        cli.error('--soak-from requires extended')
    if a.out.exists():
        cli.error('output must be new')
    for k, v in vars(a).items():
        if isinstance(v, Path):
            setattr(a, k, v.resolve())
    return run(a)


if __name__ == '__main__':
    sys.exit(main())
