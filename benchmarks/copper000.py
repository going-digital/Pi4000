#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare PAL Copper WAIT/SKIP probes with pinned vAmigaTS images."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import csv
from itertools import groupby
import json
import os
from pathlib import Path
import subprocess

import a500
import agnus000
import vamiga000


def pulse(rgb):
    r,g,b = rgb
    if r>170 and max(g,b)<108:
        return 'R'
    if min(r,g)>170 and b<108:
        return 'Y'
    if min(g,b)>170 and r<108:
        return 'C'
    if min(r,b)>170 and g<108:
        return 'M'
    return '.'


def stripes(im):
    # Find the first colour sequence between the squares. The PNGs
    # have a different crop and some have a toolbar across the top.
    pixels = im.load()
    scale = im.width/800
    best = []
    for y in range(int(.23*im.height),int(.34*im.height)):
        row = (pulse(pixels[x,y]) for x in range(im.width))
        runs = [(key,round(len(list(group))/scale)) for key,group in groupby(row) if key!='.']
        runs = [(key,n) for key,n in runs if n>=5]
        if any(k=='C' for k,n in runs) and len(runs)>len(best):
            best = runs
    if not best:
        raise ValueError('missing Copper pulses')
    return best


def feature(name,path):
    from PIL import Image
    with Image.open(path) as image:
        im = image.convert('RGB')
    if name.startswith(('copstrt','copskip3','copskip4')):
        # A true SKIP followed by WAIT leaves a full red line. The
        # startup pair has a sustained red background or none at all.
        p = im.resize((400,300)).load()
        if name=='copskip4':
            r,g,b = p[200,170]
            if g-max(r,b)<80:
                raise ValueError('Copper continued after protected MOVE')
            return 'green'
        red = sum(sum(pulse(p[x,y])=='R' for x in range(400))>=320
                  for y in range(148,168))
        return 'wide' if red>=5 else 'thin' if red else 'absent'
    if name.startswith(('waitblt','skipbfd')):
        # Bright blue can saturate to white on the photographed monitor.
        p = im.resize((160,240)).load()
        def colour(x,y):
            r,g,b = p[x,y]
            if name in ('waitblt3','waitblt4','waitblt5'):
                return 'L' if max(r,g,b)>175 else '.'
            return 'Y' if min(r,g)-b>36 else 'B' if b-max(r,g)>45 else '.'
        start = 155 if name in ('waitblt3','waitblt4','waitblt5') else 0
        rows = [[colour(x,y) for x in range(40,120,4)] for y in range(start,240)]
        bands = ''.join(k for k,g in groupby(max('YBL.',key=row.count) for row in rows)
                        if k!='.' and len(list(g))>=5)
        if not bands:
            raise ValueError('missing blitter bands')
        return bands
    runs = stripes(im)
    if name in ('copwait5','copwait6','copwait7','copwait8'):
        # A clipped edge cuts through different pulses in each capture.
        return 'extended' if max(n for k,n in runs)>20 else 'regular'
    if name.startswith('copskip'):
        runs = runs[:-1]  # final stripe extends to the crop
    return dict(order=''.join(k for k,n in runs), widths=[n for k,n in runs])


def compare(ref,guest):
    if not isinstance(ref,dict):
        return ref==guest
    # Allow for the reference crop and antialiased edges.
    return (ref['order']==guest['order'] and bool(ref['order']) and
            all(abs(r-g)<=max(2,.13*r) for r,g in zip(ref['widths'],guest['widths'],strict=True)))


def landmarks(name,rows):
    """Exact emulator regression positions, separate from image comparisons."""
    moves = [(int(r['vpos']),int(r['hpos'])) for r in rows
             if r['op']=='D3' and r['data']=='0180']
    if name in ('copskip1','copskip2'):
        positions = [h for v,h in moves if v==98]
        expected = range(70,179,12) if name=='copskip1' else range(72,169,16)
        if positions!=list(expected):
            raise ValueError(f'{name}: colour positions {positions}')
        return positions
    if name=='waitblt5':
        lines = [v for v,h in moves if v>=256]
        if lines!=[280]:
            raise ValueError(f'{name}: post-wrap lines {lines}')
        return lines
    return None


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
    if len(disks)!=23:
        raise ValueError('incomplete Copper corpus')
    args.out.mkdir(parents=True)

    def run(job):
        disk,model = job
        name = disk.stem
        case = model+'-'+name
        ref, = (Path(p) for p in manifest['files'] if Path(p).parent==disk.parent and Path(p)!=disk)
        image,trace,log = (args.out/(case+ext) for ext in ('.ppm','.csv','.log'))
        flags = ['--8372a','--8373'] if model=='ecs' else []
        env = {k:v for k,v in os.environ.items() if not k.startswith('A500_TRACE')}
        env.update(A500_TRACE=str(trace),A500_TRACE_FRAME='520')
        with log.open('w') as stream:
            subprocess.run([args.host.resolve(),*flags,args.rom,image,'520',args.root/disk],
                           stderr=stream,check=True,env=env,timeout=120)
        row = a500.verify(name,log.read_text(),image,520,flags)
        with trace.open() as stream:
            row['field'] = agnus000.audit(csv.DictReader(stream))
        if name in ('copskip1','copskip2','waitblt5'):
            with trace.open() as stream:
                row['positions'] = landmarks(name,csv.DictReader(stream))
        if not row['field']['grants']['copper']:
            raise ValueError(f'{name}: missing Copper activity')
        expected,observed = feature(name,args.root/ref),feature(name,image)
        row.update(reference=str(ref),expected=expected,observed=observed,match=compare(expected,observed))
        print(case,row['match'],expected,observed,flush=True)
        return case,row

    # JPGs carry an A500 ECS label. Exercise the unlabelled PNGs on both models.
    jobs = [(d,'ecs') for d in disks]
    jobs += [(d,'ocs') for d in disks if str(d.with_suffix('.png')) in manifest['files']]
    with ThreadPoolExecutor(args.jobs) as pool:
        results = dict(pool.map(run,jobs))
    (args.out/'results.json').write_text(json.dumps(results,indent=2)+'\n')
    failures = [n for n,v in results.items() if not v['match']]
    if failures:
        raise ValueError(f'Copper differences {failures}')


if __name__=='__main__':
    main()
