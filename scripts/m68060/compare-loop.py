#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Time baseline and the current Apple silicon build with identical guest inputs."""
import hashlib
import json
import os
from pathlib import Path
import statistics
import subprocess
import sys

if len(sys.argv) != 7:
    sys.exit("usage: compare-loop.py baseline NEW ROM WB.ADF BENCH_DIR NEW_DIR")
old, new, rom, wb, bench, out = map(Path, sys.argv[1:])
out.mkdir()
env = {k: v for k, v in os.environ.items() if not k.startswith('M68060_') and k != 'TRACE'}
results = {}
for job, frames, runs in [('wb', 1100, 3), ('sys', 1200, 3), ('speed', 1800, 1),
                          ('speed2', 1800, 1), ('speed4', 1800, 1),
                          ('speed8', 1800, 1), ('doom', 2200, 1)]:
    disk = wb if job == 'wb' else bench/('doom.adf' if job == 'doom' else 'sysinfo.adf')
    settings = dict(env, M68060_CPU_RATE=job[5:] if job.startswith('speed') and len(job)>5 else '1',
                    M68060_FAST_MB='16' if job == 'wb' else '128')
    if job.startswith('speed'):
        settings['M68060_SYSINFO_CLICK'] = '300,388'
    if job == 'doom':
        settings['M68060_PAYLOAD'] = str(bench/'doom.payload')
    samples = {'baseline': [], 'new': []}
    digest = None
    for trial in range(runs):
        order = [('baseline', old), ('new', new)]
        for label, binary in (order[::-1] if trial % 2 else order):
            stem = out/f'{job}-{label}-{trial}'
            profile = stem.with_suffix('.json')
            shot = stem.with_suffix('.ppm')
            with stem.with_suffix('.log').open('wb') as log:
                subprocess.run([binary, 'suite' if job == 'doom' else 'rom', rom, shot,
                                str(frames), disk], check=True, timeout=240, stderr=log,
                               stdout=subprocess.DEVNULL, env=dict(settings, M68060_PROFILE=str(profile)))
            data = json.loads(profile.read_text())
            actual = hashlib.sha256(shot.read_bytes()).hexdigest()
            if digest is None:
                digest = actual
            if (actual != digest or data['frames'] != frames or data['tc'] & 0x8000 or
                    data['cpu'] != '68060 Hybrid (no MMU)' or
                    data['cpu_rate'] != int(settings['M68060_CPU_RATE'])):
                sys.exit(f'Frame or CPU mismatch at {stem}')
            if label == 'new' and not (data['chained'] and data['extended_moves'] and
                                       data['stack_ops'] and sum(data['samples'].values())):
                sys.exit(f'Missing execution or profile coverage at {stem}')
            samples[label].append(data['ns']/1e9)
    speedup = statistics.median(samples['baseline'])/statistics.median(samples['new'])
    results[job] = dict(samples=samples, speedup=speedup, sha256=digest)
    print(job, samples, f'{speedup:.3f}x', flush=True)
    (out/'results.json').write_text(json.dumps(results, indent=2)+'\n')
