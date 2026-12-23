#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Assemble only our own programs. BenchBoot supplies the OS and corpus."""
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[2]
files = {}
with tempfile.TemporaryDirectory() as tmp:
    for name, source, flags in [
        ('Speed', 'tests/cm5_speed.s', ['-m68060', '-DP4LAB']),
        ('Guard', 'tests/cm5_guard.s', ['-m68000']),
        ('Tone', 'tools/lab/tone.s', ['-m68000']),
        ('Runner', 'tools/lab/runner.s', ['-m68000']),
    ]:
        path = Path(tmp)/name
        subprocess.run(['vasmm68k_mot','-quiet','-Fhunkexe',*flags,'-o',path,root/source],check=True)
        files['P4Lab/'+name] = path.read_bytes()
files['S/User-Startup'] = b'SYS:P4Lab/Runner\n'
with Path(sys.argv[1]).open('w') as f:
    for i,(name,data) in enumerate(files.items()):
        print(f'static const uint8_t program{i}[]={{'+','.join(map(str,data))+'};',file=f)
        folder,leaf = name.split('/')
        print(f'if (stage_file("{folder}","{leaf}",program{i},sizeof program{i})) return -{i+1};',file=f)
