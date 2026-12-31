#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Boot the guest network tests on Mac-hosted Emu68 using a private WP49 tree."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'benchmarks'))
import workloads060


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ['host', 'rom', 'system', 'package', 'output']:
        parser.add_argument(name, type=Path)
    parser.add_argument('--manager', type=Path, help='Optional prism2v2 WirelessManager binary')
    args = parser.parse_args()
    top = args.output.resolve()
    top.mkdir(parents=True, exist_ok=False)
    root = top / 'boot'
    shutil.copytree(args.system, root)
    for part in ('C', 'Devs', 'Prefs'):
        shutil.copytree(args.package / part, root / part, dirs_exist_ok=True)

    lines = [
        'FailAt 255', 'C:MakeDir RAM:T RAM:ENV', 'C:Assign T: RAM:T',
        'C:Assign ENV: RAM:ENV', 'C:SetPatch >RAM:patch', 'C:Report patch',
        'C:MockNet', 'Echo >RAM:net NET=$RC', 'C:Report net',
    ]
    if args.manager:
        shutil.copy(args.manager, root / 'C/WirelessManager')
        (root / 'S/mock').write_text('network={\n ssid="Test AP"\n psk=' + '0' * 64 + '\n}\n')
        lines += [
            'Stack 65536',
            'C:WirelessManager >RAM:wm networks/thea1200.device CONFIG S:mock VERBOSE',
            'Echo >RAM:rc $RC', 'C:Report rc', 'C:Report wm',
        ]
    else:
        lines += ['C:LoadWB', 'SYS:Prefs/Wireless', 'EndCLI >NIL:']
    (root / 'S/Startup-Sequence').write_text('\n'.join(lines) + '\n')
    disk = workloads060.make_disk(top, root)
    boots = 1 if args.manager else 2
    with (top / 'host.log').open('wb') as log:
        result = subprocess.run(
            [args.host, 'suite', args.rom, top / 'frame.ppm',
             '2400' if args.manager else '1600', disk],
            stdout=subprocess.PIPE, stderr=log, timeout=120,
            env=dict(os.environ, M68060_BLOCKS='1', M68060_BOOTS=str(boots),
                     M68060_TEST_NET='1'))
    (top / 'reports').write_bytes(result.stdout)
    result.check_returncode()
    if result.stdout.count(b'\x02net\nNET 0\n\x03') != boots:
        raise SystemExit(f"Missing guest pass on one or more boots. See {top}/reports")
    print(f"MockNet passed on {boots} boot(s)")
    if args.manager:
        if b'Failed to initialize driver interface' not in result.stdout:
            raise SystemExit('WirelessManager behaviour changed. Inspect the report.')
        print('Known limitation reproduced. WirelessManager rejected the driver.')


if __name__ == '__main__':
    main()
