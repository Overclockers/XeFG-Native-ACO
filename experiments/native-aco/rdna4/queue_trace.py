"""Describe temporal overlap of GPU command intervals, not hardware utilization."""
from statistics import mean


def analyze(data,samples):
    def entries(label):
        return [r[1:] for r in data if r and r[0]==label]
    def rate(label):
        (row,)=entries(label)
        value,=map(int,row)
        if value<=0:
            raise ValueError(label)
        return value
    direct,cpu=rate('rate'),rate('cpurate')
    cal=entries('calibration')
    if [r[0] for r in cal]!=['begin','end']:
        raise ValueError('missing GPU clock calibration')
    offsets=[]
    for _,a,b,c,d,f in cal:
        a,b,c,d,f=map(int,(a,b,c,d,f))
        if f<=0 or f!=int(cal[0][-1]):
            raise ValueError('compute queue frequency')
        # Convert compute timestamps into the direct queue clock domain.
        offsets.append((a/direct-c/f+(d-b)/cpu)*1000)
    ticks=entries('ticks')
    trace=entries('compute')
    if not samples or len(trace)!=len(ticks) or len(trace)!=samples+64:
        raise ValueError('missing queue timestamps')
    rows=[]
    last_direct=last_compute=0
    for idx,(t,q) in enumerate(zip(ticks,trace)):
        frame,*t=map(int,t)
        other,*q=map(int,q)
        if (idx!=frame or idx!=other or len(t)!=9 or len(q)!=8 or t!=sorted(t)
                or t[0]<last_direct or q[0]<last_compute
                or q!=sorted(q) or t[0]>=t[-1] or q[0]>=q[-1]):
            raise ValueError(('invalid queue trace',idx))
        last_direct,last_compute=t[-1],q[-1]
        if idx<64:
            continue
        rows.append((t,q))
    start,end=rows[0][0][0],rows[-1][0][-1]
    if end<=start:
        raise ValueError('invalid trace duration')
    phases=[[] for _ in range(4)]
    tails=[]
    for t,q in rows:
        shift=offsets[0]+(offsets[1]-offsets[0])*(t[0]-start)/(end-start)
        q=[v*1000/f+shift for v in q]
        t=[v*1000/direct for v in t]
        # The direct queue stamps once more after joining compute. This
        # interval also includes signal, wait and command-list overhead.
        tails.append(t[-1]-t[-2])
        for j in range(4):
            lo,hi=t[2*j:2*j+2]
            overlap=[max(0,min(hi,b)-max(lo,a)) for a,b in zip(q[::2],q[1::2])]
            phases[j].append((hi-lo,q[2*j+1]-q[2*j],sum(overlap),sum(overlap[:j])))
    def summarize(items):
        ms,work,overlap,carry=map(mean,zip(*items))
        if ms<=0:
            raise ValueError('empty direct interval')
        return dict(direct_ms=ms,compute_ms=work,overlap_ms=overlap,
                    earlier_chunk_ms=carry,fraction=overlap/ms)
    info=[summarize(group) for group in phases]
    fraction=summarize([v for p in phases[1:] for v in p])['fraction']
    return dict(samples=samples,calibration_drift_us=(offsets[1]-offsets[0])*1000,
                draw=info[0],fg=info[1:],fg_overlap_fraction=fraction,post_fg_ms=mean(tails))
