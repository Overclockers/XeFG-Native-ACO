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


def read(path, n, count, paired=False, expect=None, *, reset68=False):
    valid=resource_ids()
    if expect in ('fused-787-plain','fused-788-plain'):
        valid.add(int(expect.split('-')[1]))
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
    if set(stages)!={(k,p) for k in range(64,64+count) if not (reset68 and k==68) for p in range(1,n)}:
        raise ValueError('Physical trace missing phases')
    return stages,tensors,{rid:dict(dispatches=len(v),median_us=statistics.median(v),
                                    total_us_per_pair=sum(v)/count) for rid,v in costs.items()}


def projections(run, phases, capture=False):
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
    if capture:
        if ref!=test or any(set(v)!=raw or any(h for h,_ in v.values()) for v in ref.values()):
            raise ValueError('capture changed raw R10 colours')
        records=[dict(frame=f,phase=p,hashes=[ref[f,p][-1,-1,k][1] for k in range(4)])
                 for f,p in sorted(ref)]
        return dict(texels=len(records)*3840*2160,omitted=0,records=records)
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


def copies(run, phases, case):
    with (run/'check-B.txt').open(errors='replace') as f:
        entries=[tuple(map(int,r[1:])) for r in csv.reader(f) if r and r[0]=='v2copies']
    if [r[:2] for r in entries]!=sorted(phases):
        raise ValueError('missing, duplicated or out of order quad records')
    total=3840*2160
    for frame,phase,b,d,cam in entries:
        if (any(i%4 or i<0 or i>total for i in (b,d,cam)) or d+cam>total or
                not d or (case=='E74' and (not b or cam)) or (case=='E75' and b)):
            raise ValueError(('invalid quad counts',frame,phase,b,d,cam))
    sums=[sum(r[k] for r in entries) for k in range(2,5)]
    if case=='E75' and not sums[2]:
        raise ValueError('camera reference never exercised')
    return dict(zip(('B_from_A','D_from_C','D_from_camera'),sums))


def check(run, n, count, mode, expect, forward=False, paired=False, fusion=None, *, write=True):
    reset68=False
    if paired=='v2capture':
        from v2_capture import reset_case
        reset68=reset_case(run)
    base,ta,ca=read(run/'check-A.txt',n,count,reset68=reset68)
    test,tb,cb=read(run/'check-B.txt',n,count,paired,expect,reset68=reset68)
    if mode in ('tensors','combined') and (not ta or ta!=tb):
        raise ValueError(('Intermediate tensor differences',len(ta),len(tb)))
    if mode=='combined':
        # The first phase emits 16 flow tensors. Each phase emits 14 decoder tensors.
        expected=[str(i) for _,phase in sorted(base) for i in range(30 if phase==1 else 14)]
        if [r[0] for r in ta]!=expected:
            raise ValueError(('Incomplete 4K tensor coverage',len(ta),len(expected)))
    if mode=='tail':
        width,height={'fused-759-plain':(1280,720),'fused-759-1920':(960,540),
                      'fused-759-3440':(1720,720),'fused-787-plain':(960,540),
                      'fused-788-plain':(1720,720)}[expect]
        def tails(arm):
            with (run/f'check-{arm}.txt').open(errors='replace') as f:
                entries=[r[1:] for r in csv.reader(f) if r and r[0]=='tail']
            if [(int(b),int(p)) for b,p,_,_ in entries] != sorted(base) or not all(
                    int(size)==width*height*16 and re.fullmatch('[0-9a-f]{64}',h)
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
                'E19':([(648,8,68,1),(641,8,17,1)],(648,9,12,1)),
                'E30':([(645,60,135,1)],(645,60,45,1)),
            }[fusion]
            start,=[i for i in range(len(seq)) if seq[i:i+len(before)]==before]
            seq=seq[:start]+[after]+seq[start+len(before):]
        if paired:
            # The feature pass always changes. Tensor instrumentation can
            # split the tail and must then exercise the paired 736 consumer.
            if seq.count((783,240,68,1))!=1 or seq[-1] not in ((758,120,135,1),(736,480,270,1)):
                raise ValueError(('unexpected 4K control trace',key,seq))
            if mode in ('physical','projections','combined') and seq[-1]!=(758,120,135,1):
                raise ValueError('4K fused control required')
            replace={783:784,758:785,736:786}
            seq=[(replace.get(rid,rid),x,y,z) for rid,x,y,z in seq]
            if paired=='v2split':
                if seq[-1]!=(785,120,135,1):
                    raise ValueError(('expected fused RAW control',seq))
                seq=seq[:-1]+[(680,60,68,1),(786,480,270,1)]
        if forward and sum(rid in (741,742) for rid,*_ in seq)!=1:
            raise ValueError(('Unverified forward scatter',key))
        if expect=='fused-759-plain':
            if seq[-2:]!=[(681,40,45,1),(736,320,180,1)]:
                raise ValueError(('Unexpected QHD baseline',key,seq[-2:]))
            seq=seq[:-2]+[(759,80,90,1)]
        elif expect in ('fused-759-1920','fused-759-3440','fused-787-plain','fused-788-plain'):
            w,h=(960,540) if expect in ('fused-759-1920','fused-787-plain') else (1720,720)
            if seq[-2:]!=[(508,(w+15)//16,(h+15)//16,1),(736,w//4,h//4,1)]:
                raise ValueError(('Unexpected E26 baseline',key,seq[-2:]))
            seq=seq[:-2]+[(int(expect.split('-')[1]),(w+15)//16,(h+7)//8,1)]
        if seq!=test[key]:
            raise ValueError(('Unexpected physical dispatch',key,seq,test[key]))
    report=dict(physical_phases=len(base),intermediate_tensors=len(ta),baseline=ca,candidate=cb)
    if mode in ('projections','combined'):
        case=json.loads((run/'pins.json').read_bytes()).get('v2_case') if paired in ('v2','v2split') else None
        quad=case in ('E74','E75')
        if case in ('E82','E83','E85'):
            for key,dispatches in test.items():
                for item in [(645,60,135,1),(646,30,135,1),(671,60,34,1),(644,60,34,1)]:
                    if dispatches.count(item)!=1:
                        raise ValueError(('missing network layout participant',key,item))
        report['projections']=projections(run,base,paired=='v2capture' or quad)
        if quad:
            hits=copies(run,base,case)
            report['projections'].update(copies=hits,omitted=sum(hits.values()))
        if paired=='v2' and json.loads((run/'pins.json').read_bytes()).get('v2_tail'):
            with (run/'check-B.txt').open(errors='replace') as f:
                records=[r for r in csv.reader(f) if r and r[0] in ('tail','v2votes')]
            tails=[(int(b),int(p),int(size),h) for tag,b,p,size,h in
                   (r for r in records if r[0]=='tail')]
            if [(b,p) for b,p,_,_ in tails]!=sorted(base) or any(
                    size!=1920*1080*16 or not re.fullmatch('[a-f0-9]{64}',h) for _,_,size,h in tails):
                raise ValueError('incomplete UHD tail export')
            if case=='E78c':
                votes=[list(map(int,r[1:])) for r in records if r[0]=='v2votes']
                oracle=json.loads((run.parent/'E71-walk/profile.json').read_bytes())['capture']
                if votes!=[[e['frame'],e['phase'],e['groups']['tile'][20]] for e in oracle] or (
                        [tuple(r[:2]) for r in votes]!=sorted(base) or any(not 0<r[2]<16200 for r in votes)):
                    raise ValueError('shortcut votes disagree with independent six-colour capture')
                report['votes']=votes
            else:
                hashes=[h for _,_,_,h in tails]
                if case!='v6':
                    ref=run.parent/'E78-reference'
                    pins=json.loads((ref/'pins.json').read_bytes())
                    current=json.loads((run/'pins.json').read_bytes())
                    if (pins['v2_case']!='v6' or any(pins[k]!=v for k,v in current.items()
                            if k not in ('v2_case','plugins')) or
                            hashes!=json.loads((ref/'profile.json').read_bytes())['tail_hashes']):
                        raise ValueError('UHD shadow tail mismatch')
                report['tail_hashes']=hashes
        if paired=='v2capture':
            from v2_capture import validate
            report['capture']=validate(run,base)
    if mode=='tail':
        report['packed_tails']=len(base)
    if write:
        (run/'profile.json').write_text(json.dumps(report,indent=2))
    return report
