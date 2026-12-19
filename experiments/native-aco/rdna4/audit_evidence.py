"""Revalidate physical traces and intermediate readbacks without modifying the runs."""
import argparse
import json
from pathlib import Path

from evidence import verify
from profile_check import check
from replay import PINS, digest, require


def audit(folder):
    cfg=json.loads((folder/'pins.json').read_bytes())
    require(cfg['inputs']==PINS and cfg['plugins']['U']==PINS['master.dll'] and
            cfg['profile'] and not cfg['loads'] and not cfg['flags'] and cfg['n']==4 and
            json.loads((folder/'summary.json').read_bytes())=={},folder)
    readback=verify(folder,cfg)
    expected=None
    if cfg.get('paired') and cfg['profile']!='tensors':
        expected='fused-785-pair'
    elif cfg['profile']=='tail' or cfg['dimensions'][0] in (1920,3440):
        routes={1920:('fused-759-1920','fused-787-plain'),3440:('fused-759-3440','fused-788-plain'),
                2560:('fused-759-plain',)}
        log=(folder/'check-B.log').read_text(errors='replace')
        expected,=[marker for marker in routes[cfg['dimensions'][0]] if 'path='+marker+' ' in log]
    r=check(folder,4,cfg['verify'],cfg['profile'],expected,False,cfg.get('paired'),
            cfg.get('fusion'),write=False)
    require(json.loads(json.dumps(r))==json.loads((folder/'profile.json').read_bytes()),folder)
    result={k:v for k,v in r.items() if k not in ('baseline','candidate')}
    result.update(plugins=cfg['plugins'],host=cfg['host'],readbacks=readback['records'],
                  trace_sha256={a:digest(folder/('check-'+a+'.txt')) for a in 'AB'},
                  dispatches={k:{rid:m['dispatches'] for rid,m in r[k].items()} for k in ('baseline','candidate')})
    return result


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('folders',type=Path,nargs='+')
    p.add_argument('--out',type=Path,required=True)
    args=p.parse_args()
    require(len(set(f.name for f in args.folders))==len(args.folders),'duplicate audit label')
    data={f.name:audit(f) for f in args.folders}
    args.out.write_bytes((json.dumps(data,indent=2)+'\n').encode())
