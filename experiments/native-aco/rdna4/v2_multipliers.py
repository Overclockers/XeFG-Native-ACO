"""E96. Run isolated multiplier confirmations or recompute their U/A/B evidence."""
import argparse
import json
from statistics import mean

from acceptance import validate_case
from evidence import HERE, dump
from matrix import expected_path
from profile_check import check
from replay import check_route, check_schedule, compare, digest, execute, metrics, parser, require, rows
from v2_build import RAW
from v2_e70 import HOST, OUT, U, plugin
from v2_extents import breakdown
from variable import segments
from verify_dll import _verify, slots

ROOT = OUT/'E96'
DEST = HERE.parent/'results/gfx1201/v2/E96'
NEW_HOST = '8a004b1df83ec9943d6a1573abfcb49628bfbe640ad240c17c797e5d1e45e495'
BASE = 'f186f65bf77fdc5a427d6a4fb353318a5aa35a7e099b3cbc3fb83c69c341bde4'
RELEASE = 'b016550bc1a67de615bf09678a8670a78ffb8d958251c9ed851017448bef8b98'
FINAL = '255038607d8118c5ce7fe0189a4be6c65ef32eb26c73852e2d4c50b47fd77138'
PROBE = 'ce342aeda0b2bb6db51a80809800f829d533bb54a13c7e8c5d2670a8481c46af'
SIZES = {'q':[2560,1440,1706,960], 'u':[3840,2160,2560,1440]}
PATHS = {'q':('frame-gate','fused-759-plain'), 'u':('fused-758-plain','fused-785-pair')}
REPEATS = ('q2','q3','u3')
FULL = ['idle','light','heavy','async']
FACTORS = (2,3,5,6)
MOTION = {'pan':2,'cross':3,'dense':5,'canopy':6,'traverse':6}


def read(path):
    return json.loads(path.read_bytes())


def events(log):
    return [dict(word.split('=',1) for word in line.split() if '=' in word)
            for line in log.splitlines() if 'dispatch phase=' in line]


def unresolved(summary):
    require(set(summary)==set(FULL),'incomplete four-load confirmation')
    if any(metric['repeatable_loss'] for group in summary.values() for metric in group.values()):
        return []
    return [load for load in FULL if not summary[load]['fg_mean']['repeatable_gain']]


def qualify(first, repeat, motion):
    """One fresh crossover per unresolved load. A regression cannot be averaged away."""
    require(set(repeat)==set(unresolved(first)),'unexpected or missing confirmation')
    losses=[f'{load}/{key}' for report in (first,repeat,motion)
            for load,group in report.items() for key,value in group.items() if value['repeatable_loss']]
    measured={**first,**repeat}
    pending=[load for load in FULL if not measured[load]['fg_mean']['repeatable_gain']]
    verdict='regression' if losses else 'uncertain' if pending else 'pass'
    return dict(verdict=verdict,rechecked='|'.join(repeat),unresolved='|'.join(pending),
                losses='|'.join(losses),**{f'{k}_fg_saved_ms':round(measured[k]['fg_mean']['mean'],6)
                                           for k in FULL})


def long_cases(stage):
    if stage=='final':
        for w in SIZES:
            for n in FACTORS:
                yield w,n,'final',f'final-{w}{n}',[]
            yield w,6,'final-switch',f'final-{w}-switch',[]
        return
    if stage=='motion':
        for scene,n in MOTION.items():
            for w in SIZES:
                yield w,n,scene,f'{scene}-{w}{n}',['variable' if scene=='traverse' else 'idle']
        return
    for n in FACTORS:
        for w in SIZES:
            name=f'confirm-{w}{n}'
            if stage=='confirm':
                yield w,n,stage,name,FULL
            elif stage=='recheck':
                folder=ROOT/name
                summary=compare(read(folder/'runs.json'))
                require(summary==read(folder/'summary.json'),folder)
                pending=unresolved(summary)
                if pending:
                    yield w,n,stage,f'recheck-{w}{n}',pending


def final_build():
    path=plugin('E96F')
    cfg=read(path.parents[1]/'build.json')
    require(not cfg['probe'] and cfg['plugin']==digest(path)==FINAL and _verify(path,slots())==254
            and b'PortProfileBegin' not in path.read_bytes()
            and cfg['frame_generator']==digest(HERE.parents[2]/'src/FrameGenerator.cpp'),
            'selected DLL or runtime source changed')
    return path


def run(stage):
    host=OUT/'E96host/street.exe'
    a,b=plugin('E95R'),plugin('E96R')
    require((digest(host),digest(a),digest(b))==(NEW_HOST,BASE,RELEASE),'changed replay inputs')
    if stage=='final':
        b=final_build()
    for w,n,key,name,loads in long_cases(stage):
        folder=ROOT/name
        if (folder/'summary.json').exists():
            continue
        require(not folder.exists() and not (OUT/'pause-timing').exists(),folder)
        print(name,loads,flush=True)
        route=expected_path(SIZES[w],n,24,[],True) if stage=='final' else PATHS[w][1]
        count=8 if stage=='final' and (w,n)!=('u',2) else 480
        args=['--runtime',str(U),'--host',str(host),'--base',str(a),'--test',str(b),
              '--out',str(folder),'--size',*map(str,SIZES[w]),'--n',str(n),
              '--scene',key if key in MOTION else 'walk','--expect',route,
              '--samples','480','--verify',str(count),'--loads',*loads]
        if key=='final-switch':
            args.append('--switch')
        execute(parser().parse_args(args))


def timing(folder, cfg, routes, worst):
    result=read(folder/'runs.json')
    n=cfg['n']
    require(cfg['samples']==480 and not cfg['flags'] and cfg['fmt']==24
            and not cfg['profile'] and not cfg['switch'] and not cfg['reset'],folder)
    require([r['load'] for r in result]==[k for k in cfg['loads'] for _ in range(12)],folder)
    for rec in result:
        path=folder/('{load}-{index:02}-{arm}.csv'.format(**rec))
        data=rows(path)
        check_schedule(data,rec['load'],n)
        if cfg['scene']!='walk':
            require(['scene',cfg['scene']] in data,path)
        log=path.with_suffix('.log').read_text(errors='replace')
        check_route(data,log,n)
        expected=routes[1] if rec['arm']=='B' else routes[0]
        require(all(e['path']==expected and e['directWritten']=='true' for e in events(log)),path)
        require(digest(path)==rec['raw'] and all(rec[k]==v for k,v in metrics(data,n,480).items()),path)
        parts,peak=breakdown(data,n,rec)
        rates={key:val for key,val in rec.items() if isinstance(val,dict)}
        rates.update(parts)
        worst.append(dict(case=folder.name,load=rec['load'],index=rec['index'],arm=rec['arm'],
                          **peak,raw=rec['raw'],
                          **{f'{key}_{stat}':round(value,6) for key,metrics_ in rates.items()
                             for stat,value in metrics_.items()}))
    summary=compare(result)
    require(summary==read(folder/'summary.json'),folder)
    for load,group in summary.items():
        pairs=[r for r in result if r['load']==load and r['index']>=4]
        for key,item in group.items():
            metric,stat=key.split('_')
            a,b=[mean(r[metric][stat] for r in pairs if r['arm']==arm) for arm in 'AB']
            require(abs(a-b-item['mean'])<1e-9,key)
            yield dict(case=folder.name,n=n,load=load,metric=key,A_ms=round(a,6),B_ms=round(b,6),
                       saved_ms=round(a-b,6),saved_pct=round(100*(a-b)/a,3),noise_ms=round(item['control'],6),
                       **{f'pair{i+1}_ms':round(x,6) for i,x in enumerate(item['saved'])},
                       verdict='gain' if item['repeatable_gain'] else 'loss' if item['repeatable_loss'] else 'uncertain')


def cases():
    for w in SIZES:
        for n in FACTORS:
            yield w,n,'idle',w+str(n)
            yield w,n,'audit','audit-'+w+str(n)
            if w+str(n) in REPEATS:
                yield w,n,'repeat','repeat-'+w+str(n)
        for key in 'unshared custom_time forward jitter hud rgba bgra odd drs cut reset switch'.split():
            yield w,{'switch':6,'cut':5,'reset':6}.get(key,3),key,w+'-'+key
        for key in ['copy65',*(['missing759'] if w=='q' else ['missing784','missing785','missing786','decline785'])]:
            yield w,6,key,w+'-'+key


def verify_final(decisions):
    pin=digest(final_build())
    for row in decisions:
        size=next(s for s in SIZES.values() if s[0]==row['width'])
        selected=expected_path(size,row['n'],24,[],True)
        require((selected in ('fused-759-plain','fused-785-pair'))==(row['verdict']=='pass'),
                ('selection disagrees with performance gate',row))
        row['selected']=selected
    for w,n,key,name,_ in long_cases('final'):
        folder=ROOT/name
        cfg=read(folder/'pins.json')
        switch=key=='final-switch'
        require(cfg['host']==NEW_HOST and cfg['plugins']['A']==BASE and cfg['dimensions']==SIZES[w]
                and cfg['n']==n and cfg['fmt']==24 and not cfg['flags'] and cfg['scene']=='walk'
                and cfg['switch']==switch and not cfg['reset'] and not cfg['loads'] and not cfg['profile']
                and cfg['verify']==(480 if (w,n)==('u',2) else 8) and read(folder/'summary.json')=={},name)
        item=validate_case(folder,pin)
        for e in events((folder/'check-B.log').read_text(errors='replace')):
            factor=1+int(e['phase'].split('/')[1])
            require(e['path']==expected_path(SIZES[w],factor,24,[],True) and e['directWritten']=='true',name)
        original=w+'-switch' if switch else ('confirm-' if cfg['verify']==480 else '')+w+str(n)
        require(item['readbacks_sha256']==validate_case(ROOT/original,RELEASE)['readbacks_sha256'],name)
        yield item


def candidate_results():
    table,checks,worst,windows=[],[],[],[]
    results={}
    resources=slots()
    for tag,pin in [('E95R',BASE),('E96R',RELEASE),('E96P',PROBE)]:
        path=plugin(tag)
        require(digest(path)==pin and _verify(path,resources)==254 and
                (b'PortProfileBegin' in path.read_bytes())==(tag=='E96P'),tag)
    short=[(*case,['idle'] if case[2] in ('idle','repeat') else []) for case in cases()]
    long=[case for stage in ('confirm','recheck','motion') for case in long_cases(stage)]
    for w,n,key,name,loads in short+long:
        folder=ROOT/name
        cfg=read(folder/'pins.json')
        old,new=PATHS[w]
        a,b=BASE,RELEASE
        fault=key.startswith(('copy','decline','missing'))
        if fault:
            path=plugin('E96'+key)
            missing=int(key[7:]) if key.startswith('missing') else None
            require(_verify(path,resources,missing)==254-int(missing is not None),name)
            b=digest(path)
            build=read(path.parents[1]/'build.json')
            require(build['fault']==key and build['plugin']==b and
                    build['objects'][str(OUT/'E96R/obj/FrameGenerator.obj')]==digest(OUT/'E96R/obj/FrameGenerator.obj'),key)
        if key=='audit':
            a,b=(RAW if w=='u' else PROBE),PROBE
        host=HOST if fault or key in ('idle','repeat','audit') else NEW_HOST
        size=SIZES[w] if key!='odd' else SIZES[w][:2]+([1707,961] if w=='q' else [2559,1439])
        flags=[key] if key in ('unshared','custom_time','forward','jitter','hud','drs') else ['pad'] if key=='odd' else []
        scene=key if key in MOTION or key=='cut' else 'walk'
        require(cfg['plugins']['A']==a and cfg['n']==n and cfg['host']==host and cfg['dimensions']==size
                and cfg['verify']==(480 if key in MOTION or key in ('confirm','recheck') else 8) and cfg['loads']==loads
                and cfg['flags']==flags and cfg['fmt']=={'rgba':28,'bgra':87}.get(key,24)
                and cfg['scene']==scene and cfg['reset']==(key=='reset')
                and cfg['switch']==(key=='switch') and bool(cfg['profile'])==(key=='audit'),name)
        item=validate_case(folder,b)
        if key in ('repeat','recheck'):
            first=ROOT/(('confirm-' if key=='recheck' else '')+w+str(n))
            require(cfg==dict(read(first/'pins.json'),loads=loads) and
                    item['readbacks_sha256']==validate_case(first,b)['readbacks_sha256'],name)
            require(not {r['raw'] for r in read(first/'runs.json')}.intersection(
                    r['raw'] for r in read(folder/'runs.json')), 'reused measurements')
        log=(folder/'check-B.log').read_text(errors='replace')
        trace=events(log)
        if key=='custom_time':
            require('InterpolationTime override active' in log,name)
        if key in ('missing759','decline785'):
            require(all(e['replay']=='combined-dispatch-declined' and e['fused']=='false' for e in trace),name)
        else:
            expected={new} if loads or key in ('audit','switch','cut','reset','copy65') else {old}
            if key=='drs':
                expected={old,new}
            if key in ('hud','rgba','bgra'):
                expected={'frame-gate'}
            for phase in {e['phase'] for e in trace}:
                require({e['path'] for e in trace if e['phase']==phase}==expected,(name,phase))
        require(all(e['directWritten']==('false' if key=='copy65' else 'true') for e in trace),name)
        if key=='audit':
            mode,paired=('combined','multipliers') if w=='u' else ('tail',False)
            require((cfg['profile'],cfg['paired'])==(mode,paired),name)
            audit=check(folder,n,8,mode,new,paired=paired,write=False)
            require(json.loads(json.dumps(audit))==read(folder/'profile.json'),name)
            item.update(phases=audit['physical_phases'],tensors=audit['intermediate_tensors'],
                        projections=4*len(audit.get('projections',{}).get('records',[])),tails=audit.get('packed_tails',0))
        if loads:
            table.extend(timing(folder,cfg,PATHS[w],worst))
            results[name]=read(folder/'summary.json')
            if key=='traverse':
                windows.extend(segments(folder,n,detailed=True)[1])
        else:
            require(read(folder/'summary.json')=={},name)
        checks.append(dict(case=name,records=item['records'],paths=item['paths'],scene=scene,n=n,
                           replay='|'.join(sorted({e['replay'] for e in trace})),pins=digest(folder/'pins.json'),
                           **{k:item.get(k,'') for k in ('phases','tensors','projections','tails','readbacks_sha256','A','B')}))
    decisions=[]
    for w in SIZES:
        for n in FACTORS:
            case=w+str(n)
            motion={scene:next(iter(results[scene+'-'+case].values()))
                    for scene,factor in MOTION.items() if factor==n}
            decisions.append(dict(width=SIZES[w][0],n=n,motion='|'.join(motion),
                                  **qualify(results['confirm-'+case],results.get('recheck-'+case,{}),motion)))
    return decisions,checks,table,worst,windows


def report():
    decisions,checks,table,worst,windows=candidate_results()
    final=list(verify_final(decisions))
    DEST.mkdir(exist_ok=True,parents=True)
    dump(DEST/'checks.csv',checks)
    dump(DEST/'timing.csv',table)
    dump(DEST/'runs.csv',worst)
    dump(DEST/'segments.csv',windows)
    dump(DEST/'qualification.csv',decisions)
    dump(DEST/'final.csv',final)
    print(len(checks),'cases,',sum(r['records'] for r in checks),'readbacks per arm,',len(table),'metrics')


if __name__=='__main__':
    cli=argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--run',choices=['confirm','recheck','motion','final'])
    stage=cli.parse_args().run
    if stage:
        run(stage)
    else:
        report()
