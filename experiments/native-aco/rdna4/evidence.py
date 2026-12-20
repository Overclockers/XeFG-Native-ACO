"""Recompute timing estimates from raw timestamps and publish compact evidence."""
from collections import Counter, defaultdict
import argparse
import csv
import hashlib
import json
from pathlib import Path
import re
from statistics import mean, median
try:
    import msgpack
except ImportError:
    from pip._vendor import msgpack

from replay import ROOT, OUT, rows, images, metrics, check_route, compare, digest, require

HERE=Path(__file__).resolve().parent


def dump(path, records):
    with path.open('w',newline='',encoding='utf-8') as f:
        writer=csv.DictWriter(f,fieldnames=list(dict.fromkeys(k for r in records for k in r)),lineterminator='\n')
        writer.writeheader()
        writer.writerows(records)


def physical(path):
    definitions=dict(re.findall(r'#define\s+(\w+)\s+(\d+)',(ROOT/'src/NativeAcoImageIds.h').read_text()))
    resources={int(definitions.get(k,k)):(ROOT/'src'/p).resolve() for k,p in
               re.findall(r'(\w+) RCDATA "([^"]+\.elf)"',(ROOT/'src/NativeAco.rc').read_text())}
    calls=defaultdict(list)
    phases=Counter()
    with path.open() as f:
        for row in csv.reader(f):
            if row and row[0]=='physical':
                _,frame,phase,index,rid,x,y,z,t=row
                require(int(index)==phases[frame,phase],row)
                phases[frame,phase]+=1
                calls[int(rid)].append((int(phase),f'{x}x{y}x{z}',float(t)))
    samples=Counter(int(p) for _,p in phases)
    count=samples[1]
    require(count>0 and samples=={1:count,2:count,3:count}, 'unbalanced phase sampling')
    seen={(int(f),int(p)) for f,p in phases}
    dense={(f,p) for f in range(64,64+count) for p in (1,2,3)}
    sparse={(64+8*i,1+i%3) for i in range(24)}
    require(seen==dense or seen==sparse,'incomplete or unexpected trace')
    result=[]
    for rid,dispatches in calls.items():
        elf=resources[rid]
        data=elf.read_bytes()
        decoder=msgpack.Unpacker(strict_map_key=False)
        decoder.feed(data[data.index(b'AMDGPU\x00\x00')+8:])
        cs=next(decoder)['amdpal.pipelines'][0]['.hardware_stages']['.cs']
        counts=[sum(p==phase for p,g,t in dispatches) for phase in [1,2,3]]
        result.append(dict(id=rid,kernel=elf.stem,calls_1_2_3='/'.join(str(n/count) for n in counts),
                 grids='|'.join(sorted({g for p,g,t in dispatches})),
                 threads='x'.join(map(str,cs['.threadgroup_dimensions'])),
                 wave=cs['.wavefront_size'],vgpr=cs['.vgpr_count'],sgpr=cs['.sgpr_count'],
                 lds=cs['.lds_size'],scratch=cs['.scratch_memory_size'],
                 median_us=round(median(t for p,g,t in dispatches),4),
                 us_per_batch=round(sum(t for p,g,t in dispatches)/count,4),sha256=digest(elf)))
    return sorted(result,key=lambda r:-r['us_per_batch'])


def label(folder):
    parent=folder.parent.name
    return parent+'/'+folder.name if parent in ('matrix45','matrix26timed') else folder.name


def verify(folder,cfg):
    reference=None
    for arm in 'UAB':
        data=rows(folder/f'check-{arm}.csv')
        frame=images(data,cfg['n'],cfg['verify'],'hud' in cfg['flags'])
        if arm=='U':
            reference=frame
        else:
            check_route(data,(folder/f'check-{arm}.log').read_text(errors='replace'),cfg['n'])
            require(frame==reference,folder)
    canonical=json.dumps(sorted(reference.items()),separators=(',',':')).encode()
    return dict(run=label(folder),records=len(reference),sha256=hashlib.sha256(canonical).hexdigest(),
                host=cfg['host'],**cfg['plugins'])


def collect(dest,folders,trace=OUT/'probe/long/profile.txt'):
    dest.mkdir(exist_ok=True,parents=True)
    if trace is not None:
        dump(dest/'profile-4k.csv',physical(trace))
    experiments=[]
    runs=[]
    tests=[]
    for folder in folders:
        cfg=json.loads((folder/'pins.json').read_bytes())
        tests.append(verify(folder,cfg))
        measured=[]
        for r in json.loads((folder/'runs.json').read_bytes()):
            path=folder/('{load}-{index:02}-{arm}.csv'.format(**r))
            require(r['raw']==digest(path),path)
            data=rows(path)
            check_route(data,path.with_suffix('.log').read_text(errors='replace'),cfg['n'])
            values=metrics(data,cfg['n'],cfg['samples'])
            require(all(values[k]==r[k] for k in values),path)
            measured.append(r)
            runs.append(dict(run=label(folder),load=r['load'],index=r['index'],arm=r['arm'],
                  **{k+'_'+q:round(v,7) for k,d in values.items() for q,v in d.items()},sha256=r['raw']))
        report=compare(measured)
        require(set(report)==set(cfg['loads']),folder)
        for load,stats in report.items():
            pairs=[r for r in measured if r['load']==load and r['index']>=4]
            item=dict(run=label(folder),output=cfg['dimensions'][0],x=cfg['n'],scene=cfg['scene'],
                      load=load,batches=cfg['samples'])
            for name,d in stats.items():
                field,q=name.split('_')
                for arm in 'AB':
                    item[name+'_'+arm]=round(mean(r[field][q] for r in pairs if r['arm']==arm),6)
                item[name+'_noise']=round(d['control'],6)
                item[name+'_saved']=round(d['mean'],6)
                item[name+'_verdict']='gain' if d['repeatable_gain'] else 'loss' if d['repeatable_loss'] else '?'
            experiments.append(item)
    dump(dest/'crossover.csv',experiments)
    dump(dest/'trials.csv',runs)
    dump(dest/'readback.csv',tests)
    static=[]
    for path in sorted((OUT/'images').glob('*/stats')):
        stats=dict(line[5:].split('=',1) for line in path.read_text().splitlines() if line.startswith('stat:'))
        elf=path.parent/'public.elf'
        if path.parent.name=='645-stacked':
            elf=path.parent/'645-stacked.elf'
        static.append(dict(variant=path.parent.name,**{k:stats[k] for k in (
            'Instructions','Copies','Branches','VGPRs','SGPRs','Spilled SGPRs','Spilled VGPRs',
            'LDS size','Scratch size','Subgroups per SIMD','Latency','Code size','VMEM','SMEM')},
            sha256=digest(elf) if elf.exists() else 'not packaged'))
    dump(dest/'static.csv',static)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--out',type=Path,default=HERE.parent/'results/gfx1201')
    group=p.add_mutually_exclusive_group()
    group.add_argument('--trace',type=Path,default=OUT/'probe/long/profile.txt',
                   help='4x UHD physical replay check-B.txt or the original sparse trace')
    group.add_argument('--no-trace',action='store_true',help='Omit profile data for a Release-only series')
    p.add_argument('folders',nargs='+',type=Path)
    args=p.parse_args()
    collect(args.out,args.folders,None if args.no_trace else args.trace)
