"""Compare NGX readbacks and verify the separate proxy swap-chain smoke test."""
import argparse
import json
from pathlib import Path

from p5_yysls import DLL, evidence
from report import write
from run import images, require, rows, sha


def report(root,out):
    evidence_rows=[]
    hashes={}
    chain=root/'chain'
    proxy=(chain/'OptiScaler.log').read_text(errors='replace')
    require('P5 chain OK' in (chain/'host.log').read_text() and
            'Flip meter caps: modes 29C3, max generated frames 5, status 0, result 0' in proxy and
            'Flip meter swapchain created' in proxy and 'Custom DLSSG dlssg-to-xefg initialized' in proxy,
            'swap chain or plugin did not initialize')
    pins={str(f):sha(chain/f) for f in (DLL,'dxgi.dll')}
    hashes['chain']={f:sha(chain/f) for f in ('host.log','OptiScaler.log','p5.exe')}
    for n in range(2,7):
        for mode in ('ngx','flip'):
            folder=root/f'{mode}{n}'
            flip=mode=='flip'
            data=rows(folder/'host-only.csv')
            require(all(sha(folder/f)==h for f,h in pins.items()),'different DLL')
            hashes[folder.name]={str(f):sha(folder/f) for f in
                                 ('host-only.csv','OptiScaler.log','xe.exe',DLL.with_suffix('.log'))}
            plugin=(folder/DLL.with_suffix('.log')).read_text(errors='replace')
            route=evidence((folder/'OptiScaler.log').read_text(errors='replace'),plugin)
            require(route['input']==('DLSSG' if flip else 'NvngxFG') and
                    (not flip or route['output']=='FlipMeter'),'unexpected input / output')
            require('provider 4.0.2' in plugin and 'HDR10 true' in plugin and
                    f'| {n}x | id 1 | reset false | captured {str(n>2).lower()}' in plugin and
                    ('OutputReal none' if flip else 'OutputReal separate') in plugin and
                    not any(s in plugin for s in ('fallback','cancelled','Creating XeFG context')),'wrong route')
            actual=[(r[0],int(r[1]),int(r[2])) for r in data if r[0] in ('submit','batchSubmit')]
            expected=[('batchSubmit',f,n-1) for f in range(72)] if flip else [
                ('submit',f,k) for f in range(72) for k in range(1,n)]
            require(actual==expected,'wrong submission sequence')
            im=images(data,n-int(flip),8,True)
            if not flip:
                original=im
                require(all(im['pix',f,n-1]==im['input',f,0] for f in [*range(4),*range(64,72)]),
                        'real output mismatch')
            else:
                require(all(original[k]==v for k,v in im.items()),('different input or output',n))
                require(all(len({im['input',f,0],*(im['pix',f,j] for j in range(n-1))})==n
                            for f in range(64,72)),'duplicates')
                evidence_rows.append(dict(multiplier=n,inputs=48,matched_outputs=12*(n-1),
                                          steady_outputs=8*(n-1),ngx_submits=72*(n-1),flip_submits=72))
    out.mkdir(exist_ok=True,parents=True)
    write(out/'comparison.csv',evidence_rows)
    (out/'pins.json').write_text(json.dumps(dict(runtime=pins,runs=hashes),indent=2))
    print(sum(r['matched_outputs'] for r in evidence_rows),'matching output hashes')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root',type=Path)
    parser.add_argument('out',type=Path)
    a=parser.parse_args()
    report(a.root,a.out)
