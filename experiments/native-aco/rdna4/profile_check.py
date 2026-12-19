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


def read(path, n, count, paired=False):
    valid=resource_ids()
    if paired:
        valid.update((784,785,786))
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


def projections(run, phases):
    def load(arm):
        result=defaultdict(dict)
        with (run/f'check-{arm}.txt').open(errors='replace') as f:
            for r in csv.reader(f):
                if not r or r[0]!='projection':
                    continue
                frame,phase,c,d,slot,hits=map(int,r[1:7])
                entries=result[frame,phase]
                if len(r)!=8 or not re.fullmatch('[0-9a-f]{64}',r[7]) or (c,d,slot) in entries:
                    raise ValueError(r)
                entries[c,d,slot]=(hits,r[7])
        if set(result)!=set(phases):
            raise ValueError('missing projection readbacks')
        return result
    ref,test=load('A'),load('B')
    raw={(-1,-1,k) for k in range(4)}
    possible={(c,d) for c in range(4) for d in range(4) if c!=d}
    records=[]
    for phase in sorted(ref):
        a,b=ref[phase],test[phase]
        if set(a)!=raw or not raw.issubset(b) or any(a[k][0] or b[k][0] for k in raw):
            raise ValueError(('invalid control or missing full surface',phase))
        for c,d in possible.copy():
            # Only C's alpha is metadata. A/B must match in full, including
            # alpha. D must match in full after applying C's per-pixel flag.
            keys=[(c,-1,c) if k==c else (c,d,d) if k==d else (-1,-1,k) for k in range(4)]
            if (any(key not in b or b[key][1]!=a[-1,-1,k][1] for k,key in enumerate(keys))
                    or not 0<b[keys[c]][0]<=3840*2160 or b[keys[c]][0]!=b[keys[d]][0]):
                possible.discard((c,d))
    if len(possible)!=1:
        raise ValueError(('no unique projection reconstruction',possible))
    (c,d),=possible
    for phase in sorted(ref):
        records.append(dict(frame=phase[0],phase=phase[1],omitted=test[phase][c,-1,c][0],
                            hashes=[ref[phase][-1,-1,k][1] for k in range(4)]))
    return dict(c_slot=c,d_slot=d,texels=len(records)*3840*2160,
                omitted=sum(r['omitted'] for r in records),records=records)


def check(run, n, count, mode, expect, forward=False, paired=False, fusion=None):
    base,ta,ca=read(run/'check-A.txt',n,count)
    test,tb,cb=read(run/'check-B.txt',n,count,paired)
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
        if fusion:
            before,after={
                'E17':([(645,60,135,1),(646,30,135,1)],(645,32,39,1)),
                'E18':([(671,60,34,1),(644,60,34,1)],(671,32,39,1)),
            }[fusion]
            start,=[i for i in range(len(seq)) if seq[i:i+2]==before]
            seq=seq[:start]+[after]+seq[start+2:]
        if paired:
            # The feature pass always changes. Tensor instrumentation can
            # split the tail and must then exercise the paired 736 consumer.
            if seq.count((783,240,68,1))!=1 or seq[-1] not in ((758,120,135,1),(736,480,270,1)):
                raise ValueError(('unexpected 4K control trace',key,seq))
            if mode in ('physical','projections') and seq[-1]!=(758,120,135,1):
                raise ValueError('4K fused control required')
            replace={783:784,758:785,736:786}
            seq=[(replace.get(rid,rid),x,y,z) for rid,x,y,z in seq]
        if forward and sum(rid in (741,742) for rid,*_ in seq)!=1:
            raise ValueError(('Unverified forward scatter',key))
        if expect=='fused-759-plain':
            if seq[-2:]!=[(681,40,45,1),(736,320,180,1)]:
                raise ValueError(('Unexpected QHD baseline',key,seq[-2:]))
            seq=seq[:-2]+[(759,80,90,1)]
        elif expect in ('fused-759-1920','fused-759-3440'):
            w,h=(960,540) if expect=='fused-759-1920' else (1720,720)
            if seq[-2:]!=[(508,(w+15)//16,(h+15)//16,1),(736,w//4,h//4,1)]:
                raise ValueError(('Unexpected E26 baseline',key,seq[-2:]))
            seq=seq[:-2]+[(759,(w+15)//16,(h+7)//8,1)]
        if seq!=test[key]:
            raise ValueError(('Unexpected physical dispatch',key,seq,test[key]))
    report=dict(physical_phases=len(base),intermediate_tensors=len(ta),baseline=ca,candidate=cb)
    if mode=='projections':
        report['projections']=projections(run,base)
    if mode=='tail':
        report['packed_tails']=len(base)
    (run/'profile.json').write_text(json.dumps(report,indent=2))
    return report
