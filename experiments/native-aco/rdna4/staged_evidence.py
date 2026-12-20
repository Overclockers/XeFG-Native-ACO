"""Recheck the E65 device qualification and optionally package the tested bytes."""
import argparse
import json
from pathlib import Path

from acceptance import bundle, matrix, primary, timed, validate_case
from audit_evidence import audit
from candidate import DLL, E26B, E26B_DLL, OUT, digest
from evidence import collect, dump
from fault_evidence import audit as fault_audit
from pair_evidence import image
from replay import PINS, require
from traffic_evidence import read, rebuild, validate
from variable import segments
from verify_dll import verify_e26b, verify_pair_fault

VARIANT='783-stagedgather'
HOST=OUT/'host60/street.exe'
MARKER='fused-785-pair'
STRESS='jitter hud unshared drs forward rgba bgra switch cut reset'.split()
RAW='35efc74fdbdec546edbea0d260d929059b39a479df07df5bbdab0324f8c431e1'
ORIGINAL='7d2e9bc570539f0270ae4b2fd6edc7fe217410a89426e6b359c90d993d2ab69c'


def pins(folder,plugin):
    cfg=read(folder/'pins.json')
    require(cfg['host']==digest(HOST) and cfg['inputs']==PINS and not cfg.get('queue_trace')
            and cfg['plugins']==dict(U=PINS['master.dll'],A=E26B_DLL,B=plugin),folder)
    return cfg


def diagnostics(release):
    probe=image('E65probe',VARIANT,True)
    require(probe['elf']==release['elf'] and probe['checked_slots']==release['checked_slots'],probe)
    folder=OUT/'audit65full'
    cfg=read(folder/'pins.json')
    require(cfg['host']==digest(HOST) and cfg['verify']==480 and cfg['profile']=='combined'
            and cfg['paired']=='trial' and cfg['dimensions']==[3840,2160,2560,1440]
            and cfg['plugins']==dict(U=PINS['master.dll'],A=RAW,B=probe['plugin']),folder)
    data=audit(folder)
    require(data['physical_phases']==1440 and data['readbacks']==3388
            and data['intermediate_tensors']==27840 and len(data['projections']['records'])==1440
            and all(data['dispatches']['candidate'][rid]==1440 for rid in (784,785)),folder)
    return data


def controls(release):
    results=[]
    elf=OUT/'images'/VARIANT/'public.elf'
    for fault in ('missing784','missing785','missing786','decline785','copy','selftest'):
        folder=OUT/'fault65'/(fault+'65' if fault in ('copy','selftest') else fault)
        if fault=='selftest':
            plugin=release['plugin']
            slots=release['checked_slots']
        else:
            build=OUT/('E65'+fault)
            data=read(build/'build.json')
            dll=build/'bin'/DLL
            plugin=digest(dll)
            require(data['revision']==E26B and data['fault']==fault and not data['probe']
                    and data['plugin']==plugin and data['variants']=={'784':read(elf.parent/'manifest.json')},build)
            missing=int(fault[-3:]) if fault.startswith('missing') else None
            slots=verify_pair_fault(dll,elf,missing)
            require(slots==release['checked_slots']-int(missing is not None),dll)
        cfg=pins(folder,plugin)
        require(cfg['verify']==8 and cfg['n']==4 and cfg['fmt']==24 and not cfg['flags'],folder)
        result=fault_audit(folder)
        require(result['records']==84,folder)
        results.append(dict(result,slots_present=slots))
    return results


def compatibility(plugin):
    directory=OUT/'matrix65'
    result=matrix(directory,plugin,[3440])
    require(len(result)==40,'incomplete matrix')
    for row in result:
        folder=directory/row['case']
        cfg=pins(folder,plugin)
        require(cfg['verify']==8 and not cfg['loads'] and cfg['reset']==(row['case']=='reset')
                and cfg['scene']==(row['case'] if row['case'] in ('pan','cross','dense','canopy') else 'walk'),folder)
    stress=[]
    for name in STRESS+['pad','zero','pixel_mv']:
        folder=OUT/('stress65' if name in STRESS else 'checks65')/name
        cfg=pins(folder,plugin)
        flags=[name] if name in ('jitter','hud','unshared','drs','forward','pad','zero','pixel_mv') else []
        require(cfg['dimensions']==[3840,2160,2560,1440] and cfg['verify']==8 and not cfg['loads']
                and cfg['n']==(6 if name=='switch' else 4) and cfg['switch']==(name=='switch')
                and cfg['reset']==(name=='reset') and cfg['scene']==('cut' if name=='cut' else 'walk')
                and cfg['flags']==flags and cfg['fmt']=={'rgba':28,'bgra':87}.get(name,24),folder)
        row=validate_case(folder,plugin)
        log=(folder/'check-B.log').read_text(errors='replace')
        if name in ('jitter','hud','unshared','forward','rgba','bgra'):
            require(MARKER not in log,folder)
        if name in ('cut','reset'):
            require(MARKER in row['paths'],folder)
        if name=='switch':
            require(all('/3 ' in line for line in log.splitlines()
                        if 'dispatch phase=' in line and MARKER in line),folder)
        stress.append(row)
    return result,stress


def losses(folder):
    return [f'{folder.name}/{load}/{metric}' for load,stats in read(folder/'summary.json').items()
            for metric,item in stats.items() if item['repeatable_loss']]


def evaluate(base,out,package,original=None,cumulative_repeat=None):
    info=image('E65',VARIANT)
    plugin=info['plugin']
    require(verify_e26b(base)==info['checked_slots']==254 and rebuild(VARIANT)['elf']==info['elf'],info)
    main=OUT/'r65/E65-confirm'
    validate(main,HOST,plugin,['idle','light','heavy','async'])
    reference=primary(main,E26B_DLL,plugin)
    require(original or not cumulative_repeat,'repeat requires original baseline')
    diag=diagnostics(info)
    cases,stress=compatibility(plugin)
    faults=controls(info)
    blockers=[]
    folders=[main]
    for name in ('near65','near65repeat'):
        folder=OUT/name
        cfg=validate(folder,HOST,plugin,['variable'],scene='traverse')
        require(cfg['verify']==(480 if name=='near65' else 8),folder)
        segments(folder)
        folders.append(folder)
        blockers.extend(losses(folder))
    for n in range(2,7):
        for width in (3840,2560):
            if n==4 and width==3840:
                continue
            folder=OUT/'qhd65' if n==4 else OUT/'matrix65timed'/f'{width}-{n}x'
            cfg=pins(folder,plugin)
            require(cfg['loads']==['idle'],folder)
            timed(folder,E26B_DLL,plugin,width,n,192)
            folders.append(folder)
    for scene in ('pan','dense','cross','canopy'):
        folder=OUT/('E65-'+scene)
        cfg=validate(folder,HOST,plugin,['idle'],scene=scene)
        require(cfg['samples']==192 and cfg['verify']==8,folder)
        folders.append(folder)
    for folder in folders[3:]:
        if not losses(folder):
            continue
        repeat=OUT/'retest65'/folder.name
        if not (repeat/'summary.json').exists():
            blockers.extend(losses(folder))
            continue
        cfg=pins(folder,plugin)
        require(pins(repeat,plugin)==dict(cfg,samples=480,verify=480),repeat)
        if cfg['scene']=='walk':
            timed(repeat,E26B_DLL,plugin,cfg['dimensions'][0],cfg['n'])
        else:
            validate(repeat,HOST,plugin,['idle'],scene=cfg['scene'])
        blockers.extend(losses(repeat))
        folders.append(repeat)
    if original:
        require(digest(original)==ORIGINAL and b'PortProfileBegin' not in original.read_bytes(),
                'expected the frozen 2e8290e Release DLL')
        cumulative=OUT/'cumulative65'
        prior=primary(cumulative,ORIGINAL,plugin,repeat=cumulative_repeat)
        require(prior['host']==reference['host'] and prior['readbacks_sha256']==reference['readbacks_sha256']
                and read(cumulative/'pins.json')==dict(read(main/'pins.json'),
                    plugins=dict(U=PINS['master.dll'],A=ORIGINAL,B=plugin)),'changed cumulative replay')
        folders.append(cumulative)
        if cumulative_repeat:
            folders.append(cumulative_repeat)
    require(len({r['raw'] for f in folders for r in read(f/'runs.json')})==
            sum(len(read(f/'runs.json')) for f in folders),'duplicate timing capture')
    collect(out,folders,trace=None)
    for file,items in [('matrix',cases),('stress',stress),('faults',faults)]:
        dump(out/(file+'.csv'),items)
    report=dict(release=info,rollback=digest(base),primary=reference,blockers=blockers)
    if original:
        report['cumulative']=prior
    for file,data in [('qualification',report),('audit',diag)]:
        (out/(file+'.json')).write_bytes((json.dumps(data,indent=2)+'\n').encode())
    print('Full audit',diag['physical_phases'],'phases,',len(cases),'matrix,',len(stress),
          'stress,',len(faults),'faults, blockers',blockers)
    if package:
        require(not blockers,blockers)
        release=OUT/'E65/bin'/DLL
        elf=Path(__file__).resolve().parents[1]/'elf/feature-pair.elf'
        require(verify_e26b(release,experiment=(784,elf))==info['checked_slots'],'archival E65 resources differ')
        bundle(package,release,base,'E65')


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--base',type=Path,required=True)
    p.add_argument('--out',type=Path,required=True)
    p.add_argument('--package',type=Path)
    p.add_argument('--original',type=Path,help='Also verify the direct 2e8290e to E65 comparison')
    p.add_argument('--cumulative-repeat',type=Path)
    evaluate(**vars(p.parse_args()))
