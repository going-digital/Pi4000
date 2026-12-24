#!/usr/bin/env python3
"""Reproduce the MMULib 47.2 startup trap and isolate one PCR write on Copperline."""
import argparse
from contextlib import contextmanager
import hashlib
import json
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
import time

import cm5_mmulib as suite


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


@contextmanager
def debugger(command, work):
    info = work/'control.json'
    # Older builds print the session token on stderr. Never put it in the report.
    proc = subprocess.Popen(command + ['--control', '127.0.0.1:0', '--control-info', info],
                            cwd=work, stderr=subprocess.DEVNULL)
    try:
        for _ in range(500):
            if info.exists() or proc.poll() is not None:
                break
            time.sleep(.01)
        require(info.is_file(), 'Copperline did not start its control server')
        endpoint = json.loads(info.read_text())
        port = int(endpoint['listen'].split(':')[-1])
        with socket.create_connection(('127.0.0.1', port), timeout=60) as sock, \
                sock.makefile('rb') as reader:
            def rpc(method, **params):
                request = dict(jsonrpc='2.0', id=1, method=method, params=params)
                sock.sendall((json.dumps(request)+'\n').encode())
                while True:
                    reply = json.loads(reader.readline())
                    if 'error' in reply:
                        raise RuntimeError(reply['error'])
                    if reply.get('id') == 1:
                        return reply['result']
            rpc('auth', token=endpoint['token'])
            yield rpc
    finally:
        if proc.poll() is None:
            proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()


def read(rpc, addr, size):
    return bytes.fromhex(rpc('mem.read', addr=addr, len=size, encoding='hex')['data'])


def exception(rpc):
    stop = rpc('run_until', seconds=6)
    require(stop['reason'] == 'catch', 'expected exception before timeout')
    regs = rpc('regs.get')
    pc = rpc('pc_history')['pcs'][-1]
    sr, saved, fmt, ea, fault = struct.unpack('>HIHII', read(rpc, regs['a'][7], 16))
    return dict(pc=hex(pc), opcode=read(rpc, pc, 2).hex(), handler=hex(stop['pc']),
                sr=hex(sr), saved=hex(saved), format_vector=hex(fmt), a5=hex(regs['a'][5]),
                ea=hex(ea) if fmt >> 12 in (2, 4) else None,
                fault=hex(fault) if fmt >> 12 == 4 else None)


def replay(rpc, address, signature, change):
    bp = rpc('break.add', kind='pc', addr=address)
    stop = rpc('run_until', seconds=6)
    require(stop['reason'] == 'breakpoint' and stop['pc'] == address,
            'library relocation changed between boots')
    require(read(rpc, address-8, len(signature)) == signature, 'PCR sequence changed')
    regs = rpc('regs.get')
    d1 = regs['d'][1]
    require(d1 >> 16 == 0x430 and d1 & 2 and regs['sr'] & 0x2000,
            'expected supervisor MOVEC setting DFP')
    rpc('break.remove', id=bp['id'])
    if change:
        rpc('regs.set', reg='d1', value=d1 & ~2)
    step = rpc('step')
    require(step['pc'] == address+4, 'MOVEC did not retire')
    if change:
        rpc('regs.set', reg='d1', value=d1)
    rpc('break.add', kind='catch', vector=11)
    rpc('break.add', kind='catch', vector=61)
    events = [exception(rpc) for _ in range(2 if change else 1)]
    require(rpc('run_until', seconds=7)['reason'] == 'target', 'additional exception')
    return dict(movec=hex(address), original=hex(d1), written=hex(d1 & ~2 if change else d1),
                events=events)


def main(args):
    lib = (args.libs/'68060.library').read_bytes()
    require(hashlib.sha256(lib).hexdigest() ==
            '1b0127c4e830bdbdd6f32667ec1fd96a6ed95231728490ce7047be9661583b50',
            'this experiment requires MMULib 68060.library 47.2')
    signature = lib[0x3e6:0x3fa]
    report = {}
    args.out.mkdir(parents=True)
    for trial in ('locate', 'original', 'control'):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            tool, command = suite.disk(args, 'setpatch', work)
            with debugger(command + [args.rom.resolve()], work) as rpc:
                if trial == 'locate':
                    rpc('break.add', kind='catch', vector=11)
                    event = exception(rpc)
                    require((event['opcode'], event['format_vector']) == ('f325', '0x402c'),
                            'first Line-F was not disabled FSAVE -(A5)')
                    # Find the executing code in accelerator RAM, never patch a library.
                    ram = read(rpc, 0x08000000, 262144)
                    require(ram.count(signature) == 1, 'cannot uniquely locate the 47.2 probe')
                    address = 0x08000000 + ram.index(signature) + 8
                    report[trial] = event
                    continue
                result = replay(rpc, address, signature, trial == 'control')
            files = suite.results(tool)
            failures = suite.evaluate('setpatch', files)
            result.update(files=files, failures=failures)
            report[trial] = result
            (args.out/'trace.json').write_text(json.dumps(report, indent=2)+'\n')
            events = result['events']
            if trial == 'original':
                require(events == [report['locate']] and failures and 'finish' not in files,
                        'unmodified boot did not reproduce the failure')
            else:
                require(not failures and [(e['opcode'], e['format_vector']) for e in events]
                        == [('0148', '0xf4'), ('f200', '0x202c')],
                        'controlled boot did not complete both software handlers')
            print(trial, events, flush=True)


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    for field in ('rom', 'system', 'libs', 'out'):
        cli.add_argument(field, type=Path)
    cli.add_argument('--app', default='/Applications/Copperline.app/Contents/MacOS/copperline')
    main(cli.parse_args())
