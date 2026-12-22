"""Second-stage replay. Validate known destinations, HUD-less masks and Present pacing."""
import argparse
import json
from pathlib import Path
import statistics as st
from field_report import score, verify_assets
from p3_run import cases, SAMPLES
from report import write
from run import images, launch, metrics, require, rows, sha, stage

PAIR = ('direct','ownership','ownership','direct')


def collect(root):
    stage(root/'paced',root/'ownership')
    for size,n,scene,_ in cases():
        key=f'{size}-{n}-{scene}'
        launch(root/'ownership',key,'fsr',size,'idle',8,True,scene,n,True,True)
        if size=='4k' and n in (4,6):
            launch(root/'clean',key,'fsr',size,'idle',8,True,scene,n,True,True,clean=True)
    for n in (4,6,3,5):
        for i,arm in enumerate(PAIR):
            launch(root/arm,f'pair-{n}-{i}','fsr','4k','idle',SAMPLES,False,'walk',n,True)


def pace(root,window):
    for n,fps in ((4,144),(4,153),(6,144)):
        launch(root/'ownership',f'pace-{n}-{fps}','fsr','4k','idle',96,False,'walk',n,True,
               present_fps=fps,window=window)


def analyze(root,dest):
    owned=root/'ownership'
    pins={d:verify_assets(root/d) for d in ('ownership','direct','clean','runs/fields','runs/fused')}
    require(pins['ownership']['variant.txt']==sha(root/'paced'/'variant.txt') and
            (owned/'variant.txt').read_text()=='owned','owned mode')
    comparison, timing, cadence=[],[],[]
    for size,n,scene,_ in cases():
        key=f'{size}-{n}-{scene}.csv'
        ref=rows(root/'runs/fields'/key)
        base=images(ref,n,8,False)
        fused=images(rows(root/'runs/fused'/key),n,8,False)
        for arm in ('ownership','clean'):
            if arm=='clean' and (size!='4k' or n not in (4,6)):
                continue
            path=root/arm/key
            data=rows(path)
            img=images(data,n,8,arm=='clean')
            require(all(img[k]==v for k,v in base.items() if k[0]=='input'), 'changed input')
            require([r for r in data if r[0]=='reference']==[r for r in ref if r[0]=='reference'],
                    'changed reference')
            if arm=='ownership':
                require(img==fused,('owned/fused mismatch',key))
            def offcenter(records):
                result=[dict(sse=int(r[3]),channels=int(r[4]),hud=int(r[7])) for r in records
                        if r[0]=='quality' and int(r[2])!=n and int(r[2])*2!=n]
                require(len(result)==8*(n-1-int(n%2==0)), 'off-center coverage')
                return result
            for f in range(64,72):
                require(img['pix',f,n-1]==base['input',f,0], 'real output changed')
                if n%2==0:
                    require(img['pix',f,n//2-1]==base['pix',f,n//2-1], 'midpoint changed')
            old,new=offcenter(ref),offcenter(data)
            comparison.append(dict(size=size,n=n,scene=scene,arm=arm,baseline_db=score(old),db=score(new),
                baseline_hud=sum(x['hud'] for x in old),hud=sum(x['hud'] for x in new),sha256=sha(path)))
    for n in (3,4,5,6):
        for i,arm in enumerate(PAIR):
            path=root/arm/f'pair-{n}-{i}.csv'
            data=rows(path)
            require(not any(r[0] in ('present','quality','pix') for r in data),'polluted timing')
            m=metrics(data,n,SAMPLES)
            timing.append(dict(n=n,arm=arm,i=i,ms=m['fg']['mean'],first=m['first']['mean'],
                               p95=m['fg']['p95'],sha256=sha(path)))
    for n,fps in ((4,144),(4,153),(6,144)):
        path=owned/f'pace-{n}-{fps}.csv'
        data=rows(path)
        mode,=[r for r in data if r[0]=='presentMode']
        require(int(mode[2])==fps and int(mode[3])>0,'timer')
        ticks=[list(map(int,r[1:])) for r in data if r[0]=='present']
        require([(r[0],r[1]) for r in ticks]==[(f,k) for f in range(64,160) for k in range(1,n+1)],
                'presentation order')
        require(all(t<=a<=b and status==0 for _,_,t,a,b,_,status in ticks),'Present failed or early')
        periods=[(b[3]-a[3])*1000/int(mode[3]) for a,b in zip(ticks,ticks[1:])]
        require(min(periods)>0,'reordered deadlines')
        cadence.append(dict(n=n,fps=fps,mode=mode[1],count=len(ticks),mean_ms=st.mean(periods),
                            p99_ms=st.quantiles(periods,n=100)[98],max_ms=max(periods),
                            rebases=sum(r[5] for r in ticks),sha256=sha(path)))
    dest.mkdir(parents=True,exist_ok=True)
    for name,data in [('extra',comparison),('paired',timing),('present',cadence)]:
        write(dest/(name+'.csv'),data)
    (dest/'extra-pins.json').write_text(json.dumps(pins,indent=2))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('root',type=Path)
    p.add_argument('dest',type=Path)
    p.add_argument('--collect',action='store_true')
    p.add_argument('--pace',action='store_true')
    p.add_argument('--window',action='store_true',help='Show the test window during the pacing run')
    a=p.parse_args()
    if a.collect:
        collect(a.root.resolve())
    if a.pace:
        pace(a.root.resolve(),a.window)
    analyze(a.root.resolve(),a.dest)
