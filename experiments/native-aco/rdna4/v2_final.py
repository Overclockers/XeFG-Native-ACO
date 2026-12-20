"""E95. Fresh v6-only rollback verification when no V2 route qualifies."""
import argparse
import json
from pathlib import Path
from types import SimpleNamespace
import shutil
from acceptance import validate_case, matrix as validate_matrix
from candidate import ROOT, DLL
from evidence import dump, HERE
from fault_evidence import audit
from matrix import run, stress
from replay import compare, check_route, check_schedule, rows, metrics
from v2_build import build, V6, RAW
from v2_link import link
from v2_e70 import A, MAIN, U, ORDINARY, HOST, ORIGINAL, OUT, plugin, verify, require, digest, parser, execute
from v2_report import export
from variable import segments

DEST=HERE.parent/'results/gfx1201/v2/E95'
FINAL=plugin('E95R')
PROBE=plugin('E95P')
MSB=Path('G:/Environment/VS2026/MSBuild/Current/Bin/amd64/MSBuild.exe')
FAULTS={'missing784':'fused-758-plain','missing785':'fused-758-plain','missing786':'fused-758-plain',
        'decline785':'replay=combined-dispatch-declined','copy65':'directWritten=false','selftest65':None}


def builds():
    for name,probe,fault in [('E95R',False,None),('E95P',True,None),('E95decline785',False,'decline785'),
                             ('E95copy65',False,'copy')]:
        build(name,'v6',MAIN,OUT/'fixtures/sdk',MSB,probe,fault,probe)
    for rid in (784,785,786):
        link('E95missing'+str(rid),'v6',source='E95R',missing=rid)


def launch(name,*,base=A,test=FINAL,extra=(),loads=(),long=False,expect='fused-785-pair'):
    require(shutil.disk_usage(OUT).free>4*1024**3,'low space')
    argv=['--runtime',str(U),'--host',str(ORDINARY),'--base',str(base),'--test',str(test),
          '--out',str(OUT/name),'--verify','480' if long else '8','--samples','480' if long else '192',
          '--loads',*loads,*extra]
    if expect:
        argv+=['--expect',expect]
    print(name,flush=True)
    execute(parser().parse_args(argv))


def faults():
    records=[]
    for key,expected in FAULTS.items():
        name='E95-faults/'+key
        test=plugin('E95'+key) if expected else FINAL
        if expected:
            cfg=json.loads((test.parents[1]/'build.json').read_bytes())
            require(cfg['plugin']==digest(test) and cfg['fault']==('copy' if key=='copy65' else key),key)
        launch(name,test=test,expect=expected,extra=[] if expected else ['--fail-test'])
        records.append(audit(OUT/name))
    dump(DEST/'faults.csv',records)


def matrix(stress_only):
    root=OUT/('E95-stress' if stress_only else 'E95-matrix')
    options=SimpleNamespace(out=root,base=A,forward_base=A,test=FINAL,host=ORDINARY,runtime=U,
                            only=None,qhd=True,time_multipliers=False,stress='uhd')
    if stress_only:
        stress(options)
        records=[]
        for item in map(json.loads,(root/'stress.jsonl').read_text().splitlines()):
            records.append(validate_case(root/item['case'],digest(FINAL)))
        require(len(records)==10,'stress coverage')
        dump(DEST/'stress.csv',records)
    else:
        run(options)
        dump(DEST/'matrix.csv',validate_matrix(root,digest(FINAL)))


def dimensions():
    # Measure each size once at 4x, both primary resolutions at 2x through 6x.
    result=[]
    base=OUT/'E95-matrix'
    for line in (base/'matrix.jsonl').read_text().splitlines():
        item=json.loads(line)
        key=item['case']
        if not key[0].isdigit():
            continue
        source=base/key
        n=item['multiplier']
        out=OUT/'E95-extents'/key
        require(digest(FINAL)==json.loads((source/'pins.json').read_bytes())['plugins']['B'],key)
        args=['--runtime',str(U),'--host',str(ORDINARY),'--base',str(A),'--test',str(FINAL),
              '--out',str(out),'--verified',str(source),'--n',str(n),'--size',*map(str,item['resolution']),
              '--samples','192','--verify','8','--loads','idle']
        if item['expected']:
            args.extend(['--expect',item['expected']])
        execute(parser().parse_args(args))
        raw=json.loads((out/'runs.json').read_bytes())
        for record in raw:
            csv=out/('idle-{index:02}-{arm}.csv'.format(**record))
            data=rows(csv)
            check_schedule(data,'idle')
            check_route(data,csv.with_suffix('.log').read_text(errors='replace'),n)
            require(digest(csv)==record['raw'] and all(record[k]==v for k,v in metrics(data,n,192).items()),key)
        require(compare(raw)==json.loads((out/'summary.json').read_bytes()),key)
        for metric,values in compare(raw)['idle'].items():
            field,stat=metric.split('_')
            a,b=[sum(r[field][stat] for r in raw[4:] if r['arm']==arm)/4 for arm in 'AB']
            result.append(dict(case=key,n=n,metric=metric,A=a,B=b,noise=values['control'],
                               **{f'd{i+1}':d for i,d in enumerate(values['saved'])}))
    require(len(result)==23*6,'extent coverage')
    dump(DEST/'extents.csv',result)


def repeat():
    from v2_confirm import FULL, decision
    prior=OUT/'E95-primary'
    cfg=json.loads((prior/'pins.json').read_bytes())
    runs=json.loads((prior/'runs.json').read_bytes())
    findings=compare(runs)
    require(findings==json.loads((prior/'summary.json').read_bytes()) and set(findings)==set(FULL)
            and decision(findings)!='regression','invalid primary or regression')
    pending=[load for load in FULL if not findings[load]['fg_mean']['repeatable_gain']]
    require(pending,'no pending loads')
    name='E95-repeat'
    launch(name,long=True,loads=pending)
    current=OUT/name
    require(json.loads((current/'pins.json').read_bytes())==dict(cfg,loads=pending),'changed conditions')
    other=json.loads((current/'runs.json').read_bytes())
    require(not {r['raw'] for r in runs}.intersection(r['raw'] for r in other),'reused timings')
    require(validate_case(prior,digest(FINAL))['readbacks_sha256']==
            validate_case(current,digest(FINAL))['readbacks_sha256'],'different readbacks')
    export('E95/repeat',[name])


def main(stage):
    DEST.mkdir(exist_ok=True,parents=True)
    require(digest(A)==V6 and digest(ORDINARY)==HOST and digest(ORIGINAL)==RAW,'frozen inputs')
    if stage=='build':
        builds()
        return
    a=verify(FINAL,False)
    b=verify(PROBE,True)
    require(a['case']==b['case']=='v6' and a['slots']==b['slots'],'fresh v6 controls only')
    if stage=='faults':
        faults()
    elif stage in ('matrix','stress'):
        matrix(stage=='stress')
    elif stage=='extents':
        dimensions()
    elif stage=='audit':
        launch('E95-combined',base=ORIGINAL,test=PROBE,long=True,extra=['--profile','combined','--paired','v2'])
        export('E95/audit',['E95-combined'])
    elif stage=='primary':
        launch('E95-primary',long=True,loads=['idle','light','heavy','async'])
        export('E95/primary',['E95-primary'])
    elif stage=='repeat':
        repeat()
    elif stage=='motion':
        names=[]
        for scene in ('traverse','pan','cross','dense','canopy'):
            name='E95-'+scene
            launch(name,extra=['--scene',scene],loads=['variable' if scene=='traverse' else 'idle'],long=True)
            names.append(name)
        export('E95/motion',names)
        dump(DEST/'segments.csv',segments(OUT/'E95-traverse')[1])


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('stages',nargs='+',choices=['build','faults','matrix','stress','audit','primary','motion','extents','repeat'])
    for stage in p.parse_args().stages:
        main(stage)
