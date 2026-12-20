"""Verify the offline stress/fault runs and record their independent evidence."""
import argparse
import hashlib
import json
from pathlib import Path
from replay import OUT, check_route, digest, images, require, rows
from evidence import dump

CASES={
    'switch25': ('switch','path=fused-759-plain'),
    'missing25': ('missing resource 759','replay=combined-dispatch-declined'),
    'copy25': ('direct view unavailable','directWritten=false'),
    'selftest25': ('WMMA self-test failure','another layout'),
    'selftest65': ('WMMA self-test failure','another layout'),
    'copy65': ('direct view unavailable','directWritten=false'),
    'split11': ('E11a missing resource 758','replay=combined-dispatch-declined'),
    'decline785': ('paired tail declined after 784','replay=combined-dispatch-declined'),
    **{f'missing{rid}':(f'missing resource {rid}','path=fused-758-plain') for rid in (784,785,786)},
    **{f'missing{rid}':(f'missing resource {rid}','replay=combined-dispatch-declined') for rid in (787,788)},
}


def audit(folder):
    case,marker=CASES[folder.name]
    cfg=json.loads((folder/'pins.json').read_bytes())
    switch=case=='switch'
    fail=case=='WMMA self-test failure'
    require(cfg['switch']==switch and cfg['fail_test']==fail and not cfg['loads'],'unexpected mode')
    require(cfg['dimensions']==([1920,1080,1280,720] if folder.name=='missing787' else
                                [3440,1440,2293,960] if folder.name=='missing788' else
                                [3840,2160,2560,1440] if folder.name in ('split11','decline785','missing784','missing785','missing786','selftest65','copy65')
                                else [2560,1440,1706,960]),'resolution')
    for arm in 'UAB':
        log=(folder/f'check-{arm}.log').read_text(errors='replace')
        data=rows(folder/f'check-{arm}.csv')
        hashes=images(data,cfg['n'],cfg['verify'],False,switch)
        if arm=='U':
            upstream=hashes
            continue
        require(hashes==upstream, (folder,arm,'image mismatch'))
        if fail:
            require(marker in log and '[error]' not in log and ['ui','ACO: off'] in data
                    and ['ui','Full ACO: active (dedicated)'] not in data,'self-test fallback')
            continue
        for n in (range(2,7) if switch else [4]):
            check_route(data,log,n)
            if arm=='A':
                continue
            for i in range(1,n):
                diag=[s for s in log.splitlines() if f'dispatch phase={i}/{n-1} ' in s]
                expected=marker if n==4 else 'fused=false'
                require(diag and all(expected in s for s in diag),(folder,n,i))
                if folder.name in ('missing25','split11','decline785','missing787','missing788'):
                    require(all('fused=false' in s for s in diag),'unexpected fusion')
    canonical=json.dumps(sorted(upstream.items()),separators=(',',':')).encode()
    return dict(case=case,records=len(upstream),route='off' if fail else 'Full ACO',
                marker=marker,readback_sha256=hashlib.sha256(canonical).hexdigest(),
                log_sha256=digest(folder/'check-B.log'),host=cfg['host'],**cfg['plugins'])


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--out',type=Path,required=True)
    p.add_argument('folders',type=Path,nargs='+')
    args=p.parse_args()
    results=[audit(folder) for folder in args.folders]
    dump(args.out,results)
    print(len(results),'cases,',sum(item['records'] for item in results),'matching records per arm')
