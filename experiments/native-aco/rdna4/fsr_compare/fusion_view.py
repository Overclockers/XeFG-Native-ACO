"""Pack verified R10 sample data for offline browser inspection. Requires NumPy."""
import argparse
import base64
import csv
import json
from pathlib import Path
import numpy as np
from fusion import arms
from run import sha, require


def generate(folder, report, out):
    with (report/'scores.csv').open(newline='') as file:
        expected={(int(r['n']),r['arm']):r for r in csv.DictReader(file)
                  if r['scene']=='canopy' and r['f']=='64' and int(r['k'])==int(r['n'])-1}
    with (report/'summary.csv').open(newline='') as file:
        stats=[r for r in csv.DictReader(file) if r['n'] in ('4','6')]
    examples={}
    for n in (4,6):
        data={}
        error={}
        for arm in ['ref',*arms(n,'fusion')]:
            path=folder/f'{n}-{arm}.r10'
            digest=expected[n,'full']['reference'] if arm=='ref' else expected[n,arm]['output']
            require(sha(path)==digest,'unverified readback')
            data[arm]=np.memmap(path,mode='r',dtype='<u4',shape=(2160,3840))
            if arm=='ref':
                continue
            tiles=np.zeros((10,12),dtype=np.int64)
            for shift in (0,10,20):
                a=((data[arm]>>shift)&1023).astype(np.int32)
                b=((data['ref']>>shift)&1023).astype(np.int32)
                tiles+=np.square(a-b).reshape(10,216,12,320).sum((1,3),dtype=np.int64)
            require(tiles.sum()==int(expected[n,arm]['sse']), 'score mismatch')
            error[arm]=tiles
        change=error['full']-error['fsr-x']
        for tag,idx in [('gain',change.argmax()),('loss',change.argmin())]:
            row,col=divmod(int(idx),12)
            x,y=col*320,row*216
            raw={name:base64.b64encode(a[y:y+216,x:x+320].tobytes()).decode('ascii') for name,a in data.items()}
            examples[str(n)+tag]=dict(x=x,y=y,raw=raw)
    payload=json.dumps(dict(stats=stats,examples=examples),separators=(',',':'))
    template=Path(__file__).with_suffix('.html').read_text(encoding='utf-8')
    with out.open('x',encoding='utf-8') as file:
        file.write(template.replace('/*DATA*/',payload))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for arg in ('folder','report','out'):
        p.add_argument(arg,type=Path)
    args=p.parse_args()
    generate(args.folder,args.report,args.out)
