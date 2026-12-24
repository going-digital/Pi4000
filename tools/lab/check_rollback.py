#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Observe an existing trial through watchdog rollback without rebooting it."""
import argparse
import json
from pathlib import Path
import time

from controller import Controller


def check(c):
    c.discover()
    if not c.model.startswith('BCM2712/trial/'):
        raise RuntimeError('Start a one-shot trial first')
    before = c.stats()
    session = c.session
    started = time.monotonic()
    print(json.dumps(dict(trial=c.model, before=before)), flush=True)
    # Only discovery is allowed during the silence interval. An authenticated
    # STATUS request here would keep the trial alive and invalidate the test.
    while time.monotonic() - started < 210:
        time.sleep(5)
        try:
            c.discover()
        except OSError:
            continue
        elapsed = time.monotonic() - started
        if c.session == session:
            continue
        if not c.model.startswith('BCM2712/recovery/'):
            raise RuntimeError('Unexpected session change: '+c.model)
        if elapsed < 90:
            raise RuntimeError('Returned before the controller lease expired')
        after = c.stats()
        time.sleep(2)
        steady = c.stats()
        if after['ms'] >= (elapsed-85)*1000 or steady['frames'] == after['frames']:
            raise RuntimeError('Could not confirm fresh recovery boot and frame progress')
        print(json.dumps(dict(recovery=c.model, elapsed=round(elapsed,2), after=steady)))
        return
    raise TimeoutError('No confirmed recovery boot within 210 seconds')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--key', type=Path, required=True)
    p.add_argument('--host', required=True)
    args = p.parse_args()
    controller = Controller(args.key, args.host)
    try:
        check(controller)
    finally:
        controller.sock.close()
