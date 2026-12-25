#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Read-only analysis of Santa timing sessions, including HOME exits."""
import csv
import hashlib
import json
from pathlib import Path
import re
import statistics
import sys


def report_run(folder):
    print(folder.name)
    log = (folder/'host.log').read_text(errors='replace')
    trace = folder/'frames.csv'
    if trace.exists():
        with trace.open() as stream:
            rows = list(csv.DictReader(stream))
        if any(int(row['frame']) != i for i,row in enumerate(rows,1)):
            raise ValueError('discontinuous trace')
        start = next((i for i,r in enumerate(rows) if int(r['audio_total'])), None)
        if start and len(rows)>start:
            dt = [(int(r['ns'])-int(prev['ns']))/1e6
                  for prev,r in zip(rows[start-1:],rows[start:])]
            repeated = sum(int(r['repeat']) for r in rows[start:])
            probe = statistics.mean(int(r['probe_ns']) for r in rows[start:])/1e6
            print(f"  From first Paula activity at {start+1} through {len(rows)}, "
                  f"{1000/statistics.mean(dt):.2f} host fps, "
                  f"{50*(1-repeated/len(dt)):.2f} changed pictures/PAL second, "
                  f"{rows[-1]['skipped_total']} cumulative render skips, "
                  f"{sum(t>20 for t in dt)} intervals over 20 ms, probe {probe:.3f} ms/frame")
    profile = folder/'profile.json'
    if profile.exists():
        data = json.loads(profile.read_text())
        print(f"  Checked {data['checked']:,}, native {data['native_ops']:,}")
        if 'beam_folded' in data:
            print(f"  Beam reads {data['beam_reads']:,}, folded {data['beam_folded']:,}, "
                  f"CIA reads {data['button_reads']:,}, native masks {data['native_masks']:,}, "
                  f"native address updates {data['native_address']:,}")
        costs = []
        for word,(dispatch,execute,builds) in data.get('checked_phases',{}).items():
            samples,total = data['checked_cost'][word]
            calls = data['opcodes'][word]
            costs.append((total*calls/samples/1e9,word,calls,dispatch/samples,execute/samples,
                          (total-dispatch-execute)/samples,builds,samples))
        if costs:
            print('  Estimated seconds, opcode, calls, dispatch/execute/finish ns, sampled builds/samples')
            for s,word,c,d,e,f,b,n in sorted(costs,reverse=True)[:15]:
                print(f'  {s:7.3f} {word} {c:10} {d:8.1f} {e:8.1f} {f:8.1f} {b}/{n}')
    if not (folder/'frame.ppm').exists():
        print('  Partial run')
        return None
    marks = re.findall(r'^frames=(\d+) fps=([\d.]+)',log,re.M)
    if marks:
        frames,fps = marks[-1]
        print(f'  {frames} presented at {fps} fps')
        return int(frames),float(fps),hashlib.sha256((folder/'frame.ppm').read_bytes()).digest()
    return None


def report_trial(folder):
    legs = [folder/name for name in ('baseline','optimised','control')]
    results = [report_run(p) for p in legs if (p/'host.log').exists()]
    if len(results)!=3 or not all(results) or not (folder/'complete').exists():
        print('  Comparison incomplete')
        return
    if any(n!=1250 or fps<=0 or digest!=results[0][2] for n,fps,digest in results):
        raise ValueError('unexpected count, timing or frame mismatch')
    base,opt,plain = [r[1] for r in results]
    print(f'  Matched frames. Speedup {opt/base:.3f}x, observed profiling overhead '
          f'{100*(plain/opt-1):+.2f}% (single runs)')


if __name__=='__main__':
    for folder in map(Path,sys.argv[1:]):
        if (folder/'baseline').is_dir():
            report_trial(folder)
        else:
            report_run(folder)
