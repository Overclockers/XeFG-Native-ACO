"""Audit individual Frame Index notifications and align steady blocks with PresentMon by QPC."""
import argparse
import csv
import json
import math
from collections import Counter
from pathlib import Path
from statistics import mean, pstdev

from report import write
from run import require, rows, sha

LABELS={'S':'Software','L':'Early control','I':'Frame Index + early',
        'E':'Frame Index + exact','U':'No CPU deadline','D':'Frame Index without CPU deadline'}


def one(data, tag):
    record, = [r for r in data if r[0]==tag]
    return record[1:]


def stats(values):
    # Adjacent differences never cross a mode boundary.
    require(len(values)>1 and all(math.isfinite(v) and v>0 for v in values),'bad time series')
    return dict(mean=mean(values),sd=pstdev(values),
                jitter=mean(abs(a-b) for a,b in zip(values,values[1:])),
                p99=sorted(values)[math.ceil(.99*len(values))-1],worst=max(values))


def audit_meter(data, plan, batches, n, warmup):
    modes={i for i,c in enumerate(plan) if c in 'IED'}
    if modes:
        mask, maximum, status=map(int,one(data,'caps'))
        require(mask&1 and not mask&8 and maximum>=n-1 and not status,'caps mismatch')
    on=[list(map(int,r[1:])) for r in data if r[0]=='meterOn']
    off=[list(map(int,r[1:])) for r in data if r[0]=='meterOff']
    require([r[0] for r in on]==sorted(modes) and
            all(r[1:3]==[1,n-1] and r[4:]==[0,0] for r in on),'meter readback')
    require(off==[[i,0,0] for i in sorted(modes)],'meter shutdown')
    notices=[list(map(int,r[1:])) for r in data if r[0]=='meter']
    require([r[:3] for r in notices]==[[warmup+i*batches+j,k,n-k]
            for i in sorted(modes) for j in range(batches) for k in range(1,n+1)],'phase sequence')
    rejects=Counter()
    for f,k,left,flags,hr,status in notices:
        if hr or status:
            require((f-warmup)%batches==0 and k==1 and flags&2 and (hr,status)==(0x80004005,11),
                    ('driver rejection outside priming',f,k,hr,status))
            rejects[(f-warmup)//batches]+=1
    return rejects


def analyze(root):
    data=rows(root/'host-only.csv')
    plan, length, scale, pid=one(data,'plan')
    batches,n=int(length),int(scale)
    require(plan.startswith('S') and set(plan)<=LABELS.keys() and 3<=n<=6 and batches>=8,'invalid plan')
    require((root/'variant.txt').read_text()=='owned' and one(data,'fields')==['1'] and
            one(data,'scene')==['walk'] and one(data,'experiment')==['1','0'],'wrong replay')
    kind, fps, freq=one(data,'presentMode')
    hz=int(freq)
    w,h,refresh,ceiling,cap=map(int,one(data,'display'))
    require(kind=='window' and 24<=int(fps)==cap<=ceiling==refresh*96//100,'display mode')
    require(one(data,'active')==['f600000001000002','4.0.2'],'unexpected provider')
    require(one(data,'config')[:2]==[str(w),str(h)] and int(one(data,'config')[4])==n,'host shape')
    require([r[1:] for r in data if r[0]=='block']==[[str(i),c,str(i*batches)]
            for i,c in enumerate(plan)],'block order')
    presents=[list(map(int,r[1:])) for r in data if r[0]=='present']
    warmup=64
    require([r[:2] for r in presents]==[[f,k] for f in range(warmup,warmup+len(plan)*batches)
            for k in range(1,n+1)],'present order')
    require(all(before<=after and not hr for _,_,_,before,after,_,hr in presents),'DXGI failure')
    rejects=audit_meter(data,plan,batches,n,warmup)
    with (root/'display.csv').open(encoding='utf-8-sig',newline='') as f:
        trace=list(csv.DictReader(f))
    require(trace and {r['ProcessID'] for r in trace}=={pid} and
            len({r['SwapChainAddress'] for r in trace})==1,'wrong process or chain')
    summary, series=[],[]
    for i,mode in enumerate(plan):
        # CPUStartQPC is the start of the next CPU frame, not the flip timestamp.
        # Use it only to select a contiguous interior range of a single mode.
        lo=i*batches*n
        trim=min(8,batches//4)
        end=min(4,batches//8)
        sample=presents[lo+trim*n:lo+(batches-end)*n]
        cpu=[(y[3]-x[3])*1000/hz for x,y in zip(sample,sample[1:])]
        block=[r for r in trace if sample[0][3]<=int(r['CPUStartQPC'])<sample[-1][3]]
        require(len(block)==len(cpu),('trace coverage',root,i,len(block),len(cpu)))
        times=[int(r['CPUStartQPC']) for r in block]
        require(all(a[3]<=t<b[3] for a,t,b in zip(sample,times,sample[1:])),
                ('missing, duplicate or unordered trace event',root,i))
        require(all(r['PresentMode'] in ('Hardware: Independent Flip','Hardware Composed: Independent Flip')
            and r['SyncInterval']=='0' and r['AllowsTearing']=='1' and r['PresentRuntime']=='DXGI'
            for r in block), ('presentation path changed',root,i))
        require(all(r['DisplayedTime'] not in ('NA','') for r in block),('undisplayed samples',root,i))
        display=[float(r['DisplayedTime']) for r in block]
        frame=stats(display)
        summary.append(dict(run=root.name,block=i,mode=mode,n=n,refresh=refresh,goal=cap,
            count=len(block),composed=sum('Composed' in r['PresentMode'] for r in block),
            priming_rejects=rejects[i],rebases=sum(r[5] for r in sample),
            cpu_jitter=round(stats(cpu)['jitter'],5),**{k:round(v,5) for k,v in frame.items()}))
        for j,(a,b) in enumerate(zip(cpu,display)):
            series.append(dict(run=root.name,block=i,mode=mode,sample=j,cpu_ms=round(a,6),display_ms=b))
    # No cross-mode interleaving or per-sample filtering.
    return summary,series


def report(roots,dest):
    summaries,series,pins=[],[],{}
    for root in roots:
        require(root.name not in pins,'duplicate capture name')
        summary,samples=analyze(root)
        summaries.extend(summary)
        series.extend(samples)
        pins[root.name]={p:sha(root/p) for p in ('host-only.csv','display.csv','fsr.exe','flip-meter.txt','variant.txt')}
    dest.mkdir(exist_ok=True,parents=True)
    write(dest/'blocks.csv',summaries)
    write(dest/'intervals.csv',series)
    (dest/'pins.json').write_text(json.dumps(pins,indent=2))
    chart_data=[dict(r,cpu=[],display=[]) for r in summaries]
    lookup={(r['run'],r['block']):r for r in chart_data}
    for s in series:
        block=lookup[s['run'],s['block']]
        block['cpu'].append(s['cpu_ms'])
        block['display'].append(s['display_ms'])
    template=Path(__file__).with_name('p4_view.html').read_text(encoding='utf-8')
    payload=json.dumps(chart_data,separators=(',',':')).replace('<','\\u003c')
    (dest/'index.html').write_text(template.replace('/*BLOCKS*/[]',payload),encoding='utf-8')
    for run,mode in dict.fromkeys((r['run'],r['mode']) for r in summaries):
        group=[r for r in summaries if r['run']==run and r['mode']==mode]
        print(run,mode,*[round(mean(r[k] for r in group),4)
                         for k in ('mean','cpu_jitter','jitter','p99','worst')])


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('out',type=Path)
    p.add_argument('captures',type=Path,nargs='+')
    a=p.parse_args()
    report(a.captures,a.out)
