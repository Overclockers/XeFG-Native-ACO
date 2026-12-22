"""Recompute paired mean timings and full-frame phase errors from unmodified host CSVs."""
from collections import defaultdict
import csv
import json
import math
from pathlib import Path
import statistics
import argparse

from run import rows, require, sha, metrics, images, check_schedule, check_route, ORDER
from multi import ARMS, ORDER as TRIPLETS


def write(path, records):
    with path.open('w', newline='') as f:
        out = csv.DictWriter(f,fieldnames=list(records[0]))
        out.writeheader()
        out.writerows(records)


def check_inputs(folder, label):
    """Revalidate the uninstrumented render settings in a dedicated readback run."""
    controls = {}
    checks = []
    for path in sorted(folder.glob('*-verify-*.csv')):
        case, arm = path.stem.split('-verify-')
        n = 2 if label == 'native' else int(case)
        data = rows(path)
        count = sum(r[0]=='ticks' for r in data)-64
        img = images(data,n,count,False)
        for f in [*range(4),*range(64,64+count)]:
            require(img['pix',f,n-1] == img['input',f,0],path)
        inputs = {k:v for k,v in img.items() if k[0]=='input'}
        controls.setdefault(case,{})[arm] = inputs
        checks.append(dict(variant=label,case=case,arm=arm,hashes=len(inputs),raw_sha256=sha(path)))
    require(bool(controls), 'missing input validation')
    for case, group in controls.items():
        expected = {'xe','fsr'} if label=='native' else set(ARMS)
        require(set(group)==expected,case)
        require(all(v==next(iter(group.values())) for v in group.values()),case)
    return checks


def summarize(folder, label):
    pins=json.loads((folder/'pins.json').read_text())
    require(all(sha(folder/k)==h for k,h in pins.items()),'build changed')
    two=label=='native'
    if (folder/'variant.txt').exists() and not two:
        require((folder/'variant.txt').read_text()==label,'incorrect variant')
    times=defaultdict(list)
    manifest=[]
    order=ORDER if two else [list(ARMS)[j] for triple in TRIPLETS for j in triple]
    with (folder/('runs.csv' if two else 'multi.csv')).open() as file:
        for row in csv.DictReader(file):
            n=int(row.get('n',2))
            size=row.get('size','4k')
            arm=row['backend' if two else 'arm']
            i=int(row['run'])
            require(order[i]==arm,'unexpected crossover order')
            load=row['load']
            key=f'{size if two else n}-{load}-{i}-{arm}'
            path=folder/(key+'.csv')
            require(sha(path)==row['raw_sha256'],path)
            data=rows(path)
            check_schedule(data,load,n)
            if arm.startswith('fsr'):
                require(['active','f600000001000002','4.0.2'] in data,key)
            else:
                check_route(data,path.with_suffix('.log').read_text(errors='replace'),2 if arm=='xe-mid' else n)
            r=metrics(data,n,int(row['samples']))
            require(r['fg']['mean']==float(row['fg_ms']),key)
            result=dict(variant=label,size=size,n=n,load=load,arm=arm,run=i,samples=int(row['samples']),
                        fg_ms=r['fg']['mean'],fg_p95=r['fg']['p95'],fg_p99=r['fg']['p99'],
                        first_ms=r['first']['mean'],later_each_ms=r['later']['mean']/max(1,n-2),
                        batch_ms=r['batch']['mean'],batch_p95=r['batch']['p95'],cpu_ms=r['cpu']['mean'],
                        raw_sha256=row['raw_sha256'])
            times[size,n,load].append(result)
            manifest.append(result)
    summaries=[]
    for (size,n,load),group in times.items():
        require([r['run'] for r in group]==list(range(len(order))),'missing measurement')
        for arm in dict.fromkeys(order):
            results=[r for r in group if r['arm']==arm]
            avg={k:round(statistics.mean(r[k] for r in results),6)
                 for k in list(results[0])[7:-1]}
            summaries.append(dict(variant=label,size=size,n=n,load=load,arm=arm,
                                  processes=len(results),samples=results[0]['samples'],**avg))
    return summaries,manifest


def quality(folder,label):
    summary=[]
    records=[]
    controls={}
    for path in sorted(folder.glob('*-check-*.csv')):
        left,arm=path.stem.split('-check-')
        factor,scene=left.split('-')
        n=int(factor)
        data=rows(path)
        require(['experiment',str(int(arm!='full')),'1'] in data,path)
        scores=[list(map(int,r[1:])) for r in data if r[0]=='quality']
        count=len(scores)//n
        require(count>=8 and [(q[0],q[1]) for q in scores]==[(f,k) for f in range(64,64+count) for k in range(1,n+1)],path)
        img=images(data,n,count,False)
        ref={(int(f),int(k)):h for kind,f,k,h in (r for r in data if r[0]=='reference')}
        require(len(ref)==count*(n-1),path)
        inputs={k:v for k,v in img.items() if k[0]=='input'}
        key=(n,scene)
        controls.setdefault(key,{})[arm]=(inputs,ref,[img['pix',f,n//2-1] for f in range(64,64+count)])
        for f,k,sse,c,p99,delta,hud in scores:
            require(c==3840*2160*3 and (k<n or (sse==p99==0)),path)
            records.append(dict(variant=label,n=n,scene=scene,arm=arm,frame=f,k=k,sse=sse,channels=c,
                                p99=p99,delta_p95=delta,hud_changed_channels=hud,
                                output=img['pix',f,k-1],reference=ref.get((f,k),img['input',f,0])))
        for k in range(1,n+1):
            a=[s for s in scores if s[1]==k]
            ratio=sum(x[2] for x in a)/(1023**2*sum(x[3] for x in a))
            summary.append(dict(variant=label,n=n,scene=scene,arm=arm,k=k,pairs=count,
                                psnr_db=round(-10*math.log10(ratio),5) if ratio else '',
                                mean_p99=statistics.mean(x[4] for x in a),mean_delta_p95=statistics.mean(x[5] for x in a),
                                mean_hud_changed=statistics.mean(x[6] for x in a)))
    for key,arms in controls.items():
        require(set(arms)==set(ARMS),key)
        require(arms['full'][:2]==arms['xe-mid'][:2]==arms['fsr-mid'][:2],key)
        require(arms['full'][2]==arms['xe-mid'][2],('XeFG midpoints differ',key))
    return summary,records


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('out',type=Path)
    for key in ('native','base','refine','splat'):
        parser.add_argument('--'+key,type=Path)
    args=parser.parse_args()
    args.out.mkdir(parents=True,exist_ok=False)
    times,manifest,phases,raw,checks=[],[],[],[],[]
    refs={}
    for label,folder in vars(args).items():
        if label=='out' or not folder:
            continue
        t,m=summarize(folder,label)
        checks.extend(check_inputs(folder,label))
        times.extend(t)
        manifest.extend(m)
        (args.out/(label+'-pins.json')).write_bytes((folder/'pins.json').read_bytes())
        if label!='native':
            p,r=quality(folder,label)
            phases.extend(p)
            raw.extend(r)
            for item in r:
                k=tuple(item[key] for key in ('n','scene','frame','k'))
                require(refs.setdefault(k,item['reference'])==item['reference'],'reference changed between runs')
    for filename,records in [('timings',times),('runs',manifest),('phases',phases),('scores',raw),('inputs',checks)]:
        if records:
            write(args.out/(filename+'.csv'),records)


if __name__=='__main__':
    main()
