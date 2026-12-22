"""4K same-input comparison of the padded XeFG geometry pass and dual inference."""
import argparse
from pathlib import Path
import json
from run import launch, stage, rows, require, sha, images

ARMS={'full':('xe',False), 'amd':('fsr',False), 'fsr-x':('fsr',True),
      'xe-x':('xe',True), 'dual':('dual',True)}


def arms(n, route):
    # Legacy only decodes archived reports from the original 2x comparison.
    require(route in ('legacy','fusion','hybrid') and 2<=n<=6, 'unknown route or multiplier')
    if n==2:
        return list(ARMS) if route=='legacy' else ['amd']
    return ['fsr-x'] if route=='hybrid' else ['full','fsr-x','xe-x','dual']


def order(n, route):
    # Rotate the first entry to avoid systematically warming up on one provider.
    a=arms(n,route)
    for i in range(max(4,len(a))):
        i%=len(a)
        yield a[i:]+a[:i]


def check_group(folder,n,scene,count,route):
    common=None
    frames={}
    for label in arms(n,route):
        data=rows(folder/f'{n}-{scene}-{label}.csv')
        require(['fusion',str(int(ARMS[label][1])),str(int(label=='dual'))] in data,label)
        img=images(data,n,count,False)
        ref=[r[1:] for r in data if r[0]=='reference']
        require([(int(f),int(k)) for f,k,_ in ref]==
                [(f,k) for f in range(64,64+count) for k in range(1,n)],'reference order')
        contents=({k:v for k,v in img.items() if k[0]=='input'},ref)
        if common is None:
            common=contents
        require(common==contents,'inputs or reference differ')
        frames[label]=[img['pix',f,k] for f in range(64,64+count) for k in range(n-1)]
    if 'dual' in frames:
        for label in frames.keys()-{'dual'}:
            require(all(a!=b for a,b in zip(frames[label],frames['dual'])),('dual duplicates input arm',label))
    return frames


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('build',type=Path)
    p.add_argument('out',type=Path)
    p.add_argument('--samples',type=int,default=192)
    p.add_argument('--verify',type=int,default=8)
    p.add_argument('--scenes',nargs='+',choices=['walk','canopy','traverse','cross','pan','dense'],
                   default=['canopy','walk','traverse'])
    p.add_argument('--multipliers',nargs='+',type=int,choices=range(2,7))
    args=p.parse_args()
    route=(args.build/'variant.txt').read_text()
    require(route in ('hybrid','fusion'),'Use build.py --hybrid or --fusion')
    if args.multipliers is None:
        args.multipliers=[2,3,4,5,6] if route=='hybrid' else [4,6]
    if not (8<=args.samples<=8192 and 8<=args.verify<=8192):
        p.error('samples and verify must each be between 8 and 8192')
    if any(len(set(values))!=len(values) for values in (args.multipliers,args.scenes)):
        p.error('duplicate scene or multiplier')
    folder=args.out.resolve()
    stage(args.build,folder)
    settings=dict(route=route,samples=args.samples,verify=args.verify,scenes=args.scenes,multipliers=args.multipliers)
    (folder/'config.json').write_text(json.dumps(settings,indent=2))
    with (folder/'index.jsonl').open('x') as index:
        def run(key,label,scene,verify):
            backend,anchor=ARMS[label]
            count=args.verify if verify else args.samples
            r=launch(folder,key,backend,'4k','idle',count,verify,scene,n,anchor,verify)
            index.write(json.dumps(dict(key=key,sha256=sha(folder/(key+'.csv'))))+'\n')
            index.flush()
            print(key,'checked' if verify else round(r['fg']['mean'],4),flush=True)
        for n in args.multipliers:
            for scene in args.scenes:
                for label in arms(n,route):
                    run(f'{n}-{scene}-{label}',label,scene,True)
                check_group(folder,n,scene,args.verify,route)
            for i,group in enumerate(order(n,route)):
                for label in group:
                    run(f'{n}-time-{i}-{label}',label,'walk',False)


if __name__=='__main__':
    main()
