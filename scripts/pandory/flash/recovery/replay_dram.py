#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Execute only the pinned Thumb DRAM wrapper in isolated Unicorn memory."""
from pathlib import Path
import hashlib
import sys
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC
from inspect_backup import HASHES, regular, require

BASE = 0x20000
END = BASE+0xf000


def run(image, fault):
    cpu = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    # No device pass-through. In particular, the NAND window is unmapped.
    cpu.mem_map(BASE, 0x10000)
    cpu.mem_write(BASE, image)
    for addr in (0x07010000, 0x04005000, 0x03001000, 0x04002000):
        cpu.mem_map(addr, 4096)
    for addr in (0x40000000, 0x50000000):
        cpu.mem_map(addr, 16384)
    cpu.reg_write(UC_ARM_REG_SP, END-16)
    cpu.reg_write(UC_ARM_REG_LR, END|1)
    cpu.reg_write(UC_ARM_REG_R1, BASE+56)
    calls = []

    def callback(u, address, size, context):
        offset = address-BASE
        if offset == 0x606c and fault == 'memory':
            u.mem_write(0x50000000, bytes(4))
        if offset in (0x737c, 0x43b4, 0x6c54, 0x5f3c):
            calls.append((offset, u.reg_read(UC_ARM_REG_R0)))
            result = int(offset == 0x6c54 and fault != 'training')
            if offset == 0x43b4 and fault == 'power':
                result = 1
            u.reg_write(UC_ARM_REG_R0, result)
            u.reg_write(UC_ARM_REG_PC, u.reg_read(UC_ARM_REG_LR))
        elif not any(lo <= offset < hi for lo, hi in (
                (0x706c, 0x7176), (0x6c00, 0x6c50), (0x6380, 0x63be), (0x6048, 0x60b0))):
            raise ValueError(f'Unexpected program counter {address:#x}')

    cpu.hook_add(UC_HOOK_CODE, callback)
    cpu.emu_start(BASE+0x706d, END, timeout=5000000, count=200000)
    require(cpu.reg_read(UC_ARM_REG_PC) == END, 'Execution limit reached')
    require((0x43b4, 1500) in calls, 'Unexpected voltage argument')
    require(((0x6c54, BASE+56) in calls) == (fault != 'power'), 'Training sequence')
    result = cpu.reg_read(UC_ARM_REG_R0)
    require(result == (0 if fault else 512), 'Unexpected DRAM size or failure')
    print('Boot0 wrapper, simulated PMIC and PHY, fault', fault or 'none', 'returned', result)


if __name__ == '__main__':
    path = Path(sys.argv[1])
    regular(path, 49152)
    data = path.read_bytes()
    require(hashlib.sha256(data).hexdigest() == HASHES['Boot0.bin'], 'Unknown Boot0')
    for scenario in ('', 'power', 'training', 'memory'):
        run(data, scenario)
