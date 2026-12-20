"""Recalculate adoption verdicts from primary crossover files. Never add savings."""
from pathlib import Path
import json
from statistics import mean
from v2_confirm import decision, read, FULL
from v2_e70 import plugin, verify, require, digest, OUT
from evidence import HERE, dump
from replay import compare

CASES='E69 E73 E74 E75 E77 E78 E79a E79b E80a E80b E82 E83 E85 E88 E92c E93a E93b E93c E93d'.split()
DEST=HERE.parent/'results/gfx1201/v2/E94'


def result(case,stage,name):
    folder=OUT/name
    pins=json.loads((folder/'pins.json').read_bytes())
    candidate=plugin('E70B' if case=='E69' else case+'R')
    require(pins['plugins']['B']==digest(candidate) and pins['plugins']['A']==digest(plugin('E70R3'))
            and not pins['profile'] and pins['samples']==(192 if stage=='screen' else 480),name)
    require(verify(candidate,False)['case']==case,'wrong release')
    summary=read(name)
    require(summary==compare(json.loads((folder/'runs.json').read_bytes())),name)
    rows=[]
    for load,s in summary.items():
        fg=s['fg_mean']
        diffs=fg['saved']
        rows.append(dict(case=case,stage=stage,run=name,load=load,fg=fg['mean'],noise=fg['control'],
                         abba=mean(diffs[:2]),baab=mean(diffs[2:]),fg_stable=fg['repeatable_gain'],
                         batch=s['batch_mean']['mean'],batch_stable=s['batch_mean']['repeatable_gain'],
                         losses=' '.join(k for k,v in s.items() if v['repeatable_loss'])))
    return rows,summary


def collect(cases):
    tables=[]
    results=[]
    for case in cases:
        rows,screen=result(case,'screen','E70-settled' if case=='E69' else case+'-screen')
        tables+=rows
        status=decision(screen)
        stages=['screen']
        if case=='E88':
            status='offline-only'
        elif status=='confirm':
            rows,full=result(case,'confirm',case+'-confirm')
            tables+=rows
            stages.append('confirm')
            require(set(full)==set(FULL),'missing primary load')
            todo=[k for k in FULL if not full[k]['fg_mean']['repeatable_gain']]
            if decision(full)=='regression':
                status='regression'
            else:
                if todo:
                    rows,repeat=result(case,'repeat',case+'-repeat')
                    require(set(repeat)==set(todo),'unresolved loads only')
                    tables+=rows
                    stages.append('repeat')
                    full.update(repeat)
                status='regression' if decision(full)=='regression' else (
                    'needs-audit' if all(s['fg_mean']['repeatable_gain'] for s in full.values()) else 'uncertain')
        results.append(dict(case=case,stages=' '.join(stages),status=status))
        print(case,status,flush=True)
    DEST.mkdir(exist_ok=True,parents=True)
    dump(DEST/'crossover.csv',tables)
    dump(DEST/'decisions.csv',results)
    return [r['case'] for r in results if r['status']=='needs-audit']


if __name__=='__main__':
    if candidates:=collect(CASES):
        raise SystemExit('Further acceptance required for '+', '.join(candidates))
