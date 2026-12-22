"""Compare the Dedicated ACO switch with native FSR FG 4.0.2, at 2x only."""
import argparse
import csv
import itertools
import json
from pathlib import Path
from run import SIZES, images, launch, require, rows, sha, stage

ARMS = ('off','fsr','xe')
ORDER = tuple(itertools.permutations(ARMS))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('build',type=Path)
    p.add_argument('out',type=Path)
    p.add_argument('--samples',type=int,default=192)
    p.add_argument('--sizes',nargs='+',choices=SIZES,default=list(SIZES))
    p.add_argument('--loads',nargs='+',choices=['idle','async','light','heavy'],default=['idle','async'])
    args = p.parse_args()
    root=args.out.resolve()
    root.mkdir(parents=True,exist_ok=False)
    for sub in ('on','off'):
        folder=root/sub
        stage(args.build,folder)
        if sub=='off':
            ini=folder/'OptiScaler.ini'
            data=ini.read_bytes()
            require(data.count(b'DedicatedAco=1')==1,'expected one enabled switch')
            ini.write_bytes(data.replace(b'DedicatedAco=1',b'DedicatedAco=0'))
            pins=json.loads((folder/'pins.json').read_text())
            pins[ini.name]=sha(ini)
            (folder/'pins.json').write_text(json.dumps(pins,indent=2))
    def path(b):
        return root/('off' if b=='off' else 'on')
    with (root/'runs.csv').open('x',newline='') as raw:
        writer=csv.writer(raw)
        writer.writerow(['size','load','triplet','position','arm','samples','fg_ms','fg_p95','fg_p99','batch_ms','batch_p95','cpu_ms','sha256'])
        for size in args.sizes:
            checks = [launch(path(b),f'{size}-verify-{b}',b,size,'idle',8,True) for b in ARMS]
            require(checks[0]==checks[1]==checks[2],'different inputs')
            outputs=[images(rows(path(b)/f'{size}-verify-{b}.csv'),2,8,False) for b in ('off','xe')]
            print(size,'matched inputs',len(checks[0]),'XeFG changed hashes',sum(v!=outputs[1][k] for k,v in outputs[0].items()),flush=True)
            for load in args.loads:
                for i,order in enumerate(ORDER):
                    for j,b in enumerate(order):
                        key=f'{size}-{load}-{i}-{j}-{b}'
                        r=launch(path(b),key,b,size,load,args.samples,False)
                        writer.writerow([size,load,i,j,b,args.samples,r['fg']['mean'],r['fg']['p95'],r['fg']['p99'],
                                         r['batch']['mean'],r['batch']['p95'],r['cpu']['mean'],sha(path(b)/(key+'.csv'))])
                        raw.flush()
                        print(key,round(r['fg']['mean'],4),flush=True)


if __name__=='__main__':
    main()
