# SPDX-License-Identifier: MIT
"""Check guest keyboard.device, JOY0DAT, JOY1DAT and CIA fire bits."""
import time

from bench import JOBS, state, validate
from controller import REPORT, fan_healthy
from cpu_check import check, stats

# JOY1DAT high/low bytes, including the quadrature bits for horizontal motion.
STEPS = (
    ((1, 0, 0, 0x60), (2, 24, 12, 1), (3, 0, 3, 0)),
    ((1, 0, 0, 0xe0), (2, -24, -12, 2), (3, 3, 0, 1)),
    ((2, 0, 0, 0), (3, 1, 0, 0)), ((3, 0, 1, 0),), ((3, 0, 0, 0),),
)


def inject(c, events):
    for step in STEPS:
        for event in step:
            c.event(*event)
            events.append(event)
        time.sleep(.30)


def verify(text):
    check(text, 'hybrid')
    for name in ('CheckFCMP', 'CheckInput'):
        lines = [line for line in text.splitlines() if line.startswith(name + ' ')]
        if lines != [name + ' 0']:
            raise ValueError(f'{name} failed or missing: {lines}')


def probe(c, dest):
    before = c.stats()
    events = []
    state(c, 'probes')
    start = time.monotonic()
    try:
        while time.monotonic() - start < 45:
            s = c.stats()
            if not 0 < (s['temp_mc'] or 0) < 80000 or s['throttle'] & 15 or not fan_healthy(s):
                raise RuntimeError('Unhealthy trial')
            phase, job, rc, _ = state(c)
            if job != JOBS.index('probes') + 1:
                raise RuntimeError('Unexpected job during input test')
            if phase == 4:
                text = c.wait(REPORT)[2].decode('latin1')
                (dest/'guest.txt').write_text(text)
                print(text, flush=True)
                validate('probes', rc, text)
                verify(text)
                after = c.stats()
                cpu = stats(c)
                if cpu['faults'] or cpu['bad_exits'] or cpu['dispatches']:
                    raise RuntimeError(cpu)
                accepted = (after['inputs'] - before['inputs']) % 2**32
                if not events or after['pending'] or accepted != len(events):
                    raise RuntimeError('Incomplete or competing input')
                return dict(before=before, after=after, events=events, cpu=cpu)
            if phase == 3 and time.monotonic()-start >= 4:
                inject(c, events)
                time.sleep(.5)
            else:
                time.sleep(.2)
        raise TimeoutError('Waiting for guest probes')
    finally:
        for event in ((1, 0, 0, 0xe0), (2, 0, 0, 0), (3, 0, 0, 0)):
            c.event(*event)
