"""Repeat ADoom in one disposable AmigaDOS session and measure Exec memory."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile

import host060
import suite
import workloads060

FIELDS = ('chip', 'chip_max', 'fast', 'fast_max', 'libraries', 'library_opens',
          'devices', 'device_opens', 'resources', 'ports', 'ready', 'waiting', 'signals')


def prepare(args, root, work):
    args.case = 'doom'
    args.stress = False
    workloads060.stage(args, root)
    wad = workloads060.doom_wad(args, root)
    data = bytearray(wad.read_bytes())
    n, offset = struct.unpack_from('<II', data, 4)
    for i in range(n):
        pos, size, name = struct.unpack_from('<II8s', data, offset+16*i)
        if name.rstrip(b'\0') == b'DEMO3':
            # One-player v1.9 recording. End only the scratch copy early.
            if size != 13+2134*4+1 or data[pos+size-1] != 128:
                raise ValueError('unexpected DEMO3 format')
            data[pos+13+args.tics*4] = 128
            break
    else:
        raise ValueError('missing DEMO3')
    (work/'payload').write_bytes(data)
    for tool in ('Avail', 'Delete'):
        shutil.copy(args.system/'C'/tool, root/'C')
    subprocess.run(['vasmm68k_mot', '-quiet', '-m68060', '-Fhunkexe', '-o', root/'C/Meter',
                    host060.ROOT/'tests/cm5_meter.s'], check=True)
    subprocess.run(['vasmm68k_mot', '-quiet', '-m68000', '-Fhunkexe', '-DBOARD=1',
                    '-o', root/'C/BoardMeter', host060.ROOT/'tests/cm5_meter.s'], check=True)
    startup = root/'S/Startup-Sequence'
    prefix, _ = startup.read_text().split(workloads060.DOOM_LAUNCH, 1)
    command = 'C:Guard SYS:App >NIL: '+workloads060.DOOM_ARGS
    if getattr(args, 'original', False):
        command = 'SYS:App >NIL: '+workloads060.DOOM_ARGS
    if args.control:
        command = 'C:CPU >NIL:\nEcho >RAM:PB-Doom.err $RC'
    lines = [prefix, 'FailAt 255', 'C:Avail >NIL: FLUSH']
    for i in range(1, args.rounds+1):
        lines += [f'C:Meter pre-{i}', 'Echo >RAM:PB-Doom.err pending', command,
                  f'C:Meter post-{i}', f'C:Type >RAM:err-{i} RAM:PB-Doom.err',
                  f'RAM:Report err-{i}', f'C:Delete RAM:err-{i} QUIET',
                  'C:Avail >NIL: FLUSH', f'C:Meter clean-{i}']
    lines += ['C:BoardMeter >RAM:board', 'RAM:Report board', 'C:Probe Quit']
    startup.write_text('\n'.join(lines)+'\n')


def snapshot(text):
    words = text.split()
    values = words[:len(FIELDS)]
    if len(values) != len(FIELDS) or any(not re.fullmatch('[0-9a-f]{8}', w) for w in values):
        raise ValueError('invalid meter fields')
    row = dict(zip(FIELDS, (int(w, 16) for w in values)))
    libs = {}
    for field in words[len(FIELDS):]:
        name, _, count = field.rpartition('=')
        if not name or name in libs or not re.fullmatch('[0-9a-f]{8}', count):
            raise ValueError('bad library entry '+field)
        libs[name] = int(count, 16)
    if not libs or row['libraries'] != len(libs) or row['library_opens'] != sum(libs.values()):
        raise ValueError('incomplete library list')
    for kind in ('chip', 'fast'):
        gap = row[kind] - row[kind+'_max']
        if gap < 0:
            raise ValueError('impossible largest block')
        row[kind+'_outside_largest'] = gap
    return dict(row, opens=libs)


def delta(a, b):
    return {k: b.get(k, 0)-a.get(k, 0) for k in sorted(a.keys() | b.keys())
            if k != 'opens' and b.get(k, 0) != a.get(k, 0)}


def analyze(files, rounds, tics, control, original=False):
    errors = workloads060.verify('pressure', files, None)
    timeline = []
    for i in range(1, rounds+1):
        row = {key: snapshot(files.get(f'{key}-{i}', '')) for key in ('pre', 'post', 'clean')}
        result = files.get(f'err-{i}', '')
        scores = re.findall(r'^Error: timed (\d+) gametics in ([1-9]\d*) realtics\b', result, re.M)
        valid = result == '0' if control else (
            len(scores) == 1 and int(scores[0][0]) == tics and result.count('Error:') == 1
            and 'pending' not in result and 'dbuffer' not in result.lower())
        if not valid:
            errors.append(f'round {i} failed {result!r}')
        row['result'] = result
        row['opens_change'] = delta(row['pre']['opens'], row['post']['opens'])
        timeline.append(row)
        base = timeline[0]['clean']
        if not original:
            errors.extend(resource_errors(str(i), row, base))
        row['since_first'] = delta(base, row['clean'])
        row['opens_since_first'] = delta(base['opens'], row['clean']['opens'])
    return dict(rounds=timeline, errors=errors)


def resource_errors(tag, row, base):
    errors = []
    if row['clean']['fast'] < base['fast']:
        errors.append(f"{tag} lost {base['fast']-row['clean']['fast']} Fast bytes since first cleanup")
    if row['clean']['opens'].get('asl.library', 0) > row['pre']['opens'].get('asl.library', 0):
        errors.append(f'{tag} retained an ASL reference')
    return errors


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('host', 'rom', 'system', 'libs', 'bench', 'out'):
        parser.add_argument(name, type=Path)
    parser.add_argument('--rounds', type=int, default=7)
    parser.add_argument('--tics', type=int, default=8)
    parser.add_argument('--frames', type=int, default=59000)
    parser.add_argument('--original', action='store_true', help='measure the original guest cleanup')
    parser.add_argument('--control', action='store_true')
    args = parser.parse_args()
    if not (1 <= args.rounds <= 32 and 1 <= args.tics <= 2134 and 1 <= args.frames <= 59000):
        parser.error('invalid rounds, tics or frame limit')
    args.out.mkdir()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        root = work/'boot'
        root.mkdir()
        prepare(args, root, work)
        disk = workloads060.make_disk(work, root)
        env = dict(os.environ, M68060_PAYLOAD=str(work/'payload'), M68060_BOOTS='1')
        with (args.out/'host.log').open('wb') as log, (args.out/'reports').open('wb') as data:
            subprocess.run([args.host, 'suite', args.rom, args.out/'frame.ppm', str(args.frames), disk],
                           timeout=max(180, args.frames//20), stdout=data, stderr=log, env=env, check=True)
    files = host060.parse((args.out/'reports').read_bytes())
    report = analyze(files, args.rounds, args.tics, args.control, args.original)
    report['board_meter'] = snapshot(files.get('board', ''))
    (args.out/'pressure.json').write_text(json.dumps(report, indent=2))
    if report['errors']:
        raise ValueError(report['errors'])
    last = report['rounds'][-1]
    print('CPU control' if args.control else 'ADoom', args.rounds, 'passed',
          last['since_first'], last['opens_since_first'])


if __name__ == '__main__':
    main()
