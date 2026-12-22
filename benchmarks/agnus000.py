#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Audit the last PAL field of the Agnus bus usage and fetch tests."""
import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import csv
import json
import os
from pathlib import Path
import re
import subprocess

import a500
import vamiga000


def audit(rows):
    owners, waits, blitter = Counter(), Counter(), Counter()
    last = origin = retry = None
    for row in rows:
        op = row['op']
        if op != 'WAIT' and not op.startswith('D'):
            continue
        clock, v, h = (int(row[k]) for k in ('clock','vpos','hpos'))
        slot = v*227+h
        if origin is None:
            origin = clock-2*slot
        if not (0<=v<313 and 0<=h<227 and clock==origin+2*slot):
            raise ValueError(f'bad beam position {row}')
        if op in ('WAIT','D2') and retry and retry != (slot,row['address']):
            raise ValueError(f'broken CPU retry {row}')
        if op == 'WAIT':
            cause = int(row['data'],16)
            if cause == 2 or last != (slot,cause):
                raise ValueError(f'unmatched wait {row}')
            waits[a500.OWNERS[cause]] += 1
            retry = (slot+1,row['address'])
            continue
        owner = int(op[1:])
        if last and last[0]>=slot:
            raise ValueError(f'duplicate or unordered grant {row}')
        if not 1<=owner<=8 or (
                (owner==1 and h not in (3,5,7,9)) or
                (owner==3 and h%2) or
                (owner==4 and h not in (17,19,21,23)) or
                (owner==7 and h not in range(25,56,2)) or
                (owner==8 and h not in (11,15))):
            raise ValueError(f'illegal slot {row}')
        if owner==2:
            retry = None
        if owner==5:
            blitter[row['data']] += 1
        owners[a500.OWNERS[owner]] += 1
        last = slot,owner
    if retry and retry[0]!=313*227:
        raise ValueError('unfinished CPU access')
    if owners['refresh']!=4*313 or not owners['cpu'] or not waits:
        raise ValueError('incomplete PAL field')
    return dict(grants=owners, stalls=waits, blitter=blitter)


def yellow(path):
    # Widest uninterrupted yellow interval. Ignore the border and title.
    from PIL import Image
    with Image.open(path) as image:
        pixels = image.convert('RGB').resize((800,600)).load()
    width = 0
    for y in range(60,380,4):
        line = ''.join('1' if min(r,g)>80 and min(r,g)-b>40 else '0'
                       for r,g,b in (pixels[x,y] for x in range(90,670)))
        for pulse in re.finditer('1+',line):
            width = max(width,len(pulse[0]))
    if not width:
        raise ValueError(f'no yellow pulse in {path}')
    return width


def dmaoff_bands(path):
    # Read the coloured body of each wedge, excluding the title ruler.
    # Photographs are skewed, so use the median of a narrow column.
    from PIL import Image
    from collections import Counter
    import statistics
    with Image.open(path) as image:
        pixels=image.convert('RGB').resize((800,600)).load()
    groups=[]
    for y in range(35,520):
        rgb=[statistics.median(pixels[x,y][k] for x in range(165,196,3))
             for k in range(3)]
        if max(rgb)-min(rgb)<40:
            continue
        name=''.join(ch for ch,v in zip('RGB',rgb) if v>=(max(rgb)+min(rgb))/2)
        if not groups or y-groups[-1][-1][0]>12:
            groups.append([])
        groups[-1].append((y,name))
    return [Counter(name for _,name in group).most_common(1)[0][0]
            for group in groups if len(group)>=10]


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
    cases = vamiga000.inventory(manifest['files'])
    jobs = [(item,model) for item in cases.values() for model in ('ocs','ecs') if model in item]
    if len(jobs)!=27:
        raise ValueError('incomplete reference set')
    args.out.mkdir(parents=True)

    def run(job):
        item,model = job
        disk = args.root/item['disk']
        name = model+'-'+disk.stem
        image,trace,log = (args.out/(name+ext) for ext in ('.ppm','.csv','.log'))
        flags = ['--8372a','--8373'] if model=='ecs' else []
        env = {k:v for k,v in os.environ.items() if not k.startswith('A500_TRACE')}
        env.update(A500_TRACE=str(trace), A500_TRACE_FRAME='520')
        with log.open('w') as stream:
            subprocess.run([args.host.resolve(),*flags,args.rom,image,'520',disk],
                           stderr=stream,check=True,env=env,timeout=120)
        row = a500.verify(name,log.read_text(),image,520,flags)
        with trace.open() as stream:
            row['field'] = audit(csv.DictReader(stream))
        row['photo'] = item[model][0]
        if disk.stem=='dmaoff1':
            expected=dmaoff_bands(args.root/row['photo'])
            observed=dmaoff_bands(image)
            if observed!=expected or len(expected)!=4:
                raise ValueError(f'{name}: DMA disable bands {observed} vs {expected}')
            row['bands']=observed
        if disk.stem.startswith('bususage'):
            # Eight runs per size in each field. Registers A, B, C and D.
            mask = int(disk.stem[len('bususage'):])
            words = 8*(2*2+3*3+5*2+11+6*2+13)
            expected = {reg:words for i,reg in enumerate(('0000','0070','0072','0074'))
                        if mask & (1<<i)}
            if row['field']['blitter'] != expected:
                raise ValueError(f'{name}: incorrect blitter channel counts')
            ref,guest = yellow(args.root/row['photo']),yellow(image)
            row['yellow'] = dict(reference=ref,guest=guest,same_class=(ref>=100)==(guest>=100))
        print(name,row.get('yellow',row.get('bands','trace only')),flush=True)
        return name,row

    with ThreadPoolExecutor(args.jobs) as pool:
        results = dict(pool.map(run,jobs))
    (args.out/'results.json').write_text(json.dumps(results,indent=2)+'\n')
    differences = {k for k,v in results.items() if not v.get('yellow',{}).get('same_class',True)}
    if differences:
        raise ValueError(f'unexpected pulse differences {differences}')


if __name__=='__main__':
    main()
