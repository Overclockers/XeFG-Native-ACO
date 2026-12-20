"""Audit E71 mask populations and report fixed-position coverage per temporal phase."""
import csv
from pathlib import Path
import json
from statistics import mean

from candidate import OUT
from evidence import dump
from replay import require, rows, images
from v2_codec import cost

POP={'pixel':8294400,'quad':2073600,'issue':259200,'wave':64800,'tile':16200}
FIELDS=('pre_ab','pre_cd','pre_pairs','pre_all','srv_ab','srv_cd','srv_pairs','srv_all',
        'cameras_abcd','camera_d','six','cameras_ab')
PIXELS=POP['pixel']


def reset_case(folder):
    cfg=json.loads((folder/'pins.json').read_bytes())
    if not (cfg['reset'] or cfg['scene']=='cut'):
        return False
    from v2_report import HOST
    require(cfg['host']==HOST and cfg['paired']=='v2capture' and cfg['verify']==8
            and cfg['n']==4 and not cfg['flags'] and cfg['profile']=='combined'
            and (cfg['reset'],cfg['scene']) in ((True,'walk'),(False,'cut')), 'wrong reset contract')
    for arm in 'UAB':
        raw=rows(folder/f'check-{arm}.csv')
        frames=images(raw,4,8,False)
        require([r for r in raw if r and r[0]=='cut']==([['cut','68']] if cfg['scene']=='cut' else [])
                and all(frames['pix',68,p]==frames['input',68,0] for p in range(4)),
                ('reset must copy input in all phases',arm))
    return True


def validate(folder,phases):
    counts={}
    headers={}
    with (folder/'check-B.txt').open(errors='replace') as f:
        for row in csv.reader(f):
            if not row or row[0] not in ('v2groups','v2masks'):
                continue
            key=tuple(map(int,row[1:3]))
            if row[0]=='v2groups':
                unit=row[3]
                n,*values=map(int,row[4:])
                require(n==POP[unit] and len(values)==2*len(FIELDS) and min(values)>=0 and
                        all(a+b<=n for a,b in zip(values[::2],values[1::2])) and
                        (key,unit) not in counts,('group population',key,unit))
                counts[key,unit]=values
            else:
                values=list(map(int,row[3:]))
                require(len(values)==86 and min(values)>=0 and key not in headers,('mask population',key))
                headers[key]=values
    require(set(headers)==set(phases) and set(counts)=={(k,u) for k in phases for u in POP},
            'incomplete captures')
    entries=[]
    for key in sorted(phases):
        h=headers[key]
        masks=h[1:17]
        modes=h[17:22]
        joint=h[22:]
        require(sum(masks)==sum(modes)==POP['quad'] and sum(joint)==PIXELS,'quad count')
        require(not any(x for i,x in enumerate(joint) if (i//8)&~(i%8)),'lost prequantized equality')
        px=counts[key,'pixel']
        quads=counts[key,'quad']
        require(not any(px[1::2]) and px[2]==sum(i.bit_count()*n for i,n in enumerate(masks))
                and quads[2]==masks[15] and quads[3]==sum(masks[1:15]),('coverage',key))
        for j,mask in enumerate((1,4,5,7)):
            for offset,extract in [(0,lambda i:i//8),(4,lambda i:i%8)]:
                require(px[2*(j+offset)]==sum(x for i,x in enumerate(joint) if extract(i)&mask==mask),
                        ('inconsistent pre/post histogram',key,j))
        for unit in POP:
            d=counts[key,unit]
            size=PIXELS//POP[unit]
            for j in range(len(FIELDS)):
                require(d[2*j]*size<=px[2*j]<=(d[2*j]+d[2*j+1])*size,('coverage bounds',key,unit,j))
        entries.append(dict(frame=key[0],phase=key[1],edge_six=h[0],masks=masks,mode_quads=modes,
                            joint=joint,groups={u:counts[key,u] for u in POP},
                            **cost([4*n for n in modes])))
    return entries


def export(names,dest):
    dest.mkdir(exist_ok=True,parents=True)
    groups=[]
    capacities=[]
    for name in names:
        folder=OUT/name
        cfg=json.loads((folder/'pins.json').read_bytes())
        require(cfg['paired']=='v2capture' and cfg['profile']=='combined' and not cfg['loads'],name)
        report=json.loads((folder/'profile.json').read_bytes())
        reset=reset_case(folder)
        entries=validate(folder,[(i,p) for i in range(64,64+cfg['verify'])
                                 if not (reset and i==68) for p in (1,2,3)])
        require(report['capture']==entries and report['physical_phases']==len(entries) and
                report['intermediate_tensors']==(cfg['verify']-int(reset))*58,name)
        for rec in entries:
            prefix=dict(run=name,frame=rec['frame'],phase=rec['phase'])
            for unit,n in POP.items():
                row=dict(prefix,unit=unit,n=n)
                for j,field in enumerate(FIELDS):
                    row[field],row[field+'_mixed']=rec['groups'][unit][2*j:2*j+2]
                groups.append(row)
            capacities.append(dict(prefix,**{k:rec[k] for k in ('payload_bytes','camera_bytes','mask_bytes',
                                   'fixed_surface_bytes','edge_six')},
                                   **{f'mode{i}':n for i,n in enumerate(rec['mode_quads'])},
                                   **{f'mask{i:x}':n for i,n in enumerate(rec['masks'])}))
        print(name,'six',*(round(mean(e['groups'][u][20] for e in entries)/n,5) for u,n in POP.items()))
    dump(dest/'groups.csv',groups)
    dump(dest/'capacity.csv',capacities)


if __name__=='__main__':
    import sys
    export(sys.argv[1:],Path(__file__).resolve().parents[1]/'results/gfx1201/v2/E71')
