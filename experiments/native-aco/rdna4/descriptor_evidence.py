"""Recompute E66–69 from raw timestamp captures, resource bytes and audit logs."""
import argparse
import csv
import json
from pathlib import Path
import re

from acceptance import bundle, validate_case
from audit_evidence import audit
from candidate import DLL, OUT, REBASED, REBASED_DLL, REBASED_FEATURES, digest
from evidence import collect, dump
from pair_evidence import image
from replay import PINS, require
from staged_evidence import HOST, MARKER, RAW
from traffic_evidence import phase_table, read, rebuild, validate
from variable import segments
from verify_dll import verify_dll, verify_e26b

PREVIOUS='7e91df57fe59a4dafcba50f8c361088a9512dfa7d6e8fe012352df1f52e5e12e'
CONTROL='783-stagedgather'
TRIALS=dict(zip(('E66','E67','E68','E69'),REBASED_FEATURES,strict=True))


def baseline():
    build=read(OUT/'base66/build.json')
    dll=OUT/'base66/bin'/DLL
    require(build['revision']==REBASED and not build['probe'] and not build['variants']
            and build['plugin']==digest(dll)==REBASED_DLL and verify_dll(dll)==254,dll)
    previous=OUT/'E65/bin'/DLL
    elf=OUT/'images'/CONTROL/'public.elf'
    require(digest(previous)==PREVIOUS and digest(elf)==read(Path(__file__).with_name('images.json'))[CONTROL]['sha256']
            and verify_e26b(previous,experiment=(784,elf))==254,'pre-rebase E65')
    folder=OUT/'baseline66'
    pins=read(folder/'pins.json')
    require(not pins['loads'] and not pins['profile'] and pins['verify']==480
            and pins['scene']=='walk' and not pins['flags'] and pins['fmt']==24,folder)
    result=validate_case(folder,REBASED_DLL,expected=MARKER)
    require(result['records']==3388 and result['A']==PREVIOUS and result['host']==digest(HOST)
            and result['resolution']==[3840,2160,2560,1440] and result['multiplier']==4,result)
    return result


def check_probe(folder,info):
    cfg=read(folder/'pins.json')
    require(cfg['plugins']==dict(A=RAW,B=info['plugin'],U=PINS['master.dll'])
            and cfg['host']==digest(HOST) and cfg['profile']=='combined' and cfg['paired']=='trial'
            and cfg['dimensions']==[3840,2160,2560,1440] and cfg['verify']==8
            and cfg['scene']=='walk' and cfg['fmt']==24,folder)
    diag=audit(folder)
    require(diag['readbacks']==84 and diag['physical_phases']==24 and diag['intermediate_tensors']==464
            and len(diag['projections']['records'])==24
            and all(diag['dispatches']['candidate'][k]==24 for k in (784,785)),folder)
    return diag


def write_counts(histogram):
    """Logical R10 texels written by the three predicates, before caching."""
    require(len(histogram)==16 and min(histogram)>=0,'invalid mask histogram')
    pixel=row=quad=0
    for mask,n in enumerate(histogram):
        pixel+=n*(4-mask.bit_count())
        row+=2*n*((mask&3!=3)+(mask&12!=12))
        quad+=4*n*(mask!=15)
    require(pixel<=row<=quad<=4*sum(histogram),'inconsistent D predicates')
    return dict(pixel=pixel,row=row,quad=quad)


def mask_summary(out,audits):
    folder=OUT/'masks67'
    build=OUT/'E67mask'
    info=image('E67mask',TRIALS['E67'],True)
    diag=check_probe(folder,info)
    projection=diag['projections']
    require(read(build/'build.json')['projection_masks']==
            digest(build/'srcroot/experiments/native-aco/ProjectionAudit.h'),build)
    require(info['elf']==audits['E67']['release']['elf']
            and all(audits[k]['diagnostic']['projections']==projection for k in ('E66','E67','E68')),folder)
    shared=audits['E69']['diagnostic']['projections']
    require((shared['c_slot'],shared['d_slot'])==(projection['c_slot'],projection['d_slot'])
            and len(shared['records'])==24,'E69 projection mapping')
    hist={}
    with (folder/'check-B.txt').open(errors='replace') as f:
        for line in csv.reader(f):
            if not line or line[0]!='projection_masks':
                continue
            frame,phase,c,*bins=map(int,line[1:])
            if c==projection['c_slot']:
                require((frame,phase) not in hist and sum(bins)==1920*1080,line)
                hist[frame,phase]=bins
    table=[]
    for r,group in zip(projection['records'],shared['records'],strict=True):
        bins=hist.pop((r['frame'],r['phase']))
        counts=write_counts(bins)
        require(counts['pixel']==3840*2160-r['omitted'],r)
        require(group==dict(r,omitted=3840*2160-counts['quad']),'E69 flag count or projection changed')
        table.append(dict(frame=r['frame'],phase=r['phase'],**counts,
                          **{f'mask_{i:x}':n for i,n in enumerate(bins)}))
    require(not hist and len(table)==24,folder)
    dump(out/'masks.csv',table)
    return dict(plugin=info['plugin'],trace=diag['trace_sha256'],elf=info['elf'])


def verify_isa(out):
    names=[CONTROL,*TRIALS.values()]
    manifests=[rebuild(v,'recheck66') for v in names]
    require(manifests[0]['spv']==manifests[1]['spv'],'E66 changed shader')
    dump(out/'rebuild.csv',manifests)
    for filename in ('static.csv','isa.csv'):
        path=out/filename if filename=='static.csv' else OUT/'isa'/filename
        with path.open() as f:
            items={r['variant']:r for r in csv.DictReader(f) if r['variant'] in names}
        for name,count in zip(names,[4,1,1,2,1],strict=True):
            row=items[name]
            require(row['sha256']==digest(OUT/'images'/name/'public.elf'),name)
            if filename=='isa.csv':
                asm=(OUT/'isa'/(name+'.s')).read_text()
                loads=len(re.findall(r's_load_b256 .*?, 0xc0$',asm,re.M))
                require(row['complete']=='True' and loads==count and int(row['wmma'])==10
                        and int(row['image_gather'])==4,name)
                row['d_loads']=loads
            else:
                require(all(int(row[k])==0 for k in ('Scratch size','Spilled SGPRs','Spilled VGPRs')),name)
        dump(out/filename,[items[n] for n in names])


def export(out):
    control=baseline()
    roots=[OUT/'r66',OUT/'r69']
    entries=[json.loads(line) for root in roots for line in (root/'index.jsonl').read_text().splitlines()]
    require([r['name'] for r in entries]==list(TRIALS),'incomplete E66 series')
    audits={}
    folders=[]
    windows=[]
    for entry in entries:
        name=entry['name']
        root=roots[1] if name=='E69' else roots[0]
        tag=TRIALS[name]
        release=image(name,tag)
        probe=image(name+'probe',tag,True)
        require(entry['variants']==[tag] and release['plugin']==entry['dll'] and
                release['elf']==probe['elf'] and release['checked_slots']==probe['checked_slots']==254,name)
        folder=OUT/('audit'+name[1:])
        diag=check_probe(folder,probe)
        audits[name]=dict(release=release,probe=probe,diagnostic=diag)
        for stage in ('screen','confirm','repeat'):
            folder=root/(name+'-'+stage)
            if not folder.exists():
                require(stage!='screen' and stage not in entry,folder)
                continue
            loads=['idle','async'] if stage=='screen' else ['idle','light','heavy','async']
            if stage=='repeat':
                prev=read(root/(name+'-confirm')/'summary.json')
                loads=[k for k in loads if not prev[k]['fg_mean']['repeatable_gain']]
            cfg=validate(folder,HOST,release['plugin'],loads,control=REBASED_DLL)
            require((cfg['samples'],cfg['verify'])==((192,8) if stage=='screen' else (480,480)),folder)
            if stage!='repeat':
                require(entry[stage]=={k:v['fg_mean'] for k,v in read(folder/'summary.json').items()},folder)
            folders.append(folder)
        for suffix,count in (('',480),('repeat',8)):
            folder=OUT/('near'+name[1:]+suffix)
            if name in ('E67','E69'):
                require(folder.is_dir(),folder)
            if folder.exists():
                cfg=validate(folder,HOST,release['plugin'],['variable'],scene='traverse',control=REBASED_DLL)
                require((cfg['samples'],cfg['verify'])==(480,count),folder)
                windows.extend(segments(folder)[1])
                folders.append(folder)
    hashes=[r['raw'] for folder in folders for r in read(folder/'runs.json')]
    require(len(hashes)==len(set(hashes)),'repeated timing capture')
    collect(out,folders,trace=None)
    mask=mask_summary(out,audits)
    verify_isa(out)
    slowest=[]
    dump(out/'intervals.csv',[row for folder in folders for row in phase_table(folder,slowest)])
    dump(out/'slowest.csv',slowest)
    if windows:
        dump(out/'variable.csv',windows)
    repeats=[json.loads(line) for root in roots if (root/'repeats.jsonl').exists()
             for line in (root/'repeats.jsonl').read_text().splitlines()]
    expected=[entry['name'] for entry in entries if 'confirm' in entry and entry['status']=='inconclusive']
    require([r['name'] for r in repeats]==expected,'missing or duplicate independent confirmation')
    for repeat in repeats:
        name=repeat['name']
        folder=next(f for f in folders if f.name==name+'-repeat')
        initial=folder.parent/(name+'-confirm')
        cfg=read(folder/'pins.json')
        require(cfg==dict(read(initial/'pins.json'),loads=cfg['loads']) and repeat['dll']==cfg['plugins']['B']
                and repeat['repeat']=={k:v['fg_mean'] for k,v in read(folder/'summary.json').items()},name)
        summary=read(folder/'summary.json')
        loss=any(m['repeatable_loss'] for s in summary.values() for m in s.values())
        gain=all(s['fg_mean']['repeatable_gain'] for s in summary.values())
        require(repeat['status']==('regression' if loss else 'needs-audit' if gain else 'inconclusive'),name)
    for name,data in [('baseline',control),('diagnostics',audits),('study',entries),
                      ('repeats',repeats),('mask_probe',mask)]:
        (out/(name+'.json')).write_bytes((json.dumps(data,indent=2)+'\n').encode())


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out',type=Path,required=True)
    parser.add_argument('--bundle-base',type=Path)
    args=parser.parse_args()
    export(args.out)
    if args.bundle_base:
        bundle(args.bundle_base,OUT/'base66/bin'/DLL,OUT/'E65/bin'/DLL,'E65-main')
