#!/usr/bin/env python3
"""Trace both vector 55 handlers on an isolated AmigaOS support-package boot."""
import argparse
from pathlib import Path
import tempfile

import cm5_mmulib as suite
import exec060
from cm5_trace060 import debugger, exception, read, require


def trace(args, work):
    tool, command = suite.disk(args, 'pkg-decimal', work, stock=False)
    rom = work/'exec060.rom'
    exec060.prepare(args.rom, rom)
    with debugger(command + [rom], work) as rpc:
        rpc('break.add', kind='catch', vector=55)
        address = None
        # Nine signed integer cases in tests/cm5_package.s.
        for words in ('f2106c00', 'f2104c00') * 9:
            event = exception(rpc)
            pc = int(event['pc'], 16)
            require(read(rpc, pc, 4).hex() == words, 'unexpected packed operand')
            require(event['format_vector'] == '0x20dc', 'expected format 2 vector 55')
            require(int(event['saved'], 16) == pc+4, 'wrong packed return PC')
            require(event['ea'] == hex(rpc('regs.get')['a'][0]), 'incorrect (A0) address')
            if address is None:
                address = event['ea']
                # The software package uses FINT during conversion. A nested
                # Line-F trap here can recurse until the supervisor stack fails.
                rpc('break.add', kind='catch', vector=11)
            require(event['ea'] == address, 'packed input and output buffers differ')
            print(words, event, flush=True)
        stop = rpc('run_until', seconds=5)
        require(stop['reason'] == 'target', 'additional exception during recovery')
    failures = suite.evaluate('pkg-decimal', suite.results(tool))
    require(not failures, ', '.join(failures))
    print('Packed output and input recovered through AmigaOS')


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    for field in ('rom', 'system', 'libs'):
        cli.add_argument(field, type=Path)
    cli.add_argument('--app', required=True, type=Path)
    args = cli.parse_args()
    args.app = args.app.resolve()
    with tempfile.TemporaryDirectory() as tmp:
        trace(args, Path(tmp))
