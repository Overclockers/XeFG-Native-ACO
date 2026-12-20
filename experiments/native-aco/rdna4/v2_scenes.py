"""Relate E71 short samples to E95 long runs and retain every traverse transition."""
import csv
import json
from statistics import mean
from evidence import dump
from replay import compare, digest, require, rows, stats
from v2_final import DEST, FINAL, HOST, OUT, V6
from variable import segments


def read(path):
    with path.open(encoding='utf8') as f:
        return list(csv.DictReader(f))


def transitions():
    folder=OUT/'E95-traverse'
    (plugins,host,_,_),windows=segments(folder)
    require(plugins['A']==V6 and plugins['B']==digest(FINAL) and host==HOST,'wrong traverse pair')
    results=[]
    for rec in json.loads((folder/'runs.json').read_bytes()):
        data=rows(folder/'variable-{index:02}-{arm}.csv'.format(**rec))
        rate,=[int(r[1]) for r in data if r[0]=='rate']
        seq={int(r[1]):(int(r[-1])-int(r[2]))*1000/rate for r in data if r[0]=='ticks' and int(r[1])>=64}
        require(list(seq)==list(range(64,544)),'incomplete traversal')
        for w in windows:
            position=w['position']
            frames=[f for f in seq if f%480//40==position//40]
            first,=[f for f in frames if f%40==0]
            peak=max(frames,key=seq.get)
            require(len(frames)==40,'missing positions')
            results.append(dict(index=rec['index'],arm=rec['arm'],position=position,views=w['views'],
                                start_frame=first,previous_ms=seq[first-1],start_ms=seq[first],
                                change_ms=seq[first]-seq[first-1],worst_frame=peak,worst_ms=seq[peak],
                                **stats([seq[f] for f in frames])))
    require(len(results)==144,'missing segments')
    dump(DEST/'transitions.csv',results)


def scenes():
    masks=read(DEST.parent/'E71/groups.csv')
    result=[]
    for name in ('walk','pan','cross','dense','canopy','traverse'):
        folder=OUT/('E95-primary' if name=='walk' else 'E95-'+name)
        cfg=json.loads((folder/'pins.json').read_bytes())
        require(cfg['scene']==name and cfg['samples']==cfg['verify']==480 and cfg['host']==HOST
                and cfg['plugins']['A']==V6 and cfg['plugins']['B']==digest(FINAL),name)
        load='variable' if name=='traverse' else 'idle'
        runs=[x for x in json.loads((folder/'runs.json').read_bytes()) if x['load']==load]
        require(compare(runs)[load]==json.loads((folder/'summary.json').read_bytes())[load],name)
        row=dict(scene=name,load=load)
        for unit in ('pixel','tile'):
            sample=[r for r in masks if r['run']=='E71-'+name and r['unit']==unit]
            require([(int(r['frame']),int(r['phase'])) for r in sample]==
                    [(f,i) for f in range(64,72) for i in (1,2,3)],name)
            row['E71_six_'+unit]=sum(int(x['six']) for x in sample)/sum(int(x['n']) for x in sample)
        for arm in 'AB':
            group=[r for r in runs[4:] if r['arm']==arm]
            for field in ('fg','batch'):
                for stat in ('mean','p95','p99'):
                    row[arm+'_'+field+'_'+stat]=mean(r[field][stat] for r in group)
        result.append(row)
    dump(DEST/'scenes.csv',result)


if __name__=='__main__':
    transitions()
    scenes()
