"""Apply study.py gates to V2 matched objects, retaining both confirmations."""
import argparse
import json
from statistics import mean
from v2_e70 import plugin, ORDINARY, HOST, ORIGINAL, U, OUT, digest, require, verify, execute, parser
from v2_report import export
from v2_series import run
from evidence import HERE

FULL=('idle','light','heavy','async')


def decision(summary):
    if any(metric['repeatable_loss'] for load in summary.values() for metric in load.values()):
        return 'regression'
    def passes_order(metric):
        d=metric['saved']
        return min(mean(d[:2]),mean(d[2:]))>metric['control']
    return 'confirm' if any(passes_order(v['fg_mean']) for v in summary.values()) else 'uncertain'


def read(name):
    return json.loads((OUT/name/'summary.json').read_bytes())


def measure(name,base,test,loads,full,extra=()):
    require(digest(ORDINARY)==HOST,'host changed')
    argv=['--runtime',str(U),'--host',str(ORDINARY),'--base',str(base),'--test',str(test),
          '--out',str(OUT/name),'--expect','fused-785-pair','--verify','480' if full else '8',
          '--samples','480' if full else '192','--loads',*loads,*extra]
    print(name,flush=True)
    execute(parser().parse_args(argv))
    return read(name)


def confirm(case):
    name=case+'-screen' if case!='E69' else 'E70-settled'
    screen=read(name)
    release=plugin('E70B' if case=='E69' else case+'R')
    control=plugin('E70R3')
    a=verify(control,False)
    b=verify(release,False)
    cfg=json.loads((OUT/name/'pins.json').read_bytes())
    require(a['objects']==b['objects'] and b['case']==case and cfg['plugins']['A']==a['plugin']
            and cfg['plugins']['B']==b['plugin'] and cfg['host']==HOST,'confirmation identity')
    verdict=decision(screen)
    print(case,verdict,flush=True)
    if verdict!='confirm':
        return
    results=[case+'-confirm']
    sample=measure(results[0],control,release,FULL,True)
    loss=decision(sample)=='regression'
    unresolved=[k for k in FULL if not sample[k]['fg_mean']['repeatable_gain']]
    if not loss and unresolved:
        results.append(case+'-repeat')
        repeat=measure(results[-1],control,release,unresolved,True)
        require(set(repeat)==set(unresolved),'incomplete repeat')
        loss=decision(repeat)=='regression'
        unresolved=[k for k in unresolved if not repeat[k]['fg_mean']['repeatable_gain']]
    verdict='regression' if loss else 'uncertain' if unresolved else 'needs-audit'
    target=case+'/confirmation'
    export(target,results)
    dest=HERE.parent/'results/gfx1201/v2'/target
    (dest/'decision.json').write_text(json.dumps(dict(case=case,runs=results,status=verdict,
                                                   unresolved=unresolved),indent=2)+'\n')
    print(case,verdict,flush=True)


def flow():
    test=plugin('E88R')
    require(verify(test,False)['slots']==verify(plugin('E88P'),True)['slots'],'flow mismatch')
    measure('E88-screen',plugin('E70R3'),test,['idle','async'],False,['--fixed-phases'])
    export('E88',['E88-fused','E88-screen'])


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('cases',nargs='+')
    args=p.parse_args()
    for case in args.cases:
        if case=='E88':
            flow()
        elif case.startswith(('E92','E93')):
            run(case,False,False,False)
            confirm(case)
        else:
            confirm(case)
