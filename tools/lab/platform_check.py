# SPDX-License-Identifier: MIT
"""Fixed CM5 board tests. No arbitrary register or storage requests."""

import struct
import time
from controller import fan_healthy
from bench import save, state

FIELDS = (
    'duty fault stage pci_id pci_class link cap_lo cap_hi error namespace shift '
    'blocks_hi blocks_lo pairs read_us consistent scaler_mask standard rate '
    'hdmi_state dma_ch resyncs mai_errors scan_moves sector_checks framebuffer'
).split()


def platform(c, action=0):
    reply = c.request(11, action)
    if not reply:
        raise RuntimeError('Platform test refused while the guest is busy')
    return dict(zip(FIELDS, struct.unpack('!%dI' % len(FIELDS), reply[2])))


def timing(start, end, hz, ntsc):
    seconds = ((end['ms'] - start['ms']) & 0xFFFFFFFF) / 1000
    frames = (end['frames'] - start['frames']) & 0xFFFFFFFF
    samples = (end['samples'] - start['samples']) & 0xFFFFFFFF
    if not 15 <= seconds < 60 or not hz:
        raise RuntimeError('Invalid measurement interval')
    fps = frames / seconds
    drift = 1000 * (samples / hz - seconds)
    if abs(fps - (60 if ntsc else 50)) > 0.6 or abs(drift) > 20:
        raise RuntimeError(f'Guest timing outside tolerance: {fps:.3f} fps, {drift:.3f} ms')
    return dict(
        seconds=seconds,
        frames=frames,
        samples=samples,
        fps=round(fps, 4),
        mixer_error_ms=round(drift, 3),
    )


def trials(c, dest, data):
    captures = []
    data['platform'] = []
    for index, standard in enumerate((0, 3, 0)):
        print('Setting', 'NTSC' if standard else 'PAL', flush=True)
        platform(c, 3 if standard else 2)
        deadline = time.monotonic() + 35
        while True:
            time.sleep(1)
            diag = platform(c)
            if diag['standard'] == standard and state(c)[0] in (1, 4):
                break
            if time.monotonic() > deadline:
                raise TimeoutError('Video standard change')
        if (
            diag['stage'] != 10
            or diag['pairs'] != 256
            or diag['error']
            or not diag['consistent']
            or diag['sector_checks'] != 3
        ):
            raise RuntimeError(f'NVMe validation failed: {diag}')
        if diag['scaler_mask'] != 15:
            raise RuntimeError('Scaler mismatch')
        yield 'tone'
        rows = []
        for i in range(26):
            info = platform(c, 1 if not index and i == 2 else 0)
            stat = c.stats()
            captures.append(dict(batch=index, **stat, **info))
            save(dest / 'platform.json', captures)
            if (
                info['standard'] != standard
                or info['rate'] != diag['rate']
                or info['fault']
                or not fan_healthy(stat)
                or stat['throttle'] & 15
                or not stat['temp_mc']
                or stat['temp_mc'] >= 80000
            ):
                raise RuntimeError('Board health or video mode failure')
            rows.append(stat)
            if i != 25:
                time.sleep(1)
        result = timing(rows[0], rows[-1], diag['rate'], standard)
        data['platform'].append(dict(standard='NTSC' if standard else 'PAL', **result))
        print(result, flush=True)
    full = [s['fan_edges'] for s in captures if s.get('fan_drive', s['duty']) == 100]
    normal = [s['fan_edges'] for s in captures if s.get('fan_drive', s['duty']) < 100]
    if not full or not max(full) or not normal or max(full) < 1.25 * min(normal):
        raise RuntimeError('Fan speed change unconfirmed')
