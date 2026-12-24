#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run local PAL and NTSC A500 boot, timing and demo regressions on macOS."""
import argparse
import csv
import os
from hashlib import sha256
import json
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory

REFERENCE = {
    'cycle01vh': 'Agnus/Registers/VPOS',
    'vblank1': 'Paula/Interrupts/vblank',
    'basicint1': 'Paula/Interrupts/basicint',
    'cont1': 'CIA/CIA/Timer',
    'timing9': 'Agnus/Blitter/timing',
}
OWNERS = 'free refresh cpu copper audio blitter bitplane sprite disk'.split()


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def check_trace(path):
    with path.open() as stream:
        rows = list(csv.DictReader(stream))
    reads = [r for r in rows if r['op'] == 'R' and r['address'] == 'dff006']
    acks = [r for r in rows if r['op'] == 'ACK']
    if not reads or (reads[-1]['vpos'], reads[-1]['hpos'], reads[-1]['data']) != ('256', '5', '0005'):
        raise ValueError('VHPOSR read disagrees with the beam probe')
    if len(acks) != 1 or acks[0]['data'] != '0003' or acks[0]['vpos'] != '0':
        raise ValueError('unexpected VERTB acknowledge')
    return int(acks[0]['hpos'])


def verify(case, log, image, frames, flags, *, variable_pal=False):
    lines = log.splitlines()
    telemetry = dict((key, int(value)) for key, value in
                     re.findall(r'(\w+)=(\d+)\b', '\n'.join(lines[-4:])))
    slots = dict(zip(OWNERS, map(int, lines[-1].split(' slots ')[1].split()), strict=True))
    if sum(slots.values()) != telemetry['cck'] or not slots['cpu'] or not telemetry['irq3']:
        raise ValueError(f'{case}: inconsistent clock or IRQ counts')
    ntsc = '--ntsc' in flags
    enhanced = '--8372a' in flags
    ecs = '--a500plus' in flags or '--a600' in flags
    denise = '8373' if ecs or '--8373' in flags else '8362'
    agnus = '8375' if ecs else '8372A' if enhanced else '8370' if ntsc else '8371'
    strap = 'NTSC' if ntsc else 'PAL'
    chip = 2097152 if '--2m' in flags else 1048576 if enhanced or ecs else 524288
    slow = 524288 if '--slow' in flags else 0
    if lines[0] != f'agnus={agnus} strap={strap} chip={chip} slow={slow} denise={denise}':
        raise ValueError(f'{case}: unexpected machine profile')
    telemetry.update(agnus=agnus, denise=denise, strap=strap, chip=chip, slow=slow)
    lines_elapsed = frames * (263 if ntsc else 313)
    # Resetting LOL on a long NTSC line restarts the alternating pair.
    # One short line per reset is followed by another long/short pair.
    resets = telemetry.get('lol_resets',0)
    long_lines = (lines_elapsed-resets)//2 if ntsc else 0
    if telemetry.get('long_lines', long_lines) != long_lines:
        raise ValueError(f'{case}: inconsistent long-line count')
    if 'conflicts' in telemetry:
        if telemetry['conflicts'] or sum(telemetry[f'wait{i}'] for i in range(1,9))!=telemetry['waits']:
            raise ValueError(f'{case}: DMA contention accounting failed')
    clocks = lines_elapsed*227 + long_lines
    if variable_pal:
        # VPOSW and VHPOSW probes change the vertical counter. Cross-check
        # physical scanlines using the four fixed refresh grants per line.
        lines_done, tail = divmod(telemetry['cck'],227)
        refresh = lines_done*4 + sum(tail>h for h in (3,5,7,9))
        if ntsc or abs(lines_elapsed-lines_done)>frames or slots['refresh']!=refresh:
            raise ValueError(f'{case}: inconsistent PAL scanlines or refresh count')
        telemetry['line_delta'] = lines_done-lines_elapsed
    elif not clocks <= telemetry['cck'] < clocks+228:
        raise ValueError(f'{case}: unexpected {strap} field duration')
    if not slots['copper'] or not slots['bitplane'] or not telemetry['waits']:
        raise ValueError(f'{case}: missing display DMA or bus stalls')
    if not case.startswith('empty') and not slots['disk']:
        raise ValueError(f'{case}: no DF0 DMA')
    if case == 'cycle01vh':
        # Each Copper bar encodes one bit from 15 down to 0, every eight lines.
        pixels = image.read_bytes().split(b'\n', 3)[3]
        colours = {bytes.fromhex('333333'): 0, bytes.fromhex('cccccc'): 1}
        value = 0
        for i in range(16):
            pos = ((68+8*i-26)*2*800+325)*3
            value = (value << 1) | colours[pixels[pos:pos+3]]
        if value != 5:
            raise ValueError(f'cycle01vh measured {value:#06x}')
        telemetry['beam_probe'] = value
    if case.startswith('sota'):
        if not slots['audio'] or not slots['blitter'] or not telemetry['irq6']:
            raise ValueError('missing demo DMA or music interrupts')
        if telemetry['last_audio'] < min(frames-10, 12400):
            raise ValueError('early loss of demo audio')
    return dict(telemetry, slots=slots, frame_sha256=digest(image))


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    for name in ('host', 'rom', 'out'):
        cli.add_argument(name, type=Path)
    for name in ('atk', 'references', 'sota', 'ks204', 'ks205'):
        cli.add_argument('--'+name, type=Path)
    cli.add_argument('--stock', action='store_true', help='exercise the CM5 RAM media loader')
    args = cli.parse_args()
    baseline = json.loads(Path(__file__).with_name('a500-frames.json').read_text())
    if digest(args.rom) != baseline['rom']:
        cli.error('expected Kickstart 1.3 A500 34.5, 256 KiB')
    for key in ('ks204', 'ks205'):
        rom = getattr(args, key)
        if rom and digest(rom) != baseline[key]:
            cli.error(f'{key}: different Kickstart image')
    args.out.mkdir(parents=True)
    rows = {}

    def run(case, frames, disk=None, flags=(), rom=args.rom):
        if disk and not case.startswith('work') and digest(disk) != baseline[case]['disk']:
            raise ValueError(f'{case}: different input image')
        image = args.out/(case+'.ppm')
        command = [args.host.resolve(), *flags]
        command += [rom, image, str(frames)]
        if disk:
            command.append(disk)
        log = args.out/(case+'.log')
        env = {k: v for k, v in os.environ.items() if not k.startswith('A500_TRACE')}
        trace = args.out/'cycle01vh.csv'
        if case == 'cycle01vh':
            env.update(A500_TRACE=str(trace), A500_TRACE_FRAME=str(frames))
        with log.open('w') as stream, TemporaryDirectory() as tmp:
            if args.stock:
                tool = Path(__file__).resolve().parents[1]/'scripts/m68000/cm5/media.py'
                model = next((f[2:] for f in flags if f in
                              ('--8372a', '--8373', '--a500plus', '--a600')), 'a500')
                options = [f for f in flags if f in ('--ntsc', '--slow', '--2m')]
                blob = Path(tmp)/'stock.bin'
                if disk:
                    options += ['--disk', disk]
                subprocess.run([sys.executable, tool, model, rom, blob, *options], check=True)
                command = [args.host.resolve(), '--stock', blob, image, str(frames)]
            subprocess.run(command, stderr=stream, env=env, check=True, timeout=480)
        row = verify(case, log.read_text(), image, frames, flags)
        if case == 'cycle01vh':
            row['ack_hpos'] = check_trace(trace)
        if row['frame_sha256'] != baseline[case]['frame']:
            raise ValueError(f'{case}: changed framebuffer {image}')
        rows[case] = row
        (args.out/'results.json').write_text(json.dumps(rows, indent=2)+'\n')
        print(case, frames, 'pass', flush=True)

    run('empty', 620)
    with TemporaryDirectory() as tmp:
        adf = Path(tmp)/'work.adf'
        # Variable root timestamps alter MFM data and CPU/IRQ counts on each boot.
        stamp = '01.01.1992 00:00:00'
        subprocess.run(['xdftool', adf, 'create', '+', 'format', 'WP51', 'ofs',
                        '+', 'boot', 'install'], check=True)
        # Reopen the formatted volume before changing its root block.
        subprocess.run(['xdftool', adf, 'root', 'create_time', stamp,
                        '+', 'root', 'disk_time', stamp, '+', 'root', 'time', stamp], check=True)
        run('work', 600, adf)
        if args.ks204:
            run('empty-plus', 820, flags=('--a500plus',), rom=args.ks204)
            run('work-plus', 900, adf, ('--a500plus',), args.ks204)
        if args.ks205:
            run('empty-a600', 900, flags=('--a600',), rom=args.ks205)
            run('work-a600', 1100, adf, ('--a600',), args.ks205)
    if args.atk:
        run('atk', 600, args.atk)
        run('atk-ntsc', 720, args.atk, ('--ntsc',))
        run('atk-8372a', 600, args.atk, ('--8372a',))
        run('atk-8372a-ntsc', 720, args.atk, ('--8372a', '--ntsc', '--slow'))
        run('atk-reverse', 600, args.atk, ('--8373',))
        if args.ks204:
            run('atk-plus', 950, args.atk, ('--a500plus',), args.ks204)
            run('atk-plus-ntsc', 1150, args.atk, ('--a500plus', '--ntsc', '--2m'), args.ks204)
        if args.ks205:
            run('atk-a600', 1550, args.atk, ('--a600',), args.ks205)
    if args.references:
        for name, folder in REFERENCE.items():
            run(name, 520, args.references/folder/name/(name+'.adf'))
    if args.sota:
        for frame in (570, 2680, 12600):
            run('sota'+str(frame), frame, args.sota, ('--slow',))


if __name__ == '__main__':
    main()
