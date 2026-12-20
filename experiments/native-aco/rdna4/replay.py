"""Isolated RX 9070 XT replay. The host never installs or registers a plugin."""
import argparse
import csv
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
LOADS = {'idle': (0,0), 'light': (2,0), 'heavy': (24,0), 'async': (2,12), 'variable': (0,12)}
LOADS.update({f'async{n}':(2,n) for n in (3,6,9)})


def check_schedule(data,load,n=4):
    passes=LOADS[load][1]
    require(2<=n<=6,'unsupported multiplier')
    expected=[]
    if passes:
        first=6 if passes==12 else 3
        ends=[0]+[first+(passes-first)*i//(n-1) for i in range(n)]
        expected=[['schedule','cal',*[str(b-a) for a,b in zip(ends,ends[1:])]]]
    require([r for r in data if r and r[0]=='schedule']==expected,('unexpected async schedule',load))


def require(ok, detail):
    if not ok:
        raise ValueError(detail)


def rows(path):
    with path.open(encoding='utf-8', errors='replace') as f:
        lines = list(csv.reader(f))
    require(lines and lines[-1] == ['DONE'] and lines[0][0].startswith('adapter=1002:7550 '), path)
    return lines


def images(data, n, count, hud, switch=False):
    pattern=(4,2,3,4,5,6,4,4)
    if switch:
        require([(int(r[1]),int(r[2])) for r in data if r and r[0]=='multiplier']
                ==[(i,pattern[i%8]) for i in range(count+64)], 'multiplier sequence')
    records = [r for r in data if r and r[0] in ('pix', 'input')]
    expected = {(kind, f, i) for f in [*range(4), *range(64,64+count)]
                for kind, size in [('pix', pattern[f%8] if switch else n),
                                   ('input', 3+int(hud))] for i in range(size)}
    got = {(k,int(f),int(i)): h for k,f,i,h in records}
    require(len(records) == len(got) and set(got) == expected, 'missing or duplicate readback')
    require(all(re.fullmatch('[0-9a-f]{64}', h) for h in got.values()), 'invalid image digest')
    return got


def stats(values):
    ordered = sorted(values)
    return dict(mean=st.mean(values), median=st.median(values),
                p95=ordered[math.ceil(.95*len(values))-1], p99=ordered[math.ceil(.99*len(values))-1])


def measurements(data, n, samples, window=None):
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
    queue=[list(map(int,r[1:])) for r in data if r[0]=='submit']
    if queue:
        require([(f,p) for f,p,_,_ in queue]==[(f,p) for f,p,_,_ in submits]
                and all(end>=start for _,_,start,end in queue),'submission timestamps')
        fields['submit']=[]
    for f,*t in ticks[64:]:
        require(len(t) == 2*n+1 and sorted(t) == t and t[-1]>t[0], 'bad GPU timestamps')
        if window is not None and f%480//40!=window:
            continue
        phases = [(t[i+1]-t[i])*gpu for i in range(2,2*n,2)]
        fields['first'].append(phases[0])
        fields['later'].append(sum(phases[1:]))
        fields['fg'].append(sum(phases))
        fields['batch'].append((t[-1]-t[0])*gpu)
        fields['cpu'].append(sum(end-start for _,_,start,end in submits[f*(n-1):(f+1)*(n-1)])*cpu)
        if queue:
            fields['submit'].append(sum(end-start for _,_,start,end in queue[f*(n-1):(f+1)*(n-1)])*cpu)
    return fields


def metrics(data, n, samples, window=None):
    return {name:stats(v) for name,v in measurements(data,n,samples,window).items()}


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
    if args.trace_queues:
        require(args.n==4 and args.samples==192 and args.loads and all(
            load in ('async3','async6','async9','async') for load in args.loads)
            and not (args.profile or args.verified or args.fallback or args.flags or args.switch
                     or args.reset or args.fail_test or args.fixed_phases),'invalid queue diagnostic')
    if args.fusion:
        require(args.profile in ('physical','tensors') and args.n==4 and
                args.size==[3840,2160,2560,1440] and not args.flags and not args.paired,'fusion audit mode')
        build=json.loads((args.test.resolve().parents[1]/'build.json').read_bytes())
        expected={'E17':{'645':'645-fuse1'},'E18':{'671':'671-audit10'},
                  'E19':{'648':'648-fuse4'},'E30':{'645':'645-strips'}}[args.fusion]
        require(build['probe'] and build['plugin']==digest(args.test) and
                {k:v['variant'] for k,v in build['variants'].items()}==expected,'fusion build identity')
    if args.verified:
        require(args.loads and not (args.profile or args.fail_test or args.fallback or args.switch
                or args.reset or args.fixed_phases), 'reuse only an identical standard Release verification')
    if args.paired:
        require(args.profile in ('tensors','physical','projections','combined') and
                (args.n==4 or args.paired=='multipliers') and
                args.size==[3840,2160,2560,1440] and not args.flags,'paired audit mode')
        if args.paired!='multipliers':
            build=json.loads((args.test.resolve().parents[1]/'build.json').read_bytes())
            require(build['probe'] and build['plugin']==digest(args.test),'paired probe identity')
        if args.paired=='multipliers':
            from v2_build import RAW
            from verify_dll import verify_dll
            require(args.n!=4 and args.profile=='combined' and args.fmt==24 and not args.loads
                    and digest(args.base)==RAW and b'PortProfileBegin' in args.test.read_bytes()
                    and verify_dll(args.test)==254, 'expected a full multiplier audit against RAW')
        elif args.paired in ('v2','v2split','v2capture'):
            from v2_build import verify, RAW
            require(digest(args.base)==RAW and not args.loads and args.fmt==24
                    and args.profile in ('physical','combined','projections','tensors'),
                    'V2 diagnostics require the frozen raw control and 4K R10')
            info=verify(args.test.resolve(),True)
            if info['case'] in ('E82','E83','E85'):
                require(info.get('audit') and args.profile=='combined','tensor decoder requires combined audit')
            if args.v2_tail:
                require(info.get('audit') and args.profile=='combined' and args.paired=='v2'
                        and info['case'] in ('v6','E78','E78c','E79a','E79b','E80a','E80b'),
                        'tail export requires V2 UHD probe')
            require(info['case']!='E78c' or args.v2_tail,'missing counter export')
            if info['case'] in ('E74','E75'):
                require(info.get('audit') and args.profile=='combined','quad decoder requires combined audit')
            require((info['case']=='E71')==(args.paired=='v2capture'),'wrong capture identity')
            if args.paired!='v2' or info['case']=='E73':
                require(info.get('audit') and args.profile in ('physical','combined'),
                        'V2 readback overlay required')
            if args.paired=='v2capture':
                require(args.profile=='combined','capture requires complete projection readback')
        elif args.paired=='trial':
            from verify_dll import verify_trial
            verify_trial(build,args.test)
        else:
            producer='783-sparse' if args.paired=='offsets' else '783-omit1'
            require(build['paired'] and {k:v['variant'] for k,v in build['variants'].items()}==
                        {'784':producer,'785':'758-omit1','786':'736-omit1'},'paired build identity')
    require(not args.v2_tail or args.paired=='v2','tail export needs paired control')
    planar=False
    if args.fixed_phases:
        path=args.test.resolve().parents[1]/'build.json'
        if path.is_file() and json.loads(path.read_bytes()).get('case')=='E88':
            from v2_build import verify
            planar=verify(args.test.resolve(),bool(args.profile))['case']=='E88'
    require(not args.fixed_phases or (args.n==4 and args.size==[3840,2160,2560,1440]
            and not args.flags and args.scene=='walk' and args.fmt==24 and not args.reset
            and not args.switch and not args.fail_test and not args.fallback), 'fixed 4x schedule required')
    require(not args.switch or (args.n==6 and not args.profile and not args.loads), 'switch mode')
    require(not args.fail_test or (not args.loads and not args.profile and not args.expect
            and not args.switch and not args.fallback), 'self-test failure is verification only')
    require(args.profile != 'tensors' or not args.expect, 'Tensor instrumentation splits the tail')
    required_path='replay=combined-dispatch-declined' if args.paired=='v2split' else 'fused-785-pair'
    require(args.profile not in ('projections','combined') or (args.paired and args.expect==required_path),
            'Projection readback requires the guarded UHD candidate')
    tails={'fused-759-plain':[2560,1440,1706,960],'fused-759-1920':[1920,1080,1280,720],
           'fused-759-3440':[3440,1440,2293,960],'fused-787-plain':[1920,1080,1280,720],
           'fused-788-plain':[3440,1440,2293,960]}
    require(args.profile != 'tail' or (tails.get(args.expect)==args.size and
            (args.n==4 or args.expect=='fused-759-plain')),
            'Tail diagnostic requires the exact E25 or E26 extent')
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
                  profile=args.profile, reset=args.reset, switch=args.switch, fail_test=args.fail_test,
                  fixed_phases=args.fixed_phases, paired=args.paired, fusion=args.fusion)
    if args.paired in ('v2','v2split','v2capture'):
        config['v2_case']=info['case']
        if args.v2_tail:
            config['v2_tail']=True
    if args.trace_queues:
        config['queue_trace']=True
    if args.verified:
        source=args.verified.resolve()
        old=json.loads((source/'pins.json').read_bytes())
        old.setdefault('paired',False)
        old.setdefault('fixed_phases',False)
        require(not old['loads'] and (source/'summary.json').read_bytes().strip()==b'{}',
                'incomplete standalone verification')
        require(all(old.get(key)==val for key,val in config.items() if key not in ('samples','loads')),
                'verification environment changed')
        config['verified_pins']=digest(source/'pins.json')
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
    if args.switch:
        env['GFX12_SWITCH']='1'
    if args.profile or args.reset or args.fallback or 'custom_time' in args.flags:
        require(not args.loads, 'Diagnostics and fallback verification cannot be timed')
    if args.scene=='close':
        env['R578_CLOSE']='1'
    if args.scene not in ('walk','close','fixed'):
        env['GFX12_SCENE']=args.scene
    def launch(arm, key, count, verify, load):
        views,passes=LOADS[load]
        plugin=run/DLL
        if verify and args.verified:
            for ext in ('.csv','.txt','.log'):
                shutil.copyfile(source/(key+ext),run/(key+ext))
            data=rows(run/(key+'.csv'))
            if arm!='U':
                content=(run/(key+'.log')).read_text(errors='replace')
                check_route(data,content,args.n)
                if args.expect and arm=='B':
                    for phase in range(1,args.n):
                        require(any(f'dispatch phase={phase}/{args.n-1} ' in s and args.expect in s
                                    for s in content.splitlines()),'previously verified route differs')
            return data
        shutil.copyfile(plugins[arm],plugin)
        require(digest(plugin)==config['plugins'][arm], 'plugin changed')
        cfg=dict(env,STREET_EXTRA_VIEWS=str(views),TEST_SETTLE_MS='2600' if arm=='U' else '0')
        if load=='variable':
            cfg['GFX12_VARIABLE']='1'
        if args.fixed_phases and arm=='B':
            cfg['GFX12_FIXED_PHASES']='1'
        if args.fail_test and arm!='U':
            cfg['DLSSG_TO_XEFG_WMMA_SELFTEST']='fail'
        if args.profile and arm!='U':
            cfg['GFX12_PROFILE']='1'
            if arm=='B' and args.paired in ('v2','v2capture','v2split'):
                if info['case'] in ('E82','E85'):
                    cfg['XEFG_V2_EVEN']='1'
                if info['case'] in ('E83','E85'):
                    cfg['XEFG_V2_LANE']='1'
                if args.v2_tail:
                    cfg['XEFG_AUDIT_TAIL']='1'
                    if info['case']=='E78c':
                        cfg['XEFG_V2_COUNT']='1'
                if info['case']=='E73':
                    cfg['XEFG_V2_FIXED']='1'
                if info['case'] in ('E74','E75'):
                    cfg['XEFG_V2_DUAL' if info['case']=='E74' else 'XEFG_V2_CAM']='1'
                if args.paired=='v2capture':
                    cfg.update(XEFG_V2_CAPTURE='1',XEFG_AUDIT_TAIL='1')
                if args.paired=='v2split':
                    cfg['XEFG_V2_DECLINE']='1'
            if args.profile=='tail':
                cfg['XEFG_AUDIT_TAIL']='1'
                if arm=='A':
                    cfg['XEFG_REFERENCE_TAIL']='1'
            if args.profile in ('tensors','combined'):
                cfg['GFX12_TENSORS']='1'
            if args.profile in ('projections','combined'):
                cfg['XEFG_PROJECTION_AUDIT']='1'
        with (run/(key+'.txt')).open('wb') as output:
            subprocess.run([host,plugin,str(args.n),str(count),'fixed' if args.scene=='fixed' else 'walk',
                            '16',str(passes),'verify' if verify else 'time'],cwd=run,env=cfg,
                           stdout=output,stderr=subprocess.STDOUT,
                           timeout=2400 if args.profile=='combined' and count==480 else 600,check=True)
        path=run/(key+'.csv')
        (run/'host-only.csv').rename(path)
        log=run/(key+'.log')
        plugin.with_suffix('.log').rename(log)
        data=rows(path)
        if args.scene in ('pan','cross','dense','canopy','cut','traverse'):
            require(['scene',args.scene] in data, 'host lacks requested scene')
        if args.scene=='cut':
            require([r for r in data if r and r[0]=='cut']==[['cut','68']], 'missing cut')
        require(['config',*map(str,[w,h,x,y,args.n])] in [r[:6] for r in data], 'configuration')
        check_schedule(data,load,args.n)
        require(any(r and r[0] in ('compute','calibration') for r in data)==bool(passes and args.trace_queues),
                'instrumented and ordinary hosts cannot be interchanged')
        if load=='variable':
            schedule=[3,5,9,6,4,10,14,8,5,4,7,3]
            require([r for r in data if r and r[0]=='views']==[
                ['views',str(f),str(schedule[f%480//40])] for f in range(count+64)],
                'unexpected variable drawing load')
        if arm!='U':
            text=log.read_text(errors='replace')
            if 'custom_time' in args.flags:
                require('InterpolationTime override active' in text,'custom timing not exercised')
            if args.fixed_phases and arm=='B':
                for index,op in enumerate((1,2,2)):
                    marker='E88 planar' if planar else 'E28 joint'
                    require(f'{marker} flow phase {index} operation {op}' in text,'inactive '+marker)
            if args.fail_test:
                require('[error]' not in text and 'another layout' in text and
                        ['ui','ACO: off'] in data and ['ui','Full ACO: active (dedicated)'] not in data,
                        'unverified self-test fallback')
            else:
                for factor in (range(2,7) if args.switch else (args.n,)):
                    check_route(data,text,factor,args.fallback)
            if args.expect and arm=='B':
                for i in range(1,args.n):
                    require(any(f'dispatch phase={i}/{args.n-1} ' in line and args.expect in line
                                for line in text.splitlines()), ('missing route',args.expect,i))
        return data

    reference=None
    for arm in 'UAB':
        data=launch(arm,'check-'+arm,args.verify,True,'idle')
        got=images(data,args.n,args.verify,'hud' in args.flags,args.switch)
        if reference is None:
            reference=got
        diff=[k for k,v in got.items() if reference[k]!=v]
        require(not diff, (arm,len(diff),diff[:6]))
        print('verified',arm,len(got),flush=True)
    if args.profile:
        from profile_check import check
        check(run,args.n,args.verify,args.profile,args.expect,'forward' in args.flags,args.paired,args.fusion)
    if args.trace_queues:
        from queue_trace import analyze
        trace={}
        for load in args.loads:
            for arm in 'AB':
                key=f'{load}-{arm}'
                data=launch(arm,key,args.samples,False,load)
                trace[key]=dict(raw=digest(run/(key+'.csv')),**analyze(data,args.samples))
                print(key,trace[key]['fg_overlap_fraction'],flush=True)
        (run/'queues.json').write_text(json.dumps(trace,indent=2))
        return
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
    p.add_argument('--v2-tail',action='store_true')
    p.add_argument('--runtime',type=Path,required=True)
    p.add_argument('--host',type=Path,default=OUT/'host/street.exe')
    p.add_argument('--base',type=Path,default=OUT/'base/bin'/DLL)
    p.add_argument('--test',type=Path,required=True)
    p.add_argument('--out',type=Path,required=True)
    p.add_argument('--n',type=int,choices=range(2,7),default=4)
    p.add_argument('--size',type=int,nargs=4,default=[3840,2160,2560,1440])
    p.add_argument('--fmt',type=int,choices=[24,28,87],default=24)
    p.add_argument('--flags',nargs='*',default=[],choices=['hud','pad','jitter','forward','zero','drs','half','unshared','pixel_mv','custom_time'])
    p.add_argument('--scene',choices=['walk','close','fixed','pan','cross','dense','canopy','cut','traverse'],default='walk')
    p.add_argument('--fallback',action='store_true')
    p.add_argument('--profile',choices=['physical','tensors','tail','projections','combined'])
    p.add_argument('--trace-queues',action='store_true',help='Compute timestamps only, no performance verdict')
    p.add_argument('--reset',action='store_true')
    p.add_argument('--switch',action='store_true')
    p.add_argument('--fixed-phases',action='store_true',help='Declare the offline 4x phase sequence for E28 or E88')
    p.add_argument('--paired',nargs='?',const='plain',default=False,choices=['plain','offsets','trial','v2','v2capture','v2split','multipliers'],
                   help='Audit the exact 784 / 785 / 786 dispatch mapping')
    p.add_argument('--fusion',choices=['E17','E18','E19','E30'],help='Audit a specific dispatch substitution')
    p.add_argument('--fail-test',action='store_true')
    p.add_argument('--expect',help='Required candidate diagnostic substring on every phase')
    p.add_argument('--verify',type=int,choices=[8,480],default=8)
    p.add_argument('--verified',type=Path,help='Recheck a completed standalone U/A/B run with identical pins')
    p.add_argument('--samples',type=int,choices=[192,480],default=192)
    p.add_argument('--loads',choices=LOADS,nargs='*',default=['idle'])
    return p


if __name__=='__main__':
    execute(parser().parse_args())
