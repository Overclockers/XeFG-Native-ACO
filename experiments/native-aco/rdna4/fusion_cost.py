"""Count workgroup halo recomputation for adjacent U-Net layers.

Logical bytes assume one full read per consumer and one full write per
producer. No cache hit rate, compression or DRAM bandwidth is inferred.
"""
import argparse
import csv
from pathlib import Path


def interval(start,end,extent,op):
    # Half-open input, including the 3x3 convolution. Pooling sees two
    # consecutive conv results, upsampling sees two bilinear source texels.
    if op=='pool':
        lo,hi=2*start-1,2*end+1
    elif op=='conv':
        lo,hi=start-1,end+1
    elif op=='up':
        lo,hi=(start-2)//2,(end-1)//2+2
    else:
        raise ValueError(op)
    return max(lo,0), min(hi,extent)


def axis(source,dest,tile,op):
    intervals=[interval(i,min(i+tile,dest),source,op) for i in range(0,dest,tile)]
    if intervals[0][0]!=0 or intervals[-1][1]!=source or any(
            a[1]<b[0] for a,b in zip(intervals,intervals[1:])):
        raise ValueError('incomplete support')
    spans=[b-a for a,b in intervals]
    return sum(spans),max(spans)


def costs(out_w,out_h):
    w,h=out_w//2,out_h//2
    dims=[(w,h)]
    for _ in range(4):
        w,h=(w+1)//2,(h+1)//2
        dims.append((w,h))
    # Producer cost counts only 3x3 convolution MACs. Pooling produces
    # four candidates per output. Skip additions and quantization are extra.
    for eid,name,src,dst,op,cin,cout,candidates,retained in [
            ('E17','0+1',1,2,'pool',16,16,4,True),
            ('E18','9+10',1,1,'conv',16,16,1,False),
            ('E18','10+11',1,0,'up',16,16,1,False),
            ('E19','3+4',4,4,'conv',64,128,4,False),
            ('E19','4+5',4,3,'up',128,64,1,False)]:
        sw,sh=dims[src]
        dw,dh=dims[dst]
        tiles=[(8,4),(16,4),(16,8),(32,8),(32,16),(64,16)]
        if name in ('0+1','9+10'):
            tiles.append((15,7) if name=='0+1' else (30,14))
        if name=='3+4':
            tiles.append((14,6))
        for x,y in tiles:
            a,ax=axis(sw,dw,x,op)
            b,by=axis(sh,dh,y,op)
            n=a*b-sw*sh
            yield dict(experiment=eid,output=out_w,layers=name,tile=f'{x}x{y}',
                       extra_positions=n,extra_fraction=round(n/(sw*sh),6),
                       extra_conv_mac=n*9*cin*cout*candidates,
                       max_intermediate_bytes=ax*by*cout,
                       retained_skip=retained,logical_bytes_avoided=sw*sh*cout*(1 if retained else 2))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('output',type=Path)
    result=[row for size in [(3840,2160),(2560,1440)] for row in costs(*size)]
    with p.parse_args().output.open('w',newline='') as f:
        writer=csv.DictWriter(f,fieldnames=list(result[0]),lineterminator='\n')
        writer.writeheader()
        writer.writerows(result)
