#!/usr/bin/env python3
"""Diagnose 68060 divide-by-zero delivery in an isolated Copperline process."""
import argparse
from pathlib import Path
import subprocess
import tempfile

from cm5_cpu import prepare
from cm5_trace060 import debugger, read, require

# FDIV.X FP1,FP0 / MOVEQ #1,D7 / FNOP / MOVEC A3,VBR
SEQUENCE = bytes.fromhex('f2000420 7e01 f2800000 4e7bb801')


def trace(command, work, mode):
    with debugger(command, work) as rpc:
        require(rpc('run_until', seconds=10)['reason'] == 'loadseg', 'no guest program')
        base = rpc('segments.list')['current'][0]['start']
        code = read(rpc, base, 256)
        require(code.count(SEQUENCE) == 1, 'unexpected CheckVectors code')
        fault = base + code.index(SEQUENCE)
        if mode == 'MASKED':
            # Keep the cleared FPCR by skipping FMOVE.L D2,FPCR.
            require(code[fault-base-4:fault-base] == bytes.fromhex('f2029000'), 'FPCR setup')
            rpc('mem.write', addr=fault - 4, encoding='hex', data='4e714e71')
        require(rpc('run_until', pc=fault)['pc'] == fault, 'FDIV not reached')
        regs = rpc('regs.get')
        table, frame = regs['a'][2], regs['a'][4]
        handler = read(rpc, table + 200, 4)
        require(regs['fpu']['fpcr'] == (0 if mode == 'MASKED' else 0x400),
                'unexpected exception mask')
        if mode == 'TRAP':
            # Positive control for MOVEC and private VBR routing. Modify RAM only.
            rpc('mem.write', addr=table + 128, encoding='hex', data=handler.hex())
            rpc('mem.write', addr=fault + 4, encoding='hex', data='4e40')
        elif mode == 'REPLAY':
            # Context switch before delivery. Save, restore, then wait.
            rpc('mem.write', addr=fault + 6, encoding='hex', data='f314f354f2800000')
        elif mode == 'FADD':
            rpc('mem.write', addr=fault + 6, encoding='hex', data='f2000422')
        rpc('step')
        fp = rpc('regs.get')['fpu']
        rpc('step')
        waiting = fault + 6
        if mode == 'REPLAY':
            rpc('step')
            rpc('step')
            waiting += 4
        if mode != 'TRAP':
            rpc('step')
        entry = rpc('regs.get')
        caught = entry['pc'] == int.from_bytes(handler, 'big')
        print(f"{mode} FDIV={fault:#x} FP0={fp['fp'][0]} FPSR={fp['fpsr']:#x} "
              f"FPIAR={fp['fpiar']:#x} handler={caught}")
        if mode == 'MASKED':
            return (entry['pc'] == waiting + 4 and not caught
                    and int(fp['fp'][0], 16) == 0x7fff8000000000000000
                    and fp['fpsr'] & 0xffff == 0x410)
        if not caught:
            return False
        stack = read(rpc, entry['a'][7], 8)
        pc = int.from_bytes(stack[2:6], 'big')
        vector = int.from_bytes(stack[6:], 'big')
        print(f'  stacked PC={pc:#x} format/vector={vector:#x}')
        if mode == 'TRAP':
            return pc == fault + 6 and vector == 0x80
        rpc('step')  # FSAVE (A4)
        saved = read(rpc, frame, 12)
        print(f'  FSAVE={saved.hex()}')
        return (vector == 200 and pc == waiting and entry['d'][7] == 1
                and fp['fpiar'] == fault and fp['fpsr'] & 0xffff == 0x410
                and fp['fp'][0] == regs['fpu']['fp'][0]
                and saved == bytes.fromhex('0000e002 00000000 00000000'))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('rom', type=Path)
    parser.add_argument('--app', type=Path,
                        default=Path('/Applications/Copperline.app/Contents/MacOS/copperline'))
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        kit = work/'CPUTrial'
        prepare(kit)
        config = work/'cpu.toml'
        config.touch()
        command = [args.app.resolve(), '-c', config, '--model', 'A1200', '--cpu', '68060',
                   '--fpu', '--no-jit', '--noaudio', '--accelerator', '16M',
                   '--run', kit/'CheckVectors']
        rom = args.rom.resolve()
        results = []
        for mode in ('TRAP', 'MASKED', 'FNOP', 'FADD', 'REPLAY'):
            run = work/mode
            run.mkdir()
            results.append(trace(command + [rom], run, mode))
        # Final unmodified guest run without debugger, including RTE and cleanup.
        result = subprocess.run(command + ['--exit-on-return', '--screenshot-after', '20',
                                           work/'timeout.png', rom], cwd=work, timeout=120)
        print(f'CheckVectors RC={result.returncode}')
        return 0 if all(results) and result.returncode == 0 else 1


if __name__ == '__main__':
    raise SystemExit(main())
