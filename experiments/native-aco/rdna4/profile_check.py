"""Validate physical kernel dispatches independently of the UI route."""
from collections import defaultdict
import csv
import json
from pathlib import Path
import statistics
import re


def resource_ids():
    src=Path(__file__).resolve().parents[3]/'src'
    defines=dict(re.findall(r'#define\s+(\w+)\s+(\d+)',(src/'NativeAcoImageIds.h').read_text()))
    return {int(defines.get(k,k)) for k in re.findall(r'(\w+) RCDATA "[^"]+\.elf"',
                                                       (src/'NativeAco.rc').read_text())}


def read(path, n, count):
    valid=resource_ids()
    stages = defaultdict(list)
    tensors = []
    costs = defaultdict(list)
    with path.open(errors='replace') as f:
        for r in csv.reader(f):
            if not r:
                continue
            if r[0]=='tensor':
                tensors.append(r[1:])
            if r[0]=='count-mismatch':
                raise ValueError(r)
            if r[0]!='physical':
                continue
            frame,phase,index,rid,x,y,z = map(int,r[1:8])
            seq = stages[frame,phase]
            if min(rid,x,y,z)<=0 or index!=len(seq) or rid not in valid:
                raise ValueError(r)
            seq.append((rid,x,y,z))
            costs[rid].append(float(r[8]))
    if set(stages)!={(k,p) for k in range(64,64+count) for p in range(1,n)}:
        raise ValueError('Physical trace missing phases')
    return stages,tensors,{rid:dict(dispatches=len(v),median_us=statistics.median(v),
                                    total_us_per_pair=sum(v)/count) for rid,v in costs.items()}


def check(run, n, count, mode, expect, forward=False):
    base,ta,ca=read(run/'check-A.txt',n,count)
    test,tb,cb=read(run/'check-B.txt',n,count)
    if mode=='tensors' and (not ta or ta!=tb):
        raise ValueError(('Intermediate tensor differences',len(ta),len(tb)))
    if mode=='tail':
        def tails(arm):
            with (run/f'check-{arm}.txt').open(errors='replace') as f:
                entries=[r[1:] for r in csv.reader(f) if r and r[0]=='tail']
            if [(int(b),int(p)) for b,p,_,_ in entries] != sorted(base) or not all(
                    int(size)==1280*720*16 and re.fullmatch('[0-9a-f]{64}',h)
                    for _,_,size,h in entries):
                raise ValueError('Incomplete tail readback')
            return entries
        if tails('A') != tails('B'):
            raise ValueError('Different packed tail activations')
    for key,seq in base.items():
        if forward and sum(rid in (741,742) for rid,*_ in seq)!=1:
            raise ValueError(('Unverified forward scatter',key))
        if expect=='fused-759-plain':
            if seq[-2:]!=[(681,40,45,1),(736,320,180,1)]:
                raise ValueError(('Unexpected QHD baseline',key,seq[-2:]))
            seq=seq[:-2]+[(759,80,90,1)]
        if seq!=test[key]:
            raise ValueError(('Unexpected physical dispatch',key,seq,test[key]))
    report=dict(physical_phases=len(base),intermediate_tensors=len(ta),baseline=ca,candidate=cb)
    if mode=='tail':
        report['packed_tails']=len(base)
    (run/'profile.json').write_text(json.dumps(report,indent=2))
    return report
