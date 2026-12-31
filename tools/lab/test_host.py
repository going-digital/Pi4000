#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Integration test with a private WP49 boot tree and a loopback-only Mac host."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import socket
import sys
import wave
import time
from controller import Controller, keygen

here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parents[1]/'benchmarks'))
import workloads060


def main(host, rom, system, package, top):
    root = top/'boot'
    shutil.copytree(system, root)
    shutil.copytree(package/'Devs/Networks',root/'Devs/Networks',dirs_exist_ok=True)
    shutil.copy(package/'C/MockNet',root/'C')
    echo = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    echo.bind(('127.0.0.1',40769))
    echo.settimeout(30)
    subprocess.run(['vasmm68k_mot','-quiet','-m68060','-Fhunkexe','-DP4LAB','-o',root/'C/LabSpeed',
                    here.parents[1]/'tests/cm5_speed.s'], check=True)
    subprocess.run(['vasmm68k_mot','-quiet','-Fhunkexe','-o',root/'C/LabTone',
                    here/'tone.s'], check=True)
    (root/'S/Startup-Sequence').write_text(
        'FailAt 255\nC:MakeDir RAM:T RAM:ENV\nC:Assign T: RAM:T\nC:Assign ENV: RAM:ENV\n'
        'C:SetPatch >RAM:patch\nC:MockNet\nEcho >RAM:ready $RC\nC:Report ready\n')
    disk = workloads060.make_disk(top,root)
    key = top/'p4lab.key'
    keygen(key)
    env = dict(os.environ, P4LAB_KEY=str(key), P4LAB_PORT='0', M68060_BLOCKS='1', M68060_UPLINK='loopback')
    with (top/'log').open('w') as log, (top/'reports').open('wb') as reports:
        proc = subprocess.Popen([host,'suite',rom,top/'final.ppm','2600',disk],
                                stdout=reports,stderr=log,env=env)
        try:
            for _ in range(300):
                text = (top/'log').read_text()
                if 'P4LAB ' in text or proc.poll() is not None:
                    break
                time.sleep(.02)
            port = int(text.split('P4LAB 127.0.0.1:')[1].split()[0])
            c = Controller(key, '127.0.0.1', port)
            print(c.discover(),flush=True)
            data, peer = echo.recvfrom(64)
            assert data == b'Amiga' and peer[0] == '127.0.0.1'
            echo.sendto(b'reply', peer)
            echo.close()
            assert c.wait(7,timeout=30)[2] == b'ready\n0\n'
            print('SANA-II UDP echo passed',flush=True)
            time.sleep(.4)
            print(c.stats(), flush=True)
            c.capture(top/'cli.ppm')
            c.event(2,4,2,0)
            c.event(3,0,0,1)
            c.event(3,0,0,0)
            result = c.run(json.loads((here/'speed.json').read_text()),top/'run')[0]
            print(result, flush=True)
            assert result['passed'] and result['after']['inputs'] == 21
            assert len(result['report'].splitlines())==4
            c.run([dict(command='labtone',report='tone',expect='active',samples=24000)],top/'tone')
            with wave.open(str(top/'tone/000/sound.wav')) as wav:
                assert wav.getframerate()==48000 and wav.getnframes()==24000
                assert len(set(wav.readframes(24000)))>10
            print('Guest Paula sample captured')
        finally:
            proc.wait(timeout=100)
            assert proc.returncode == 0


if __name__ == '__main__':
    if len(sys.argv) != 6:
        raise SystemExit('Usage: test_host.py HOST ROM BOOT_TREE PACKAGE OUTPUT')
    main(*(Path(s).resolve() for s in sys.argv[1:]))
