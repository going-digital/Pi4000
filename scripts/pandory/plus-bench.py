#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Build local single-job disks, or summarize USB session folders on the Mac."""
import argparse
import wall_speed
import santa
from pathlib import Path
import json
import shutil
import sys
import tempfile
import re

sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'benchmarks'))
import soak060
import workloads060
import suite
import host060


def build(args):
    out=args.output.resolve()
    out.mkdir(parents=True,exist_ok=False)
    args.original=args.signal_pressure=args.signal_probe=args.shared_cli=False
    args.stress=False
    args.rounds=1
    for name in tuple(args.jobs):
        with tempfile.TemporaryDirectory() as tmp:
            work=Path(tmp)
            args.out=work
            args.case=name
            if name in ('sysinfo','aibb','xsysinfo'):
                if name=='xsysinfo':
                    args.case='sysinfo'
                root=work/'boot'
                root.mkdir()
                workloads060.stage(args,root)
                if name=='xsysinfo':
                    shutil.copyfile(args.bench/'xsysinfo/xSysInfo',root/'App')
                    shutil.copyfile(args.bench/'xsysinfo/Libs/identify.library',root/'Libs/identify.library')
                disk=workloads060.make_disk(work,root)
            elif name=='stone':
                disk=args.bench/'stone/StoneBench.adf'
            elif name=='state':
                disk=args.bench.parent/'state.adf'
            else:
                args.jobs=[name]
                disk=soak060.prepare(args,work)
                shutil.copyfile(work/'payload',out/(name+'.payload'))
                shutil.copyfile(work/'manifest.json',out/(name+'.json'))
            if disk.stat().st_size!=901120:
                raise ValueError('bad ADF '+name)
            shutil.copyfile(disk,out/(name+'.adf'))


def addressing(ea):
    mode,reg=divmod(ea&63,8)
    if mode<7:
        return ('Dn','An','(An)','(An)+','-(An)','disp(An)','indexed(An)')[mode]
    return ('abs.W','abs.L','disp(PC)','indexed(PC)','#imm','reserved','reserved','reserved')[reg]


def classify(op):
    # Only decode addressing fields when defined by the primary word.
    top=op>>12
    if 1<=top<=3:
        dest=((op>>3)&56)|((op>>9)&7)
        return f'MOVE {addressing(op)} to {addressing(dest)}'
    if op&0xfb80==0x4880 and (op&56)>=16:
        return 'MOVEM '+addressing(op)
    if op&0xffc0 in (0x4e80,0x4ec0):
        return ('JMP ' if op&64 else 'JSR ')+addressing(op)
    if op&0xf0f8==0x50c8:
        return 'DBcc'
    if op&0xf1c0==0x41c0:
        return 'LEA '+addressing(op)
    if top in (9,11,13) and (op>>6)&7 in (0,1,2):
        return {9:'SUB ',11:'CMP ',13:'ADD '}[top]+addressing(op)+' to Dn'
    if op&0xffc0==0xf200:
        return 'FPU general'
    if op&0xff80==0xf280:
        return 'FBcc'
    return ('immediate/bit','MOVE','MOVE','MOVE','misc','quick/Scc','branch',
            'MOVEQ','OR/divide','SUB group','line A','CMP/EOR group',
            'AND/multiply','ADD group','shift/bitfield','line F')[top]


def hotspots(profile):
    from collections import Counter
    ops=Counter(profile.get('opcodes',{}))
    if not ops:
        return ''
    groups=Counter()
    for word,count in ops.items():
        groups[classify(int(word,16))]+=count
    def top(counter):
        return ', '.join(f'{k} {v/total:.1%}' for k,v in counter.most_common(6))
    total=sum(ops.values())
    return f'\nChecked words ({total}) {top(ops)}\nAddressing groups {top(groups)}'


def result(folder,job):
    profile=json.loads((folder/'profile.json').read_text())
    frames,ns=profile['frames'],profile['ns']
    if not frames or ns<=0:
        raise ValueError('missing timing')
    details=''
    if profile.get('frame_ns'):
        details+=f", {frames*1e9/profile['frame_ns']:.2f} fps before screenshot I/O"
    if 'slots' in profile:
        details+=(f", {profile['cpu']}, TC={profile['tc']:#06x}, {profile['slots']} slots"
                 f", {profile['publish']} publishes / {profile['dispatch']} dispatches"
                 f", {profile['displaced']} replacements, {profile['wraps']} wraps")
    if 'resident_ops' in profile:
        rate=profile.get('cpu_sixteenths',profile['cpu_rate']*16)/16
        details+=(f", final CPU budget {rate:g}x, {profile['resident_ops']} resident"
                  f" ({profile['native_ops']} native, {profile['branches']} branches,"
                  f" {profile['loads']} loads, {profile['stores']} stores), {profile['checked']} checked")
    if 'alu_ops' in profile:
        details+=f", {profile['alu_ops']} ALU, {profile['movem_ops']} MOVEM"
    if 'samples' in profile:
        samples=profile['samples']
        total=sum(samples.values())
        shares=', '.join(f'{k} {v*100/total:.1f}%' for k,v in samples.items()) if total else 'unavailable'
        details+=(f"\n{profile['chained']} chains, {profile['edge_stale']} stale targets,"
                  f" {profile['extended_moves']} extended moves, {profile['stack_ops']} stack operations"
                  f"\nCPU samples ({total}) {shares}"
                  f"\nFramebuffer {profile['display_ns']/frames/1e6:.2f} ms/frame,"
                  f" pacing {profile['pacing_ns']/1e9:.2f} s")
    if 'process_cpu_ns' in profile and profile['ns']:
        details+=f"\nCPU use (100% per core) process {100*profile['process_cpu_ns']/profile['ns']:.1f}%, main {100*profile['main_cpu_ns']/profile['ns']:.1f}%"
    if 'reject_sites' in profile:
        details+=f"\nDirect edges {profile['direct_edges']}, dual-base blocks {profile['dual_ram']}"
        guards='check control pending disabled shadow special subnormal single double round traps'.split()
        details+='\nFP guards '+', '.join(f"{k} {profile['fp_'+k]}" for k in guards)
        kinds=('unsupported','budget','FP state','FP operand')
        details+=f"\nSampled exits (1/256, {profile['reject_dropped']} dropped)"
        for pc,words,kind,hits in sorted(profile['reject_sites'],key=lambda row:-row[3])[:12]:
            details+=f"\n  {pc} {words} {kinds[kind]} {hits}"
    details+=hotspots(profile)
    if 'memory_blocks' in profile:
        details+=f"\nNative memory blocks {profile['memory_blocks']}"
    if 'fused_ops' in profile:
        details+=(f"\nFused {profile['fused_ops']} operations, {profile['fused_fp']} FP, "
                  f"{profile['fused_nops']} FBF, {profile['loop_edges']} native back edges")
    if 'ram_ops' in profile:
        details+=(f"\nNative RAM {profile['ram_ops']} transfers in {profile['ram_blocks']} blocks, "
                  f"{profile['register_fast']} register fallbacks, {profile['db_edges']} DBcc, "
                  f"{profile['diamonds']} two-arm branches, {profile['expanded_ticks']} crossed CIA ticks")
        reasons=('cold_block','unsupported_block','short_budget','changed_code','unsafe_memory','fp_guard','fp_replay')
        details+='\nBlock rejections '+', '.join(f"{k} {profile[k]}" for k in reasons)
        costs=[]
        for word,(samples,ns_total) in profile.get('checked_cost',{}).items():
            count=profile['opcodes'].get(word,0)
            if count and samples:
                costs.append((ns_total*count/samples,word,ns_total/samples,samples))
        if costs:
            details+='\nEstimated checked time (samples include timer overhead)'
            for estimated,word,mean,samples in sorted(costs,reverse=True)[:10]:
                details+=f"\n  {word} {estimated/1e6:.2f} ms, {mean:.1f} ns/sample, {samples} samples"
    names={'op00':'FMOVE','op22':'FADD','op28':'FSUB','op23':'FMUL','op20':'FDIV',
           'op38':'FCMP','op3a':'FTST','fb00':'FBF/FNOP'}
    for key, cost in sorted(profile.get('fp_costs',{}).items(),
                            key=lambda item:-item[1]['count']):
        path,op=key.split('-')
        count,samples=cost['count'],cost['samples']
        sample_ns=cost['sample_ns']/samples
        elapsed=f'{sample_ns:.1f} ns/sample' if samples>=10 else 'too few timing samples'
        details+=f"\n{path} {names.get(op,op)} {count} executions, {samples} samples, {elapsed}"
    extra=''
    if job=='speed':
        if frames!=1100:
            raise ValueError('incomplete Workbench run')
    elif job in suite.BATCH:
        files=host060.parse((folder/'reports').read_bytes())
        if 'final' not in files:
            raise ValueError('guest did not finish')
        tag=job+'-1'
        rc=files['rc-'+tag].strip()
        times=[int(x) for x in re.findall(r'^report frame=(\d+) cycles=',(folder/'host.log').read_text(),re.M)]
        if len(times)!=len(files):
            raise ValueError('report markers do not match guest records')
        marks=dict(zip(files,times))
        duration=marks['end-'+tag]-marks['start-'+tag]
        soak060.check_job(job,rc,duration)
        extra=f', job frames {duration}'
        if job=='doom':
            extra+=f', ADoom guest score {2134*35/suite.doom_score(rc):.2f} fps'
    return f'{frames} emulated frames in {ns/1e9:.2f}s, {frames*1e9/ns:.2f} fps overall{extra}{details}'


def report(root):
    for trial in sorted(root.glob('plus.*/santatrial.*')):
        print(trial.relative_to(root))
        santa.report_trial(trial)
    for run in sorted(root.glob('plus.*/diagnostics.*')):
        print(run.relative_to(root),'complete' if (run/'complete').exists() else 'incomplete')
        if (run/'ceiling.log').exists():
            text=(run/'ceiling.log').read_text()
            print(text)
            if 'speed' in text.splitlines():
                try:
                    print(wall_speed.summary(text))
                except ValueError as exc:
                    print('Invalid wall timing',exc)
        for mode in ('off','pixel','scalar','neon','worker'):
            try:
                print(mode,result(run/mode,'speed'))
                if mode=='worker':
                    print('\n'.join(x for x in (run/mode/'host.log').read_text().splitlines()
                                    if 'worker' in x or 'Presented=' in x))
            except (OSError,KeyError,ValueError) as exc:
                print(mode,'No verified score',exc)
        for rate in (1,2,4,8):
            folder=run/f'sysinfo-{rate}'
            if not folder.exists():
                continue
            try:
                data=json.loads((folder/'profile.json').read_text())
                if data['frames']!=1800 or data['cpu_rate']!=rate or not (folder/'frame.ppm').is_file():
                    raise ValueError('incomplete SysInfo run')
                print(f'SysInfo Speed {rate}x',folder/'frame.ppm',result(folder,'sysinfo'))
            except (OSError,KeyError,ValueError) as exc:
                print(rate,'No verified SysInfo capture',exc)
    for log in sorted(root.glob('plus.*/*/host.log')):
        folder=log.parent
        job=folder.name.split('.')[0]
        print(folder.relative_to(root))
        if job.startswith('santa'):
            santa.report_run(folder)
            continue
        if job in ('speed',*suite.BATCH) or (folder/'profile.json').is_file():
            try:
                print(result(folder,job))
            except (OSError,KeyError,ValueError) as exc:
                print('No verified score',exc)
        print('\n'.join(log.read_text(errors='replace').splitlines()[-3:]))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    sub=p.add_subparsers(dest='mode',required=True)
    b=sub.add_parser('build')
    for key in ('system','libs','bench','output'):
        b.add_argument(key,type=Path)
    b.add_argument('--santa',type=Path,help='Private Santa Claus Fever Amiga executable')
    b.add_argument('jobs',nargs='+',choices=('sysinfo','aibb','state','xsysinfo','stone','santa',*suite.BATCH))
    sub.add_parser('report').add_argument('results',type=Path)
    a=p.parse_args()
    if a.mode=='build':
        if 'santa' in a.jobs and (not a.santa or not a.santa.is_file()):
            p.error('supply --santa pointing to the local Amiga executable')
        build(a)
    else:
        report(a.results)
