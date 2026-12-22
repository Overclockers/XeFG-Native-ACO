"""Offline midpoint pilot. Alternate three backends and keep every GPU measurement."""
import argparse
import csv
from pathlib import Path
from run import launch, stage, rows, require, sha

ARMS = {'full': ('xe',False), 'xe-mid': ('xe',True), 'fsr-mid': ('fsr',True)}
# Every position in each triplet is occupied twice by each backend.
ORDER = [(0,1,2), (2,1,0), (1,2,0), (0,2,1), (2,0,1), (1,0,2)]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('build',type=Path)
    p.add_argument('out',type=Path)
    p.add_argument('--samples',type=int,default=192)
    p.add_argument('--verify',type=int,default=8)
    p.add_argument('--scenes',nargs='+',choices=['walk','cross','canopy','pan','dense','traverse'],default=['walk','canopy','cross'])
    p.add_argument('--loads',nargs='*',choices=['idle','async','light','heavy'],default=['idle'])
    p.add_argument('--multipliers',nargs='+',type=int,choices=(4,6),default=[4,6])
    args = p.parse_args()
    folder = args.out.resolve()
    stage(args.build,folder)
    with (folder/'multi.csv').open('x',newline='') as file:
        writer = csv.writer(file)
        writer.writerow(['n','load','run','arm','samples','fg_ms','fg_p95','fg_p99','first_ms','later_each_ms','batch_ms','batch_p95','raw_sha256'])
        for n in args.multipliers:
            for scene in args.scenes:
                checked = []
                for arm,(provider,anchor) in ARMS.items():
                    key=f'{n}-{scene}-check-{arm}'
                    input_hashes=launch(folder,key,provider,'4k','idle',args.verify,True,scene,n,anchor,True)
                    data=rows(folder/(key+'.csv'))
                    refs=[r[1:] for r in data if r[0]=='reference']
                    require(len(refs)==args.verify*(n-1),key)
                    require(len([r for r in data if r[0]=='quality'])==args.verify*n,key)
                    checked.append((input_hashes,refs))
                    print(key,'ok',flush=True)
                require(checked[0]==checked[1]==checked[2], 'nonidentical inputs or ground truth')
            # Check normal jittered inputs too. Quality runs use integer animation ticks and zero jitter.
            hashes=[launch(folder,f'{n}-verify-{arm}',provider,'4k','idle',args.verify,True,'walk',n,anchor)
                    for arm,(provider,anchor) in ARMS.items()]
            require(hashes[0]==hashes[1]==hashes[2], 'timing configuration inputs differ')
            for load in args.loads:
                for i,j in enumerate(v for triplet in ORDER for v in triplet):
                    arm=list(ARMS)[j]
                    provider,anchor=ARMS[arm]
                    key=f'{n}-{load}-{i}-{arm}'
                    r=launch(folder,key,provider,'4k',load,args.samples,False,'walk',n,anchor)
                    writer.writerow([n,load,i,arm,args.samples,r['fg']['mean'],r['fg']['p95'],r['fg']['p99'],
                                     r['first']['mean'],r['later']['mean']/(n-2),r['batch']['mean'],r['batch']['p95'],
                                     sha(folder/(key+'.csv'))])
                    file.flush()
                    print(key,round(r['fg']['mean'],4),flush=True)


if __name__=='__main__':
    main()
