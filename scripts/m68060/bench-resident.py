#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Same-machine comparison with SM24 using the private SysInfo 4.4 disk."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

if len(sys.argv) != 6:
    sys.exit("usage: bench-resident.py HYBRID ROM WB.ADF SYSINFO.ADF NEW-DIR")
host, rom, wb, sysinfo, out = map(Path, sys.argv[1:])
out.mkdir()
for name, disk, frames in [('wb', wb, 1100), ('sys', sysinfo, 1200), ('speed', sysinfo, 1800)]:
    reference = None
    for rate in ('sm24', '1', '2', '4'):
        stem = out / f'{name}-{rate}'
        profile = stem.with_suffix('.json')
        shot = stem.with_suffix('.ppm')
        env = {k: v for k, v in os.environ.items() if not k.startswith('M68060_') and k != 'TRACE'}
        if name != 'wb':
            env['M68060_FAST_MB'] = '128'
            if rate == 'sm24':
                env['M68060_BLOCKS'] = '1'
        if rate != 'sm24':
            env['M68060_CPU_RATE'] = rate
        if name == 'speed':
            env['M68060_SYSINFO_CLICK'] = '300,388'
        with stem.with_suffix('.log').open('w') as log:
            subprocess.run([host, 'rom', rom, shot, str(frames), disk], check=True,
                           env=dict(env, M68060_PROFILE=str(profile)), stderr=log, timeout=240)
        data = json.loads(profile.read_text())
        digest = hashlib.sha256(shot.read_bytes()).hexdigest()
        if data['frames'] != frames or data['tc'] & 0x8000 or data['cpu'] != '68060 Hybrid (no MMU)':
            sys.exit(f'Bad frame count or CPU mode in {stem}')
        if rate != 'sm24' and (not data['native_ops'] or data['cpu_rate'] != int(rate)):
            sys.exit(f'No resident JIT or wrong rate in {stem}')
        if rate == 'sm24':
            reference = digest
        elif (rate == '1' or name != 'speed') and reference != digest:
            sys.exit(f'Different reference picture in {stem}')
        if name == 'speed' and rate not in ('sm24', '1') and reference == digest:
            sys.exit(f'Unchanged speed card in {stem}')
        print(stem.name, round(data['ns']/1e9, 3), digest, flush=True)
