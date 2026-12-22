"""Capture the same last generated phase in every 6x arm and verify against scored RGB hashes."""
import argparse
import csv
from pathlib import Path
from field_run import ARMS
from run import launch, require, sha, stage, rows


def capture(root,report,out):
    with (report/'scores.csv').open(newline='') as file:
        expected={(r['scene'],r['arm']):r['output'] for r in csv.DictReader(file)
                  if r['f']=='64' and r['k']=='5'}
    for arm in ARMS:
        dest=out/arm
        stage(root/arm,dest)
        for scene in ('canopy','traverse'):
            launch(dest,scene,'xe' if arm=='full' else 'fsr','4k','idle',8,True,scene,6,arm!='full',
                   True,capture=True,fixed_fields=arm=='fixed')
            gen=dest/'output5.r10'
            ref=dest/'reference5.r10'
            require(sha(gen)==expected[scene,arm],(arm,scene))
            require(['reference','64','5',sha(ref)] in rows(root/arm/(scene+'.csv')),scene)
            gen.rename(out/f'{scene}-{arm}.r10')
            original=out/f'{scene}-ref.r10'
            if original.exists():
                require(sha(ref)==sha(original),scene)
            else:
                ref.rename(original)
            print(scene,arm,'verified',flush=True)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for k in ('runs','report','out'):
        p.add_argument(k,type=Path)
    a=p.parse_args()
    capture(a.runs,a.report,a.out.resolve())
