"""R10 CPU oracle. Quad order TL, TR, BL, BR. No floating-point guesses."""
from itertools import product
from math import ceil

RGB=(1<<30)-1
# Codes are external here. Four materialized surfaces keep their allocation.
# A, B, C, D and both cameras refer to the same logical pixel, prevalidated R10.
RAW, COPY_C, TWO_PAIRS, CONSTANT, CAMERAS = range(5)
WRITTEN=((0,1,2,3),(0,1,2),(0,2),(2,),())


def encode(pixels, camera=None):
    if not 1<=len(pixels)<=4 or any(len(p)!=4 or any(not 0<=x<=RGB for x in p) for p in pixels):
        raise ValueError('invalid projection')
    if camera is not None and (len(camera)!=len(pixels) or
            any(len(pair)!=2 or any(not 0<=x<=RGB for x in pair) for pair in camera)):
        raise ValueError('invalid R10 camera pair')
    if camera is not None and all((a,b,c,d)==(old,new,old,new)
                                   for (a,b,c,d),(old,new) in zip(pixels,camera)):
        mode=CAMERAS
    elif all(a==b==c==d for a,b,c,d in pixels):
        mode=CONSTANT
    elif all(a==b and c==d for a,b,c,d in pixels):
        mode=TWO_PAIRS
    elif all(c==d for a,b,c,d in pixels):
        mode=COPY_C
    else:
        mode=RAW
    return mode,[{i:p[i] for i in WRITTEN[mode]} for p in pixels]


def reference(code,surfaces,camera=None):
    # Deliberately independent of the encoder and its live-slot table.
    if code==0:
        return tuple(surfaces[i] for i in range(4))
    if code==1:
        return surfaces[0],surfaces[1],surfaces[2],surfaces[2]
    if code==2:
        return surfaces[0],surfaces[0],surfaces[2],surfaces[2]
    if code==3:
        return (surfaces[2],)*4
    if code==4 and camera is not None:
        return camera[0],camera[1],camera[0],camera[1]
    raise ValueError('unknown code or missing camera')


def cost(histogram,pixels=3840*2160):
    """One phase. Histogram counts pixels grouped by their quad's selected code."""
    if len(histogram)!=5 or min(histogram)<0 or sum(histogram)!=pixels:
        raise ValueError('invalid population')
    stores=sum(n*len(live) for n,live in zip(histogram,WRITTEN))
    return dict(payload_bytes=4*stores,camera_bytes=8*histogram[CAMERAS],
                mask_bytes=ceil(pixels/4),fixed_surface_bytes=16*pixels)


def selftest():
    vectors=[(1,2,3,4),(0,1,RGB,RGB),(RGB,RGB,0,0),(0,)*4,(0,RGB,0,RGB)]
    for i,p in enumerate(vectors):
        assert encode([p],[(0,RGB)])[0]==i
    total=0
    for length in range(1,5):
        for quad in product(vectors,repeat=length):
            cams=[(0,RGB)]*length
            mode,writes=encode(quad,cams)
            for j,w in enumerate(writes):
                assert reference(mode,w,cams[j])==quad[j]
                for poison in (0,RGB,0x15555555):
                    mem=dict.fromkeys(range(4),poison)
                    mem.update(w)
                    assert reference(mode,mem,cams[j])==quad[j]
            total+=1
    for mask in range(16):
        quad=[vectors[1 if mask>>j&1 else 0] for j in range(4)]
        code,_=encode(quad)
        assert (code==COPY_C)==(mask==15)
        for j,(a,b,c,d) in enumerate(quad):
            marked=c|((3 if mask>>j&1 else 0)<<30)
            assert (marked&RGB if marked>>30==3 else d)==d
    for invalid in (4,5,6,7,255):
        try:
            reference(invalid,{})
        except ValueError:
            continue
        raise AssertionError(invalid)
    # Nearest values on opposite sides of each R10 half-step stay distinct.
    # Use integer rationals so the test does not assume a host UNORM rounding mode.
    for k in range(1023):
        left,right=((2*k+1)*1024+s for s in (-1,1))
        lo,hi=((n+1024)//2048 for n in (left,right))
        assert (lo,hi)==(k,k+1)
        for shift in (0,10,20):
            assert encode([(0,0,lo<<shift,hi<<shift)])[0]==RAW
    # Explicit nonrectangular valid masks at right and bottom edges.
    for w,h in ((1,1),(3,2),(2,3),(5,7)):
        visited=set()
        for y,x in product(range(0,h,2),range(0,w,2)):
            coords=[(x+i,y+j) for j,i in product(range(2),repeat=2) if x+i<w and y+j<h]
            pixels=[vectors[(u+v)%5] for u,v in coords]
            mode,writes=encode(pixels)
            assert [reference(mode,q) for q in writes]==pixels
            assert not visited.intersection(coords)
            visited.update(coords)
        assert len(visited)==w*h
    assert cost([3840*2160,0,0,0,0])['payload_bytes']==132710400
    print(total,'quad sequences, 16 D masks, 1023 half-steps x RGB, 4 edge extents passed')


if __name__=='__main__':
    selftest()
