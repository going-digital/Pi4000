#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Check an idle lab target at a known IP. No keyboard events or storage writes."""
from argparse import ArgumentParser
import json
from pathlib import Path
import time
import wave

from controller import Controller, PORT


def main():
    p = ArgumentParser(description=__doc__)
    p.add_argument('--key', required=True, type=Path)
    p.add_argument('--host', required=True)
    p.add_argument('--port', type=int, default=PORT)
    p.add_argument('--mouse', action='store_true', help='Move 16 counts right and back without buttons')
    p.add_argument('output', type=Path)
    args = p.parse_args()
    dest = args.output
    dest.mkdir(parents=True, exist_ok=False)
    c = Controller(args.key, args.host, args.port)
    info = c.discover()
    result = dict(build=info['model'], passed=False)
    try:
        before = result['before'] = c.stats()
        result['screen'] = c.capture(dest/'screen.ppm')
        pixels = (dest/'screen.ppm').read_bytes().split(b'\n',3)[3]
        if len(set(zip(pixels[::3],pixels[1::3],pixels[2::3]))) < 2:
            raise RuntimeError('Uniform framebuffer. Check guest boot.')
        if args.mouse:
            c.event(2,16,0,0)
            time.sleep(.25)
            c.event(2,-16,0,0)
        result['audio'] = c.capture(dest/'audio.wav',12000)
        with wave.open(str(dest/'audio.wav')) as f:
            result['rate'] = f.getframerate()
            result['silent'] = not any(f.readframes(12000))
        after = result['after'] = c.stats()
        delta = lambda k: (after[k]-before[k]) & 0xffffffff
        if args.mouse and delta('inputs') != 2:
            raise RuntimeError('Input events not applied')
        if not delta('ms') or not delta('frames'):
            raise RuntimeError('Guest frames stalled')
        result['fps'] = round(delta('frames')*1000/delta('ms'),2)
        result['passed'] = True
    finally:
        c.sock.close()
        (dest/'result.json').write_text(json.dumps(result,indent=2)+'\n')
        print(json.dumps(result))


if __name__ == '__main__':
    main()
