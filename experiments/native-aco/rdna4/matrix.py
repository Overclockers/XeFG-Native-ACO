"""Run a correctness matrix before confirming a retained candidate."""
from pathlib import Path
import argparse
import json

from replay import execute, parser, OUT, DLL, images, rows, require

SIZES = [(1280,720),(1600,900),(1920,1080),(1920,1200),(2560,1080),
         (2560,1440),(2560,1600),(2880,1620),(2880,1800),(3200,1800),
         (3440,1440),(3840,1080),(3840,1600),(3840,2160),(5120,1440)]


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
        if options.qhd and size[:2]==[2560,1440] and fmt==24 and not args.fallback:
            eligible = size[2:]==[1706,960] and n==4 and not set(flags)&{'hud','forward','jitter'}
            args.expect='fused-759-plain' if eligible else 'fused=false'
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
    p.add_argument('--time-multipliers',action='store_true',help='192-batch idle crossover for 2x, 3x, 5x, 6x')
    run(p.parse_args())
