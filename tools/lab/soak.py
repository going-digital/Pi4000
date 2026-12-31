#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Check a CM5 batch, floppy trial or soak against the saved guest, board and media evidence."""

import argparse
import csv
import hashlib
import json
import wave
from pathlib import Path

from PIL import Image
from controller import fan_healthy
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


# Unscaled RGB of the reviewed SKID ROW card from the WP179 private
# trial. This reference applies to the exact disk accepted by embed_adf.
STATE_END = '408175fd4366c7abc75040acd0c59cdb02867560339d676bcb407b2c65d65bf1'


def audit_state(dest, data):
    require(data.get('recovered'), 'Floppy recovery unconfirmed')
    stats, caps = data['stats'], data['captures']
    require(stats and caps and caps[-1]['seconds'] >= 240, 'Incomplete floppy observation')
    require(all(0 < (s['temp_mc'] or 0) < 80000 and not s['throttle'] & 15 for s in stats),
            'Floppy board health failure')
    if any('fan_drive' in s for s in stats):
        require(all('fan_drive' in s and fan_healthy(s) for s in stats), 'Floppy fan fault')
    require(delta(stats[-1]['frames'], stats[0]['frames']) > 0, 'No frame progress')
    audible = sum(media(dest, cap) for cap in caps)
    pictures = {cap['screen_sha256'] for cap in caps if not cap['uniform']}
    require(audible and len(pictures) >= 3, 'Missing floppy demo activity')
    require(caps[-1]['screen_sha256'] == STATE_END, 'Review unexpected final screen')
    return len(caps), audible, len(pictures)


def audit_controls(dest, data):
    """Recheck the four saved controls for an unattended Hybrid pass."""
    from cpu_check import check, counter_hz

    for phase, name, folder in (('initial', 'probes', 'initial'), ('speed', 'speed', 'speed'),
                                ('tone', 'tone', 'tone'), ('closing', 'probes', 'post-app')):
        part = data.get(phase, {})
        if name == 'probes':
            cpu = part.get('cpu', {})
            require(all(cpu.get(key) == 0 for key in ('dispatches', 'faults', 'bad_exits')),
                    f'Unexpected Hybrid counters at {phase}')
            part = part.get('probes', {})
        require(part.get('passed') and part.get('name') == name, f'Missing control at {phase}')
        path = dest / folder
        require(json.loads((path / 'result.json').read_text()) == part,
                f'Control result mismatch at {phase}')
        text = (path / 'guest.txt').read_text()
        scores = validate(name, part['rc'], text)
        require(all(part.get(k) == v for k, v in scores.items()), f'Score mismatch at {phase}')
        if name == 'probes':
            check(text, 'hybrid')
        elif name == 'speed':
            require(text.startswith('speed\n'), 'Expected the full Speed report')
            counter_hz(text)
        require(part.get('captures'), f'Missing control capture at {phase}')
        audible = sum(media(path, cap) for cap in part['captures'])
        require(name != 'tone' or audible, 'Silent tone control')


def verified_rows(dest, data, *, single=False):
    jobs = data['jobs']
    cycles, remainder = divmod(len(jobs), len(BATCH))
    require(not remainder and data.get('recovered'), 'Incomplete run or recovery')
    if single:
        require(cycles == 1 and not data.get('thermal') and 'soak_ms' not in data,
                'Expected one non-thermal batch')
    elif data.get('thermal_short'):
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
    last = jobs[0]['before']['ms'] if single else data['start_ms']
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
                require(sample['pairs'] == pairs and 0 <= sample['duty'] <= 100
                        and (sample['duty'] or 'fan_drive' in sample) and fan_healthy(sample), f'NVMe or PWM failure at {label}')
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
        if any('fan_drive' in stat for stat in stats):
            require(all(fan_healthy(stat) for stat in stats), f'Fan fault at {label}')
        else:
            require(row['fan_max'] > 0, f'No fan feedback at {label}')
        if name != 'doom':
            require(audible and row['pictures'] >= 2, f'Missing demo activity at {label}')
            if i >= len(BATCH):
                check_replay(row, rows[i % len(BATCH)])
        for phase in ('pre', 'clean', 'post'):
            require(row[phase + '_signals'] == baseline, f'Parent signal mask changed at {label}')
            require(row[phase + '_asl'] == 0, f'ASL reference at {label}')
        rows.append(row)
    return rows


def check_replay(row, baseline):
    # A demo can exit successfully several minutes before its ending.
    require(row['job'] == baseline['job'], 'Unexpected baseline order')
    require(row['seconds'] >= 0.9 * baseline['seconds'], f"Short replay at {row['job']}")


def audit(dest, data, *, single=False, reference=None):
    rows = verified_rows(dest, data, single=single)
    if reference is not None:
        require(single, 'Reference comparison requires a single batch')
        require(not reference.samefile(dest), 'Choose a separate reference batch')
        prior = json.loads((reference / 'results.json').read_text())
        require(prior.get('passed'), 'Reference batch did not pass')
        # Read the source evidence directly, without modifying its CSV.
        baseline = verified_rows(reference, prior, single=True)
        for row, old in zip(rows, baseline, strict=True):
            if row['job'] != 'doom':
                check_replay(row, old)
            row['reference_seconds'] = old['seconds']
            row['delta_seconds'] = round(row['seconds'] - old['seconds'], 3)
    filename = 'batch.csv' if single else 'soak.csv'
    with (dest / filename).open('w', newline='') as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)
    return rows


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('dest', type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--state', action='store_true', help='Check a State of the Art trial')
    mode.add_argument('--single', action='store_true', help='Verify one full batch, without a soak')
    parser.add_argument('--controls', action='store_true',
                        help='Recheck unattended Hybrid CPU, Speed and Tone evidence')
    parser.add_argument('--reference', type=Path, help='Compare --single with a prior full pass')
    args = parser.parse_args()
    if args.reference and not args.single:
        parser.error('--reference requires --single')
    if args.controls and not args.single:
        parser.error('--controls requires --single')
    dest = args.dest
    data = json.loads((dest / 'results.json').read_text())
    if args.state:
        count, audible, pictures = audit_state(dest, data)
        print(count, 'capture pairs,', audible, 'non-silent,', pictures, 'distinct pictures, end card verified')
    else:
        if args.controls:
            audit_controls(dest, data)
            print('Hybrid controls verified')
        rows = audit(dest, data, single=args.single, reference=args.reference)
        print(len(rows), 'jobs verified,', sum(r['captures'] for r in rows), 'capture pairs')
