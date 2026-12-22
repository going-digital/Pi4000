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
    elif name.startswith('fill'):
        feature = fill_area
    else:
        return
    expected = feature(args.root/ref)
    observed = feature(args.out/(name+'.ppm'))
    row.update(expected=expected,observed=observed,match=expected==observed)
    if feature==interrupt_bands and (len(expected)!=5 or len(observed)!=5):
        raise ValueError(f'{name}: missing interrupt bands')


def check_photos(results,strict):
    differences = {n for n,r in results.items() if not r.get('match',True)}
    if not differences:
        return
    # Keep the measured discrepancy visible and reject any new pattern.
    known = (differences=={'bltint6'} and
             results['bltint6']['observed']==['R','R','GR','G','G'])
    if strict or not known:
        raise ValueError(f'unexpected photo differences {sorted(differences)}')
    print('Known bltint6 interrupt difference in bands 3 and 4')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('root','out'):
        parser.add_argument(name,type=Path)
    for name in ('--host','--rom'):
        parser.add_argument(name,type=Path,required=True)
    parser.add_argument('--strict',action='store_true',help='fail on known photo differences too')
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
    check_photos(results,args.strict)


if __name__=='__main__':
    main()
