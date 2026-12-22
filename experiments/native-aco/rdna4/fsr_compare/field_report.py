"""Audit the raw GPU captures and re-compute image errors and GPU timestamp statistics."""
import argparse
import json
import math
import statistics as st
from pathlib import Path
from field_run import CASES, ARMS
from probe_run import CORE, PIN, FIELDS
from run import require, rows, sha, images, check_route, metrics, check_schedule
from report import write


def verify_assets(folder):
    pins=json.loads((folder/'pins.json').read_text())
    require(pins[CORE]==PIN and all(sha(folder/k)==v for k,v in pins.items()),folder)
    return pins


def probe_stats(root):
    import numpy as np
    from probe_math import load, positions, candidates, reconstruct, rgb
    stats,manifest=[],[]
    for n,size in [(6,'4k'),(2,'4k'),(2,'qhd')]:
        for scene in CASES:
            case=root/f'{n}-{size}-{scene}'
            digests=json.loads((case/'verified.json').read_text())
            required=set(FIELDS)|{f'{k}{j}.r10' for k in ('reference','output') for j in range(1,n) if n==6}
            require(set(digests)==required,'incomplete digest list')
            for i in range(3):
                folder=case/str(i)
                verify_assets(folder)
                log=rows(folder/'check.csv')
                require(['active','f600000001000002','4.0.2'] in log and ['scene',scene] in log,case)
                img=images(log,n,8,False)
                record=[r for r in log if r[0] in ('pix','input','quality','reference')]
                if not i:
                    control=record
                    continue
                require(record==control,'probe changed output')
                for k,v in digests.items():
                    require(sha(folder/(k if k.endswith('.r10') else k+'.bin'))==v,(case,k))
                require(img['input',64,0]==digests['previous'] and img['input',65,0]==digests['current'],case)
                if n==2:
                    require(img['pix',65,0]==digests['native'],case)
                else:
                    for k in range(1,6):
                        require(['reference','65',str(k),digests[f'reference{k}.r10']] in log and
                                img['pix',65,k-1]==digests[f'output{k}.r10'],case)
            manifest.append(dict(case=case.name,**{k:digests[k] for k in FIELDS}))
            d=load(case/'1')
            mask=d['weights'].astype('f')
            sums=mask[:,:,:5].sum(2)
            require(np.isfinite(mask).all() and mask.min()>=0 and mask.max()<=1 and
                    not mask[:,:,5].any() and np.max(np.abs(sums-1))<.002,case)
            xy=positions(d)
            b,w=candidates(d,xy)
            t=rgb(d['native'][xy[:,1],xy[:,0]])
            err=np.abs(reconstruct(b,w)-t)
            def mae(pred):
                return round(float(np.mean(np.abs(pred-t))),4)
            shape=lambda k:'x'.join(map(str,d[k].shape[1::-1]))
            stats.append(dict(case=case.name,flow=shape('forward'),splat=shape('splat0'),mask=shape('weights'),
                              min_sum=round(float(sums.min()),7),max_sum=round(float(sums.max()),7),
                              max_pad=float(mask[:,:,5].max()),sample_pixels=len(xy),
                              mae=mae(reconstruct(b,w)),p99=round(float(np.percentile(err,99)),2),
                              uniform_mae=mae(np.rint(b.mean(1))),
                              swapped_flow_mae=mae(reconstruct(b[:,[0,1,3,2,4]],w)),
                              swapped_game_mae=mae(reconstruct(b[:,[1,0,2,3,4]],w))))
    return stats,manifest


def score(seq):
    return round(10*math.log10(1023**2*sum(r['channels'] for r in seq)/sum(r['sse'] for r in seq)),5)


def analyze(root,probe,out):
    checks,manifest=probe_stats(probe)
    raw=[json.loads(x) for x in (root/'index.jsonl').read_text().splitlines()]
    index={(r['arm'],r['key']):r['sha256'] for r in raw}
    require(len(index)==len(raw)==28,'run count')
    timings,frames,phases,summary=[],[],[],[]
    pins={k:verify_assets(root/k) for k in ARMS}
    require(pins['fixed']==pins['shift'],'different fields build')
    def read(arm,key,scene):
        f=root/arm/(key+'.csv')
        require(sha(f)==index.pop((arm,key)),key)
        log=rows(f)
        quality=key in CASES
        require(['experiment',str(int(arm!='full')),str(int(quality))] in log and ['scene',scene] in log,arm)
        require(['config','3840','2160','2560','1440','6',*['0']*5,str(int(quality)),*['0']*4] in log,arm)
        check_schedule(log,'idle',6)
        if arm=='full':
            check_route(log,f.with_suffix('.log').read_text(errors='replace'),6)
        else:
            require(['active','f600000001000002','4.0.2'] in log,arm)
        if arm in ('fixed','shift'):
            require(['fields',str(int(arm=='shift'))] in log and ['synthesis','191','480','270','1'] in log,arm)
        return log
    for scene in CASES:
        target=probe/f'6-4k-{scene}'
        baseline=rows(target/'0/check.csv')
        native=json.loads((target/'verified.json').read_text())['native']
        for arm in ARMS:
            log=read(arm,scene,scene)
            img=images(log,6,8,False)
            def inputs(data):
                return [r for r in data if r[0] in ('input','reference')]
            require(inputs(log)==inputs(baseline),'input or reference mismatch')
            if arm=='hybrid':
                require(img==images(baseline,6,8,False),'hybrid changed')
            if arm in ('fixed','shift'):
                require(img['pix',65,2]==native,'native midpoint mismatch')
                midpoint=[img['pix',f,2] for f in range(64,72)]
                if arm=='fixed':
                    fixed=midpoint
                else:
                    require(fixed==midpoint,'centre changed')
            values=[list(map(int,r[1:])) for r in log if r[0]=='quality']
            require([(r[0],r[1]) for r in values]==[(f,k) for f in range(64,72) for k in range(1,7)],'quality coverage')
            for f,k,sse,channels,p99,delta,hud in values:
                require(channels==3840*2160*3 and (k!=6 or sse==0 and img['pix',f,5]==img['input',f,0]),'boundary')
                frames.append(dict(scene=scene,arm=arm,f=f,k=k,sse=sse,channels=channels,p99=p99,delta=delta,hud=hud,
                                   output=img['pix',f,k-1]))
            for k in range(1,7):
                batch=[r for r in frames if r['scene']==scene and r['arm']==arm and r['k']==k]
                phases.append(dict(scene=scene,arm=arm,k=k,psnr=score(batch) if k<6 else '',
                                   avg_p99=st.mean(r['p99'] for r in batch),avg_delta_p95=st.mean(r['delta'] for r in batch),
                                   avg_hud_errors=st.mean(r['hud'] for r in batch)))
    for i in range(4):
        for pos,arm in enumerate(ARMS[i:]+ARMS[:i]):
            log=read(arm,f'time{i}','walk')
            require(not any(r[0] in ('pix','input','reference','quality') for r in log),'readback in timing')
            m=metrics(log,6,192)
            timings.append(dict(arm=arm,round=i,position=pos,fg=m['fg']['mean'],first=m['first']['mean'],
                                p95=m['fg']['p95'],batch=m['batch']['mean'],cpu=m['cpu']['mean']))
    require(not index,'extra measurements')
    for arm in ARMS:
        items=[r for r in frames if r['arm']==arm and r['k']!=6]
        timing={k:round(st.mean(r[k] for r in timings if r['arm']==arm),6) for k in ('fg','first','p95','batch','cpu')}
        by_scene={s:score([r for r in items if r['scene']==s]) for s in CASES}
        summary.append(dict(arm=arm,**timing,psnr=score(items),off_center=score([r for r in items if r['k']!=3]),**by_scene))
    out.mkdir(parents=True,exist_ok=False)
    for name,data in [('probe',checks),('fields',manifest),('raw',raw),('runs',timings),('scores',frames),
                      ('phases',phases),('summary',summary)]:
        write(out/(name+'.csv'),data)
    (out/'pins.json').write_text(json.dumps(pins,indent=2))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('runs','probe','out'):
        p.add_argument(name,type=Path)
    args=p.parse_args()
    analyze(args.runs,args.probe,args.out)
