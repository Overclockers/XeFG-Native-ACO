"""E81, E84, E86–E90. Recompute proofs from local readbacks, not DLL addresses."""
import csv
import json
from pathlib import Path
from zipfile import ZipFile
from statistics import mean
import numpy as np
from camera_dependencies import classify
from candidate import OUT, digest
from evidence import HERE, dump
from fusion_cost import costs
from locality import grow, fractions
from replay import require
from v2_assets import pins

DEST=HERE.parent/'results/gfx1201/v2'
TENSORS=[(645,960,540,16,'646 671'),(646,480,270,32,'647 670'),(647,240,135,64,'648 669'),
         (648,120,68,128,'641'),(641,120,68,64,'669'),(669,240,135,64,'642'),
         (642,240,135,32,'670'),(670,480,270,32,'643'),(643,480,270,16,'671'),
         (671,960,540,16,'644'),(644,960,540,16,'785 or 680')]


def network():
    out=DEST/'E81'
    out.mkdir(exist_ok=True,parents=True)
    rows=[]
    with (OUT/'E70-combined/check-B.txt').open(errors='replace') as f:
        shapes=[r[3] for r in csv.reader(f) if r and r[0]=='tensor' and r[2]=='unet']
    require(shapes==[f'{w}x{h}x{ch}' for _,w,h,ch,_ in TENSORS]*24,'graph changed')
    for i,(rid,w,h,ch,readers) in enumerate(TENSORS):
        pitch=((w+15)//16)*16+18
        rows.append(dict(layer=i,producer=rid,readers=readers,width=w,height=h,channels=ch,
                         pitch=pitch,rows=h+4,logical_bytes=w*h*ch,physical_bytes=pitch*(h+4)*ch,
                         layout='planar',E82='even-odd' if i==0 else 'unchanged',
                         E83='8-byte halves' if i==9 else 'unchanged'))
    dump(out/'layouts.csv',rows)
    # Check both storage permutations against a physical traversal. These
    # address tests are independent of the C++ hash and the GPU readbacks.
    for mode in ('even','lane'):
        store=np.full(978*2,-1)
        for x in range(960):
            for half in (0,1):
                off=2+32*(x//16)+(2*(8*(x%2)+(x%16)//2)+half if mode=='even' else x%16+half*16)
                require(store[off]==-1 and 2<=off<1922,'overlap or halo')
                store[off]=x*2+half
        chunks=store[2:1922].reshape(60,2,-1)
        order=(chunks.reshape(60,2,8,2).transpose(0,2,1,3) if mode=='even'
               else chunks.transpose(0,2,1))
        require(np.array_equal(order.ravel(),np.arange(1920)),mode)
    out=DEST/'E84'
    out.mkdir(exist_ok=True,parents=True)
    dump(out/'halo.csv',[r for size in ((3840,2160),(2560,1440)) for r in costs(*size)])


def influence(prev,skip,h,w):
    # A fine output at 2i uses i-1,i. At 2i+1 it uses i,i+1. Outside
    # the image is constant zero. All four corners carry nonzero weights.
    def support(axis):
        a=np.arange(axis)
        return (a-1)//2+1,(a+1)//2+1
    y0,y1=support(h)
    x0,x1=support(w)
    p=np.pad(prev,1)
    expanded=(p[np.ix_(y0,x0)]|p[np.ix_(y0,x1)]|p[np.ix_(y1,x0)]|p[np.ix_(y1,x1)])
    return grow(expanded|skip)


def propagation(z,scene):
    records=csv.reader(z.read(f'street/masks-{scene}/host.csv').decode().splitlines())
    meta={(int(r[1]),int(r[2])):tuple(map(int,r[3:])) for r in records if r and r[0]=='changed-positions'}
    require(len(meta)==192,'missing phase captures')
    for seq in sorted({s for s,i in meta}):
        actual=[]
        bounds=[]
        for i in range(13):
            if i<12:
                w,h,blocks,n=meta[seq,i]
                raw=z.read(f'masks/{scene}/{seq:02}-{i:02}.bin')
                bits=np.unpackbits(np.frombuffer(raw,dtype=np.uint8).reshape(h,-1),axis=1,bitorder='little')
                observed=bits[:,:w].astype(bool)
                require(int(bits.sum())==n==observed.sum(),'mask differs')
            else:
                w,h=1920,1080
                observed=None
            if not i:
                actual.append(observed)
                bounds.append(observed)
                continue
            def layer(seen):
                a=seen[-1]
                if i<=4:
                    v=grow(a)
                    return np.pad(v,((0,h*2-v.shape[0]),(0,w*2-v.shape[1]))).reshape(h,2,w,2).any(axis=(1,3))
                if i in (6,8,10,12):
                    return influence(a,seen[{6:3,8:2,10:1,12:0}[i]],h,w)
                return grow(a)
            local=layer(actual)
            bound=layer(bounds)
            require(not np.any(local & ~bound),'support shrank')
            if observed is not None:
                require(not np.any(observed & ~local),('dependency violation',scene,seq,i))
            actual.append(observed)
            bounds.append(bound)
            yield dict(scene=scene,sequence=seq,layer=i-1,measured_same='' if observed is None else 1-observed.mean(),
                       local_16x8=fractions(local)['16x8'],**{'input_'+k:v for k,v in fractions(bound).items()})


def phases():
    out=DEST/'E86'
    out.mkdir(exist_ok=True,parents=True)
    asm=OUT/'images/783-stagedgather/changed.s'
    require(digest(asm)=='e2ddbee2ae15df2d4d56da894a0d3c81ab94bbb2492728de3abb2d3bb82d6d0b','wrong 784')
    reads=classify(asm.read_text())
    require(sum(r['uses_flow'] for r in reads)==sum(r['uses_scatter'] for r in reads)==8,'resource slice')
    dump(out/'camera.csv',reads)
    out=DEST/'E89'
    out.mkdir(exist_ok=True,parents=True)
    name='experiments/native-aco/results/fg-phase-reuse-evidence.zip'
    path=OUT/'fixtures'/name
    require(digest(path)==pins()[name],'phase masks')
    with ZipFile(path) as z:
        rows=[r for scene in ('original','paving') for r in propagation(z,scene)]
    dump(out/'support.csv',rows)
    for scene in ('original','paving'):
        print(scene,[round(mean(r['input_16x8'] for r in rows if r['scene']==scene and r['layer']==i),5)
                     for i in range(12)])


if __name__=='__main__':
    network()
    phases()
