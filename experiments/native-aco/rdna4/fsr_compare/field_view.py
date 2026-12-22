"""Bundle exact RGB10 subregions for the pass-190 experiment as offline HTML."""
import argparse
import base64
import csv
import json
from pathlib import Path
import numpy as np
from field_run import ARMS
from run import require


def bundle(folder,report,out):
    with (report/'scores.csv').open(newline='') as file:
        expected={(r['scene'],r['arm']):int(r['sse']) for r in csv.DictReader(file)
                  if r['f']=='64' and r['k']=='5'}
    with (report/'summary.csv').open(newline='') as file:
        stats={r['arm']:r for r in csv.DictReader(file)}
    samples={}
    for scene in ('canopy','traverse'):
        fields={k:np.memmap(folder/f'{scene}-{k}.r10',mode='r',dtype='<u4',shape=(2160,3840))
                for k in ('ref',*ARMS)}
        errors={}
        for arm in ARMS:
            e=np.zeros((10,12),dtype=np.int64)
            for shift in [0,10,20]:
                a=((fields[arm]>>shift)&1023).astype(np.int32)
                b=((fields['ref']>>shift)&1023).astype(np.int32)
                e+=np.square(a-b).reshape(10,216,12,320).sum((1,3),dtype=np.int64)
            require(e.sum()==expected[scene,arm],'RGB score changed')
            errors[arm]=e
        gain=errors['hybrid']-errors['shift']
        for label,num in [('gain',gain.argmax()),('loss',gain.argmin()),('old',(errors['hybrid']-errors['full']).argmax())]:
            row,col=divmod(int(num),12)
            x,y=col*320,row*216
            raw={name:base64.b64encode(a[y:y+216,x:x+320].tobytes()).decode('ascii') for name,a in fields.items()}
            samples[scene+label]=dict(x=x,y=y,raw=raw)
    content=json.dumps(dict(stats=stats,samples=samples),separators=(',',':'))
    template=Path(__file__).with_suffix('.html').read_text(encoding='utf-8')
    with out.open('x',encoding='utf-8') as f:
        f.write(template.replace('/*DATA*/',content))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for k in ('folder','report','out'):
        p.add_argument(k,type=Path)
    a=p.parse_args()
    bundle(a.folder,a.report,a.out)
