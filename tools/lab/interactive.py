# SPDX-License-Identifier: MIT
"""Keep one authenticated trial session while driving interactive Workbench tests."""
import json
import select
import sys
import time

from PIL import Image

from bench import JOBS, save, state
from controller import REPORT


def stone_report(c, folder):
    raw = bytearray()
    while len(raw) < 16384:
        reply = c.request(REPORT, len(raw))
        if not reply:
            break
        raw.extend(reply[2])
        if len(reply[2]) < 1024:
            break
    if raw:
        (folder / 'StoneBench.txt').write_text(raw.decode('latin-1'), encoding='utf-8')
    return len(raw)


def snapshot(c, folder, index):
    stem = folder / f'screen-{index:03}'
    digest = c.capture(stem.with_suffix('.ppm'))
    with Image.open(stem.with_suffix('.ppm')) as image:
        image.resize((image.width, 2 * image.height), Image.Resampling.NEAREST).save(
            stem.with_suffix('.png'))
    print(stem.with_suffix('.png'), flush=True)
    return dict(file=stem.name + '.png', sha256=digest)


def command(c, text):
    parts = text.split()
    if not parts or text == 'snap':
        return
    if parts[0] == 'amiga' and len(parts) == 2:
        code = int(parts[1], 0)
        if not 0 <= code < 96:
            raise ValueError('Expected a non-modifier key')
        c.event(1, buttons=0x67)
        try:
            time.sleep(.12)
            command(c, 'key ' + parts[1])
        finally:
            time.sleep(.12)
            c.event(1, buttons=0xe7)
    elif parts[0] == 'key' and len(parts) == 2:
        code = int(parts[1], 0)
        if not 0 <= code < 128:
            raise ValueError('Expected a raw key number from 0 to 127')
        c.event(1, buttons=code)
        time.sleep(.12)
        c.event(1, buttons=code | 128)
    elif parts[0] in ('move', 'click', 'drag') and len(parts) in (3, 4):
        x, y = map(int, parts[1:3])
        button = int(parts[3]) if len(parts) == 4 else 1
        if button not in (1, 2):
            raise ValueError('Button must be 1 or 2')
        if max(abs(x), abs(y)) > 2048:
            raise ValueError('Mouse movement too large')
        if parts[0] == 'drag':
            c.event(2, buttons=button)
            time.sleep(.3)
        while x or y:
            dx, dy = (max(-80, min(80, v)) for v in (x, y))
            if parts[0] == 'drag':
                c.event(2, dx, dy, button)
            else:
                c.event(2, dx, dy)
            x -= dx
            y -= dy
            time.sleep(.065)
        if parts[0] == 'drag':
            time.sleep(.25)
            c.event(2)
        if parts[0] == 'click':
            time.sleep(.2)
            c.event(2, buttons=button)
            time.sleep(.14)
            c.event(2)
    else:
        raise ValueError('Expected snap, key/amiga N, move X Y or click/drag X Y [button]')


def run(c, name, folder):
    folder.mkdir()
    result = dict(name=name, captures=[], passed=False)
    done = False
    start = time.monotonic()
    state(c, name)
    print(name, 'running. Enter snap, move X Y, click/drag X Y [button], key/amiga N, done or stop.', flush=True)
    try:
        with (folder / 'telemetry.jsonl').open('w') as log:
            # SysSpeed can spend several minutes resizing PAL windows for each depth.
            limit = 1800 if name == 'sysspeed' else 900
            while time.monotonic() - start < limit:
                phase, job, rc, _ = state(c, result_row=result)
                stat = c.stats()
                print(json.dumps(stat), file=log, flush=True)
                if not 0 < (stat['temp_mc'] or 0) < 80000 or stat['throttle'] & 15:
                    raise RuntimeError('Unsafe or missing board telemetry')
                if job != JOBS.index(name) + 1:
                    raise RuntimeError('Wrong active job')
                if phase == 4:
                    result['rc'] = rc
                    if rc:
                        raise RuntimeError(f'{name} returned {rc}')
                    if not result['captures'] and not result.get('detached'):
                        result['detached'] = True
                        print('Early CLI return. Enter done after reviewing the screen and quitting.', flush=True)
                    if done or not result.get('detached'):
                        if name == 'stonebench':
                            result['report_bytes'] = stone_report(c, folder)
                        result['passed'] = True
                        print(name, 'returned', rc, flush=True)
                        return result
                if not result['captures'] and time.monotonic() - start > 5:
                    result['captures'].append(snapshot(c, folder, 0))
                if select.select([sys.stdin], [], [], 1)[0]:
                    line = sys.stdin.readline()
                    if not line or line.strip() == 'stop':
                        raise RuntimeError('Interactive run stopped')
                    if line.strip() == 'done' and phase == 4 and result['captures']:
                        done = True
                        continue
                    try:
                        command(c, line.strip())
                    except ValueError as exc:
                        print(exc, flush=True)
                        continue
                    time.sleep(.6)
                    result['captures'].append(snapshot(c, folder, len(result['captures'])))
            raise TimeoutError(name)
    finally:
        save(folder / 'result.json', result)
