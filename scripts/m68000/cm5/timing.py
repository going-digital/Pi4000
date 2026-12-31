#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Capture or audit the stock CM5 kernel's per-field USB timing records."""
import argparse
import csv
import json
import math
from pathlib import Path
from statistics import mean, median

COLUMNS = ('field hz finish work deadline cck samples state errors resyncs '
           'dma ring rate queued').split()


def capture(device, path, count):
    import os
    import select
    import termios
    import tty

    with path.open('xb') as out, open(device, 'rb', buffering=0) as port:
        old = termios.tcgetattr(port)
        try:
            tty.setraw(port, termios.TCSANOW)
            buf = b''
            while count:
                if not select.select([port], [], [], 15)[0]:
                    raise TimeoutError('no timing records for 15 seconds')
                chunk = os.read(port.fileno(), 8192)
                if not chunk:
                    raise EOFError('CM5 disconnected')
                buf += chunk
                while b'\n' in buf and count:
                    record, buf = buf.split(b'\n', 1)
                    out.write(record + b'\n')
                    count -= 1
        finally:
            termios.tcsetattr(port, termios.TCSANOW, old)


def audit(rows, count, clock):
    if len(rows) != count or count < 2:
        raise ValueError(f'expected {count} fields, got {len(rows)}')
    if any(len(row) != len(COLUMNS) for row in rows):
        raise ValueError('truncated timing record')
    hz = rows[0][1]
    if hz <= 0:
        raise ValueError('invalid timer frequency')
    work_ms, queued_ms, slack_ms = [], [], []
    worst_pcm = 0
    ccks = pcm = played = 0
    previous = first = rows[0]
    worst_phase = 0
    for i, row in enumerate(rows, 1):
        field, freq, finish, work, due, cycles, samples, state, err, sync, pos, ring, rate, lead = row
        if field != i or freq != hz or cycles <= 0 or work <= 0 or finish < work:
            raise ValueError(f'bad timing or missing record at field {i}')
        ccks += cycles
        pcm += samples
        worst_pcm = max(worst_pcm, abs(pcm - ccks * 48000 / clock))
        if due != ccks * hz // clock:
            raise ValueError(f'deadline diverged from colour clock at field {i}')
        if state != 1 or err or sync:
            raise ValueError(f'field {i}: state={state} errors={err} resyncs={sync}')
        if (rate != 48000 or ring != first[11] or not 0 <= pos < ring
                or not 0 < lead < ring or not 0 < samples <= 1024):
            raise ValueError(f'invalid audio ring or sample count at field {i}')
        if i > 1:
            dt = finish - previous[2]
            if not 0 < dt * rate < ring * hz:
                raise ValueError(f'ambiguous DMA wrap at field {i}')
            delta = (pos - previous[10]) % ring
            if not delta:
                raise ValueError(f'DMA stalled at field {i}')
            played += delta
        phase = 1000 * (played / rate - (finish - first[2]) / hz)
        worst_phase = max(worst_phase, abs(phase))
        work_ms.append(work * 1000 / hz)
        queued_ms.append(lead * 1000 / rate)
        slack_ms.append((due - finish) * 1000 / hz)
        previous = row

    elapsed = (finish - first[2]) / hz
    window = min(500, count // 2)
    return dict(fields=count, guest_seconds=ccks / clock, fields_per_second=count * clock / ccks,
                mean_work_ms=mean(work_ms), p99_work_ms=sorted(work_ms)[math.ceil(.99*count)-1],
                worst_work_ms=max(work_ms), min_slack_ms=min(slack_ms),
                late_fields=sum(x < 0 for x in slack_ms), pcm_frames=pcm,
                pcm_error_frames=pcm - ccks * rate / clock, pcm_max_abs_error_frames=worst_pcm, dma_frames_per_second=played / elapsed,
                dma_end_error_ms=phase, dma_max_abs_error_ms=worst_phase,
                queue_min_ms=min(queued_ms), queue_median_ms=median(queued_ms),
                queue_max_ms=max(queued_ms),
                queue_change_ms=median(queued_ms[-window:]) - median(queued_ms[:window]),
                errors=err, resyncs=sync)


def within_limits(result):
    return (result['late_fields'] == 0 and result['pcm_max_abs_error_frames'] <= 2
            and result['dma_max_abs_error_ms'] <= 5 and abs(result['queue_change_ms']) <= 5)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path, help='headerless CSV, created exclusively with --device')
    parser.add_argument('--device', help='POSIX USB serial device to capture')
    parser.add_argument('--fields', type=int, default=12600)
    parser.add_argument('--ntsc', action='store_true')
    args = parser.parse_args()
    if args.fields < 2:
        parser.error('need at least two fields')
    if args.device:
        capture(args.device, args.log, args.fields)
    with args.log.open() as f:
        rows = [list(map(int, row)) for row in csv.reader(f)]
    result = audit(rows, args.fields, 3579545 if args.ntsc else 3546895)
    print(json.dumps(result, indent=2))
    if not within_limits(result):
        raise SystemExit('outside stock timing tolerances')


if __name__ == '__main__':
    main()
