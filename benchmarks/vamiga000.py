#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Inventory vAmigaTS and compare selected PAL 68000 disks with A500 references."""
import argparse
import csv
import hashlib
import json
import os
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import statistics
import subprocess
import urllib.request

import a500

BASE = Path(__file__).with_suffix('.json')


def inventory(paths):
    """Index by directory. Different categories reuse disk names."""
    cases = {}
    for path in sorted(map(Path, paths)):
        key = path.parent.as_posix()
        if path.suffix.lower() == '.adf':
            cases.setdefault(key, {})['disk'] = str(path)
        elif path.suffix.lower() in ('.jpg', '.jpeg', '.png'):
            # Some reference names contain typos. Require a model label.
            match = re.search(r'_A500_(ECS|OCS5?)(?:_68000)?$', path.stem, re.I)
            if match:
                model = 'ecs' if match[1].upper() == 'ECS' else 'ocs'
                cases.setdefault(key, {}).setdefault(model, []).append(str(path))
    return {k: dict(v, category='/'.join(k.split('/')[:2])) for k,v in cases.items() if 'disk' in v}


def check(root, manifest, fetch):
    for name, digest in manifest['files'].items():
        file = root/name
        if not file.exists() and fetch:
            url = ('https://raw.githubusercontent.com/dirkwhoffmann/vAmigaTS/' +
                   manifest['revision'] + '/' + name)
            with urllib.request.urlopen(url, timeout=45) as response:
                data = response.read()
        else:
            data = file.read_bytes()
        blob = b'blob %d\0' % len(data) + data
        if hashlib.sha1(blob).hexdigest() != digest:
            raise ValueError(f'unexpected reference {name}')
        if not file.exists():
            file.parent.mkdir(parents=True, exist_ok=True)
            with file.open('xb') as stream:
                stream.write(data)


def bars(image):
    # Locate each red separator independently to allow for camera tilt and scale.
    img = image.convert('RGB').resize((800,600))
    lines = []
    for y in range(48,418):
        r,g,b = img.getpixel((331,y))
        if r-max(g,b)>50 and (not lines or y-lines[-1]>6):
            lines.append(y)
    if len(lines)!=17 or any(not 13<=b-a<=21 for a,b in zip(lines,lines[1:])):
        raise ValueError(f'ambiguous beam separators {lines}')
    word = 0
    for top,bottom in zip(lines,lines[1:]):
        y = (top+bottom)//2
        light = statistics.median(min(img.getpixel((x,y))) for x in range(255,455,10))
        if 105 < light < 145:
            raise ValueError(f'ambiguous beam bar at {y}')
        word = (word<<1) | int(light>=145)
    return word


def verdict(image):
    # StackFrame and Interrupt disks colour the background after comparing
    # their captured registers and stack frame with the on-disk table.
    im = image.convert('RGB').resize((800,600))
    # A solid green NO_EXCEPTION_GENERATED loop must never pass.
    # Check for the bright result column as well as the background.
    peaks = [max(im.getpixel((x,y))[1] for x in range(440,590,2))
             for y in range(72,510)]
    if sum(a>178>=b for a,b in zip(peaks,peaks[1:])) < 12:
        raise ValueError('missing exception result rows')
    votes = []
    for x in (80,100,700,720):
        for y in (100,250,400):
            r,g,b = im.getpixel((x,y))
            if g-r>35 and g>=b: votes.append('green')
            if r-max(g,b)>35: votes.append('red')
    for colour in ('green','red'):
        if votes.count(colour)>=10:
            return colour
    raise ValueError('no unambiguous exception verdict')


def ipl_marks(image):
    # Each of nine blocks begins with left-hand blue bars. Locate them
    # independently on each display, then check for a separate yellow pulse
    # at the right. This compares the interrupt outcome, not bar endpoints.
    im = image.convert('RGB').resize((800,600))
    bands = []
    for y in range(85,460):
        blue = sum(b-max(r,g)>45 for r,g,b in
                   (im.getpixel((x,y)) for x in range(100,190,5)))
        if blue < 10:
            continue
        if not bands or y > bands[-1][-1]+5:
            bands.append([])
        bands[-1].append(y)
    if len(bands)!=9 or any(not 16<=band[-1]-band[0]<=25 for band in bands):
        raise ValueError('cannot locate nine IPL blocks')
    marks = []
    for band in bands:
        # The photographed raster can slope down to the right. Include
        # the gaps between blue lines and allow six rows of vertical skew
        # below the block. Do not include the preceding block’s tail.
        rows = range(band[0],band[-1]+7)
        yellow = max(sum(min(r,g)-b>55 and abs(r-g)<60 for r,g,b in
                         (im.getpixel((x,y)) for x in range(520,605,2))) for y in rows)
        if 5<=yellow<10:
            raise ValueError('ambiguous IPL pulse')
        marks.append(int(yellow>=10))
    return marks


def compare(disk, photo, screen, events):
    from PIL import Image
    name = disk.stem
    with Image.open(photo) as reference, Image.open(screen) as image:
        if name.startswith(('interrupt','addrerr','stackframe')):
            expected, observed = verdict(reference), verdict(image)
            return dict(kind='photographed verdict', expected=expected, observed=observed,
                        status='match' if expected==observed=='green' else 'mismatch')
        if name.startswith('cycle'):
            address = 'dff006' if name.endswith('vh') else 'dff004'
            read = [e for e in events if e['op']=='R' and e['address']==address][-1]
            expected = bars(reference)
            observed = bars(image)
            return dict(kind='photographed beam word', expected=expected, observed=observed,
                        read=read, status='match' if expected==observed==int(read['data'],16) else 'mismatch')
        if name.startswith('probe'):
            source = disk.with_suffix('.s').read_text().split('expected:')[-1]
            words = re.findall(r'\$([a-fA-F0-9]{4})',source)
            reads = [e for e in events if e['op']=='R' and e['address']=='dff006'][-16:]
            if len(words)!=16 or len(reads)!=16:
                raise ValueError('incomplete beam sequence')
            diffs = [dict(expected=w.lower(), **e) for w,e in zip(words,reads)
                     if w.lower()!=e['data']]
            return dict(kind='source table', differences=diffs,
                        status='mismatch' if diffs else 'match')
        if 'IPL' in disk.parts:
            expected, observed = ipl_marks(reference), ipl_marks(image)
            return dict(kind='photographed IPL pulses', expected=expected, observed=observed,
                        status='match' if expected==observed else 'mismatch')
        raise ValueError('no decoder for this disk')


def run(args, case, model, photo):
    disk = args.root/case['disk']
    name = disk.stem
    out = args.out/model
    out.mkdir(exist_ok=True)
    screen,trace,log = (out/(name+s) for s in ('.ppm','.csv','.log'))
    flags = ['--8372a','--8373'] if model=='ecs' else []
    # The exception suite records inherited Kickstart registers too.
    # Slow RAM reproduces the A4 value ($1558) in addrerr30 and 31.
    if case['category']=='CPU/Exceptions':
        flags.append('--slow')
    env = {k:v for k,v in os.environ.items() if not k.startswith('A500_TRACE')}
    env.update(A500_TRACE=str(trace), A500_TRACE_FRAME='520')
    if case['category']=='CPU/Exceptions':
        env['A500_TRACE_EXCEPTIONS'] = '1'
    with log.open('x') as stream:
        subprocess.run([args.host.resolve(),*flags,args.rom,screen,'520',disk],
                       env=env,stderr=stream,timeout=120,check=True)
    meta = a500.verify(name,log.read_text(),screen,520,flags)
    with trace.open() as stream:
        events = [e for e in csv.DictReader(stream) if e['op'] in ('ACK','IPL') or
                  e['address'] in ('dff004','dff006','dff09c','dff09a')]
    result = compare(disk,args.root/photo,screen,events)
    result.update(frame=meta['frame_sha256'],ack=[e for e in events if e['op']=='ACK'][-3:],
                  photo=photo, disk=case['disk'], model=model,slow=meta['slow'])
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root',type=Path)
    parser.add_argument('out',type=Path)
    parser.add_argument('--host',type=Path)
    parser.add_argument('--rom',type=Path)
    parser.add_argument('--fetch',action='store_true')
    parser.add_argument('--inventory',action='store_true',help='catalogue local files only')
    parser.add_argument('--category',action='append')
    parser.add_argument('--jobs',type=int,choices=range(1,9),default=1)
    args = parser.parse_args()
    manifest = json.loads(BASE.read_text())
    if args.inventory:
        if not args.root.is_dir(): parser.error('missing reference root')
        paths = [p.relative_to(args.root) for p in args.root.rglob('*') if p.is_file()]
    else:
        if not args.host or not args.rom: parser.error('supply --host and --rom')
        if a500.digest(args.rom)!=json.loads(BASE.with_name('a500-frames.json').read_text())['rom']:
            parser.error('expected Kickstart 34.005')
        check(args.root,manifest,args.fetch)
        paths = manifest['files']
    cases = inventory(paths)
    args.out.mkdir(parents=True)
    (args.out/'inventory.json').write_text(json.dumps(cases,indent=2)+'\n')
    if args.inventory:
        print(len(cases),'disk directories')
        return
    jobs = []
    for key,case in cases.items():
        if args.category and case['category'] not in args.category: continue
        for model in ('ocs','ecs'):
            if model not in case: continue
            photo, = case[model]
            label = model+'/'+key
            jobs.append((label,case,model,photo))

    def compare_job(job):
        label,case,model,photo = job
        try:
            return label,run(args,case,model,photo)
        except (ValueError,IndexError,KeyError,subprocess.SubprocessError,OSError) as exc:
            return label,dict(status='error',detail=str(exc))

    rows = {}
    with ThreadPoolExecutor(args.jobs) as pool:
        for label,row in pool.map(compare_job,jobs):
            rows[label] = row
            print(label,row['status'],row.get('detail',''),flush=True)
            (args.out/'results.json').write_text(json.dumps(rows,indent=2)+'\n')
    if not rows or any(r['status'] != 'match' for r in rows.values()):
        raise SystemExit(1)


if __name__=='__main__':
    main()
