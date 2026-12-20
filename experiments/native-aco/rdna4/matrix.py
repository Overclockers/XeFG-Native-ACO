"""Run a correctness matrix before confirming a retained candidate."""
from pathlib import Path
import argparse
import json

from replay import execute, parser, OUT, DLL, images, rows, require

SIZES = [(1280,720),(1600,900),(1920,1080),(1920,1200),(2560,1080),
         (2560,1440),(2560,1600),(2880,1620),(2880,1800),(3200,1800),
         (3440,1440),(3840,1080),(3840,1600),(3840,2160),(5120,1440)]


def stress(options):
    """Check positive and negative gates with the measured release and upstream."""
    options.out.mkdir(exist_ok=False,parents=True)
    wide=options.stress=='wide'
    size=[3440,1440,2293,960] if wide else [3840,2160,2560,1440]
    marker='fused-788-plain' if wide else 'fused-785-pair'
    for name in 'jitter hud unshared drs forward rgba bgra switch cut reset'.split():
        print(name,flush=True)
        base=options.forward_base if name=='forward' else options.base
        args=parser().parse_args(['--host',str(options.host),'--runtime',str(options.runtime),
            '--base',str(base),'--test',str(options.test),'--out',str(options.out/name),'--loads'])
        args.size=size
        if name in ('jitter','hud','unshared','drs','forward'):
            args.flags=[name]
        if name in ('rgba','bgra'):
            args.fmt=28 if name=='rgba' else 87
        if name=='switch':
            args.switch=True
            args.n=6
        if name=='cut':
            args.scene='cut'
        args.reset=name=='reset'
        if name in ('cut','reset'):
            args.expect=marker
        execute(args)
        log=(args.out/'check-B.log').read_text(errors='replace')
        if name in ('jitter','hud','unshared','forward','rgba','bgra'):
            require(marker not in log, (name,'unvalidated route'))
        if name=='switch':
            for line in log.splitlines():
                if 'dispatch phase=' in line:
                    if not wide and getattr(options,'expanded',False):
                        expected='fused-758-plain' if 'phase=1/1 ' in line else marker
                        require('path='+expected+' ' in line,'wrong UHD path after multiplier change')
                    elif marker in line:
                        require('/3 ' in line,'unexpected multiplier')
        matches=images(rows(args.out/'check-B.csv'),args.n,8,'hud' in args.flags,args.switch)
        with (options.out/'stress.jsonl').open('a') as f:
            f.write(json.dumps(dict(case=name,records=len(matches),matched=marker in log))+'\n')


def cases():
    for w,h in SIZES:
        yield f'{w}x{h}', [w,h,1706 if (w,h)==(2560,1440) else round(w*2/3),round(h*2/3)], 4, 24, []
    for n in [2,3,5,6]:
        for w,h,x,y in [(3840,2160,2560,1440),(2560,1440,1706,960)]:
            yield f'{w}-{n}x',[w,h,x,y],n,24,[]
    for name,x,y,flags in [
        ('odd',1707,961,['pad']),('halfscale',1280,720,['pixel_mv']),
        ('drs',1707,961,['pad','drs']),('hud',1707,961,['hud','pad']),
        ('jitter',1706,960,['jitter']),('forward',1706,960,['forward']),
        ('unshared',1706,960,['unshared']),('reset',1706,960,[]),
        ('native',2560,1440,[]),('half',2560,1440,['half']),('small',640,360,[])]:
        yield name,[2560,1440,x,y],4,24,flags
    for fmt in [28,87]:
        yield f'color{fmt}',[2560,1440,1706,960],4,fmt,[]
    for scene in ['pan','cross','dense','canopy']:
        yield scene,[2560,1440,1706,960],4,24,[]


def expected_path(size,n,fmt,flags,expanded):
    """Keep pre-E96 QHD expectations available for frozen controls."""
    if fmt!=24:
        return None
    if expanded and size==[3840,2160,2560,1440] and not flags:
        return 'fused-758-plain' if n==2 else 'fused-785-pair'
    if size[:2]==[2560,1440]:
        timing=n==4 or (expanded and not set(flags)&{'unshared','custom_time'})
        eligible=size[2:]==[1706,960] and timing and not set(flags)&{'hud','forward','jitter'}
        return 'fused-759-plain' if eligible else 'fused=false'


def run(options):
    options.out.mkdir(exist_ok=False,parents=True)
    for name,size,n,fmt,flags in cases():
        if options.only and name not in options.only:
            continue
        args=parser().parse_args(['--host',str(options.host),'--runtime',str(options.runtime),
                                  '--base',str(options.base),'--test',str(options.test),
                                  '--out',str(options.out/name),'--loads'])
        if name == 'forward' and options.forward_base:
            args.base = options.forward_base
        args.flags=flags
        args.size=size
        args.fmt=fmt
        args.n=n
        if options.time_multipliers and n!=4:
            args.loads=['idle']
        args.reset=name=='reset'
        if name in ['pan','cross','dense','canopy']:
            args.scene=name
        args.fallback=name in ['native','half','small']
        expanded=getattr(options,'expanded',False)
        if (options.qhd or expanded) and not args.fallback:
            args.expect=expected_path(size,n,fmt,flags,expanded)
        print(name,flush=True)
        execute(args)
        records=images(rows(args.out/'check-B.csv'),n,8,'hud' in flags)
        entry=dict(case=name,records=len(records),resolution=size,multiplier=n,fmt=fmt,
                   flags=flags,expected=args.expect,route='fallback' if args.fallback else 'Full ACO')
        with (options.out/'matrix.jsonl').open('a') as f:
            f.write(json.dumps(entry)+'\n')


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--runtime',type=Path,required=True)
    p.add_argument('--host',type=Path,default=OUT/'host/street.exe')
    p.add_argument('--base',type=Path,default=OUT/'base/bin'/DLL)
    p.add_argument('--test',type=Path,required=True)
    p.add_argument('--out',type=Path,required=True)
    p.add_argument('--only',nargs='+',choices=[r[0] for r in cases()])
    p.add_argument('--forward-base',type=Path,help='Control with corrected forward scatter diagnostics')
    p.add_argument('--qhd',action='store_true')
    p.add_argument('--expanded',action='store_true',help='Check E96 QHD 2x-6x and UHD 3x-6x, retaining 758 at UHD 2x')
    p.add_argument('--stress',choices=['uhd','wide'],help='Run the 10 input and history cases separately')
    p.add_argument('--time-multipliers',action='store_true',help='192-batch idle crossover for 2x, 3x, 5x, 6x')
    opts=p.parse_args()
    if opts.stress:
        require(opts.forward_base and not opts.only and not opts.time_multipliers,'stress control required')
        stress(opts)
    else:
        run(opts)
