"""Audit an ordered traffic sweep and separate dual-queue diagnostic runs."""
import argparse
import csv
import json
import re
from pathlib import Path
from statistics import mean

from candidate import E26B_DLL, OUT, digest
from evidence import collect, dump, verify
from replay import check_schedule, check_route, rows, require, PINS, compare, stats
from queue_trace import analyze
from pair_evidence import image
from audit_evidence import audit
from variable import segments


VARIANTS={'E61':'783-linear','E62':'783-ahead','E63':'783-stage',
          'E64':'783-gather','E65':'783-stagedgather'}


def rebuild(name, directory='recheck60'):
    src=OUT/'images'/name
    other=OUT/directory/name
    for artifact in ('mapped.spv','body.bin','public.elf'):
        require((src/artifact).read_bytes()==(other/artifact).read_bytes(),(name,artifact))
    info=read(src/'manifest.json')
    rebuilt=read(other/'manifest.json')
    # E65 became a pinned resource after its original trial. Only its new
    # expectation field can differ. Check it against the shipping pin.
    if name=='783-stagedgather' and info['expected'] is None and rebuilt['expected'] is not None:
        pin=read(Path(__file__).with_name('images.json'))[name]['sha256']
        require(rebuilt['expected']==info['sha256']==pin,name)
        rebuilt=dict(rebuilt,expected=None)
    require(info==rebuilt and info['spv']==digest(src/'mapped.spv')
            and info['body']==digest(src/'body.bin') and info['sha256']==digest(src/'public.elf'),src)
    def rounding_points(path):
        text=path.read_text()
        ids=re.findall(r'OpDecorate (%\d+) NoContraction',text)
        defs={s.split()[0]:s.split()[2:] for s in text.splitlines() if ' = Op' in s}
        require(len(set(ids))==len(ids)==28,path)
        return {k:defs[k] for k in ids}
    require(rounding_points(src/'base.s')==rounding_points(src/'changed.s'),name)
    return dict(variant=name,spv=info['spv'],body=info['body'],elf=info['sha256'],
                driver=info['driver'],no_contraction=28,**info['config'])


def read(path):
    return json.loads(path.read_bytes())


def phase_times(raw,record,samples):
    """Attribute the Release delta to drawing, each FG call and remaining time."""
    rate,=[int(r[1]) for r in raw if r and r[0]=='rate']
    ticks=[list(map(int,r[1:])) for r in raw if r and r[0]=='ticks']
    require(rate>0 and [t[0] for t in ticks]==list(range(64+samples)),'GPU clock or sample count')
    fields={name:[] for name in ('draw','phase1','phase2','phase3','gaps','join')}
    for _,*t in ticks[64:]:
        require(len(t)==9 and t==sorted(t),'non-monotone direct trace')
        spans=[(b-a)*1000/rate for a,b in zip(t,t[1:])]
        for name,value in zip(fields,(*spans[::2],sum(spans[1:6:2]),spans[7])):
            fields[name].append(value)
    result={k:stats(v) for k,v in fields.items()}
    def total(*names):
        return sum(result[k]['mean'] for k in names)
    require(abs(total('phase1','phase2','phase3')-record['fg']['mean'])<1e-8
            and abs(total(*fields)-record['batch']['mean'])<1e-8,'unaccounted GPU time')
    return result


def longest_batch(raw,record,folder):
    """Keep the worst observed batch from every process, including submission gaps."""
    rate,=[int(r[1]) for r in raw if r and r[0]=='rate']
    cpu,=[int(r[1]) for r in raw if r and r[0]=='cpurate']
    ticks=[list(map(int,r[1:])) for r in raw if r and r[0]=='ticks'][64:]
    frame,*t=max(ticks,key=lambda row:row[-1]-row[1])
    out=dict(run=folder.name,load=record['load'],index=record['index'],arm=record['arm'],
             frame=frame,batch_ms=round((t[-1]-t[0])*1000/rate,7))
    parts=('draw','gap1','phase1','gap2','phase2','gap3','phase3','join')
    out.update({k:round((b-a)*1000/rate,7) for k,a,b in zip(parts,t,t[1:])})
    def phase_ticks(kind):
        return [list(map(int,r[2:])) for r in raw if r and r[0]==kind and int(r[1])==frame]
    calls,submits=phase_ticks('cpu'),phase_ticks('submit')
    require([r[0] for r in calls]==[r[0] for r in submits]==[1,2,3],folder)
    for (i,_,end),(_,start,_) in zip(calls,submits):
        require(end<=start,folder)
        out[f'cpu_before_submit{i}']=round((start-end)*1000/cpu,7)
    return out


def phase_table(folder,slowest=None):
    cfg=read(folder/'pins.json')
    records=read(folder/'runs.json')
    for rec in records:
        raw=rows(folder/('{load}-{index:02}-{arm}.csv'.format(**rec)))
        rec['parts']=phase_times(raw,rec,cfg['samples'])
        if slowest is not None:
            slowest.append(longest_batch(raw,rec,folder))
    for load in cfg['loads']:
        group=[r for r in records if r['load']==load]
        for key in group[0]['parts']:
            # Use the same order and noise rule as the aggregate FG metric.
            report=compare([dict(r,fg=r['parts'][key]) for r in group])[load]['fg_mean']
            a,b=[mean(r['parts'][key]['mean'] for r in group[4:] if r['arm']==arm) for arm in 'AB']
            yield dict(run=folder.name,load=load,interval=key,A=round(a,7),B=round(b,7),
                       saved=round(report['mean'],7),noise=round(report['control'],7),
                       min_saved=round(min(report['saved']),7),max_saved=round(max(report['saved']),7))


def sensitivity(trace):
    """Reprocess the trace with each calibration held fixed, keeping every sample."""
    for key,result in read(trace/'queues.json').items():
        raw=rows(trace/(key+'.csv'))
        out=dict(run=key,drift_us=result['calibration_drift_us'],linear=result['fg_overlap_fraction'])
        for cal in [r for r in raw if r[0]=='calibration']:
            fixed=[r[:2]+cal[2:] if r[0]=='calibration' else r for r in raw]
            out[cal[1]]=analyze(fixed,result['samples'])['fg_overlap_fraction']
        yield out


def validate(folder,host,plugin,loads,trace=False,scene='walk',*,control=E26B_DLL):
    cfg=read(folder/'pins.json')
    require(cfg['plugins']=={'U':PINS['master.dll'],'A':control,'B':plugin}
            and cfg['host']==digest(host) and cfg['inputs']==PINS and cfg['n']==4
            and cfg['fmt']==24 and cfg['dimensions']==[3840,2160,2560,1440]
            and not any(cfg[k] for k in ('flags','profile','reset','switch','fail_test',
                                          'fixed_phases','paired','fusion')) and cfg['scene']==scene
            and bool(cfg.get('queue_trace'))==trace and cfg['loads']==loads,folder)
    verify(folder,cfg)
    if trace:
        require(cfg['samples']==192 and cfg['verify']==8 and not (folder/'runs.json').exists(),folder)
        summary=read(folder/'queues.json')
        runs=[(load,arm,load+'-'+arm) for load in loads for arm in 'AB']
        require(set(summary)=={key for _,_,key in runs},folder)
    else:
        recs=read(folder/'runs.json')
        require(compare(recs)==read(folder/'summary.json') and
                [r['load'] for r in recs]==[load for load in loads for _ in range(12)],folder)
        runs=[(r['load'],r['arm'],'{load}-{index:02}-{arm}'.format(**r)) for r in recs]
    for load,arm,key in runs:
        path=folder/(key+'.csv')
        data=rows(path)
        check_schedule(data,load)
        require(['scene',scene] in data and any(r and r[0] in ('compute','calibration')
                                                for r in data)==trace,path)
        log=path.with_suffix('.log').read_text(errors='replace')
        require('PCI 1002:7550 driver 32.0.32031.5009' in log,path)
        check_route(data,log,4)
        for phase in range(1,4):
            hits=[s for s in log.splitlines() if f'dispatch phase={phase}/3 ' in s]
            require(hits and all('fused-785-pair' in s for s in hits),path)
        if trace:
            require(dict(raw=digest(path),**analyze(data,192))==summary[key],path)
    return cfg


def export(out,base,host,trace_host,groups):
    from verify_dll import verify_e26b
    require(digest(base)==E26B_DLL and digest(host)!=digest(trace_host),'host or control mismatch')
    slots=verify_e26b(base)
    e58=image('E58','783-both')['plugin']
    loads=['light','async3','async6','async9','async']
    folders=[OUT/'sweep60',OUT/'sweep60r']
    a=validate(folders[0],host,e58,loads)
    b=validate(folders[1],host,e58,loads[::-1])
    require(a==dict(b,loads=loads) and a['samples']==192 and a['verify']==8,'sweep mismatch')
    trace=OUT/'queues60'
    validate(trace,trace_host,e58,loads[1:],True)
    diagnostics={}
    builds={}
    for group in groups:
        directory=OUT/group
        repeats=directory/'repeats.jsonl'
        confirmations={}
        if repeats.exists():
            for line in repeats.read_text().splitlines():
                item=json.loads(line)
                require(item['name'] not in confirmations,repeats)
                confirmations[item['name']]=item
        for line in (directory/'index.jsonl').read_text().splitlines():
            entry=json.loads(line)
            name=entry['name']
            variant,=entry['variants']
            require(VARIANTS[name]==variant and entry['status']!='failed',name)
            data=image(name,variant)
            require(data['plugin']==entry['dll'] and data['checked_slots']==slots
                    and name not in builds,name)
            builds[name]=dict(data,variant=variant)
            for stage in ('screen','confirm','repeat'):
                folder=directory/(name+'-'+stage)
                if not folder.exists():
                    require(stage not in entry,folder)
                    require(stage!='repeat' or not ('confirm' in entry and entry['status']=='inconclusive'),folder)
                    continue
                if stage=='repeat':
                    prev=read(directory/(name+'-confirm')/'summary.json')
                    selected=[l for l in ('idle','light','heavy','async') if not prev[l]['fg_mean']['repeatable_gain']]
                else:
                    selected=['idle','async'] if stage=='screen' else ['idle','light','heavy','async']
                cfg=validate(folder,host,data['plugin'],selected)
                require((cfg['samples'],cfg['verify'])==((192,8) if stage=='screen' else (480,480)),folder)
                if stage!='repeat':
                    require(entry[stage]=={k:v['fg_mean'] for k,v in read(folder/'summary.json').items()},folder)
                else:
                    item=confirmations.pop(name)
                    first=directory/(name+'-confirm')
                    require(entry['status']=='inconclusive' and item['dll']==data['plugin']
                            and item['repeat']=={k:v['fg_mean'] for k,v in read(folder/'summary.json').items()}
                            and cfg==dict(read(first/'pins.json'),loads=selected)
                            and verify(first,cfg)['sha256']==verify(folder,cfg)['sha256'],folder)
                folders.append(folder)
            probe=OUT/('audit'+name[1:])
            if probe.exists():
                diag=audit(probe)
                arm=image(name+'probe',variant,True)
                require(diag['host']==digest(host) and diag['plugins']['B']==arm['plugin'] and arm['elf']==data['elf']
                        and arm['checked_slots']==slots
                        and diag['physical_phases']==24 and diag['intermediate_tensors']==464
                        and len(diag['projections']['records'])==24
                        and all(diag['dispatches']['candidate'][i]==24 for i in (784,785)),probe)
                diagnostics[name]=diag
            require(name in diagnostics or 'confirm' not in entry,name)
        require(not confirmations,repeats)
    require(set(builds)==set(VARIANTS),'incomplete study')
    windows=[]
    for candidate in ('E63','E64','E65'):
        for suffix,count in [('',480),('repeat',8)]:
            folder=OUT/('near'+candidate[1:]+suffix)
            cfg=validate(folder,host,builds[candidate]['plugin'],['variable'],scene='traverse')
            require((cfg['samples'],cfg['verify'])==(480,count),folder)
            _,parts=segments(folder)
            windows.extend(parts)
            folders.append(folder)
    hashes=[r['raw'] for f in folders for r in read(f/'runs.json')]
    require(len(hashes)==len(set(hashes)),'duplicate timing capture')
    collect(out,folders,trace=None)
    dump(out/'calibration.csv',list(sensitivity(trace)))
    slowest=[]
    dump(out/'intervals.csv',[item for folder in folders for item in phase_table(folder,slowest)])
    dump(out/'slowest.csv',slowest)
    dump(out/'rebuild.csv',[rebuild(v) for v in ['783-control','783-both',*VARIANTS.values()]])
    dump(out/'variable.csv',windows)
    wanted={'783-sparse','783-both'}|{v['variant'] for v in builds.values()}
    for file in ('static.csv','isa.csv'):
        path=out/file if file=='static.csv' else OUT/'isa'/file
        with path.open() as f:
            selected=[r for r in csv.DictReader(f) if r['variant'] in wanted]
        require({r['variant'] for r in selected}==wanted and all(
            r['sha256']==digest(OUT/'images'/r['variant']/'public.elf')
            and (file!='isa.csv' or r['complete']=='True') for r in selected),path)
        dump(out/file,selected)
    for file,obj in [('builds',builds),('diagnostics',diagnostics),
                     ('queues',dict(host=digest(trace_host),plugins=read(trace/'pins.json')['plugins'],
                                    runs=read(trace/'queues.json')))]:
        (out/(file+'.json')).write_bytes((json.dumps(obj,indent=2)+'\n').encode())
    print(len(folders),'crossovers,',len(diagnostics),'probes,',len(builds),'candidates')


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--base',required=True,type=Path)
    p.add_argument('--host',type=Path,default=OUT/'host60/street.exe')
    p.add_argument('--trace-host',type=Path,default=OUT/'trace60/street.exe')
    p.add_argument('--out',required=True,type=Path)
    p.add_argument('groups',nargs='+')
    export(**vars(p.parse_args()))
