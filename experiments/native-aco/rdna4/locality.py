"""E08/E31 estimates using archived per-strip counts and per-pixel differences.
The archive contains readbacks, never load Python or DLLs from it.
"""
import argparse
from collections import defaultdict
import csv
import hashlib
import json
from pathlib import Path
from zipfile import ZipFile

import numpy as np


def projections(z):
    groups=defaultdict(list)
    for name in z.namelist():
        if '/data/' not in name or not name.endswith('.bin'):
            continue
        frame=np.frombuffer(z.read(name),dtype=np.uint8).reshape(64800,3)
        # Reconstitute the device record before checking its original hash.
        raw=np.zeros((64800,4),dtype='<u4')
        raw[:,0]=np.arange(64800)+0x57500000
        raw[:,1:]=frame
        raw[:,3]<<=16
        if hashlib.sha256(raw.tobytes()).hexdigest()!=z.read(name[:-4]+'.sha256').decode().strip():
            raise ValueError(name)
        if not (np.all(frame[:,0]<=frame[:,1]) and np.max(frame[:,1])<=128):
            raise ValueError('inconsistent projection certificate')
        # Device records store all four strips of a tile consecutively.
        groups[name.split('/data/')[0]].append(frame[:,:2].reshape(16200,4,2))
    out={}
    for k,frames in groups.items():
        data=np.stack(frames)
        # Aggregate adjacent 32x4 strips. A tile qualifies iff every pixel does.
        tile=data.sum(axis=2)
        out[k]={'phases':len(frames),'pixels':len(frames)*3840*2160,
                'certified':float(data[:,:,:,0].mean()/128),
                'equal_rgb6':float(data[:,:,:,1].mean()/128),
                'strip32x4':float((data[:,:,:,0]==128).mean()),
                'tile32x16':float((tile[:,:,0]==512).mean()),
                'tile32x16_equal6':float((tile[:,:,1]==512).mean())}
    return out


def grow(a):
    p=np.pad(a,1)
    h,w=a.shape
    return np.logical_or.reduce([p[y:y+h,x:x+w] for y in range(3) for x in range(3)])


def fractions(mask):
    h,w=mask.shape
    result={}
    for x,y in [(8,2),(16,4),(16,8),(32,8),(32,16)]:
        pad=np.pad(mask,((0,-h%y),(0,-w%x)))
        tile=pad.reshape(pad.shape[0]//y,y,pad.shape[1]//x,x).any(axis=(1,3))
        rows=np.minimum(y,h-np.arange(tile.shape[0])*y)
        cols=np.minimum(x,w-np.arange(tile.shape[1])*x)
        result[f'{x}x{y}']=float(rows @ (~tile) @ cols / (w*h))
    return result


def phases(z,scene):
    records=csv.reader(z.read(f'street/masks-{scene}/host.csv').decode().splitlines())
    meta={(int(r[1]),int(r[2])):tuple(map(int,r[3:])) for r in records if r and r[0]=='changed-positions'}
    if len(meta)!=192:
        raise ValueError('incomplete phase capture')
    results=defaultdict(list)
    for seq in sorted({s for s,i in meta}):
        seen=[]
        for i in range(12):
            w,h,blocks,changed=meta[seq,i]
            buf=z.read(f'masks/{scene}/{seq:02}-{i:02}.bin')
            bits=np.unpackbits(np.frombuffer(buf,dtype=np.uint8).reshape(h,-1),axis=1,bitorder='little')
            actual=bits[:,:w].astype(bool)
            if int(bits.sum())!=changed or changed!=actual.sum():
                raise ValueError('bad change mask')
            if i:
                prev=seen[-1]
                if i<=4:
                    raw=grow(prev)
                    expected=np.pad(raw,((0,2*h-raw.shape[0]),(0,2*w-raw.shape[1]))).reshape(h,2,w,2).any(axis=(1,3))
                elif i in (6,8,10):
                    skip=seen[{6:3,8:2,10:1}[i]]
                    expanded=prev.repeat(2,0).repeat(2,1)[:h,:w]
                    expected=grow(grow(expanded)|skip)
                else:
                    expected=grow(prev)
                if np.any(actual & ~expected):
                    raise ValueError(('dependency violation',scene,seq,i))
                results[i-1].append(dict(fractions(expected),exact_same=1-float(actual.mean())))
            seen.append(actual)
    return {k:{field:float(np.mean([v[field] for v in vs])) for field in vs[0]}
            for k,vs in results.items()}


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('archives',type=Path,nargs='?',default=Path(__file__).resolve().parents[3]/
                   'obj/gfx12/fixtures/experiments/native-aco/results')
    p.add_argument('output',type=Path)
    args=p.parse_args()
    with ZipFile(args.archives/'fg-projection-coverage-evidence.zip') as z:
        out={'projections':projections(z)}
    with ZipFile(args.archives/'fg-phase-reuse-evidence.zip') as z:
        out['phase_locality']={k:phases(z,k) for k in ['original','paving']}
    args.output.write_text(json.dumps(out,indent=2)+'\n')
