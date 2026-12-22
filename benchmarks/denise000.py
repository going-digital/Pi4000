#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Audit stock PAL ECS Denise reload and window timing."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import csv
import json
import os
from pathlib import Path
import subprocess

import a500
import agnus000
import vamiga000


def run(args,disk):
    name = disk.stem
    image,trace,log = (args.out/(name+ext) for ext in ('.ppm','.csv','.log'))
    flags = ['--8372a','--8373']
    env = {k:v for k,v in os.environ.items() if not k.startswith('A500_TRACE')}
    env.update(A500_TRACE=str(trace),A500_TRACE_FRAME='520')
    with log.open('w') as stream:
        subprocess.run([args.host.resolve(),*flags,args.rom,image,'520',args.root/disk],
                       stderr=stream,check=True,env=env,timeout=120)
    row = a500.verify(name,log.read_text(),image,520,flags)
    with trace.open() as stream:
        row['field'] = agnus000.audit(csv.DictReader(stream))
    return row


def dots(case,step):
    # Each $cccc word contributes four pairs of lit lores pixels.
    # Measured transition on the fifteen-row Copper sweep, in row order.
    phase = (step + (8 if case in (2,4) else 0)) % 16
    paired = 6 <= phase < 14
    if case in (3,4):
        paired = not paired
    odd = (step-6)%16
    even = (odd+8)%16 if case in (2,4) else odd
    palette = [(0,0,0),(0,255,255),(255,51,51),(68,68,255)]
    def lit(x):
        return 0<=x<16 and x%4<2
    return [palette[lit(x-odd)+2*(paired and lit(x-even))] for x in range(32) for _ in range(2)]


def edges(name):
    # Hardware test offsets $60 through $63, repeated with opposite writes.
    shift = 4 if name[6] in '34' else 0
    if name.endswith('b'):
        return [559+shift]*7+[783]*5, [82]*7+[-1]*5
    return [623+shift]*7+[559+shift]*5, [114+shift]*7+[82]*5


def verify(args,name,row):
    from PIL import Image
    with Image.open(args.out/(name+'.ppm')) as image:
        pixels = image.convert('RGB').load()
    if name.startswith('bpl0dat'):
        with (args.out/(name+'.csv')).open() as stream:
            strobes = [(int(r['vpos']),int(r['hpos'])) for r in csv.DictReader(stream)
                       if r['op']=='D3' and r['data']=='0110']
        if strobes!=[(v,78) for v in range(66,96,2)] or row['field']['grants'].get('bitplane'):
            raise ValueError(f'{name} unexpected DMA or strobes {strobes}')
        row['strobes'] = strobes
        for i,(v,h) in enumerate(strobes):
            actual = [pixels[x,2*(v-26)] for x in range(154,218)]
            expected = dots(int(name[-1]),i)
            if actual!=expected:
                x = next(x for x in range(64) if actual[x]!=expected[x])
                raise ValueError(f'{name} v={v} x={154+x} {actual[x]} expected {expected[x]}')
        row['observed'] = '15 manual rows'
    else:
        def visible(v):
            return [x for x in range(800) if any(pixels[x,2*(v-26)])]
        actual = ([max(visible(v),default=-1) for v in range(67,91,2)],
                  [min(visible(v),default=-1) for v in range(99,123,2)])
        if actual!=edges(name):
            raise ValueError(f'{name} unexpected window edges {actual}')
        following = [min(visible(v),default=-1) for v in range(68,92,2)]
        expected = edges(name[:-1])[1] if name.endswith('b') else [82]*12
        if following!=expected:
            raise ValueError(f'{name} incorrect following line starts {following}')
        row['following_starts'] = following
        row['observed'] = actual


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('root','out'):
        parser.add_argument(name,type=Path)
    for name in ('--host','--rom'):
        parser.add_argument(name,type=Path,required=True)
    parser.add_argument('--fetch',action='store_true')
    parser.add_argument('--jobs',type=int,default=2)
    args = parser.parse_args()
    manifest = json.loads(Path(__file__).with_suffix('.json').read_text())
    vamiga000.check(args.root,manifest,args.fetch)
    disks = [Path(p) for p in manifest['files'] if p.endswith('.adf')]
    if len(disks)!=12:
        raise ValueError('incomplete Denise corpus')
    args.out.mkdir(parents=True)

    def check(disk):
        ref, = (Path(p) for p in manifest['files'] if Path(p).parent==disk.parent and Path(p)!=disk)
        row = run(args,disk)
        row['reference'] = str(ref)
        verify(args,disk.stem,row)
        print(disk.stem,row['observed'],flush=True)
        return disk.stem,row

    with ThreadPoolExecutor(args.jobs) as pool:
        results = dict(pool.map(check,disks))
    (args.out/'results.json').write_text(json.dumps(results,indent=2)+'\n')


if __name__=='__main__':
    main()
