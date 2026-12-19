"""Recheck an entire Release matrix and package only the measured DLLs."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import zipfile

from candidate import DLL, OUT, digest
from evidence import dump
from matrix import cases
from replay import PINS, check_route, images, require, rows, compare, metrics


def validate_case(folder, release, fallback=False, expected=None):
    cfg=json.loads((folder/'pins.json').read_bytes())
    require((folder/'summary.json').is_file() and cfg['inputs']==PINS and
            cfg['plugins']['U']==PINS['master.dll'] and cfg['plugins']['B']==release,folder)
    n=cfg['n']
    switch=cfg.get('switch',False)
    for arm in 'UAB':
        data=rows(folder/f'check-{arm}.csv')
        hashes=images(data,n,cfg['verify'],'hud' in cfg['flags'],switch)
        if arm=='U':
            upstream=hashes
            continue
        require(hashes==upstream,(arm,folder))
        log=(folder/f'check-{arm}.log').read_text(errors='replace')
        for count in range(2,7) if switch else [n]:
            check_route(data,log,count,fallback)
        if arm=='B':
            routes=sorted(set(re.findall(r' path=([^ ]+) replay=',log)))
            if expected:
                for phase in range(1,n):
                    require(any(f'dispatch phase={phase}/{n-1} ' in line and expected in line
                                for line in log.splitlines()),(folder,phase,expected))
    canonical=json.dumps(sorted(upstream.items()),separators=(',',':')).encode()
    return dict(case=folder.name,records=len(upstream),resolution=cfg['dimensions'],multiplier=n,
                fmt=cfg['fmt'],flags=cfg['flags'],scene=cfg['scene'],expected=expected,
                route='fallback' if fallback else 'Full ACO',paths='|'.join(routes),
                readbacks_sha256=hashlib.sha256(canonical).hexdigest(),host=cfg['host'],**cfg['plugins'])


def matrix(root, release):
    records=[]
    entries=[json.loads(line) for line in (root/'matrix.jsonl').read_text().splitlines()]
    require([r['case'] for r in entries]==[x[0] for x in cases()],'incomplete matrix')
    for (name,size,n,fmt,flags),entry in zip(cases(),entries):
        fallback=name in ('native','half','small')
        expected=entry['expected']
        if name=='3840x2160':
            expected='fused-785-pair'
        if name=='2560x1440':
            expected='fused-759-plain'
        item=validate_case(root/name,release,fallback,expected)
        require((size,n,fmt,flags,entry['records'])==(item['resolution'],item['multiplier'],
                item['fmt'],item['flags'],item['records']),name)
        records.append(item)
    return records


def primary(folder, base, release):
    cfg=json.loads((folder/'pins.json').read_bytes())
    require(cfg['dimensions']==[3840,2160,2560,1440] and cfg['n']==4 and cfg['fmt']==24
            and cfg['samples']==cfg['verify']==480 and not cfg['flags'] and cfg['scene']=='walk'
            and cfg['plugins']['A']==base and not cfg['profile'],'wrong primary')
    item=validate_case(folder,release,False,'fused-785-pair')
    require(item['records']==3388,'incomplete primary readback')
    measurements=json.loads((folder/'runs.json').read_bytes())
    for r in measurements:
        p=folder/'{load}-{index:02}-{arm}.csv'.format(**r)
        require(r['raw']==digest(p),p)
        data=rows(p)
        log=p.with_suffix('.log').read_text(errors='replace')
        check_route(data,log,4)
        require(('fused-785-pair' if r['arm']=='B' else 'fused-758-plain') in log,p)
        require(all(r[k]==v for k,v in metrics(data,4,480).items()),p)
    report=compare(measurements)
    require(set(report)=={'idle','light','heavy','async'},'incomplete load coverage')
    for load,fields in report.items():
        require(fields['fg_mean']['repeatable_gain'] and
                all(not v['repeatable_loss'] for v in fields.values()),load)
    return item


def bundle(out, release, base):
    files={'release/'+DLL:release,'rollback/'+DLL:base}
    out.mkdir(parents=True,exist_ok=False)
    for name,src in files.items():
        p=out/name
        p.parent.mkdir()
        p.write_bytes(src.read_bytes())
    sums=out/'SHA256SUMS.txt'
    sums.write_bytes(''.join(digest(p)+'  '+n+'\n' for n,p in sorted(files.items())).encode())
    archive=out/'XeFG-gfx1201-E45d.zip'
    with zipfile.ZipFile(archive,'x',zipfile.ZIP_DEFLATED) as z:
        for name in [*files,sums.name]:
            z.write(out/name,name)
    with zipfile.ZipFile(archive) as z:
        require(z.testzip() is None and z.read(sums.name)==sums.read_bytes(),'invalid archive')
        for name,p in files.items():
            require(z.read(name)==p.read_bytes(),name)
    print(archive,digest(archive))


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--base',type=Path,default=OUT/'base/bin'/DLL)
    for key in ['release','matrix','primary','out']:
        p.add_argument('--'+key,type=Path,required=True)
    p.add_argument('--stress',type=Path)
    p.add_argument('--package',type=Path)
    args=p.parse_args()
    for dll in [args.base,args.release]:
        require(b'PortProfileBegin' not in dll.read_bytes(),'probe build')
    release=digest(args.release)
    first=primary(args.primary,digest(args.base),release)
    result=matrix(args.matrix,release)
    args.out.mkdir(exist_ok=True,parents=True)
    dump(args.out/'matrix45.csv',result)
    if args.stress:
        names='jitter hud unshared drs forward rgba bgra switch cut reset'.split()
        tests=[validate_case(args.stress/name,release) for name in names]
        dump(args.out/'stress45.csv',tests)
    print(first['records'],'primary and',sum(r['records'] for r in result),'matrix records per arm')
    if args.package:
        bundle(args.package,args.release,args.base)


if __name__=='__main__':
    main()
