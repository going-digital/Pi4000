#!/usr/bin/env python3
"""Prepare private, local AmigaOS 3.1.4 startup libraries for a full 68060."""
import argparse
from hashlib import sha256
from pathlib import Path

CPU = '68060.library'
MMU = 'mmu.library'
LOADER = '680x0.library'
ORIGINAL = {
    CPU: '1b0127c4e830bdbdd6f32667ec1fd96a6ed95231728490ce7047be9661583b50',
    MMU: '2aa0f7f719d35bf45dcf35638af704a88612c8696ebd7db6f325dca03a4bd69b',
    LOADER: '22d550efc3bd8cc882e25610a4a57069d486d1a66d8791dfecdfba8d36b28aba',
}
ADAPTED = 'c9a29b2d7064c48fee67861f2df0fe562d3d959e1bd974cfd74c4947b6b7f402'


def prepare(libs, out, loader=False, *, stock=True):
    """Write only into a new directory. Never edit the supplied libraries."""
    if out.exists() or out.is_symlink():
        raise FileExistsError(f'choose a new directory: {out}')
    data = {}
    for name in ([CPU, MMU, LOADER] if loader else [CPU, MMU]):
        raw = (libs/name).read_bytes()
        if sha256(raw).hexdigest() != ORIGINAL[name]:
            raise ValueError(f'{name}: expected the unmodified tested MMULib release')
        data[name] = raw

    if not stock:
        # At the 47.2 FPU probe exit, preserve the DFP value just read from PCR.
        # BTST reports the same previous bit in Z as BSET without setting it.
        # Keep MOVEC and the later lazy FPU/context management code intact.
        cpu = data[CPU]
        if cpu[0x3ea:0x3ee] != bytes.fromhex('08c1 0001'):
            raise ValueError('expected BSET #1,D1 at the probe exit')
        data[CPU] = cpu[:0x3eb] + b'\x01' + cpu[0x3ec:]
        if sha256(data[CPU]).hexdigest() != ADAPTED:
            raise ValueError('unexpected adapted CPU library')
    out.mkdir(parents=True)
    for name, contents in data.items():
        with (out/name).open('xb') as f:
            f.write(contents)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('libs', type=Path, help='original MMULib/Libs directory')
    parser.add_argument('out', type=Path, help='new private staging directory outside the repo')
    parser.add_argument('--loader', action='store_true', help='include stock 680x0.library 47.3')
    parser.add_argument('--regression-patch', action='store_true',
                        help='apply the historical 47.2 probe change for early Exec tests')
    args = parser.parse_args()
    try:
        prepare(args.libs, args.out, args.loader, stock=not args.regression_patch)
    except (ValueError, OSError) as exc:
        parser.error(str(exc))
    print('Prepared local SetPatch libraries in', args.out)
    print('For a full 68060 test system only. Do not redistribute the modified copy.')
