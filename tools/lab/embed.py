#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Assemble only our own programs. BenchBoot supplies the OS and corpus."""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[2]
files = {}
profile = sys.argv[2] if len(sys.argv) > 2 else 'off'
extras = sys.argv[4:5] == ['ON']
if extras:
    sys.path.insert(0, str(root/'benchmarks'))
    import utilities
    utilities.stage(files, Path(os.environ['P4_APP_CACHE']), os.environ['P4_APPS'].split(','))
with tempfile.TemporaryDirectory() as tmp:
    if profile != 'off':
        from cpu_files import stage
        stage(files, 'mmu' if profile == 'shadow' else profile, tmp)
    for name, source, flags in [
        ('Speed', 'tests/cm5_speed.s', ['-m68060', '-DP4LAB']),
        ('Guard', 'tests/cm5_guard.s', ['-m68000']),
        ('Tone', 'tools/lab/tone.s', ['-m68000']),
        ('Runner', 'tools/lab/runner.s', ['-m68000']),
    ]:
        if name == 'Speed' and profile in ('040', '060', 'peak', 'flat', 'hybrid'):
            flags.append('-DARM_CLOCK')
            if profile == 'hybrid' and os.environ.get('P4_FP_REGISTERS') == '1':
                flags.append('-DFP_REGISTERS')
        if name == 'Runner' and profile != 'off':
            flags.append('-DCPUTRIAL')
            if profile == 'hybrid':
                flags.append('-DHYBRID')
                if extras:
                    flags.append('-DUTILITIES')
        path = Path(tmp)/name
        subprocess.run(['vasmm68k_mot','-quiet','-Fhunkexe',*flags,'-o',path,root/source],check=True)
        files['P4Lab/'+name] = path.read_bytes()
files['S/User-Startup'] = b'SYS:P4Lab/Runner\n'
with Path(sys.argv[1]).open('w') as f:
    if profile != 'off' and sys.argv[3:4] != ['ON']:
        from cpu_files import short_demo, TICS
        start,digest = short_demo(Path(os.environ['P4_WAD']).read_bytes())
        print('static const uint8_t expected[]={'+','.join(map(str,digest))+'};',file=f)
        print(f'if (stage_quick({start}, {TICS}, expected)) return -50;',file=f)
    for i,(name,data) in enumerate(files.items()):
        print(f'static const uint8_t program{i}[]={{'+','.join(map(str,data))+'};',file=f)
        folder,leaf = name.split('/')
        print(f'if (stage_file("{folder}","{leaf}",program{i},sizeof program{i})) return -{i+1};',file=f)
