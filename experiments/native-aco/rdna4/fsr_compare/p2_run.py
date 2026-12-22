"""6x P2 ablations on the same 4K input. Keep captures separate from timing."""
import argparse
import json
import statistics as st
from pathlib import Path
from field_run import CASES
from field_report import verify_assets,score
from report import write
from run import launch, stage, require, rows, sha, images, metrics, check_schedule

ARMS=('fields','direct','batch','visibility')


def run(builds,out):
    out.mkdir(parents=True,exist_ok=False)
    for kind,path in zip(ARMS,builds):
        require((path/'variant.txt').read_text()==kind,kind)
        stage(path,out/kind)
    with (out/'manifest.jsonl').open('x') as manifest:
        def start(kind,key,scene,verify):
            d=out/kind
            m=launch(d,key,'fsr','4k','idle',8 if verify else 192,verify,scene,6,True,verify)
            manifest.write(json.dumps(dict(kind=kind,key=key,sha256=sha(d/(key+'.csv'))))+'\n')
            manifest.flush()
            print(kind,key,'checked' if verify else round(m['fg']['mean'],5),flush=True)
        for scene in CASES:
            for arm in ARMS:
                start(arm,scene,scene,True)
        for j in range(4):
            for arm in ARMS[j:]+ARMS[:j]:
                start(arm,f'time{j}','walk',False)


def analyze(root,dest):
    manifest=[json.loads(r) for r in (root/'manifest.jsonl').read_text().splitlines()]
    index={(r['kind'],r['key']):r['sha256'] for r in manifest}
    require(len(index)==len(manifest)==28,'run count')
    assets={arm:verify_assets(root/arm) for arm in ARMS}
    def get(arm,key,scene,quality):
        path=root/arm/(key+'.csv')
        require(sha(path)==index.pop((arm,key)),path)
        data=rows(path)
        for tag in [['scene',scene],['active','f600000001000002','4.0.2'],['fields','1'],
                    ['synthesis','191','480','270','1'],['experiment','1',str(int(quality))],
                    ['config','3840','2160','2560','1440','6',*['0']*5,str(int(quality)),*['0']*4]]:
            require(tag in data,tag)
        check_schedule(data,'idle',6)
        return data
    frames,timing,summary=[],[],[]
    for scene in CASES:
        for arm in ARMS:
            data=get(arm,scene,scene,True)
            img=images(data,6,8,False)
            refs=[r for r in data if r[0] in ('input','reference')]
            if arm=='fields':
                base,expected=img,refs
            require(refs==expected and len(refs)==76,'input or reference mismatch')
            checks=[list(map(int,r[1:])) for r in data if r[0]=='quality']
            require([(r[0],r[1]) for r in checks]==[(f,k) for f in range(64,72) for k in range(1,7)],'quality coverage')
            for f,k,sse,channels,p99,delta,hud in checks:
                require(channels==3840*2160*3,'extent')
                if k==6:
                    require(img['pix',f,5]==img['input',f,0] and not sse,'real copy')
                    continue
                match=img['pix',f,k-1]==base['pix',f,k-1]
                require(match or (arm!='direct' and k!=3),'unexpected change')
                frames.append(dict(arm=arm,scene=scene,f=f,k=k,sse=sse,channels=channels,p99=p99,delta=delta,
                                   hud=hud,match=int(match),output=img['pix',f,k-1]))
    for j in range(4):
        for pos,arm in enumerate(ARMS[j:]+ARMS[:j]):
            data=get(arm,f'time{j}','walk',False)
            require(not any(r[0] in ('quality','reference','pix','input') for r in data),'readback')
            m=metrics(data,6,192)
            timing.append(dict(arm=arm,round=j,position=pos,ms=m['fg']['mean'],first=m['first']['mean'],
                               p95=m['fg']['p95'],batch=m['batch']['mean'],cpu=m['cpu']['mean']))
    for arm in ARMS:
        group=[r for r in frames if r['arm']==arm]
        means={k:round(st.mean(r[k] for r in timing if r['arm']==arm),6) for k in ('ms','first','p95','batch','cpu')}
        per_scene={s:score([r for r in group if r['scene']==s]) for s in CASES}
        summary.append(dict(arm=arm,**means,psnr=score(group),matches=sum(r['match'] for r in group),**per_scene))
    require(not index,'extra runs')
    dest.mkdir(parents=True,exist_ok=False)
    for name,data in [('scores',frames),('runs',timing),('summary',summary),('manifest',manifest)]:
        write(dest/(name+'.csv'),data)
    (dest/'pins.json').write_text(json.dumps(assets,indent=2))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('runs',type=Path)
    p.add_argument('report',type=Path)
    p.add_argument('--builds',nargs=4,type=Path,metavar=('FIELDS','DIRECT','BATCH','VISIBILITY'))
    args=p.parse_args()
    if args.builds:
        run(args.builds,args.runs.resolve())
    analyze(args.runs,args.report)
