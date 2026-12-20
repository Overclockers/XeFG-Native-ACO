"""Serial V2 verification and screening of prebuilt, hash-checked candidates."""
import argparse
import shutil
from v2_e70 import OUT, ORIGINAL, ORDINARY, U, plugin, require, verify, digest, HOST, parser, execute, export
from v2_build import CASES


def replay(name,base,test,extra=(),loads=()):
    if loads:
        import time
        while (OUT/'pause-timing').exists():
            time.sleep(2)
    require(digest(ORDINARY)==HOST and shutil.disk_usage(OUT).free>3*1024**3,'host or free space')
    argv=['--runtime',str(U),'--host',str(ORDINARY),'--base',str(base),'--test',str(test),
          '--out',str(OUT/name),'--expect','replay=combined-dispatch-declined' if 'v2split' in extra
          else 'fused-785-pair','--verify','8','--samples','192','--loads',*loads,*extra]
    print(name,flush=True)
    execute(parser().parse_args(argv))


def run(case,split,shadow,screen):
    control=plugin('E70R3')
    anchor=verify(control,False)
    release=plugin(case+'R')
    probe=plugin(case+'P')
    a,b=verify(release,False),verify(probe,True)
    require(a['case']==b['case']==case and a['slots']==b['slots'] and
            a['objects']==anchor['objects'] and
            {int(k) for k,h in a['slots'].items() if anchor['slots'][k]!=h}==set(CASES[case]),
            'wrong probe, objects, or changed slots')
    names=[]
    def audit(suffix,paired='v2',flags=()):
        names.append(case+'-'+suffix)
        replay(names[-1],ORIGINAL,probe,['--profile','combined','--paired',paired,*flags])
    if not screen:
        audit('fused')
        if split:
            audit('split','v2split')
        if shadow:
            audit('shadow',flags=['--v2-tail'])
    else:
        import json
        require(json.loads((OUT/(case+'-fused')/'pins.json').read_bytes())['plugins']['B']==b['plugin']
                and (OUT/(case+'-fused')/'summary.json').read_text().strip()=='{}','missing audit')
        names.append(case+'-fused')
    names.append(case+'-screen')
    replay(names[-1],control,release,loads=['idle','async'])
    export(case,names)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('cases',nargs='+',choices=CASES)
    p.add_argument('--split',action='store_true')
    p.add_argument('--shadow',action='store_true')
    p.add_argument('--screen-only',action='store_true')
    args=p.parse_args()
    for key in args.cases:
        run(key,args.split,args.shadow,args.screen_only)
