#!/usr/bin/env python3
"""Prepare Pi4000 guest benchmarks and summarise marked serial or file logs."""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import struct
import sys
import tarfile
import tempfile
import zipfile

HERE = Path(__file__).resolve().parent
WORK = HERE.parent / 'work' / 'bench'
RELEASES = json.loads((HERE / 'releases.json').read_text())
COMMANDS = {
    'silk': 'SilkCut.exe',
    'ocean': 'OceanMachine.exe',
    'star': 'Starstruck-Final.exe',
    'rift': 'Rift.exe',
    'doom': ('ADoom1.4.1 -native -screenmode 0x00021000 -forcedemo '
             '-width 320 -height 200 -nosfx -timedemo demo3'),
    'sysinfo': 'SysInfo',
    'aibb': 'aibb',
    'turrican': 'WHDLoad Turrican3.slave PRELOAD',
}
CLEANUP = ('doom', 'silk', 'ocean', 'rift')
BATCH = ('doom', 'silk', 'ocean', 'star', 'rift')
FIELDS = 'ms epochs last lru hash rom verify rejected translate frames verify_us translate_us display_us mips'.split()


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def archive(cache, key, fetch=False, *, releases=RELEASES):
    spec = releases[key]
    path = cache / spec['url'].split('/')[-1]
    if not path.exists() and fetch:
        cache.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=cache) as tmp:
            part = Path(tmp) / 'download'
            subprocess.run(['curl', '-q', '--proto', '=https', '--fail', '--silent',
                            '--show-error', '--location', '--retry', '2', '--max-time', '180',
                            '--max-filesize', '67108864', '-o', str(part), spec['url']], check=True)
            if digest(part) != spec['sha256']:
                raise ValueError(f'{key}: unexpected download, check upstream release')
            part.rename(path)
    if digest(path) != spec['sha256']:
        raise ValueError(f'{path}: checksum mismatch')
    return path.resolve()


def capture_doom_errors(exe):
    """Redirect the pinned port's private console stream on the staging copy only."""
    data = bytearray(exe.read_bytes())
    if hashlib.sha256(data).hexdigest() != '7213e332b853b9dec0ae4b8ee18eb762b1c8c247c76fa223bc16c9da04c66e7c':
        raise ValueError('unknown ADoom executable, cannot redirect its console')
    # The CLI runtime opens "*" directly with dos.library/Open, bypassing
    # shell stderr redirection. Append a filename to HUNK_CODE, leaving
    # existing offsets and relocations intact. Sizes are in 32-bit words.
    name = b'RAM:PB-Doom.err\x00'
    end = 0x30 + struct.unpack_from('>I', data, 0x2c)[0] * 4
    data[end:end] = name
    for offset in (0x14, 0x2c):
        words = struct.unpack_from('>I', data, offset)[0]
        struct.pack_into('>I', data, offset, words + len(name) // 4)
    # CLI startup only. Open a new file instead of opening the console.
    struct.pack_into('>I', data, 0x32dd4, 1006)  # MODE_NEWFILE
    struct.pack_into('>h', data, 0x32dde, end - 0x32dde)  # LEA d16(PC),A0
    exe.write_bytes(data)


def doom_score(text):
    """Only accept one complete, positive result for the pinned shareware DEMO3."""
    scores = re.findall(r'(?im)^(?:Error: )?timed (\d+) gametics in (\d+) realtics\b', text)
    if len(scores) != 1 or scores[0][0] != '2134' or not int(scores[0][1]):
        return None
    return int(scores[0][1])


def guest_script(jobs, count, *, output="SYS:Bench", first=1, launcher=None):
    lines = ['FailAt 10', 'Stack 100000']
    for i in range(first, first + count):
        for job in jobs:
            sub = job + ('/SysInfo' if job == 'sysinfo' else '')
            tag = f'{job}-{i}'
            command = COMMANDS[job]
            if launcher:
                # RunCommand inherits Guard's PROGDIR: in PBTrial, while
                # the shareware WAD lives beside the game executable.
                if job == 'doom':
                    command = command.replace(' ', f' -waddir SYS:Bench/{sub}/ ', 1)
                command = launcher+' '+command
            lines.extend([f'CD SYS:Bench/{sub}', f'Echo >{output}/pb-start-{tag} start',
                          'FailAt 255'])
            if job == 'doom':
                # ADoom reports even a successful timedemo via I_Error.
                lines.extend(['Echo >RAM:PB-Doom.err pending',
                              command.replace(' ', f' >{output}/{tag}.log ', 1),
                              f'Type >{output}/{tag}.txt RAM:PB-Doom.err',
                              f'Search >NIL: {output}/{tag}.txt "timed 2134 gametics in "'])
            else:
                lines.append(command)
            lines.extend(['If WARN',
                          f'  Echo >{output}/pb-fail-{tag} failed', 'Else',
                          f'  Echo >{output}/pb-end-{tag} returned', 'EndIf', 'FailAt 10'])
    return '\n'.join(lines + ['CD SYS:', ''])


def autoboot(system, root, job):
    """Add a one-shot User-Startup hook to a private copy of a folder boot."""
    source = system.resolve()
    if root.is_relative_to(source) or not source.is_dir():
        raise ValueError('select a separate folder boot as --system')
    dest = root / 'BenchBoot'
    shutil.copytree(source, dest, symlinks=True)
    if any(p.is_symlink() for p in dest.rglob('*')):
        raise ValueError('use a self-contained system folder without symlinks')
    def child(folder, name):
        return next((p for p in folder.iterdir() if p.name.lower() == name), folder / name)
    startup = child(dest, 's')
    seq = child(startup, 'startup-sequence')
    if b'user-startup' not in seq.read_bytes().lower():
        raise ValueError('Startup-Sequence must execute S:User-Startup')
    if child(dest, 'bench').exists():
        raise ValueError('source already contains Bench')
    user = child(startup, 'user-startup')
    script = 'batch' if job == 'batch' else 'run-' + job
    if not (root / 'Bench' / script).is_file():
        raise ValueError('requested launcher unavailable')
    (root / 'Bench').rename(dest / 'Bench')
    with user.open('ab') as stream:
        stream.write(('\nIf NOT EXISTS SYS:Bench/started\n'
                      '  Echo >SYS:Bench/started running\n'
                      f'  Execute SYS:Bench/{script}\nEndIf\n').encode('ascii'))


def prepare(args):
    target = args.output.resolve()
    if target.exists():
        raise ValueError(f'{target} already exists. Choose a fresh --output')
    if args.turrican and target.is_relative_to(args.turrican.resolve()):
        raise ValueError('choose an output outside the game folder')
    target.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=target.parent) as tmp:
        root = Path(tmp) / 'stage'
        guest = root / 'Bench'
        guest.mkdir(parents=True)
        for key in RELEASES:
            src = archive(args.cache, key)
            folder = guest / key
            if key == 'state':
                subprocess.run(['xdms', 'u', str(src), '+state.adf'], cwd=root, check=True)
                if (root / 'state.adf').stat().st_size != 901120:
                    raise ValueError('unexpected State of the Art disk size')
            elif key == 'wad':
                with tarfile.open(src) as tar:
                    wad = tar.extractfile('doom-wad-shareware-1.9.fixed/doom1.wad').read()
                    if not wad.startswith(b'IWAD'):
                        raise ValueError('invalid Doom IWAD')
                    (guest / 'doom').mkdir(exist_ok=True)
                    (guest / 'doom/doom1.wad').write_bytes(wad)
            elif src.suffix == '.zip':
                with zipfile.ZipFile(src) as z:
                    z.extractall(folder)
            else:
                folder.mkdir(exist_ok=True)
                subprocess.run(['lha', 'xq', str(src)], cwd=folder, check=True)
        capture_doom_errors(guest / 'doom/ADoom1.4.1')
        if args.turrican:
            if not (args.turrican / 'Turrican3.slave').is_file():
                raise ValueError('supply the installed WHDLoad drawer containing Turrican3.slave')
            (guest / 'turrican').rename(guest / 'installer')
            shutil.copytree(args.turrican, guest / 'turrican', symlinks=True)
            if any(p.is_symlink() for p in (guest / 'turrican').rglob('*')):
                raise ValueError('use a game folder without symlinks')
        for name, command in COMMANDS.items():
            if name == 'turrican' and not args.turrican:
                continue
            if name != 'turrican':
                sub = guest / name
                if name == 'sysinfo':
                    sub = sub / 'SysInfo'
                if not (sub / command.split()[0]).is_file():
                    raise ValueError(f'missing executable for {name}')
            (guest / ('run-' + name)).write_text(guest_script([name], args.repeat), encoding='ascii')
        (guest / 'batch').write_text(guest_script(BATCH, args.repeat), encoding='ascii')
        if args.system:
            autoboot(args.system, root, args.job)
        root.rename(target)
    print(f'Prepared {target}. Read benchmarks/README.md before deploying.')


def record(board, tag, status, rows, skip):
    job, number = tag.split('-')
    result = dict(board=board, workload=job, run=number, status=status)
    rows = rows[skip:]
    result['samples'] = len(rows)
    if not rows:
        return result
    t = {k: sum(r[k] for r in rows) for k in FIELDS}
    sec = t['ms'] / 1000
    result.update(seconds=round(sec, 3), mips=round(sum(r['ms']*r['mips'] for r in rows)/t['ms'], 2))
    for k in ('epochs','last','lru','hash','rom','verify','rejected','translate','frames'):
        result[k+'_per_s'] = round(t[k]/sec, 2)
    for k in ('verify','translate','display'):
        result[k+'_ms_per_s'] = round(t[k+'_us']/1000/sec, 2)
    return result


def parse(lines, skip, manual=None):
    tag, board, rows = manual, '', []
    for line in lines:
        mark = re.search(r'BENCH pb-(start|end|fail)-([a-z]+-[0-9]+)\s*$', line)
        if mark and not manual:
            action, name = mark.groups()
            if action == 'start':
                if tag:
                    yield record(board, tag, 'incomplete', rows, skip)
                tag, board, rows = name, '', []
            elif name == tag:
                yield record(board, tag, 'returned' if action == 'end' else 'failed', rows, skip)
                tag, board, rows = None, '', []
            continue
        match = re.search(r'(CM[45]) (ms=.+)', line)
        if not tag or not match:
            continue
        data = dict(re.findall(r'(\w+)=(\d+)', match[2]))
        if not all(k in data for k in FIELDS) or not int(data['ms']):
            continue
        if board and board != match[1]:
            raise ValueError('mixed boards in one run')
        board = match[1]
        rows.append({k: int(data[k]) for k in FIELDS})
    if tag:
        yield record(board, tag, 'manual' if manual else 'incomplete', rows, skip)


def report(args):
    with args.log.open(errors='replace') as stream:
        rows = list(parse(stream, args.skip, args.manual))
    if not rows:
        raise ValueError('no benchmark markers. For a trimmed capture use --manual JOB-N')
    for row in rows:
        row['build'] = args.build
        if args.results and row['workload'] == 'doom':
            f = args.results / ('doom-' + row['run'] + '.txt')
            if f.exists():
                ticks = doom_score(f.read_text(errors='replace'))
                if ticks and row['status'] in ('returned', 'manual'):
                    row['doom_fps'] = round(35 * 2134 / ticks, 2)
    if args.expect_batch:
        expected = [(j, str(i)) for i in range(1, args.expect_batch + 1) for j in BATCH]
        actual = [(r['workload'], r['run']) for r in rows]
        if actual != expected:
            print('Batch missing, duplicated or out of order', file=sys.stderr)
    columns = ['board','build','workload','run','status','samples','seconds','mips',
               *(k+'_per_s' for k in FIELDS[1:10]), 'verify_ms_per_s','translate_ms_per_s',
               'display_ms_per_s','doom_fps']
    writer = csv.DictWriter(sys.stdout, fieldnames=columns)
    writer.writeheader()
    writer.writerows(rows)
    if args.expect_batch and actual != expected:
        return 1
    if any(r['status'] in ('failed','incomplete') or not r['samples'] or
           (args.results and r['workload'] == 'doom' and 'doom_fps' not in r) for r in rows):
        return 1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cache', type=Path, default=WORK / 'cache')
    actions = parser.add_subparsers(dest='action', required=True)
    actions.add_parser('fetch')
    actions.add_parser('verify')
    p = actions.add_parser('prepare')
    p.add_argument('--output', type=Path, default=WORK / 'stage')
    p.add_argument('--repeat', type=int, choices=range(1, 10), default=3)
    p.add_argument('--turrican', type=Path)
    p.add_argument('--system', type=Path)
    p.add_argument('--job', choices=['batch', *COMMANDS], default='batch')
    p = actions.add_parser('report')
    p.add_argument('log', type=Path)
    p.add_argument('--build', required=True)
    p.add_argument('--skip', type=int, default=1)
    p.add_argument('--manual')
    p.add_argument('--results', type=Path)
    p.add_argument('--expect-batch', type=int, choices=range(1,10))
    args = parser.parse_args()
    if args.action == 'prepare':
        if not args.system and args.job != 'batch':
            parser.error('--job selects the automatic launch for --system')
        prepare(args)
    elif args.action == 'report':
        if args.skip < 0 or (args.manual and not re.fullmatch('[a-z]+-[0-9]+', args.manual)):
            parser.error('use a non-negative skip and a manual name like state-1')
        return report(args)
    else:
        for key in RELEASES:
            print(key, archive(args.cache, key, args.action == 'fetch'))


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (OSError, ValueError, subprocess.CalledProcessError, tarfile.TarError, zipfile.BadZipFile) as exc:
        sys.exit(str(exc))
