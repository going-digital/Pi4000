# SPDX-License-Identifier: MIT
"""Bounded guest-frame recording for the managed Hybrid trial."""
from PIL import Image
from controller import FETCH, PICTURE, fan_healthy


def arm(c, delay=1999):
    first, version, _ = c.wait(PICTURE, 205, delay)
    if version != 0x53434e31:
        raise ValueError('Requires a CM5_SCENES kernel')
    return first


def download(c, dest):
    dest.mkdir()
    for i in range(7):
        s = c.stats()
        if not 0 < (s['temp_mc'] or 0) < 80000 or s['throttle'] & 15 or not fan_healthy(s):
            raise RuntimeError('Unhealthy board during scene download')
        c.wait(PICTURE, 206, i)
        data = bytearray()
        while len(data) < 576000:
            size, fmt, part = c.wait(FETCH, PICTURE, len(data))
            if size != 576000 or fmt != (800 << 16 | 240) or not part or len(data)+len(part)>size:
                raise ValueError('Invalid scene data')
            data.extend(part)
        image = Image.frombytes('RGB', (800, 240), bytes(data))
        image.getchannel('G').save(dest/f'{i:02}.png')
        print('Received sheet', i, flush=True)
