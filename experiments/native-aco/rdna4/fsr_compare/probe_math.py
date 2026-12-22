"""Independent sampled reconstruction of the SDR full-rect midpoint, in RGB10."""
from pathlib import Path
import numpy as np
from run import rows, require


def mix(a,b,t):
    return a+(b-a)*t


def rgb(p):
    return ((p[...,None]>>np.array([0,10,20],dtype=np.uint32))&1023).astype('f')


def linear(image,uv,decode=None,half=False):
    h,w=image.shape[:2]
    q=np.clip(uv*np.float32([w,h])-.5,0,np.float32([w-1,h-1]))
    ij=q.astype(np.int32)
    x,y=ij.T
    xx,yy=np.minimum(x+1,w-1),np.minimum(y+1,h-1)
    dx,dy=(q-ij.astype('f')).T
    def get(y,x):
        return decode(image[y,x]) if decode else image[y,x].astype('f')
    def row(j):
        val=mix(get(j,x),get(j,xx),dx[:,None])
        return val.astype('e').astype('f') if half else val
    v=mix(row(y),row(yy),dy[:,None])
    return v.astype('e').astype('f') if half else v


def load(folder):
    log=rows(folder/'check.csv')
    _,w,h,*_=next(r for r in log if r[0]=='config')
    w,h=int(w),int(h)
    fields=[(int(r[3]),int(r[2])) for r in log if r[0]=='field']
    require(len(fields)==4 and fields[0]==fields[1] and fields[2]==fields[3],fields)
    def read(name,dt,shape):
        return np.memmap(folder/(name+'.bin'),dtype=dt,mode='r').reshape(shape)
    data={k:read(k,'<u4',(h,w)) for k in ['previous','current','native']}
    data['weights']=read('weights','<f2',(h//4,w//4,6))
    for k in ('forward','backward'):
        data[k]=read(k,'<f2',(*fields[0],2))
    for k in ('splat0','splat1'):
        a=read(k,'<u4',(*fields[2],2))
        data[k]=a.view('<f2').reshape(*fields[2],4)[:,:,:2]
        data[k+'ok']=((a[:,:,0]!=0x7bff7bff)&(a[:,:,1]!=0))[:,:,None]
    return data


def candidates(data,xy,time=.5,move=False):
    h,w=data['native'].shape
    extent=np.float32([w,h])
    uv=(xy.astype('f')+.5)/extent
    old,new=data['previous'],data['current']
    middle=uv
    if move and time!=.5:
        # One inverse step, estimating the displacement between real frames
        # from two midpoint-to-endpoint flow estimates. No ground truth input.
        velocity=linear(data['backward'],uv)-linear(data['forward'],uv)
        middle=np.clip(uv+(.5-time)*velocity,0,1)
    side0,side1=2*time,2*(1-time)
    def game(k,color,scale):
        s=data[k]
        sw,sh=s.shape[1],s.shape[0]
        if move and time!=.5:
            i,j=np.clip((middle-.5/extent)*np.float32([sw,sh]),0,[sw-1,sh-1]).astype(np.int32).T
        else:
            i,j=(xy[:,0]*sw)//w,(xy[:,1]*sh)//h
        delta=s[j,i].astype('f')
        delta[delta[:,0]==65504]=0
        return linear(color,uv-scale*delta,rgb),linear(data[k+'ok'],middle)
    a,u=game('splat0',old,side0)
    b,v=game('splat1',new,side1)
    def optical(k,color,scale):
        offset=linear(data[k],middle.astype('e').astype('f')).astype('e').astype('f')
        return linear(color,uv+scale*offset,rgb)
    x,y=xy.T
    bases=[mix(a,b,v),mix(b,a,u),optical('forward',old,side0),optical('backward',new,side1),
           mix(rgb(old[y,x]),rgb(new[y,x]),time)]
    weights=linear(data['weights'],middle,half=True)[:,:5]
    if time!=.5:
        weights*=np.float32([side0,side1,side1,side0,1])
        weights/=np.maximum(1e-6,weights.sum(1,keepdims=True))
    return np.stack(bases,axis=1),weights


def reconstruct(bases,weights):
    return np.clip(np.rint((bases*weights[:,:,None]).sum(axis=1)),0,1023)


def positions(data):
    h,w=data['native'].shape
    ids=np.random.default_rng(190).choice(w*h,131072,replace=False)
    return np.column_stack([ids%w,ids//w]).astype(np.int32)
