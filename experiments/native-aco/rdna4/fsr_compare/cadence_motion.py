"""Measure rendered angular phase errors against independent Street renders."""
import argparse
import csv
from pathlib import Path
import numpy as np

W,H=3840,2160
S=96
F=(H/2)/np.tan(.5)

def luminance(a):
    return ((a & 1023)*.2126+((a>>10)&1023)*.7152+((a>>20)&1023)*.0722).astype('f')

def analyze(folder,speed,n):
    data=np.memmap(folder/'cadence.r10',dtype='<u4',mode='r',shape=(8,n*2-1,3,S,W))
    assert data.nbytes==(folder/'cadence.r10').stat().st_size
    # Uniform screen samples away from the strip edges and the HUD reticle.
    z,y,x=np.mgrid[0:3,28:68:5,130:3714:8]
    ax=(x+.5-W/2)/F
    ay=(y-S/2+.5+(z+1)*H/4-H/2)/F
    def patch(a):
        return a.reshape(3,8,-1,16).mean(axis=(1,3)).reshape(-1)
    mask=(abs(x-W/2)>20)
    offsets=np.linspace(-.75,.75,61)
    grids=[]
    # A point observed at theta+delta is found at theta by undoing
    # the yaw. For a correct image the best correction should be zero.
    for delta in offsets*speed/n:
        c,s=np.cos(delta),np.sin(delta)
        d=c-ax*s
        u=(ax*c+s)/d*F+W/2-.5
        v=(ay/d-ay)*F+y
        i,j=np.floor(u).astype('i'),np.floor(v).astype('i')
        if i.min()<0 or j.min()<0 or i.max()+1>=W or j.max()+1>=S:
            raise ValueError('outside reference')
        grids.append((i,j,(u-i).astype('f'),(v-j).astype('f')))
    result=[]
    last=0.
    for f in range(8):
        for k in range(n):
            if k==n-1:
                offset=tail=0.
            else:
                ref=luminance(data[f,2*k+1])
                gen=luminance(data[f,2*k])[z,y,x]
                texture=patch(abs(ref[z,y,x-2]-ref[z,y,x+2])*mask)>8
                errors=[]
                for i,j,fx,fy in grids:
                    sample=((1-fx)*ref[z,j,i]+fx*ref[z,j,i+1])*(1-fy)+((1-fx)*ref[z,j+1,i]+fx*ref[z,j+1,i+1])*fy
                    errors.append(patch(np.minimum(abs(sample-gen),100)*mask))
                loss=np.array(errors)[:,texture]
                assert loss.shape[1]>10
                offset=offsets[np.argmin(loss.mean(axis=1))]
                tail=np.percentile(abs(offsets[np.argmin(loss,axis=0)]),90)
            result.append([f+64,k+1,offset,1+offset-last,tail])
            last=offset
    return np.array(result)

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('base',type=Path)
    p.add_argument('out',type=Path)
    p.add_argument('--fast-base',type=Path,help='Alternate run prefix for the faster rotation')
    p.add_argument('--n',type=int,default=4)
    args=p.parse_args()
    with args.out.open('w',newline='') as f:
        w=csv.writer(f)
        w.writerow(['scene','arm','batch','phase','offset_steps','step','patch_p90_abs_steps'])
        for scene,speed in [('yaw',.0125),('fastyaw',.0375)]:
            hashes=None
            for arm in ['fsr','xe']:
                base=args.fast_base if args.fast_base and scene=='fastyaw' else args.base
                folder=Path(str(base)+'-'+scene+'-'+arm)
                with (folder/'host-only.csv').open(encoding='utf8',errors='replace') as src:
                    sig=[r for r in csv.reader(src) if r[0] in ('input','reference')]
                    assert sum(r[0]=='reference' for r in sig)==8*(args.n-1)
                    if hashes is not None: assert hashes==sig
                    hashes=sig
                a=analyze(folder,speed,args.n)
                for row in a:w.writerow([scene,arm,*row])
                print(scene,arm,'step mean',a[:,3].reshape(8,args.n).mean(axis=0).round(4),
                      'peak offset',abs(a[:,2]).max(),'median patch P90',np.median(a[a[:,1]<args.n,4]))
if __name__=='__main__':
    main()
