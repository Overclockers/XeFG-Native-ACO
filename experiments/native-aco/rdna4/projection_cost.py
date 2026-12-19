"""Match reconstructed D surfaces to uninstrumented timings by animation position."""
import argparse
import json
from pathlib import Path
from statistics import correlation, mean

from evidence import dump, verify
from profile_check import projections
from replay import check_route, compare, digest, measurements, require, rows


def analyze(audit, release):
    a,b=[json.loads((f/'pins.json').read_bytes()) for f in (audit,release)]
    for key in ('host','inputs','dimensions','scene','flags','fmt','n','verify'):
        require(a[key]==b[key],key)
    require(a['profile']=='combined' and not b['profile'] and a['n']==4 and
            b['samples']==b['verify']==480 and a['paired']=='offsets','expected paired 4K 4x audit')
    require(verify(audit,a)['sha256']==verify(release,b)['sha256'],'readbacks differ')
    result=projections(audit,[(f,p) for f in range(64,544) for p in (1,2,3)])
    hits={(r['frame'],r['phase']):r['omitted'] for r in result['records']}
    frames=[dict(frame=f,position=f%480,
                 omitted=sum(hits[f,p] for p in (1,2,3)),
                 **{f'phase{p}':hits[f,p] for p in (1,2,3)}) for f in range(64,544)]
    rates=[r['omitted']/(3840*2160*3) for r in frames]
    runs=json.loads((release/'runs.json').read_bytes())
    require(set(compare(runs))=={'idle','light','heavy','async'},'incomplete crossover')
    for load in b['loads']:
        values=[]
        for run in runs:
            if run['load']!=load:
                continue
            path=release/'{load}-{index:02}-{arm}.csv'.format(**run)
            require(digest(path)==run['raw'],path)
            data=rows(path)
            check_route(data,path.with_suffix('.log').read_text(errors='replace'),4)
            values.append(measurements(data,4,480))
        for metric in ('fg','batch'):
            saved=[]
            for i,frame in enumerate(frames):
                v=[r[metric][i] for r in values]
                diff=mean(v[x]-v[y] for x,y in ((4,5),(7,6),(9,8),(10,11)))
                frame[f'{load}_{metric}_saved']=round(diff,7)
                saved.append(diff)
            by_rate=sorted(zip(rates,saved))
            print(load,metric,'Pearson r',round(correlation(rates,saved),4),'quartile mean saved (ms)',
                  [round(mean(x[1] for x in by_rate[i:i+120]),5) for i in range(0,480,120)])
    return frames


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('audit',type=Path)
    p.add_argument('release',type=Path)
    p.add_argument('--out',type=Path,required=True)
    args=p.parse_args()
    dump(args.out,analyze(args.audit,args.release))
