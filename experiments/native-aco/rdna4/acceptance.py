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


EXTENTS={
    1920:([1920,1080,1280,720],'fused-787-plain','tail=508'),
    3440:([3440,1440,2293,960],'fused-788-plain','tail=508'),
    2560:([2560,1440,1706,960],'fused-759-plain','tail=681'),
    3840:([3840,2160,2560,1440],'fused-785-pair','fused-758-plain'),
}


def matrix(root, release, widths=()):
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
        if size[0] in widths and name==f'{size[0]}x{size[1]}' and size==EXTENTS[size[0]][0]:
            expected=EXTENTS[size[0]][1]
        item=validate_case(root/name,release,fallback,expected)
        require((size,n,fmt,flags,entry['records'])==(item['resolution'],item['multiplier'],
                item['fmt'],item['flags'],item['records']),name)
        records.append(item)
    return records


def timed(folder, base, release, width):
    size,expected,control=EXTENTS[width]
    cfg=json.loads((folder/'pins.json').read_bytes())
    require(cfg['dimensions']==size and cfg['n']==4 and cfg['fmt']==24
            and cfg['samples']==cfg['verify']==480 and not cfg['flags'] and cfg['scene']=='walk'
            and cfg['plugins']['A']==base and not cfg['profile'],'wrong primary')
    item=validate_case(folder,release,False,expected)
    require(item['records']==3388,'incomplete primary readback')
    measurements=json.loads((folder/'runs.json').read_bytes())
    for r in measurements:
        p=folder/'{load}-{index:02}-{arm}.csv'.format(**r)
        require(r['raw']==digest(p),p)
        data=rows(p)
        log=p.with_suffix('.log').read_text(errors='replace')
        check_route(data,log,4)
        marker=expected if r['arm']=='B' else control
        for phase in (1,2,3):
            events=[s for s in log.splitlines() if f'dispatch phase={phase}/3 ' in s]
            require(events and all(marker in s for s in events),p)
        require(all(r[k]==v for k,v in metrics(data,4,480).items()),p)
    report=compare(measurements)
    require(set(report)==set(cfg['loads']) and len(cfg['loads'])==len(report),'incorrect load manifest')
    for load,fields in report.items():
        require(all(not v['repeatable_loss'] for v in fields.values()),(folder,load,'regression'))
    return cfg,item,report


def primary(folder, base, release, width=3840, repeat=None):
    cfg,item,report=timed(folder,base,release,width)
    require(set(report)=={'idle','light','heavy','async'},'incomplete load coverage')
    pending={load for load,value in report.items() if not value['fg_mean']['repeatable_gain']}
    require(bool(pending)==bool(repeat),(width,'one confirmation required only for uncertain loads',pending))
    if repeat:
        other,checked,confirmation=timed(repeat,base,release,width)
        require(set(confirmation)==pending and other==dict(cfg,loads=other['loads'])
                and item['readbacks_sha256']==checked['readbacks_sha256'],'different confirmation conditions')
        original=json.loads((folder/'runs.json').read_bytes())
        repeated=json.loads((repeat/'runs.json').read_bytes())
        require(not {r['raw'] for r in repeated}.intersection(r['raw'] for r in original),
                'reused timings in independent confirmation')
        require(all(v['fg_mean']['repeatable_gain'] for v in confirmation.values()),
                (width,'inconclusive after confirmation'))
    return item


def bundle(out, release, base, label='E45d'):
    files={'release/'+DLL:release,'rollback/'+DLL:base}
    out.mkdir(parents=True,exist_ok=False)
    for name,src in files.items():
        p=out/name
        p.parent.mkdir()
        p.write_bytes(src.read_bytes())
    sums=out/'SHA256SUMS.txt'
    sums.write_bytes(''.join(digest(p)+'  '+n+'\n' for n,p in sorted(files.items())).encode())
    archive=out/f'XeFG-gfx1201-{label}.zip'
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
    p.add_argument('--wide',type=Path,help='E26 protected 3440x1440 confirmation')
    p.add_argument('--fhd',type=Path,help='E26 protected 1920x1080 confirmation')
    p.add_argument('--wide-repeat',type=Path,help='One independent repeat of all uncertain wide loads')
    p.add_argument('--primary-repeat',type=Path,help='One independent repeat of all uncertain UHD loads')
    p.add_argument('--package',type=Path)
    args=p.parse_args()
    for dll in [args.base,args.release]:
        require(b'PortProfileBegin' not in dll.read_bytes(),'probe build')
    release=digest(args.release)
    first=primary(args.primary,digest(args.base),release,repeat=args.primary_repeat)
    require(not args.wide_repeat or args.wide,'wide confirmation requires initial run')
    widths=[]
    for width,folder in [(3440,args.wide),(1920,args.fhd)]:
        if folder:
            primary(folder,digest(args.base),release,width,args.wide_repeat if width==3440 else None)
            widths.append(width)
    if widths:
        build=json.loads((args.release.parents[1]/'build.json').read_bytes())
        require(build['plugin']==release and not build['fault'] and not build['probe']
                and sorted(build['extents'])==sorted(widths),'extent build mismatch')
    result=matrix(args.matrix,release,widths)
    args.out.mkdir(exist_ok=True,parents=True)
    version='26' if widths else '45'
    dump(args.out/f'matrix{version}.csv',result)
    if args.stress:
        names='jitter hud unshared drs forward rgba bgra switch cut reset'.split()
        tests=[validate_case(args.stress/name,release) for name in names]
        dump(args.out/f'stress{version}.csv',tests)
    print(first['records'],'primary and',sum(r['records'] for r in result),'matrix records per arm')
    if args.package:
        bundle(args.package,args.release,args.base,'E26' if widths else 'E45d')


if __name__=='__main__':
    main()
