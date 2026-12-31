#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Audit stock PAL OCS and ECS sprite attachment and collision registers."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import csv
import json
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

from PIL import Image

import a500
import agnus000
import vamiga000


def photo_word(image):
    # Use the central column to avoid the skew at the monitor edges.
    # Fit the sixteen red separators before sampling the grey bars.
    im = image.convert('RGB').resize((256,384))
    levels = [im.getpixel((128,y)) for y in range(384)]
    def red(y):
        r,g,b = levels[y]
        return r-g
    def fit(top,step):
        return sum(max(red(round(top+i*step)+d) for d in (-1,0,1)) for i in range(16))
    score,top,step = max(((fit(y,p/10),y,p/10) for y in range(94,130) for p in range(104,117)
                         if min(levels[y+5])>=145), default=(0,0,0))
    if score<1200:
        raise ValueError('missing collision markers')
    bars = [min(levels[round(top+(i+0.5)*step)]) for i in range(16)]
    if any(100<x<145 for x in bars):
        raise ValueError(f'uncertain collision levels {bars}')
    return sum((x>=145)<<(15-i) for i,x in enumerate(bars))


def guest_word(image):
    levels = {(51,51,51):0, (204,204,204):1}
    word = 0
    for i in range(16):
        colour = image.getpixel((400,148+16*i))
        if colour not in levels:
            raise ValueError(f'bad bit {15-i} colour {colour}')
        word = 2*word+levels[colour]
    return word


def run(args,manifest,disk,model):
    name = model+'-'+disk.stem
    image,log = (args.out/(name+ext) for ext in ('.ppm','.log'))
    flags = ['--8372a','--8373'] if model=='ecs' else []
    env = {k:v for k,v in os.environ.items() if not k.startswith('A500_TRACE')}
    with TemporaryDirectory(dir=args.out) as tmp:
        trace = Path(tmp)/'field.csv'
        env.update(A500_TRACE=str(trace),A500_TRACE_FRAME='520')
        with log.open('w') as stream:
            subprocess.run([args.host.resolve(),*flags,args.rom,image,'520',args.root/disk],
                           stderr=stream,check=True,env=env,timeout=120)
        row = a500.verify(name,log.read_text(),image,520,flags)
        with trace.open() as stream:
            row['field'] = agnus000.audit(csv.DictReader(stream))
        if not row['field']['grants'].get('sprite'):
            raise ValueError(f'{name} no sprite DMA')
        if disk.stem.startswith('attached'):
            if row['frame_sha256']!=manifest['frames'][disk.stem]:
                raise ValueError(f'{name} changed sprite raster')
        else:
            ref, = (p for p in manifest['files'] if Path(p).parent==disk.parent and 'ECS' in p)
            with Image.open(args.root/ref) as photo, Image.open(image) as guest:
                expected,observed = photo_word(photo),guest_word(guest)
            with trace.open() as stream:
                reads = [r for r in csv.DictReader(stream)
                         if r['op']=='R' and r['address']=='dff00e']
            if observed!=expected or [int(r['data'],16) for r in reads]!=[expected]:
                raise ValueError(f'{name} photo={expected:04x} bars={observed:04x} reads={reads}')
            row.update(reference=ref,word=f'{observed:04x}',reads=reads)
    print(name,row.get('word','raster'),flush=True)
    return name,row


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
    if len(disks)!=24:
        raise ValueError('incomplete sprite corpus')
    args.out.mkdir(parents=True)

    def check(job):
        return run(args,manifest,*job)

    jobs = [(disk,model) for disk in disks for model in ('ocs','ecs')]
    with ThreadPoolExecutor(args.jobs) as pool:
        results = dict(pool.map(check,jobs))
    (args.out/'results.json').write_text(json.dumps(results,indent=2)+'\n')


if __name__=='__main__':
    main()
