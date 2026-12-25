"""Compare strict, stock Hybrid and packed Hybrid using identical private disks."""
import hashlib
import json
import os
from pathlib import Path
import statistics
import subprocess
import sys

if len(sys.argv) != 7:
    sys.exit("usage: bench-hybrid.py STRICT HYBRID ROM WORKBENCH.ADF SYSINFO.ADF NEW-DIR")
strict, hybrid, rom, wb, sysinfo, out = map(Path, sys.argv[1:])
out.mkdir()
for name, disk, frames in [('wb', wb, 1100), ('sys', sysinfo, 1200)]:
    times = {key: [] for key in ('strict', 'legacy', 'packed')}
    hashes = {}
    for i in range(3):
        for j in range(3):
            mode = list(times)[(i+j) % 3]
            env = {k: v for k, v in os.environ.items() if not k.startswith('M68060_')}
            if mode == 'legacy':
                env['M68060_LEGACY_CACHE'] = '1'
            if name == 'sys':
                env.update(M68060_FAST_MB='128', M68060_BLOCKS='1')
            stem = out / f'{name}-{mode}-{i}'
            profile = stem.with_suffix('.json')
            shot = stem.with_suffix('.ppm')
            host = strict if mode == 'strict' else hybrid
            subprocess.run([host, 'rom', rom, shot, str(frames), disk], check=True,
                           env=dict(env, M68060_PROFILE=str(profile)))
            data = json.loads(profile.read_text())
            digest = hashlib.sha256(shot.read_bytes()).hexdigest()
            if hashes.setdefault(mode, digest) != digest or data['frames'] != frames:
                sys.exit(f'Unstable frame in {stem}')
            times[mode].append(data['ns']/1e9)
            print(stem.name, data['publish'], data['code_bytes'], digest, flush=True)
    if hashes['packed'] != hashes['legacy']:
        sys.exit('Hybrid cache changed the picture')
    for mode, samples in times.items():
        print(name, mode, statistics.median(samples), samples, flush=True)
