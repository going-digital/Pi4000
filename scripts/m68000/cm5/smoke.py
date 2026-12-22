#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise the linked AArch64 kernel in Unicorn with a simulated property mailbox."""
import argparse
from pathlib import Path
import struct
import subprocess
import unicorn as uc
import unicorn.arm64_const as arm

cli = argparse.ArgumentParser(description=__doc__)
cli.add_argument('build', type=Path)
cli.add_argument('media', type=Path, nargs='?', help='defaults to a synthetic address error ROM')
cli.add_argument('--dtb', type=Path, help='exercise simulated HDMI0 DMA using this CM5 IO board DTB')
cli.add_argument('--mode', choices=['720','1080','1080-16'], default='720',
                 help='Simulate fallback, native 1080p or negotiated RGB565')
args = cli.parse_args()
w,h = (1280,720) if args.mode=='720' else (1920,1080)
bits = 16 if args.mode=='1080-16' else 32
pitch = w*(bits//8) + (0 if bits == 16 else 64)
requested = []
symbols = {}
for line in subprocess.check_output(['aarch64-none-elf-nm', args.build/'a500'], text=True).splitlines():
    fields = line.split()
    if len(fields) == 3:
        symbols[fields[2]] = int(fields[0], 16)
u = uc.Uc(uc.UC_ARCH_ARM64, uc.UC_MODE_ARM)
u.ctl_set_cpu_model(arm.UC_CPU_ARM64_MAX)
# Unicorn starts in EL1. Enter after EL2 board setup with flat memory,
# zeroed BSS, a stack and a simulated 1 MHz counter.
u.reg_write(arm.UC_ARM64_REG_SP, 0x8000000)
u.reg_write(arm.UC_ARM64_REG_LR, symbols['park'])
u.reg_write(arm.UC_ARM64_REG_CPACR_EL1, 3 << 20)
counter = 0


def timer(cpu, reg, cp, ctx):
    global counter
    if cp.crn != 14:
        return False
    counter += 500
    cpu.reg_write(reg, 1000000 if cp.op2 == 0 else counter)
    return True


u.hook_add(uc.UC_HOOK_INSN, timer, None, 1, 0, arm.UC_ARM64_INS_MRS)
u.mem_map(0, 0x8200000)
u.mem_map(0x9000000, 4096)
u.mem_map(0x30000000, 0x900000)
u.mem_map(0x18000000, 0x100000)
u.mem_map(0x107c580000, 4096)
if args.dtb:
    u.mem_write(0x18000000, args.dtb.read_bytes())
    u.mem_map(0xa000000, 0xc00000)
    u.mem_map(0x1000010000, 4096)
    u.mem_map(0x107c700000, 0x30000)
    u.mem_write(0x107c580000, struct.pack('<I', 0x54))
    u.mem_write(0x107c7014e8, struct.pack('<I', 3))
    u.mem_write(0x107c7014c4, struct.pack('<I', 0x10000))

    def hardware(cpu, access, addr, size, value, ctx):
        if addr == 0x107c580118:
            word, = struct.unpack('<I', cpu.mem_read(addr, 4))
            cpu.mem_write(addr, struct.pack('<I', word + 1))
        elif addr == 0x100001070c:
            cpu.mem_write(addr, bytes(4))  # DMA40 reset has completed

    for addr in (0x107c580118, 0x100001070c):
        u.hook_add(uc.UC_HOOK_MEM_READ, hardware, begin=addr, end=addr)
u.mem_map(0x107c013000, 4096)
u.mem_write(0x80000, (args.build/'kernel-stock.img').read_bytes())
if args.media:
    media = args.media.read_bytes()
else:
    from media import pack
    from test_media import fault_rom
    media = pack('a500', fault_rom())
u.mem_write(0x8000000, media)


def reply(cpu, access, addr, size, token, ctx):
    assert token == 0x9000008
    data = list(struct.unpack('<26I', cpu.mem_read(token-8, 104)))
    data[1] = 0x80000000
    if data[2] == 0x40003:
        if args.mode=='720':
            data[1] = 0x80000001
        else:
            data[4:7] = [0x80000008,w,h]
    elif data[2] == 0x48003:
        assert data[5:7]==data[10:12]==[w,h]
        # The IO Board echoed 32 bits despite allocating only 3840 bytes per row.
        requested.append(data[15])
        data[19:21] = [0x30000000,pitch*h]
        data[24] = pitch
    elif data[2] == 0x30020:
        data[1] = 0x80000001  # No EDID. Use the 48 kHz stereo fallback.
    else:
        assert data[2] == 0x40006
        data[4:6] = [0x80000004, 0]
    cpu.mem_write(token-8, struct.pack('<26I', *data))
    cpu.mem_write(0x107c013880, struct.pack('<I', token))


def mark(cpu, address, size, name):
    print(name)

    if name == 'stock_field':
        if seen:
            left = (w-h*25//18)//2
            pos = 0x30000000 + left*(bits//8)
            pixel = int.from_bytes(cpu.mem_read(pos,bits//8),'little')
            expected = 0xffff0000 if bits==32 else 0xf800
            if (bits==32 and pixel >> 24 != 255) or (not args.media and pixel != expected):
                raise ValueError(f'unexpected first pixel {pixel:#x}')
            print(f'first pixel {pixel:#x}')
            cpu.emu_stop()
        seen.append(True)
    elif name in ('park', '_exit', '_ZSt9terminatev'):
        cpu.emu_stop()


# One visit before presentation cannot satisfy the link guard. Check
# that calls continue during pacing even with USB diagnostics off.
def service(cpu, address, size, ctx):
    global visits
    visits += 1


visits = 0
u.hook_add(uc.UC_HOOK_CODE, service, None, symbols['aga_hdmi_service'], symbols['aga_hdmi_service'])
seen = []
u.hook_add(uc.UC_HOOK_MEM_WRITE, reply, begin=0x107c0138a0, end=0x107c0138a0)
for name in ('stock_main','__register_frame','stock_open','cpu00_reset','aga_hdmi_boot',
             'stock_field','park','_exit','_ZSt9terminatev'):
    u.hook_add(uc.UC_HOOK_CODE, mark, name, symbols[name], symbols[name])
try:
    u.emu_start(symbols['stock_main'], 0, timeout=30000000, count=200000000)
finally:
    print('pc=%x lr=%x' % (u.reg_read(arm.UC_ARM64_REG_PC), u.reg_read(arm.UC_ARM64_REG_LR)))
assert requested == ([32, 16] if bits == 16 else [32]), requested
if visits < 2:
    raise SystemExit('HDMI service missing during the field wait')
print(f'HDMI service visits {visits}')
if len(seen) != 2:
    raise SystemExit('did not complete first emulated field')
if args.dtb:
    cs, cb = struct.unpack('<II', u.mem_read(0x1000010700, 8))
    if not cs & 1 or not 0xabc0000 <= (cb << 5) < 0xac00000:
        raise SystemExit(f'DMA7 did not start: {cs:#x} {cb:#x}')
    control = struct.unpack('<8I', u.mem_read(cb << 5, 32))
    if (control[1] != 0xabc0000 or control[3:5] != (0x7c72001c, 0x10)
            or control[5] != 5760*8 or control[6] != cb):
        raise SystemExit(f'bad HDMI descriptor {control}')
    print('HDMI0 DMA7 circular descriptor passed')
