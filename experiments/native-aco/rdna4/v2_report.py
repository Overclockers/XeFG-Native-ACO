"""Recalculate crossover statistics and audited GPU stage costs from raw V2 runs."""
import argparse
import json
from statistics import mean

from candidate import OUT, digest
from evidence import dump, physical, verify, HERE
from profile_check import check
from replay import rows, metrics, check_schedule, check_route, require, compare
from traffic_evidence import read, phase_times, longest_batch
from queue_trace import analyze

HOST='ce16681782cbdc296105c96107650fa17e607e04ac081fabcfdb65eabd22b91a'
TRACE='54ae259b7a355532e6bbb0de472c7d3eee9c4c29688b92018767bf96a9f2f3e1'


def timing(folder,cfg,slowest):
    raw=[]
    for rec in read(folder/'runs.json'):
        name='{load}-{index:02}-{arm}'.format(**rec)
        path=folder/(name+'.csv')
        data=rows(path)
        check_schedule(data,rec['load'])
        check_route(data,path.with_suffix('.log').read_text(errors='replace'),4)
        require(digest(path)==rec['raw'] and all(rec[k]==v for k,v in
                metrics(data,4,cfg['samples']).items()),('changed measurement',name))
        slowest.append(longest_batch(data,rec,folder))
        raw.append(dict(rec,**phase_times(data,rec,cfg['samples'])))
    require(compare(raw)==read(folder/'summary.json') and
            [r['load'] for r in raw]==[k for k in cfg['loads'] for _ in range(12)],folder)
    for load in cfg['loads']:
        group=[r for r in raw if r['load']==load]
        for metric in ('fg','batch','first','later','cpu','submit','draw','phase1','phase2','phase3','gaps','join'):
            for stat in ('mean','median','p95','p99'):
                key=metric+'_'+stat
                series=[r[metric][stat] for r in group]
                noise=max(abs(series[0]-series[1]),abs(series[2]-series[3]))
                diff=[series[i]-series[j] for i,j in ((4,5),(7,6),(9,8),(10,11))]
                a,b=[mean(r[metric][stat] for r in group[4:] if r['arm']==arm) for arm in 'AB']
                require(abs(a-b-mean(diff))<1e-8,key)
                yield dict(run=folder.name,load=load,metric=key,A=a,B=b,noise=noise,
                           **{f'd{i+1}':d for i,d in enumerate(diff)},saved=mean(diff),
                           verdict='gain' if min(diff)>noise else 'loss' if max(diff)<-noise else 'uncertain')


def export(stage,names):
    dest=HERE.parent/'results/gfx1201/v2'/stage
    dest.mkdir(parents=True,exist_ok=True)
    index=[]
    table=[]
    slow=[]
    for name in names:
        folder=OUT/name
        cfg=read(folder/'pins.json')
        trace=cfg.get('queue_trace')
        require(cfg['host']==(TRACE if trace else HOST) and cfg['n']==4 and
                cfg['dimensions']==[3840,2160,2560,1440] and cfg['fmt']==24 and not cfg['flags'],name)
        rec=verify(folder,cfg)
        rec.update(pins=digest(folder/'pins.json'),scene=cfg['scene'],profile=cfg['profile'],
                   samples=cfg['samples'] if cfg['loads'] else 0,loads=' '.join(cfg['loads']))
        if cfg['profile']:
            require(not cfg['loads'] and cfg['paired'] in ('v2','v2capture','v2split'),name)
            expected=None if cfg['profile']=='tensors' else 'fused-785-pair'
            if cfg['paired']=='v2split':
                expected='replay=combined-dispatch-declined'
            report=check(folder,4,cfg['verify'],cfg['profile'],expected,paired=cfg['paired'],write=False)
            require(json.loads(json.dumps(report))==read(folder/'profile.json'),name)
            rec.update(phases=report['physical_phases'],tensors=report['intermediate_tensors'],
                       projections=len(report.get('projections',{}).get('records',[]))*4)
            if cfg['profile'] in ('physical','tensors'):
                dump(dest/(name+'-stages.csv'),physical(folder/'check-B.txt'))
        elif trace:
            trace_data=read(folder/'queues.json')
            require(set(trace_data)=={load+'-'+arm for load in cfg['loads'] for arm in 'AB'},name)
            for key,entry in trace_data.items():
                path=folder/(key+'.csv')
                require(entry==dict(raw=digest(path),**analyze(rows(path),cfg['samples'])),key)
            (dest/(name+'-queues.json')).write_text(json.dumps(trace_data,indent=2))
        elif cfg['loads']:
            table.extend(timing(folder,cfg,slow))
        index.append(rec)
    dump(dest/'runs.csv',index)
    if table:
        dump(dest/'timings.csv',table)
        dump(dest/'worst.csv',slow)
        for row in table:
            if row['metric'] in ('fg_mean','batch_mean'):
                print(*(row[k] for k in ('run','load','metric')),
                      *(round(row[k],5) for k in ('A','B','noise','saved')),row['verdict'])


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('stage')
    p.add_argument('names',nargs='+')
    export(**vars(p.parse_args()))
