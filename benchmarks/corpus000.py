#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Stream the pinned A500 corpus through the PAL stock machine."""
import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import gzip
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import urllib.parse
import urllib.request

from PIL import Image, ImageOps

import a500
import vamiga000
import visual000

MANIFEST = Path(__file__).with_suffix('.json')
ORDER = ('CPU/IPL/', 'CPU/Timing/', 'CIA/', 'Paula/', 'CPU/', 'Agnus/', 'Denise/')


def jobs(manifest, categories=(), labels=()):
    profiles = {}
    cases = vamiga000.inventory(manifest['files'])
    def order(key):
        return next((i for i,s in enumerate(ORDER) if key.startswith(s)),len(ORDER))
    for key in sorted(cases,key=order):
        item = cases[key]
        if categories and item['category'] not in categories:
            continue
        for model in ('ecs','ocs'):
            if model in item:
                profiles[model+'/'+key] = dict(disk=item['disk'], photos=item[model],
                    category=item['category'], model=model)
    if labels:
        missing = set(labels).difference(profiles)
        if missing:
            raise ValueError('unknown or excluded profiles: '+', '.join(sorted(missing)))
        profiles = {label:profiles[label] for label in labels}
    if not profiles:
        raise ValueError('no matching A500 profiles')
    return profiles


def read_blob(args,manifest,name):
    digest = manifest['files'][name]
    path = args.cache/digest
    disk = name.lower().endswith('.adf')
    if path.exists():
        data = path.read_bytes()
        if disk:
            data = gzip.decompress(data)
    elif args.fetch:
        url = ('https://raw.githubusercontent.com/dirkwhoffmann/vAmigaTS/' +
               manifest['revision'] + '/' + urllib.parse.quote(name))
        with urllib.request.urlopen(url,timeout=45) as response:
            data = response.read()
    else:
        raise FileNotFoundError(name)
    if hashlib.sha1(b'blob %d\0'%len(data)+data).hexdigest()!=digest:
        raise ValueError(f'bad blob for {name}')
    if not path.exists():
        with tempfile.NamedTemporaryFile(dir=args.cache,delete=False) as f:
            f.write(gzip.compress(data,compresslevel=1) if disk else data)
        os.replace(f.name,path)
    return data


def capture(args,manifest,label,job):
    data = read_blob(args,manifest,job['disk'])
    flags = ['--8372a','--8373'] if job['model']=='ecs' else []
    if job['category']=='CPU/Exceptions':
        flags.append('--slow')
    env = {k:v for k,v in os.environ.items() if not k.startswith('A500_')}
    with tempfile.TemporaryDirectory(dir=args.out) as temp:
        root = Path(temp)
        disk,screen = root/'df0.adf',root/'screen.ppm'
        disk.write_bytes(data)
        run = subprocess.run([args.host.resolve(),*flags,args.rom,screen,'520',disk],
                             env=env,capture_output=True,timeout=120,text=True)
        if run.returncode:
            raise ValueError(f'host exit {run.returncode}: {run.stderr[-400:]}')
        variable = ('/VPOS/' in job['disk'] and Path(job['disk']).stem in
                    ('lof2','probe11','probe12','probe13','vhpos4','vhpos5'))
        meta = a500.verify(label,run.stderr,screen,520,flags,variable_pal=variable)
        path = Path('frames')/(hashlib.sha256(label.encode()).hexdigest()+'.png')
        with Image.open(screen) as im:
            im.save(args.out/path,compress_level=2)
        return dict(path=str(path),frame=meta['frame_sha256'],cck=meta['cck'],
                    waits=meta['waits'],irq3=meta['irq3'],line_delta=meta.get('line_delta',0))


def blue_widths(image):
    """Median blue area per scanline in each CPU/Timing block, in colour clocks."""
    import numpy as np
    r,g,b = np.asarray(image,dtype=np.int16).transpose(2,0,1)
    w = image.width
    blue = b-np.maximum(r,g)>48
    rows = np.flatnonzero(blue[:,w//6:w//4].mean(axis=1)>.6)
    blocks = [z for z in np.split(rows,np.flatnonzero(np.diff(rows)>3)+1) if len(z)>=4]
    if len(blocks)!=7 or blocks[0][0]<13:
        raise ValueError('expected seven CPU timing blocks')
    # A dashed Copper ruler above the first block provides the horizontal
    # scale. Use the median pitch to reject merged marks and screen glare.
    top = int(blocks[0][0])
    white = np.minimum(np.minimum(r,g),b)>155
    line = white[top-13:top+2].any(axis=0)
    gaps = np.diff(np.flatnonzero(np.diff(line.astype(int))==1))
    marks = gaps[(gaps>w*.033)&(gaps<w*.05)]
    if len(marks)<10:
        raise ValueError('missing timing ruler')
    pitch = np.median(marks)
    return [round(float(np.median(blue[z].sum(axis=1))*8/pitch),1) for z in blocks]


def background(image):
    """Classify the broad result stripe in the two TOD alarm probes."""
    im = image.convert('RGB').resize((32,48))
    for y in range(7,15):
        row = [im.getpixel((x,y)) for x in range(5,26)]
        for i,name in enumerate(('red','green')):
            if sum(rgb[i]-rgb[1-i]>55 for rgb in row)>17:
                return name
    raise ValueError('missing TOD verdict stripe')


def tod_bands(image):
    # Ignore the purple sync stripe at the top. Fit the chart separately
    # in each image, then sample each half of the six interrupt regions.
    im = image.resize((80,320))
    line = []
    for y in range(320):
        r,g,b = im.getpixel((40,y))
        line.append('B' if b-max(r,g)>55 else 'Y' if min(r,g)-b>55 else '.')
    bars = [i for i in range(52,210) if line[i]!='.']
    if not bars or not 95<=bars[-1]-bars[0]<=115:
        raise ValueError('missing TOD chart')
    pitch = (bars[-1]-bars[0]+1)/12
    result = ''.join(line[int(bars[0]+(i+.5)*pitch)] for i in range(12))
    if '.' in result:
        raise ValueError('uncertain TOD colour')
    return result


def distance(photo,guest):
    """Coarse visual triage only. Monitor geometry and exposures vary."""
    from PIL import ImageChops, ImageOps, ImageStat
    def small(im):
        return ImageOps.autocontrast(im.resize((48,36)),cutoff=1,preserve_tone=True)
    a,b = small(photo),small(guest)
    centre = b.crop((4,4,44,32))
    return round(min(sum(ImageStat.Stat(ImageChops.difference(
        a.crop((4+x,4+y,44+x,32+y)),centre)).mean)/3
        for x in (-2,0,2) for y in (-2,0,2)),2)


def inputs(suite):
    return json.loads(MANIFEST.with_name(suite+'000.json').read_text())['files']


COPPER = inputs('copper')
SPRITES = inputs('sprites')
BLITTER = inputs('blitter')
AGNUS = inputs('agnus')


def pot_field(image):
    """Compare the field colour while allowing short line-boundary races."""
    import numpy as np
    rgb = np.asarray(image.convert('RGB').resize((100,100)),dtype=np.int16)
    delta = rgb[10:90,10:90,1]-rgb[10:90,10:90,0]
    if (delta>50).mean()>.85:
        return 'green'
    if (delta<-50).mean()>.85:
        return 'red'
    raise ValueError('uncertain POT field')


def basicint_positions(image):
    """Level 5 white strobes in colour clocks from the first Copper ruler tick."""
    import numpy as np
    rgb = np.asarray(image.convert('RGB').resize((800,600)),dtype=np.int16)
    white = (rgb.min(axis=2)>150) & (np.ptp(rgb,axis=2)<55)

    def runs(row):
        xs = np.flatnonzero(row)
        return [g for g in np.split(xs,np.flatnonzero(np.diff(xs)>1)+1) if len(g)>7]

    ticks = max((runs(row) for row in white[110:146]),key=lambda bars: (len(bars),sum(map(len,bars))))
    if len(ticks)!=18:
        raise ValueError('missing basicint ruler')
    centers = np.array([g.mean() for g in ticks])
    pitch,origin = np.polyfit(np.arange(18),centers,1)
    if not 30<pitch<36 or np.max(np.abs(centers-origin-pitch*np.arange(18)))>2:
        raise ValueError('irregular ruler')
    rows = np.flatnonzero(white[:,300:700].sum(axis=1)>15)
    rows = rows[(rows>=146)&(rows<450)]
    groups = np.split(rows,np.flatnonzero(np.diff(rows)>2)+1)
    if len(groups)!=17:
        raise ValueError('missing level 5 pulses')
    result = []
    for group in groups:
        y = group[white[group,300:700].sum(axis=1).argmax()]
        bars = [g for g in runs(white[y]) if g[0]>300 and 39<=len(g)<=57]
        if len(bars)!=1:
            raise ValueError('uncertain level 5 pulse')
        result.append(round(float(8*(bars[0].mean()-origin)/pitch),1))
    return result


def audio_bursts(image):
    """Measure separated short and long IRQ stripes before the dense tail."""
    import numpy as np
    rgb = np.asarray(image.convert('RGB').resize((800,600)))
    # White and cyan correspond to the second and third writes in irq4.
    # Exclude the enable strobe on the left and the ruler above the chart.
    lit = (rgb[:,200:720,1:].min(axis=2)>125).sum(axis=1)>15
    rows = np.flatnonzero(lit[127:402])+127
    if not len(rows):
        raise ValueError('missing audio IRQ chart')
    groups = np.split(rows,np.flatnonzero(np.diff(rows)>3)+1)
    return ['short' if len(g)<=4 else 'long' for g in groups]


def decode(job,photo,guest):
    import agnus000
    import blitter000
    import copper000
    import sprites000
    disk,category = job['disk'],job['category']
    name = Path(disk).stem
    ref = job['photos'][0]
    def verdict(kind,a,b,ok=None):
        if ok is None:
            ok = a==b
        return dict(kind=kind,expected=a,observed=b,status='match' if ok else 'mismatch')
    if category=='CPU/Exceptions':
        a,b = map(vamiga000.verdict,(photo,guest))
        return verdict('exception',a,b,a==b=='green')
    if '/POT/' in disk and name in ('cmp0lo','cmp1lo','cmp1hi'):
        return verdict('POT counter comparison',*map(pot_field,(photo,guest)))
    if '/basicint/' in disk and name=='basicint6':
        a,b = map(basicint_positions,(photo,guest))
        return verdict('level 5 pulse centres (CCK)',a,b,
                       all(abs(x-y)<=2 for x,y in zip(a,b)))
    if '/timing/' in disk and name=='dmatim3':
        return verdict('audio IRQ burst widths',*map(audio_bursts,(photo,guest)))
    if category=='CPU/IPL':
        try:
            return verdict('IPL pulse pattern',*map(vamiga000.ipl_marks,(photo,guest)))
        except ValueError:
            return verdict('wide IPL pulses',*map(visual000.broad_ipl,(photo,guest)))
    if category=='CPU/Timing':
        a,b = map(blue_widths,(photo,guest))
        delta = [round(y-x,1) for x,y in zip(a,b)]
        return dict(kind='median blue width',expected=a,observed=b,delta_cck=delta,
                    status='measured')
    if '/todvice/' in disk:
        return verdict('TOD alarm',*map(background,(photo,guest)))
    if '/tod/' in disk and name in ('tod2','tod3'):
        return verdict('TOD bands',*map(tod_bands,(photo,guest)))
    if ref in SPRITES and not name.startswith('attached'):
        return verdict('sprite word',sprites000.photo_word(photo),sprites000.guest_word(guest))
    if '/VPOS/' in disk and name.startswith('cycle'):
        return verdict('beam word',*map(vamiga000.bars,(photo,guest)))
    if '/vblank/' in disk and name in ('vblank5','vblank6'):
        return verdict('vertical blank byte',visual000.register_word(photo,8),
                       visual000.register_word(guest,8))
    if '/Copper/cross/' in disk and name.startswith('cross'):
        return verdict('Copper wrap interval',*map(visual000.copper_cross,(photo,guest)))
    if '/Copper/cross/' in disk and name.startswith('steal'):
        return verdict('Copper contention colour',*map(visual000.copper_steal,(photo,guest)))
    if '/DIWH/' in disk and name=='minmax3':
        return verdict('DIWH stripe lines',*map(visual000.diwh_minmax,(photo,guest)))
    if '/Copper/halt/' in disk:
        return verdict('Copper top and bottom borders',*map(visual000.halt_bands,(photo,guest)))
    if '/Copper/lc/' in disk:
        a,b = map(visual000.copper_band,(photo,guest))
        return verdict('Copper colour interval (120 rows)',a,b,
                       a[0]==b[0] and max(abs(x-y) for x,y in zip(a[1:],b[1:]))<=4)
    if ref in COPPER:
        a,b = [copper000.feature(name,im.filename) for im in (photo,guest)]
        return verdict('Copper',a,b,copper000.compare(a,b))
    if ref in BLITTER:
        if name.startswith(('timing','irqtim')):
            irq = name.startswith('irqtim')
            a = blitter000.timing_photo(photo.filename,irq)
            b = blitter000.timing_raster(guest,irq)
            if irq:
                diffs = [y[1]-x[1] for x,y in zip(a,b) if max(x[1],y[1])<178]
                return dict(kind='IRQ ends',status='measured',visible=len(diffs),
                            exact=diffs.count(0),error_cck=sum(map(abs,diffs)))
            return dict(kind='Copper edges',status='match' if a==b else 'mismatch',
                        exact=sum(x==y for x,y in zip(a,b)))
        if name.startswith('bltint'):
            a,b = [blitter000.interrupt_bands(im.filename) for im in (photo,guest)]
            return verdict('interrupt bands',a,b,a==b and len(a)==5)
        if name.startswith('fill'):
            return verdict('fill',*[blitter000.fill_area(im.filename) for im in (photo,guest)])
    if ref in AGNUS and name=='dmaoff1':
        a,b = [agnus000.dmaoff_bands(im.filename) for im in (photo,guest)]
        return verdict('DMA bands',a,b,a==b and len(a)==4)
    if ref in AGNUS and name.startswith('bususage'):
        a,b = [agnus000.yellow(im.filename) for im in (photo,guest)]
        return verdict('contention class',a,b,(a>=100)==(b>=100))
    if category in ('CIA/CIA','Paula/Interrupts','Mainboard/Ports','CPU/Misc',
                    'Denise/Sprites','Denise/Registers','Agnus/Registers'):
        try:
            return verdict('16-bit display',*map(visual000.register_word,(photo,guest)))
        except ValueError:
            pass
    return visual000.compare(photo,guest)


def analyse(args,manifest,job,row):
    path = args.out/row['path']
    with Image.open(path) as guest:
        # Check the original PPM digest even on a resumed run.
        header = f'P6\n{guest.width} {guest.height}\n255\n'.encode()
        if hashlib.sha256(header+guest.tobytes()).hexdigest()!=row['frame']:
            raise ValueError('changed capture')
        scores = []
        candidates = []
        for name in job['photos']:
            read_blob(args,manifest,name)
            with Image.open(args.cache/manifest['files'][name]) as photo:
                if photo.getexif().get(274,1)!=1:
                    photo = ImageOps.exif_transpose(photo)
                scores.append(distance(photo.convert('RGB'),guest))
                if len(job['photos'])==1:
                    try:
                        result = decode(job,photo,guest)
                    except ValueError as exc:
                        result = visual000.compare(photo,guest)
                        result['reason'] = str(exc)
                else:
                    candidates.append(visual000.compare(photo,guest))
                    result = dict(kind='multiple photos',status='review',candidates=candidates)
        return dict(result,distances=scores)


def run(args,manifest):
    profiles = jobs(manifest,args.category,args.profile)
    identity = dict(revision=manifest['revision'],rom=a500.digest(args.rom),
                    host=a500.digest(args.host),manifest=a500.digest(MANIFEST),field=520)
    args.cache.mkdir(parents=True,exist_ok=True)
    identity_file = args.out/'identity.json'
    journal = args.out/'capture.jsonl'
    previous = {}
    if args.resume:
        if json.loads(identity_file.read_text())!=identity:
            raise ValueError('host, ROM or manifest changed since capture')
        for line in journal.read_text().splitlines():
            key,row = json.loads(line)
            if 'path' in row:
                previous[key] = row
    else:
        args.out.mkdir(parents=True)
        (args.out/'frames').mkdir()
        identity_file.write_text(json.dumps(identity,indent=2)+'\n')
    baseline = json.loads(args.baseline.read_text()) if args.baseline else None
    results = {}
    def one(label):
        job = profiles[label]
        row = previous.get(label)
        try:
            if not row:
                row = capture(args,manifest,label,job)
            measured = analyse(args,manifest,job,row)
            if baseline is not None:
                measured['changed'] = row['frame']!=baseline.get(label)
        except (OSError,ValueError,subprocess.SubprocessError) as exc:
            measured = dict(status='error',reason=str(exc))
        return label,row,measured

    with journal.open('a') as log, ThreadPoolExecutor(args.jobs) as pool:
        for label,row,measured in pool.map(one,profiles):
            if row and label not in previous:
                print(json.dumps([label,row]),file=log,flush=True)
            results[label] = dict(profiles[label],**(row or {}),**measured)
            print(label,measured['status'],measured.get('reason',''),flush=True)
    (args.out/'results.json').write_text(json.dumps(results,indent=2)+'\n')
    counts = Counter(row['status'] for row in results.values())
    changes = [label for label,r in results.items() if r.get('changed')]
    print(dict(counts),len(changes),'changed frames')
    if changes:
        print(*changes,sep='\n')
    return int(bool(counts['error'] or changes or
                    (args.strict and counts['match']!=len(results))))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('cache',type=Path)
    parser.add_argument('out',type=Path)
    parser.add_argument('--host',type=Path,required=True)
    parser.add_argument('--rom',type=Path,required=True)
    parser.add_argument('--jobs',type=int,choices=range(1,9),default=2)
    parser.add_argument('--category',action='append')
    parser.add_argument('--profile',action='append',help='exact model/path label, repeatable')
    parser.add_argument('--fetch',action='store_true')
    parser.add_argument('--resume',action='store_true')
    parser.add_argument('--strict',action='store_true',help='require a positive decoded match on every profile')
    parser.add_argument('--baseline',type=Path,help='check a label to PPM SHA-256 map')
    args = parser.parse_args()
    if a500.digest(args.rom)!=json.loads(MANIFEST.with_name('a500-frames.json').read_text())['rom']:
        parser.error('expected Kickstart 34.005')
    raise SystemExit(run(args,json.loads(MANIFEST.read_text())))


if __name__=='__main__':
    main()
