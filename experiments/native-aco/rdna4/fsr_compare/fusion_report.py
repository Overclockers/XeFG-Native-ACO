"""Recompute fusion measurements from the independent verify and time processes."""
import argparse
import json
import math
import statistics as st
from pathlib import Path
from fusion import ARMS, arms, check_group, order
from run import require, rows, sha, check_route, check_schedule, metrics, images
from report import write


def analyze(folder, dest):
    cfg=json.loads((folder/'config.json').read_text())
    route=cfg.get('route','legacy')
    require((folder/'variant.txt').read_text()==('fusion' if route=='legacy' else route),'route mismatch')
    pins=json.loads((folder/'pins.json').read_text())
    require(all(sha(folder/k)==h for k,h in pins.items()),'assets changed')
    entries=[json.loads(line) for line in (folder/'index.jsonl').read_text().splitlines()]
    index={r['key']:r['sha256'] for r in entries}
    require(len(entries)==len(index),'duplicate records')
    manifests,phases,frames,times,summary=[],[],[],[],[]

    def read(key,arm,n,scene,quality):
        path=folder/(key+'.csv')
        require(sha(path)==index.pop(key),key)
        data=rows(path)
        backend,anchor=ARMS[arm]
        require(['fusion',str(int(anchor)),str(int(backend=='dual'))] in data,key)
        require(['experiment',str(int(anchor)),str(int(quality))] in data,key)
        require(['scene',scene] in data,key)
        expected=['config','3840','2160','2560','1440',str(n),*['0']*5,str(int(quality)),*['0']*4]
        require([r for r in data if r[0]=='config']==[expected],key)
        check_schedule(data,'idle',n)
        if backend in ('fsr','dual'):
            require(['active','f600000001000002','4.0.2'] in data,key)
        if backend in ('xe','dual'):
            check_route(data,path.with_suffix('.log').read_text(errors='replace'),2 if anchor else n)
        manifests.append(dict(key=key,sha256=sha(path)))
        return data

    for n in cfg['multipliers']:
        for scene in cfg['scenes']:
            count=cfg['verify']
            check_group(folder,n,scene,count,route)
            for arm in arms(n,route):
                data=read(f'{n}-{scene}-{arm}',arm,n,scene,True)
                img=images(data,n,count,False)
                ref={(int(f),int(k)):h for _,f,k,h in (s for s in data if s[0]=='reference')}
                checks=[list(map(int,s[1:])) for s in data if s[0]=='quality']
                require([(s[0],s[1]) for s in checks]==[(f,k) for f in range(64,64+count) for k in range(1,n+1)],'quality order')
                for f,k,sse,channels,p99,delta,hud in checks:
                    require(channels==3840*2160*3 and (k<n or (sse==0 and img['pix',f,k-1]==img['input',f,0])),'real frame')
                    frames.append(dict(n=n,scene=scene,arm=arm,f=f,k=k,sse=sse,channels=channels,p99=p99,
                                       delta_p95=delta,hud_channels=hud,output=img['pix',f,k-1],
                                       reference=ref[f,k] if k<n else img['input',f,0]))
                for k in range(1,n+1):
                    a=[s for s in checks if s[1]==k]
                    mse=sum(s[2] for s in a)/sum(s[3] for s in a)
                    phases.append(dict(n=n,scene=scene,arm=arm,k=k,pairs=count,
                                       psnr_db=round(10*math.log10(1023**2/mse),5) if mse else '',
                                       mean_p99=st.mean(s[4] for s in a),mean_delta_p95=st.mean(s[5] for s in a),
                                       mean_hud_channels=st.mean(s[6] for s in a)))
        for i,sequence in enumerate(order(n,route)):
            for j,arm in enumerate(sequence):
                data=read(f'{n}-time-{i}-{arm}',arm,n,'walk',False)
                require(not any(r[0] in ('input','pix','quality','reference') for r in data),'readback contaminates timing')
                m=metrics(data,n,cfg['samples'])
                times.append(dict(n=n,arm=arm,round=i,position=j,samples=cfg['samples'],fg_ms=m['fg']['mean'],
                                  fg_p95=m['fg']['p95'],fg_p99=m['fg']['p99'],first_ms=m['first']['mean'],
                                  batch_ms=m['batch']['mean'],batch_p95=m['batch']['p95'],cpu_ms=m['cpu']['mean']))
        for arm in arms(n,route):
            samples=[r for r in times if r['n']==n and r['arm']==arm]
            group=[r for r in frames if r['n']==n and r['arm']==arm and r['k']<n]
            full={(r['scene'],r['k']):r['psnr_db'] for r in phases if r['n']==n and r['arm']=='full' and r['k']<n}
            diffs=[(round(r['psnr_db']-full[r['scene'],r['k']],5),r['scene'],r['k'])
                   for r in phases if full and r['n']==n and r['arm']==arm and r['k']<n]
            worst=min(diffs,default=('','',''))
            fields=('fg_ms','fg_p95','fg_p99','first_ms','batch_ms','batch_p95','cpu_ms')
            avg={k:round(st.mean(r[k] for r in samples),6) for k in fields}
            summary.append(dict(n=n,arm=arm,**avg,psnr_db=round(10*math.log10(1023**2*sum(r['channels'] for r in group)/sum(r['sse'] for r in group)),5),
                                worst_delta_db=worst[0],scene=worst[1],phase=worst[2]))
    require(not index,'extra runs')
    dest.mkdir(parents=True,exist_ok=False)
    for name,r in [('summary',summary),('runs',times),('phases',phases),('scores',frames),('manifest',manifests)]:
        write(dest/(name+'.csv'),r)
    for name in ('config.json','pins.json'):
        (dest/name).write_bytes((folder/name).read_bytes())


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('folder',type=Path)
    p.add_argument('out',type=Path)
    args=p.parse_args()
    analyze(args.folder,args.out)
