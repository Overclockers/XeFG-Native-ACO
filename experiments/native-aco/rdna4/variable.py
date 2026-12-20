"""Re-evaluate every 40-position segment of the two variable-load crossovers."""
import argparse
import json
from pathlib import Path
from statistics import mean

from evidence import dump, verify
from replay import check_route, check_schedule, compare, digest, metrics, require, rows


def segments(folder, n=4, *, detailed=False):
    cfg=json.loads((folder/'pins.json').read_bytes())
    require(cfg['scene']=='traverse' and cfg['samples']==480 and cfg['n']==n and
            cfg['loads']==['variable'] and not cfg['profile'],folder)
    verify(folder,cfg)
    schedule=[3,5,9,6,4,10,14,8,5,4,7,3]
    groups=[[] for _ in schedule]
    for run in json.loads((folder/'runs.json').read_bytes()):
        csv=folder/'{load}-{index:02}-{arm}.csv'.format(**run)
        require(run['load']=='variable' and run['raw']==digest(csv),csv)
        raw=rows(csv)
        check_route(raw,csv.with_suffix('.log').read_text(errors='replace'),n)
        check_schedule(raw,'variable',n)
        require(['scene','traverse'] in raw and
                [r for r in raw if r[0]=='views']==[
                    ['views',str(f),str(schedule[f%480//40])] for f in range(544)],csv)
        for i,group in enumerate(groups):
            group.append(dict(run,**metrics(raw,n,480,window=i)))
        for key in ('fg','batch','first'):
            require(abs(mean(g[-1][key]['mean'] for g in groups)-run[key]['mean'])<1e-9,csv)
    result=[]
    for i,group in enumerate(groups):
        report=compare(group)['variable']
        record=dict(trial=folder.name,position=i*40,views=schedule[i])
        for key,value in report.items():
            if detailed:
                metric,stat=key.split('_')
                for arm in 'AB':
                    record[key+'_'+arm]=round(mean(r[metric][stat] for r in group[4:] if r['arm']==arm),6)
            record[key+'_saved']=round(value['mean'],6)
            record[key+'_noise']=round(value['control'],6)
            record[key+'_verdict']='gain' if value['repeatable_gain'] else 'loss' if value['repeatable_loss'] else '?'
        result.append(record)
    return (cfg['plugins'],cfg['host'],cfg['inputs'],cfg['dimensions']),result


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('runs',type=Path,nargs=2)
    p.add_argument('--out',type=Path,required=True)
    a=p.parse_args()
    (first,x),(second,y)=map(segments,a.runs)
    require(first==second and a.runs[0].resolve()!=a.runs[1].resolve(),'different configuration or duplicate run')
    dump(a.out,x+y)
