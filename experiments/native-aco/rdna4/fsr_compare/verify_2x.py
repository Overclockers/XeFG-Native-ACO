"""Recompute the three-arm 2x comparison, including the paired deltas and image checks."""
import argparse
import csv
import json
from collections import defaultdict
from pathlib import Path
from statistics import mean

from compare_2x import ARMS, ORDER
from run import SIZES, check_off, check_route, check_schedule, images, metrics, require, rows, sha
from report import write


def verify(root):
    def folder(b):
        return root/('off' if b=='off' else 'on')

    def validate(b, size, name, load):
        path=folder(b)/(name+'.csv')
        data=rows(path)
        require(['scene','walk'] in data and any(r[:6]==['config',*map(str,SIZES[size]),'2'] for r in data),name)
        check_schedule(data,load,2)
        if b=='fsr':
            require(['active','f600000001000002','4.0.2'] in data,name)
        else:
            log=path.with_suffix('.log').read_text(errors='replace')
            if b=='off':
                check_off(data,log)
            else:
                require(['DedicatedAco','1'] in data,name)
                check_route(data,log,2)
        return data,sha(path)

    pins={}
    for variant in ('on','off'):
        folder_path=root/variant
        pins[variant]=json.loads((folder_path/'pins.json').read_text())
        for k,h in pins[variant].items():
            require(sha(folder_path/k)==h,k)
    ini='OptiScaler.ini'
    require({k for k,h in pins['on'].items() if pins['off'][k]!=h}=={ini},'asset mismatch')
    require((root/'on'/ini).read_bytes().replace(b'DedicatedAco=1',b'DedicatedAco=0')==
            (root/'off'/ini).read_bytes(),'config mismatch')
    with (root/'runs.csv').open() as f:
        runs=list(csv.DictReader(f))
    measurements=defaultdict(dict)
    for row in runs:
        size,load,b=row['size'],row['load'],row['arm']
        triplet,position=int(row['triplet']),int(row['position'])
        key=f'{size}-{load}-{triplet}-{position}-{b}'
        require(b==ORDER[triplet][position],key)
        data,h=validate(b,size,key,load)
        require(h==row['sha256'] and not any(r[0] in ('pix','input') for r in data),key)
        r=metrics(data,2,int(row['samples']))
        values=dict(fg_ms=r['fg']['mean'],fg_p95=r['fg']['p95'],fg_p99=r['fg']['p99'],
                    batch_ms=r['batch']['mean'],batch_p95=r['batch']['p95'],cpu_ms=r['cpu']['mean'])
        require(all(float(row[k])==v for k,v in values.items()),key)
        group=measurements[size,load]
        require((triplet,b) not in group,key)
        group[triplet,b]=values
    summary=[]
    pairs=[]
    inputs=[]
    for size in sorted({k[0] for k in measurements}):
        frames={}
        for b in ARMS:
            data,h=validate(b,size,f'{size}-verify-{b}','idle')
            frames[b]=images(data,2,8,False)
            for f in [*range(4),*range(64,72)]:
                require(frames[b]['pix',f,1]==frames[b]['input',f,0],(b,f))
            inputs.append(dict(size=size,arm=b,sha256=h,inputs=36,real_copies=12,
                               changed_vs_off=sum(frames[b]['pix',f,0]!=frames['off']['pix',f,0]
                                                  for f in [*range(4),*range(64,72)])))
        require(all(len({frames[b][k] for b in ARMS})==1 for k in frames['off'] if k[0]=='input'),size)
    for (size,load),group in measurements.items():
        require(len(group)==len(ARMS)*len(ORDER),'incomplete crossover')
        for b in ARMS:
            avg={k:round(mean(group[i,b][k] for i in range(len(ORDER))),6) for k in group[0,b]}
            summary.append(dict(size=size,load=load,arm=b,**avg))
        for i in range(len(ORDER)):
            diff={k:round(group[i,'off'][k]-group[i,'fsr'][k],6) for k in group[0,'off']}
            pairs.append(dict(size=size,load=load,triplet=i,**diff))
    require(summary,'missing measurements')
    return dict(summary=summary,off_minus_fsr=pairs,images=inputs,runs=runs)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('root',type=Path)
    p.add_argument('out',type=Path)
    args=p.parse_args()
    result=verify(args.root)
    args.out.mkdir(parents=True,exist_ok=False)
    for name,records in result.items():
        write(args.out/(name+'.csv'),records)
