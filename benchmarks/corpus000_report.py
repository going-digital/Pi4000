#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Create a local, offline comparison viewer from a completed corpus000 run."""
import argparse
import base64
import io
import json
from pathlib import Path

from PIL import Image, ImageOps

import corpus000


def thumbnail(data,detail):
    with Image.open(io.BytesIO(data)) as image:
        if image.getexif().get(274,1)!=1:
            image = ImageOps.exif_transpose(image)
        image.thumbnail((640,480) if detail else (288,216))
        buf = io.BytesIO()
        image.convert('RGB').save(buf,format='JPEG',quality=87 if detail else 70)
        return base64.b64encode(buf.getvalue()).decode('ascii')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('cache',type=Path)
    parser.add_argument('out',type=Path)
    args = parser.parse_args()
    args.fetch = False
    manifest = json.loads(corpus000.MANIFEST.read_text())
    results = json.loads((args.out/'results.json').read_text())
    page = Path(__file__).with_suffix('.html').read_text()
    with (args.out/'review.html').open('x') as stream:
        start,end = page.split('/* INSERT ROWS */')
        stream.write(start)
        for label,r in results.items():
            if r['status']=='error':
                raise ValueError('finish failed profiles before exporting')
            detail = r['status']=='mismatch'
            frames = [thumbnail(corpus000.read_blob(args,manifest,p),detail) for p in r['photos']]
            guest = thumbnail((args.out/r['path']).read_bytes(),detail)
            summary = {k:v for k,v in r.items() if k not in
                       ('photos','disk','frame','path','cck','irq3','waits','model','category')}
            item = [label,r['category'],summary,frames,guest,r['photos']]
            stream.write(json.dumps(item,separators=(',',':')).replace('<',r'\u003c')+',\n')
        stream.write(end)


if __name__=='__main__':
    main()
