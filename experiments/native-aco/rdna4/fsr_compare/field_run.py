"""Compare 6x synthesis using raw MLFI fields, midpoint-only fusion and complete XeFG."""
from pathlib import Path
import argparse
import json
from run import launch, stage, require, rows, sha

CASES=('canopy','walk','traverse')
ARMS=('full','hybrid','fixed','shift')


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('fusion','hybrid','fields','out'):
        p.add_argument(name,type=Path)
    args=p.parse_args()
    folder=args.out.resolve()
    folder.mkdir(parents=True,exist_ok=False)
    for arm in ARMS:
        kind='fields' if arm in ('shift','fixed') else 'fusion' if arm=='full' else 'hybrid'
        build=getattr(args,kind)
        require((build/'variant.txt').read_text()==kind,kind)
        stage(build,folder/arm)
    with (folder/'index.jsonl').open('x') as index:
        def run(arm,key,scene,verify):
            root=folder/arm
            data=launch(root,key,'xe' if arm=='full' else 'fsr','4k','idle',8 if verify else 192,
                        verify,scene,6,arm!='full',verify,fixed_fields=arm=='fixed')
            path=root/(key+'.csv')
            log=rows(path)
            if arm in ('fixed','shift'):
                require(['fields',str(int(arm=='shift'))] in log and ['synthesis','191','480','270','1'] in log,arm)
            index.write(json.dumps(dict(arm=arm,key=key,sha256=sha(path)))+'\n')
            index.flush()
            print(arm,key,'checked' if verify else round(data['fg']['mean'],4),flush=True)
        for scene in CASES:
            for arm in ARMS:
                run(arm,scene,scene,True)
        for i in range(len(ARMS)):
            for arm in ARMS[i:]+ARMS[:i]:
                run(arm,f'time{i}','walk',False)


if __name__=='__main__':
    main()
