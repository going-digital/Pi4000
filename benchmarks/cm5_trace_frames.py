#!/usr/bin/env python3
"""Measure 68060 FSAVE/FRESTORE on the guest supervisor stack in Copperline."""
import argparse
from pathlib import Path
import tempfile

from cm5_cpu import prepare
from cm5_trace060 import debugger, read, require


def trace(command, work):
    with debugger(command, work) as rpc:
        require(rpc('run_until', seconds=10)['reason'] == 'loadseg', 'no guest program')
        base = rpc('segments.list')['current'][0]['start']
        code = read(rpc, base, 144)
        signature = bytes.fromhex('7017 f327')  # MOVEQ #23,D0 / FSAVE -(A7)
        require(code.count(signature) == 1, 'unexpected Check060 code')
        pc = base + code.index(signature) + 2
        require(rpc('run_until', pc=pc)['pc'] == pc, 'FSAVE not reached')
        top = rpc('regs.get')['a'][7]

        # Replace the rest of this disposable supervisor probe in RAM only.
        # A0 points to the reserved scratch area at SP. FRESTORE (A0)
        # forces NULL without using postincrement. FMOVE.L D0,FP0 selects IDLE.
        pair = 'f327f35f'
        program = 'f350' + pair + pair + 'f2004000' + pair
        rpc('mem.write', addr=pc, encoding='hex', data=program)
        rpc('mem.write', addr=top, encoding='hex', data='00'*12)
        require(rpc('regs.get')['a'][0] == top, 'unexpected workspace')
        rpc('step')
        passed = True
        for state, fmt in [('NULL', 0), ('NULL repeat', 0), ('IDLE', 0x60)]:
            if fmt:
                rpc('step')
            guard = b'\xa5'*4
            rpc('mem.write', addr=top-16, encoding='hex', data=guard.hex()*5)
            rpc('step')
            saved = rpc('regs.get')['a'][7]
            data = read(rpc, top-16, 20)
            rpc('step')
            restored = rpc('regs.get')['a'][7]
            size = top - saved
            print(f'{state} push={size} pop={restored-saved} frame={data[4:16].hex()}')
            passed &= (size == 12 and restored == top and data[6] == fmt
                       and data[:4] == data[16:] == guard)
            require(restored == top, 'unbalanced A7')
        return passed


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('rom', type=Path)
    cli.add_argument('--app', type=Path,
                     default=Path('/Applications/Copperline.app/Contents/MacOS/copperline'))
    args = cli.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        kit = work/'CPUTrial'
        prepare(kit)
        config = work/'cpu.toml'
        config.touch()
        command = [args.app.resolve(), '-c', config, '--model', 'A1200', '--cpu', '68060',
                   '--fpu', '--no-jit', '--noaudio', '--accelerator', '16M',
                   '--run', kit/'Check060', args.rom.resolve()]
        return 0 if trace(command, work) else 1


if __name__ == '__main__':
    raise SystemExit(main())
