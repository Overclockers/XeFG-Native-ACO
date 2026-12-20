"""Serial E70 replay. Select an unexecuted range with --first and --last."""
import argparse
import shutil
from candidate import ROOT, OUT, DLL, digest
from replay import execute, parser, require, PINS
from v2_build import verify, V6, RAW, resources
from verify_dll import _verify, verify_dll
from v2_report import HOST, TRACE, export
from traffic_evidence import rebuild

MAIN=ROOT.parents[1]
OLD=MAIN/'obj/rdna4-lab/obj/gfx12'
U=MAIN/'obj/tail-fix/runtime'
A=MAIN/'obj/v6-preview/v6/bin'/DLL
B=OLD/'E69/bin'/DLL
ORIGINAL=MAIN/'obj/gfx12/auditRaw/bin'/DLL
ORDINARY=OLD/'host60/street.exe'
INSTRUMENTED=OLD/'trace60/street.exe'
FROZEN_B='0bbcc9d3356cd111f7b5decfd3346eea31e2c42face174b1682d08729304f71c'
ORDER=['light','async3','async6','async9','async']


def plugin(name):
    return OUT/name/'bin'/DLL


def preflight():
    for path,pin in [(A,V6),(B,FROZEN_B),(ORIGINAL,RAW),(ORDINARY,HOST),(INSTRUMENTED,TRACE)]:
        require(digest(path)==pin,path)
    require(verify_dll(A)==_verify(B,resources('E69')[0])==254,'frozen image mismatch')
    for name,pin in PINS.items():
        require(digest(U/name)==pin,name)
    builds={}
    for release,probe,case in [('E70R3','E70P','v6'),('E70B','E70BP','E69'),('E70C','E70CP','E67')]:
        a=verify(plugin(release),False)
        b=verify(plugin(probe),True)
        require(a['case']==b['case']==case and a['slots']==b['slots'] and
                a['dependencies']==b['dependencies'],'Release/probe mismatch')
        builds[release]=a
    control=builds['E70R3']
    for key in ('E70B','E70C'):
        candidate=builds[key]
        require(candidate['objects']==control['objects'] and
                [i for i,h in control['slots'].items() if h!=candidate['slots'][i]]==['784'],
                'not an isolated 784 experiment')
    for label in ('783-control','783-stagedgather','783-quadd','783-quadflag'):
        rebuild(label,'recheck-v2')


def cases():
    for suffix,probe,mode in [('physical','E70P','physical'),('split','E70P','tensors'),
                              ('combined','E70P','combined'),('B-check','E70BP','combined'),
                              ('C-check','E70CP','combined')]:
        yield suffix,ORIGINAL,plugin(probe),[],['--profile',mode,'--paired','v2']
    a,b,c=map(plugin,('E70R3','E70B','E70C'))
    yield 'anchor',A,a,[],[]
    yield 'matched',a,b,['idle','heavy'],[]
    yield 'sweep',a,b,ORDER,[]
    yield 'reverse',a,b,ORDER[::-1],[]
    yield 'queues',a,b,ORDER[1:],['--trace-queues']
    yield 'C-vs-B',c,b,['idle','async'],[]
    yield 'settled-aa',A,A,['idle','async'],[]
    yield 'settled',a,b,['idle','light','heavy','async3','async6','async9','async'],[]
    yield 'decline',ORIGINAL,plugin('E70Audit'),[],['--profile','physical','--paired','v2split']
    yield 'clean-physical',ORIGINAL,plugin('E70P'),[],['--profile','physical','--paired','v2']


def run(first,last):
    preflight()
    for i,(suffix,a,b,loads,extra) in enumerate(cases()):
        if i<first or i>last:
            continue
        name='E70-'+suffix
        host=INSTRUMENTED if '--trace-queues' in extra else ORDINARY
        require(shutil.disk_usage(OUT).free>3*1024**3,'insufficient replay space')
        argv=['--runtime',str(U),'--host',str(host),'--base',str(a),'--test',str(b),
              '--out',str(OUT/name),'--verify','8','--samples','192','--loads',*loads,*extra]
        if 'v2split' in extra:
            argv.extend(['--expect','replay=combined-dispatch-declined'])
        elif 'tensors' not in extra:
            argv.extend(['--expect','fused-785-pair'])
        print(name,argv,flush=True)
        execute(parser().parse_args(argv))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--first',type=int,default=0)
    p.add_argument('--last',type=int,default=14)
    p.add_argument('--report',action='store_true')
    args=p.parse_args()
    if args.report:
        export('E70',['E70-verify','E70-aa','E70-screen']+
               ['E70-'+s for s,*_ in cases() if (OUT/('E70-'+s)/'summary.json').exists() or
                (OUT/('E70-'+s)/'queues.json').exists()])
    else:
        run(args.first,args.last)
