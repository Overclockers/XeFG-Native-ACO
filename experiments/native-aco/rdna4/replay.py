"""Isolated RX 9070 XT replay. The host never installs or registers a plugin."""
import argparse
import csv
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import statistics as st
import subprocess

from candidate import ROOT, OUT, DLL, digest

REPLAY = Path(__file__).resolve().parents[1]/'rdna3/replay'
PINS = {name: h for h, name in (line.split() for line in
        (REPLAY/'runtime.sha256').read_text().splitlines())}
LOADS = {'idle': (0,0), 'light': (2,0), 'heavy': (24,0), 'async': (2,12)}


def require(ok, detail):
    if not ok:
        raise ValueError(detail)


def rows(path):
    with path.open(encoding='utf-8', errors='replace') as f:
        lines = list(csv.reader(f))
    require(lines and lines[-1] == ['DONE'] and lines[0][0].startswith('adapter=1002:7550 '), path)
    return lines


def images(data, n, count, hud):
    records = [r for r in data if r and r[0] in ('pix', 'input')]
    expected = {(kind, f, i) for f in [*range(4), *range(64,64+count)]
                for kind, size in [('pix', n), ('input', 3+int(hud))] for i in range(size)}
    got = {(k,int(f),int(i)): h for k,f,i,h in records}
    require(len(records) == len(got) and set(got) == expected, 'missing or duplicate readback')
    require(all(re.fullmatch('[0-9a-f]{64}', h) for h in got.values()), 'invalid image digest')
    return got


def stats(values):
    ordered = sorted(values)
    return dict(mean=st.mean(values), median=st.median(values),
                p95=ordered[math.ceil(.95*len(values))-1], p99=ordered[math.ceil(.99*len(values))-1])


def metrics(data, n, samples):
    def rate(key):
        value, = [int(r[1]) for r in data if r[0] == key]
        require(value > 0, key)
        return 1000 / value
    gpu, cpu = rate('rate'), rate('cpurate')
    ticks = [list(map(int,r[1:])) for r in data if r[0]=='ticks']
    submits = [list(map(int,r[1:])) for r in data if r[0]=='cpu']
    require([r[0] for r in ticks] == list(range(64+samples)), 'timestamp count')
    require([(f,p) for f,p,_,_ in submits] == [(f,p) for f in range(64+samples)
            for p in range(1,n)], 'CPU sequence')
    require(all(end>=start for _,_,start,end in submits), 'negative CPU interval')
    fields = {k:[] for k in ['first','later','fg','batch','cpu']}
    for f,*t in ticks[64:]:
        require(len(t) == 2*n+1 and sorted(t) == t and t[-1]>t[0], 'bad GPU timestamps')
        phases = [(t[i+1]-t[i])*gpu for i in range(2,2*n,2)]
        fields['first'].append(phases[0])
        fields['later'].append(sum(phases[1:]))
        fields['fg'].append(sum(phases))
        fields['batch'].append((t[-1]-t[0])*gpu)
        fields['cpu'].append(sum(end-start for _,_,start,end in submits[f*(n-1):(f+1)*(n-1)])*cpu)
    return {name:stats(v) for name,v in fields.items()}


def check_route(data, log, n, fallback=False):
    require('[error]' not in log and 'gfx1201' in log, 'driver or plugin failure')
    if fallback:
        require(['ui','ACO: network only'] in data, 'unexpected fallback')
        return
    require(['ui','Full ACO: active (dedicated)'] in data, 'Full ACO inactive')
    for i in range(1,n):
        events = [s for s in log.splitlines() if f'dispatch phase={i}/{n-1} ' in s]
        require(events and all(('mask=15 expected=15 ' in s or (i>1 and 'mask=12 expected=12 ' in s))
                and 'nativeImages=true' in s and 'featureRecorded=true' in s
                and 'composeRecorded=true' in s and 'indirect=false' in s and 'unclassified=0 ' in s
                for s in events), f'incomplete phase {i}')


def execute(args):
    require(args.profile != 'tensors' or not args.expect, 'Tensor instrumentation splits the tail')
    require(args.profile != 'tail' or (args.expect == 'fused-759-plain' and
            args.size == [2560,1440,1706,960] and args.n == 4), 'Tail diagnostic requires E25')
    run = args.out.resolve()
    host = args.host.resolve()
    runtime = args.runtime.resolve()
    base, test = args.base.resolve(), args.test.resolve()
    if args.loads:
        for dll in (base,test):
            require(b'PortProfileBegin' not in dll.read_bytes(), 'Probe builds cannot be timed')
    plugins = {'A':base, 'B':test}
    run.mkdir(parents=True, exist_ok=False)
    for key,h in PINS.items():
        src = runtime/key
        if key=='master.dll' and not src.exists():
            src = runtime/DLL
        require(digest(src)==h, key)
        if key=='master.dll':
            plugins['U']=src
        else:
            shutil.copyfile(src,run/key)
    config = dict(host=digest(host), plugins={k:digest(v) for k,v in plugins.items()},
                  inputs=PINS, dimensions=args.size, n=args.n, fmt=args.fmt, flags=args.flags,
                  samples=args.samples, verify=args.verify, loads=args.loads, scene=args.scene,
                  profile=args.profile, reset=args.reset)
    (run/'pins.json').write_text(json.dumps(config,indent=2))
    w,h,x,y=args.size
    env={k:v for k,v in os.environ.items() if not k.upper().startswith(
         ('DLSSG_TO_XEFG_','RTXMFG_','XEFG_','GFX12_','STREET_','LAB_','TEST_','R6','R5','R4','PICK_','DUMP_'))}
    env.update(TEST_PCI=str(0x7550), TEST_W=str(w),TEST_H=str(h),TEST_X=str(x),TEST_Y=str(y),
               TEST_FMT=str(args.fmt),STREET_PROFILE_OFFSET='0',STREET_PROFILE_SPREAD='1',
               STREET_DELAY_ITER='0',R611_SCHEDULE='cal',LAB_COLD='1',R611_NOPROBE='1')
    env.update({'LAB_'+f.upper():'1' for f in args.flags})
    if args.reset:
        env['GFX12_RESET']='1'
    if args.profile or args.reset or args.fallback:
        require(not args.loads, 'Diagnostics and fallback verification cannot be timed')
    if args.scene=='close':
        env['R578_CLOSE']='1'
    if args.scene not in ('walk','close','fixed'):
        env['GFX12_SCENE']=args.scene
    def launch(arm, key, count, verify, load):
        views,passes=LOADS[load]
        require(not passes or args.n==4, 'calibrated async load requires 4x')
        plugin=run/DLL
        shutil.copyfile(plugins[arm],plugin)
        require(digest(plugin)==config['plugins'][arm], 'plugin changed')
        cfg=dict(env,STREET_EXTRA_VIEWS=str(views),TEST_SETTLE_MS='2600' if arm=='U' else '0')
        if args.profile and arm!='U':
            cfg['GFX12_PROFILE']='1'
            if args.profile=='tail':
                cfg['XEFG_AUDIT_TAIL']='1'
                if arm=='A':
                    cfg['XEFG_REFERENCE_TAIL']='1'
            if args.profile=='tensors':
                cfg['GFX12_TENSORS']='1'
        with (run/(key+'.txt')).open('wb') as output:
            subprocess.run([host,plugin,str(args.n),str(count),'fixed' if args.scene=='fixed' else 'walk',
                            '16',str(passes),'verify' if verify else 'time'],cwd=run,env=cfg,
                           stdout=output,stderr=subprocess.STDOUT,timeout=600,check=True)
        path=run/(key+'.csv')
        (run/'host-only.csv').rename(path)
        log=run/(key+'.log')
        plugin.with_suffix('.log').rename(log)
        data=rows(path)
        if args.scene in ('pan','cross','dense','canopy'):
            require(['scene',args.scene] in data, 'host lacks requested scene')
        require(['config',*map(str,[w,h,x,y,args.n])] in [r[:6] for r in data], 'configuration')
        if passes:
            require(['schedule','cal','6','2','2','2'] in data, 'missing compute load')
        if arm!='U':
            text=log.read_text(errors='replace')
            check_route(data,text,args.n,args.fallback)
            if args.expect and arm=='B':
                for i in range(1,args.n):
                    require(any(f'dispatch phase={i}/{args.n-1} ' in line and args.expect in line
                                for line in text.splitlines()), ('missing route',args.expect,i))
        return data

    reference=None
    for arm in 'UAB':
        data=launch(arm,'check-'+arm,args.verify,True,'idle')
        got=images(data,args.n,args.verify,'hud' in args.flags)
        if reference is None:
            reference=got
        diff=[k for k,v in got.items() if reference[k]!=v]
        require(not diff, (arm,len(diff),diff[:6]))
        print('verified',arm,len(got),flush=True)
    if args.profile:
        from profile_check import check
        check(run,args.n,args.verify,args.profile,args.expect,'forward' in args.flags)
    result=[]
    for load in args.loads:
        for i,arm in enumerate('AAAAABBABAAB'):
            key=f'{load}-{i:02}-{arm}'
            data=launch(arm,key,args.samples,False,load)
            rec=dict(load=load,index=i,arm=arm,raw=digest(run/(key+'.csv')),
                     **metrics(data,args.n,args.samples))
            result.append(rec)
            (run/'runs.json').write_text(json.dumps(result,indent=2))
            print(key,*(round(rec[k]['mean'],5) for k in ('fg','batch','first')),flush=True)
    (run/'summary.json').write_text(json.dumps(compare(result),indent=2))


def compare(records):
    report={}
    for load in sorted(set(r['load'] for r in records)):
        group=[r for r in records if r['load']==load]
        require(''.join(r['arm'] for r in group)=='AAAAABBABAAB'
                and [r['index'] for r in group]==list(range(12)), 'incomplete crossover')
        report[load]={}
        for field,stat in [('fg','mean'),('batch','mean'),('first','mean'),
                           ('fg','p95'),('batch','p95'),('first','p95')]:
            v=[r[field][stat] for r in group]
            noise=max(abs(v[0]-v[1]),abs(v[2]-v[3]))
            diffs=[v[i]-v[j] for i,j in [(4,5),(7,6),(9,8),(10,11)]]
            report[load][field+'_'+stat]=dict(control=noise,saved=diffs,mean=st.mean(diffs),
                repeatable_gain=all(x>noise for x in diffs),
                repeatable_loss=all(x < -noise for x in diffs))
    return report


def parser():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--runtime',type=Path,required=True)
    p.add_argument('--host',type=Path,default=OUT/'host/street.exe')
    p.add_argument('--base',type=Path,default=OUT/'base/bin'/DLL)
    p.add_argument('--test',type=Path,required=True)
    p.add_argument('--out',type=Path,required=True)
    p.add_argument('--n',type=int,choices=range(2,7),default=4)
    p.add_argument('--size',type=int,nargs=4,default=[3840,2160,2560,1440])
    p.add_argument('--fmt',type=int,choices=[24,28,87],default=24)
    p.add_argument('--flags',nargs='*',default=[],choices=['hud','pad','jitter','forward','zero','drs','half','unshared','pixel_mv'])
    p.add_argument('--scene',choices=['walk','close','fixed','pan','cross','dense','canopy'],default='walk')
    p.add_argument('--fallback',action='store_true')
    p.add_argument('--profile',choices=['physical','tensors','tail'])
    p.add_argument('--reset',action='store_true')
    p.add_argument('--expect',help='Required candidate diagnostic substring on every phase')
    p.add_argument('--verify',type=int,choices=[8,480],default=8)
    p.add_argument('--samples',type=int,choices=[192,480],default=192)
    p.add_argument('--loads',choices=LOADS,nargs='*',default=['idle'])
    return p


if __name__=='__main__':
    execute(parser().parse_args())
