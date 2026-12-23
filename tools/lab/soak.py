#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Check a completed CM5 soak against the saved guest, board and media evidence."""

import csv
import hashlib
import json
import sys
import wave
from pathlib import Path

from PIL import Image
from bench import BATCH, check_duration, validate


def require(condition, message):
    if not condition:
        raise ValueError(message)


def delta(end, start):
    value = (end - start) & 0xFFFFFFFF
    require(value < 0x80000000, 'Counter reset')
    return value


def media(folder, cap):
    path = folder / cap['path']
    with Image.open(path / 'screen.ppm') as image:
        rgb = image.tobytes()
        require(hashlib.sha256(rgb).hexdigest() == cap['screen_sha256'], 'RGB mismatch')
        with Image.open(path / 'screen.png') as preview:
            require(
                preview.tobytes()
                == image.resize(
                    (image.width, image.height * 2), Image.Resampling.NEAREST
                ).tobytes(),
                'PNG mismatch',
            )
    with wave.open(str(path / 'audio.wav')) as sound:
        require(
            (sound.getnchannels(), sound.getsampwidth(), sound.getnframes(), sound.getframerate())
            == (2, 2, 24000, cap['rate']),
            'Invalid sample format',
        )
        pcm = sound.readframes(24000)
        require(hashlib.sha256(pcm).hexdigest() == cap['audio_sha256'], 'PCM mismatch')
    return any(pcm)


def audit(dest, data):
    jobs = data['jobs']
    cycles, remainder = divmod(len(jobs), len(BATCH))
    require(not remainder and data.get('recovered'), 'Incomplete run or recovery')
    if data.get('thermal_short'):
        require(data.get('thermal') and cycles == 3, 'Expected three thermal batches')
        require(delta(jobs[-1]['after']['ms'], data['start_ms']) >= 3600000,
                'Less than one hour of board time')
    else:
        require(cycles >= 7, 'Incomplete run')
        minimum = 14400000 if data.get('thermal') else 7200000
        require(minimum <= data['soak_ms'] <= delta(
            jobs[-len(BATCH)]['before']['ms'], data['start_ms']), 'Short soak')
    pairs = 256
    rows = []
    last = data['start_ms']
    for i, job in enumerate(jobs):
        name = BATCH[i % len(BATCH)]
        label = f'{i + 1:03}-{name}'
        folder = dest / label
        require(
            job['folder'] == label and job['name'] == name and job['passed'],
            f'Unexpected result at {label}',
        )
        require(
            dict(folder=label, **json.loads((folder / 'result.json').read_text())) == job,
            f'Inconsistent {label}',
        )
        check_duration(job)
        score = validate(name, job['rc'], (folder / 'guest.txt').read_text())
        require(all(job[k] == v for k, v in score.items()), f'Guest score mismatch at {label}')
        log = [json.loads(line) for line in (folder / 'telemetry.jsonl').read_text().splitlines()]
        require(log and log[-1]['phase'] == 4, f'No completion at {label}')
        stats = [job['before'], *log, job['after']]
        gaps = []
        for stat in stats:
            gaps.append(delta(stat['ms'], last))
            last = stat['ms']
            require(
                0 < (stat['temp_mc'] or 0) < 80000 and not stat['throttle'] & 15,
                f'Board health failure at {label}',
            )
        if data.get('thermal'):
            for sample in log:
                pairs += 16
                require(sample['pairs'] == pairs and 0 < sample['duty'] <= 100
                        and sample['fan_edges'] > 0, f'NVMe or PWM failure at {label}')
        caps = job['captures']
        require(bool(caps), f'Missing captures at {label}')
        audible = sum(media(folder, c) for c in caps)
        row = dict(
            cycle=i // len(BATCH) + 1,
            job=name,
            seconds=job['guest_ms'] / 1000,
            fps=job.get('fps', ''),
            frames=delta(job['after']['frames'], job['before']['frames']),
            peak_c=max(s['temp_mc'] for s in stats) / 1000,
            fan_max=max(s['fan_edges'] for s in stats),
            readings=len(log),
            gap_ms=max(gaps),
            captures=len(caps),
            audible=audible,
            pictures=len({c['screen_sha256'] for c in caps if not c['uniform']}),
        )
        if data.get('thermal'):
            row.update(pairs=pairs, min_duty=min(s['duty'] for s in log),
                       max_duty=max(s['duty'] for s in log))
        baseline = jobs[0]['memory']['pre']['signals']
        for phase in ('pre', 'clean', 'post'):
            row.update({phase + '_' + k: v for k, v in job['memory'][phase].items()})
        require(row['fan_max'] > 0, f'No fan feedback at {label}')
        if name != 'doom':
            require(audible and row['pictures'] >= 2, f'Missing demo activity at {label}')
            # Tolerate loading time variation, reject a partial replay even
            # when the application exits successfully after the first minute.
            reference = rows[i % len(BATCH)] if i >= len(BATCH) else row
            require(row['seconds'] >= 0.9 * reference['seconds'], f'Short replay at {label}')
        for phase in ('pre', 'clean', 'post'):
            require(row[phase + '_signals'] == baseline, f'Parent signal mask changed at {label}')
            require(row[phase + '_asl'] == 0, f'ASL reference at {label}')
        rows.append(row)
    with (dest / 'soak.csv').open('w', newline='') as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)
    return rows


if __name__ == '__main__':
    dest = Path(sys.argv[1])
    rows = audit(dest, json.loads((dest / 'results.json').read_text()))
    print(len(rows), 'jobs verified,', sum(r['captures'] for r in rows), 'capture pairs')
