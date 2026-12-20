"""Re-audit the isolated E26b series without rerunning or installing any DLL."""
import argparse
import csv
import json
from pathlib import Path
from acceptance import timed
from audit_evidence import audit
from candidate import DLL, E26B_DLL, OUT, digest, paired_trial
from evidence import collect, dump
from replay import require
from variable import segments
from verify_dll import verify_e26b, verify_trial

TRIALS = {
    48:'758-weights',49:'758-select',50:'758-joint',51:'758-loop',
    52:'783-matrix',53:'783-matrix2',54:'783-dot4',55:'783-dot8',
    56:'783-trim',57:'783-words',58:'783-both',59:'758-narrow',
}


def load(path):
    return json.loads(path.read_bytes())


def image(name, variant, probe=False):
    folder=OUT/name
    build=load(folder/'build.json')
    dll=folder/'bin'/DLL
    slot,info=paired_trial(build)
    elf=OUT/'images'/variant/'public.elf'
    require(build['probe']==probe and build['plugin']==digest(dll) and info['variant']==variant
            and info['sha256']==digest(elf) and info==load(elf.parent/'manifest.json'),folder)
    require((b'PortProfileBegin' in dll.read_bytes())==probe,folder)
    _,slots=verify_trial(build,dll)
    return dict(slot=slot,checked_slots=slots,plugin=build['plugin'],elf=info['sha256'],
                spv=info['spv'],driver=info['driver'])


def review(dest, base):
    require(digest(base)==E26B_DLL,'unrecognized E26b DLL')
    slots=verify_e26b(base)
    folders=[]
    builds={}
    probes={}
    for idx,variant in TRIALS.items():
        name=f'E{idx}'
        if idx in (54,55):
            directory=OUT/'images'/variant
            stats=(directory/'stats').read_text().splitlines()
            spill=next(int(s.split('=')[1]) for s in stats if s.startswith('stat:Spilled SGPRs='))
            require(spill>0 and not (directory/'public.elf').exists(),variant)
            builds[name]=dict(variant=variant,spilled_sgprs=spill,spv=digest(directory/'mapped.spv'))
            continue
        build=image(name,variant)
        require(build['checked_slots']==slots,name)
        builds[name]=dict(variant=variant,**build)
        group=OUT/('r48' if idx<=51 else 'r52' if idx<=53 else 'r56' if idx<=58 else 'r59')
        screen=group/(name+'-screen')
        cfg,_,_=timed(screen,E26B_DLL,build['plugin'],3840,samples=192)
        require(cfg['loads']==['idle','async'],screen)
        folders.append(screen)
        if idx not in (56,57,58):
            continue
        full,repeat=[group/(name+'-'+suffix) for suffix in ('confirm','repeat')]
        a,first,report=timed(full,E26B_DLL,build['plugin'],3840)
        b,second,final=timed(repeat,E26B_DLL,build['plugin'],3840)
        pending={k for k,r in report.items() if not r['fg_mean']['repeatable_gain']}
        require(set(report)=={'idle','light','heavy','async'} and pending==set(final)=={'async'}
                and not final['async']['fg_mean']['repeatable_gain'] and b==dict(a,loads=b['loads'])
                and first['readbacks_sha256']==second['readbacks_sha256'],name)
        require(not {r['raw'] for r in load(full/'runs.json')}.intersection(
            r['raw'] for r in load(repeat/'runs.json')),name)
        folders.extend([full,repeat])
        probe=image(name+'probe',variant,True)
        require(probe['elf']==build['elf'] and probe['checked_slots']==slots,name)
        check=audit(OUT/f'audit{idx}')
        require(check['plugins']['B']==probe['plugin'] and check['intermediate_tensors']==464
                and check['physical_phases']==24 and len(check['projections']['records'])==24
                and all(check['dispatches']['candidate'][i]==24 for i in (784,785)),name)
        probes[name]=check
    near=[]
    for tag in ('near58','near58repeat'):
        folder=OUT/tag
        pins,summary=segments(folder)
        require(pins[0]['A']==E26B_DLL and pins[0]['B']==builds['E58']['plugin'],folder)
        if near:
            require(pins==first_pins,'different traverse setup')
        first_pins=pins
        near.extend(summary)
        folders.append(folder)
    for scene in ('pan','dense','cross','canopy'):
        folder=OUT/('E58-'+scene)
        cfg=load(folder/'pins.json')
        require(cfg['plugins']['A']==E26B_DLL and cfg['plugins']['B']==builds['E58']['plugin']
                and cfg['scene']==scene and cfg['loads']==['idle'] and cfg['samples']==192,folder)
        folders.append(folder)
    host=load(folders[0]/'pins.json')['host']
    for folder in folders:
        require(load(folder/'pins.json')['host']==host,folder)
        for run in load(folder/'runs.json'):
            log=folder/'{load}-{index:02}-{arm}.log'.format(**run)
            require('PCI 1002:7550 driver 32.0.32031.5009' in log.read_text(errors='replace'),log)
    collect(dest,folders,trace=None)
    dump(dest/'variable.csv',near)
    with (OUT/'isa/isa.csv').open() as f:
        isa={r['variant']:r for r in csv.DictReader(f)}
    wanted=set(TRIALS.values())-{'783-dot4','783-dot8'}|{'783-control','783-sparse','758-control','758-omit1'}
    for v in wanted:
        require(isa[v]['complete']=='True' and isa[v]['sha256']==digest(OUT/'images'/v/'public.elf'),v)
    dump(dest/'isa.csv',[isa[v] for v in sorted(wanted)])
    for file,records in [('builds',builds),('diagnostics',probes)]:
        (dest/(file+'.json')).write_bytes((json.dumps(records,indent=2)+'\n').encode())
    print(len(builds),'experiments,',len(folders),'timed series,',len(probes),'probe builds')


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--base',type=Path,required=True)
    p.add_argument('--out',type=Path,required=True)
    args=p.parse_args()
    review(args.out,args.base)
