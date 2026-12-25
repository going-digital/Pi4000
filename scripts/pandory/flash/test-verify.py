#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
import hashlib
import tempfile
from pathlib import Path
import verify

def reject():
    try:
        verify.check(d)
    except ValueError:
        return
    raise AssertionError("Invalid backup accepted")

verify.PART=4096
with tempfile.TemporaryDirectory() as tmp:
    d=Path(tmp)
    sizes, sums=[], []
    for name in ('mmcblk2', 'mmcblk2boot0', 'mmcblk2boot1'):
        data=bytes(range(128))*65 + b'x'
        sizes.append(f'{name}\t{len(data)}\n')
        for offset in range(0,len(data),verify.PART):
            p=d/f'{name}.img.{offset//verify.PART:06d}'
            chunk=data[offset:offset+verify.PART]
            p.write_bytes(chunk)
            sums.append(f'{hashlib.sha256(chunk).hexdigest()}  {p.name}\n')
        assert b''.join(f.read_bytes() for f in sorted(d.glob(name+'.img.*')))==data
    (d/'Sizes.tsv').write_text(''.join(sizes))
    (d/'SHA256SUMS').write_text(''.join(sums))
    reject()
    marker=d/'VERIFIED'
    marker.write_text(f'3 {len(data)*3}\n')
    assert verify.check(d)
    p.write_bytes(bytes(len(chunk)))
    reject()
    p.write_bytes(chunk[:-1])
    reject()
    p.unlink()
    reject()
    p.write_bytes(chunk)
    marker.rename(d/'LIMITED')
    assert not verify.check(d)
    (d/'SHA256SUMS').write_text(''.join(sums[:-1]))
    reject()
print('Independent verifier PASS')
