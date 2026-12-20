"""Recheck each E95 extent and derive the complete phase and percentile tables."""
import json
import re
from statistics import mean

from acceptance import validate_case
from evidence import dump
from matrix import cases
from replay import PINS, check_route, check_schedule, compare, digest, metrics, require, rows, stats
from v2_final import DEST, FINAL, HOST, OUT, V6


def breakdown(data,n,record):
    rate,=[int(r[1]) for r in data if r and r[0]=='rate']
    ticks=[list(map(int,r[1:])) for r in data if r and r[0]=='ticks'][64:]
    parts=['draw',*(f'phase{i}' for i in range(1,n)),'gaps','join']
    values={k:[] for k in parts}
    for frame,*t in ticks:
        require(len(t)==2*n+1 and t==sorted(t),frame)
        spans=[(b-a)*1000/rate for a,b in zip(t,t[1:])]
        for k,v in zip(parts,(*spans[::2],sum(spans[1:-1:2]),spans[-1])):
            values[k].append(v)
    summary={k:stats(v) for k,v in values.items()}
    require(abs(sum(v['mean'] for v in summary.values())-record['batch']['mean'])<1e-8 and
            abs(sum(summary[k]['mean'] for k in parts[1:-2])-record['fg']['mean'])<1e-8,'unaccounted time')
    frame,*t=max(ticks,key=lambda r:r[-1]-r[1])
    intervals=['draw']
    for i in range(1,n):
        intervals.extend((f'gap{i}',f'phase{i}'))
    intervals.append('join')
    slow=dict(frame=frame,batch=(t[-1]-t[0])*1000/rate)
    slow.update({k:(b-a)*1000/rate for k,a,b in zip(intervals,t,t[1:])})
    return summary,slow


def report():
    details=[]
    overview=[]
    worst=[]
    release=digest(FINAL)
    for key,size,n,fmt,flags in cases():
        if not key[0].isdigit():
            continue
        folder=OUT/'E95-extents'/key
        source=OUT/'E95-matrix'/key
        cfg=json.loads((folder/'pins.json').read_bytes())
        original=json.loads((source/'pins.json').read_bytes())
        require(cfg==dict(original,loads=['idle'],samples=192,verified_pins=digest(source/'pins.json'))
                and cfg['plugins']==dict(A=V6,B=release,U=PINS['master.dll']) and cfg['host']==HOST
                and (cfg['dimensions'],cfg['n'],cfg['fmt'],cfg['flags'])==(size,n,fmt,flags)
                and cfg['verify']==8 and not cfg['profile'] and not original['loads'],key)
        check=validate_case(folder,release)
        require(check==validate_case(source,release) and check['records']==12*(n+3),key)
        raw=json.loads((folder/'runs.json').read_bytes())
        require(compare(raw)==json.loads((folder/'summary.json').read_bytes()) and len(raw)==12,key)
        for rec in raw:
            path=folder/'idle-{index:02}-{arm}.csv'.format(**rec)
            data=rows(path)
            check_schedule(data,'idle')
            log=path.with_suffix('.log').read_text(errors='replace')
            check_route(data,log,n)
            paths='|'.join(sorted(set(re.findall(r' path=([^ ]+) replay=',log))))
            m=metrics(data,n,192)
            require(paths and paths==check['paths'] and rec['load']=='idle' and rec['raw']==digest(path)
                    and all(rec[k]==v for k,v in m.items()),path)
            parts,slow=breakdown(data,n,rec)
            rec.update(parts)
            worst.append(dict(case=key,n=n,arm=rec['arm'],index=rec['index'],**slow,raw=rec['raw']))
        summary=dict(case=key,n=n,path=check['paths'])
        for field,value in raw[0].items():
            if not isinstance(value,dict):
                continue
            for stat in ('mean','median','p95','p99'):
                seq=[r[field][stat] for r in raw]
                noise=max(abs(seq[0]-seq[1]),abs(seq[2]-seq[3]))
                ds=[seq[i]-seq[j] for i,j in ((4,5),(7,6),(9,8),(10,11))]
                a,b=[mean(r[field][stat] for r in raw[4:] if r['arm']==arm) for arm in 'AB']
                require(abs(a-b-mean(ds))<1e-8,key)
                details.append(dict(case=key,n=n,metric=field+'_'+stat,A=a,B=b,noise=noise,
                                    d1=ds[0],d2=ds[1],d3=ds[2],d4=ds[3],saved=mean(ds),
                                    verdict='gain' if min(ds)>noise else 'loss' if max(ds)<-noise else 'uncertain'))
                if field in ('fg','batch') and stat in ('mean','p95'):
                    summary.update({f'{field}_{stat}_{label}':round(v,6) for label,v in [('A',a),('B',b)]})
        overview.append(summary)
    require(len(overview)==23 and len(worst)==276,'incomplete extents')
    for name,records in [('extent-stats',details),('extent-worst',worst),('sizes',overview)]:
        dump(DEST/(name+'.csv'),records)
    print(len(overview),'configurations,',len(worst),'processes,',len(details),'comparisons')


if __name__=='__main__':
    report()
