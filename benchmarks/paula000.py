#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare two aligned 48 kHz stereo Mac stock-host captures."""
import argparse
from array import array
import hashlib
import json
from pathlib import Path
import re


def measure(pcm, log, reference):
    if not pcm or len(pcm)%4 or len(reference)!=len(pcm):
        raise ValueError('need two nonempty equal-length stereo captures')
    samples = int(re.search(r'\bsamples=(\d+)',log)[1])
    clocks = int(re.search(r'\bcck=(\d+)',log)[1])
    hz = 3579545 if 'NTSC' in log else 3546895
    error = samples-clocks*48000/hz
    if len(pcm)!=4*samples or abs(error)>1:
        raise ValueError(f'audio clock mismatch {error:.3f} stereo samples')
    left = array('h',pcm)
    right = array('h',reference)
    if not any(left):
        raise ValueError('silent capture')
    first = next((i//2 for i,(a,b) in enumerate(zip(left,right)) if a!=b),None)
    return dict(stereo_samples=samples,cck=clocks,clock_error_samples=error,
                first_difference=first,peak=max(map(abs,left)),
                max_error=max(abs(a-b) for a,b in zip(left,right)),
                sha256=hashlib.sha256(pcm).hexdigest())


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    for arg in ('pcm','log','reference'):
        parser.add_argument(arg,type=Path)
    args=parser.parse_args()
    result=measure(args.pcm.read_bytes(),args.log.read_text(),args.reference.read_bytes())
    print(json.dumps(result,indent=2))
    raise SystemExit(int(result['first_difference'] is not None))
