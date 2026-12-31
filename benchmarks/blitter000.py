#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Audit stock PAL ECS blitter completion and interrupt tests."""
import argparse
from collections import Counter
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


def expected_dma(name):
    # Ten sweeps of six sizes for the BBUSY probes. Timing probes
    # perform 315 words per active channel in the captured PAL field.
    if name.startswith(('fill','bltint')):
        return {}  # fill is finished by field 520, bltint uses no channels
    busy = name.startswith('bbusy')
    mask = int(''.join(c for c in name if c.isdigit()))
    words = 10*(4+9+10+11+12+13) if busy else 315
    if name.endswith('l'):
        words = 10*sum(range(1,7))
        mask = (mask&6) | int(bool(mask&2))  # C gates line writes
    return {reg:words for i,reg in enumerate(('0000','0070','0072','0074')) if mask&(1<<i)}


def timing_photo(path, irq=False):
    # Extract connected bright components from the pinned 1024x768
    # monitor photos. Allow for camera tilt by following each bar.
    from PIL import Image
    with Image.open(path) as image:
        if image.size!=(1024,768):
            raise ValueError('unexpected timing photo geometry')
        pixels = image.convert('RGB').load()
    bright = {(x,y) for y in range(78,755) for x in range(30,999)
              if max(pixels[x,y])>=183 and sum(pixels[x,y])>370}
    ticks,bars = [],[]
    while bright:
        x,y = bright.pop()
        queue = [(x,y)]
        left = right = x
        top = bottom = y
        for i,j in queue:
            for point in ((i,j+1),(i,j-1),(i+1,j),(i-1,j)):
                if point not in bright:
                    continue
                bright.remove(point)
                queue.append(point)
                x,y = point
                left,right = min(left,x),max(right,x)
                top,bottom = min(top,y),max(bottom,y)
        middle = (top+bottom)/2
        width = right-left+1
        if 11<width<38:
            ticks.append((middle,left))
        elif middle>(89 if irq else 95) and 55<width<(1000 if irq else 740):
            bars.append((middle,left,right+1))
    count = 21 if irq else 20
    scale = 8 if irq else 4  # IRQ reads use individual colour clocks
    if len(ticks)!=7*count or len(bars)!=105:
        raise ValueError(f'{path}: found {len(ticks)} ticks and {len(bars)} bars')
    ticks.sort()
    bars.sort()
    edges = []
    for planes in range(7):
        # A pair of Copper MOVEs spans four slots. Recalibrate for
        # each ruler using the intervals between consecutive leading edges.
        ruler = sorted(x for y,x in ticks[count*planes:count*(planes+1)])
        pitch = (ruler[-1]-ruler[0])/(count-1)
        if any(abs(x-ruler[0]-i*pitch)>pitch/4 for i,x in enumerate(ruler)):
            raise ValueError(f'{path}: irregular ruler at {planes} planes')
        for _,left,right in bars[15*planes:15*planes+15]:
            edges.append([round(scale*(x-ruler[0])/pitch) for x in (left,right)])
    return edges


def timing_raster(image, irq=False):
    unit = 4 if irq else 8
    # The reference ruler starts at output x=88. Each Copper slot is
    # eight hires pixels. Reject gaps and sub-slot changes in the guest.
    edges = []
    for planes in range(7):
        for j in range(15):
            y = 76+64*planes+4*j
            row = [x for x in range(800) if any(image.getpixel((x,y)))]
            if not row or row[-1]-row[0]+1!=len(row) or row[0]%unit or len(row)%unit:
                raise ValueError(f'invalid Copper timing bar at y={y}')
            edges.append([(row[0]-88)//unit,(row[-1]+1-88)//unit])
    return edges


def interrupt_bands(path):
    # Compare the first five groups. The sixth meets the border on
    # some monitors and the final group is hidden by the busy loop.
    from PIL import Image
    with Image.open(path) as image:
        pixels = image.convert('RGB').resize((400,300)).load()
    bands = []
    for y in range(48,151):
        row = [pixels[x,y] for x in range(180,353)]
        red = sum(r-max(g,b)>45 for r,g,b in row)
        green = sum(g-max(r,b)>30 for r,g,b in row)
        if max(red,green)<=6:
            continue
        if not bands or y-bands[-1][-1][0]>3:
            bands.append([])
        bands[-1].append((y,'R' if red>green else 'G'))
    return [''.join(k for k,_ in groupby(c for y,c in band)) for band in bands[:5]]


def fill_area(path):
    from PIL import Image
    with Image.open(path) as image:
        pixels = image.convert('RGB').resize((400,240)).load()
    area = sum(r-max(g,b)>35 for y in range(65,230)
               for r,g,b in (pixels[x,y] for x in range(400)))
    if area<100:
        raise ValueError('missing fill pattern')
    return 'filled' if area>2000 else 'outline'


def verify(args,name,ref,row):
    if expected_dma(name)!=row['field']['blitter']:
        raise ValueError(f'{name}: wrong channel counts {row["field"]["blitter"]}')
    if name.startswith('bltint'):
        with (args.out/(name+'.csv')).open() as stream:
            counts = Counter((r['op'],r['address'],r['data']) for r in csv.DictReader(stream)
                             if r['op'] in ('W','ACK'))
        starts = counts['W','dff058','0041']
        acks = sum(v for (op,addr,d),v in counts.items() if op=='ACK' and d=='0003')
        if starts!=35 or acks!=36:
            raise ValueError(f'{name}: {starts} starts and {acks} level 3 acknowledgements')
        row.update(starts=starts,irq3_acks=acks)
        feature = interrupt_bands
    elif name.startswith('irqtim'):
        from PIL import Image
        with Image.open(args.out/(name+'.ppm')) as image:
            observed = timing_raster(image.convert('RGB'), True)
        expected = timing_photo(args.root/ref, True)
        # One missing endpoint means only a lower bound is available.
        clipped = [i for i,(x,y) in enumerate(zip(expected,observed))
                   if x[1]>=178 or y[1]>=178]
        delta = [None if i in clipped else y[1]-x[1]
                 for i,(x,y) in enumerate(zip(expected,observed))]
        if any(abs(x[0]-y[0])>1 for x,y in zip(expected,observed)):
            raise ValueError(f'{name}: unexpected start position')
        row.update(expected_cck=expected,observed_cck=observed,
                   end_delta_cck=delta,clipped_rows=clipped,
                   observed=f'{delta.count(0)}/{105-len(clipped)} IRQ ends, {len(clipped)} clipped')
        return
    elif name.startswith('timing'):
        from PIL import Image
        with Image.open(args.out/(name+'.ppm')) as image:
            observed = timing_raster(image.convert('RGB'))
        expected = timing_photo(args.root/ref)
        errors = [i for i,(a,b) in enumerate(zip(expected,observed)) if a!=b]
        row.update(expected_edges=expected,observed_edges=observed,
                   mismatch_rows=errors,match=not errors,
                   observed=f'{105-len(errors)}/105 bars')
        return
    elif name.startswith('fill'):
        feature = fill_area
    else:
        return
    expected = feature(args.root/ref)
    observed = feature(args.out/(name+'.ppm'))
    row.update(expected=expected,observed=observed,match=expected==observed)
    if feature==interrupt_bands and (len(expected)!=5 or len(observed)!=5):
        raise ValueError(f'{name}: missing interrupt bands')


# These are regression limits, not hardware tolerances. Keep irqtim0
# exact and prevent any of the other seven disks from silently worsening.
IRQ_LIMITS = {
    'irqtim0': (0, 0), 'irqtim1': (0, 224), 'irqtim2': (0, 229),
    'irqtim3': (1, 206), 'irqtim5': (1, 261), 'irqtim7': (4, 203),
    'irqtim9': (0, 238), 'irqtim15': (4, 165),
}


def check_photos(results):
    for name in IRQ_LIMITS.keys() & results.keys():
        delta = results[name]['end_delta_cck']
        clipped, limit = IRQ_LIMITS[name]
        if (len(delta)!=105 or delta.count(None)>clipped or
                sum(abs(d) for d in delta if d is not None)>limit):
            raise ValueError(f'{name}: interrupt timing regression')
    differences = {n for n,r in results.items() if not r.get('match',True)}
    if differences:
        raise ValueError(f'unexpected photo differences {sorted(differences)}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('root','out'):
        parser.add_argument(name,type=Path)
    for name in ('--host','--rom'):
        parser.add_argument(name,type=Path,required=True)
    parser.add_argument('--strict',action='store_true',help='accepted for compatibility, photo checks are always strict')
    parser.add_argument('--fetch',action='store_true')
    parser.add_argument('--jobs',type=int,default=2)
    args = parser.parse_args()
    manifest = json.loads(Path(__file__).with_suffix('.json').read_text())
    vamiga000.check(args.root,manifest,args.fetch)
    disks = [Path(p) for p in manifest['files'] if p.endswith('.adf')]
    if len(disks)!=48:
        raise ValueError('incomplete blitter corpus')
    args.out.mkdir(parents=True)

    def check(disk):
        ref, = (Path(p) for p in manifest['files'] if Path(p).parent==disk.parent and Path(p)!=disk)
        row = run(args,disk)
        row['reference'] = str(ref)
        verify(args,disk.stem,ref,row)
        print(disk.stem,row.get('observed','DMA'),row.get('expected',''),flush=True)
        return disk.stem,row

    with ThreadPoolExecutor(args.jobs) as pool:
        results = dict(pool.map(check,disks))
    (args.out/'results.json').write_text(json.dumps(results,indent=2)+'\n')
    check_photos(results)


if __name__=='__main__':
    main()
