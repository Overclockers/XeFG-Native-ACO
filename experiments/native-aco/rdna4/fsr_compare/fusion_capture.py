"""Re-render the canopy example, keeping only frames identical to measured outputs."""
import argparse
import csv
from pathlib import Path

from fusion import ARMS, arms
from run import launch, stage, require, sha


def capture(build, report, out):
    require((build/'variant.txt').read_text()=='fusion', 'Use build.py --fusion')
    with (report/'scores.csv').open(newline='') as file:
        expected={(int(r['n']),r['arm']):r for r in csv.DictReader(file)
                  if r['scene']=='canopy' and r['f']=='64' and int(r['k'])==int(r['n'])-1}
    stage(build,out)
    for n in (4,6):
        for arm in arms(n,'fusion'):
            backend,anchor=ARMS[arm]
            launch(out,f'{n}-{arm}',backend,'4k','idle',8,True,'canopy',n,anchor,True,capture=True)
            for source,name in [('output',arm),('reference','ref')]:
                raw=out/f'{source}{n-1}.r10'
                require(sha(raw)==expected[n,arm][source], f'{n}-{arm} {source} differs from scored frame')
                raw.replace(out/f'{n}-{name}.r10')
            print(n,arm,'verified',flush=True)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for arg in ('build','report','out'):
        p.add_argument(arg,type=Path)
    args=p.parse_args()
    capture(args.build,args.report,args.out.resolve())
