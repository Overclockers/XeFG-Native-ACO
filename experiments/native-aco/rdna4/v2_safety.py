"""Offline phase opt-in negative tests and strict admission checks for V2 artifacts."""
import argparse
from dataclasses import dataclass,fields,replace
import json
from acceptance import validate_case
from evidence import dump,HERE
from v2_e70 import A, OUT, plugin, verify, require, digest
from v2_final import launch

DEST=HERE.parent/'results/gfx1201/v2/E90'


@dataclass(frozen=True)
class Pair:
    context:int=1
    pair:int=1
    source_generation:int=1
    captured_content:int=1
    camera:int=1
    jitter:int=0
    dimensions:tuple=(3840,2160,2560,1440)
    multiplier:int=4
    format:int=24
    reset:bool=False
    cut:bool=False
    cancelled:bool=False
    concurrent:bool=False


class Oracle:
    """Protocol model only. No runtime authorization based on a resource pointer."""
    def __init__(self):
        self.invalidate()

    def invalidate(self):
        self.key=None
        self.next=0

    def accept(self,key,index,time):
        if (key.reset or key.cut or key.concurrent or key.cancelled or key.jitter or
            key.dimensions!=(3840,2160,2560,1440) or key.format!=24 or key.multiplier!=4 or
            index not in (1,2,3) or time!=index/4):
            self.invalidate()
            return 'uncached'
        if index==1:
            self.key=key
            self.next=2
            return 'produce'
        if key!=self.key or index!=self.next:
            self.invalidate()
            return 'uncached'
        self.next+=1
        if index==3:
            self.invalidate()
        return 'consume'


def model():
    a=Pair()
    results=[]
    for field in fields(a):
        subject=field.name
        value=getattr(a,subject)
        other=replace(a,**{subject:(3840,2160,2560,1439) if subject=='dimensions'
                            else not value if type(value)==bool else value+1})
        for phase in (2,3):
            ref=Oracle()
            require(ref.accept(a,1,.25)=='produce',subject)
            if phase==3:
                require(ref.accept(a,2,.5)=='consume',subject)
            require(ref.accept(other,phase,phase/4)=='uncached' and
                    ref.accept(a,phase,phase/4)=='uncached',subject)
            results.append(dict(change=subject,phase=phase,decision='uncached'))
    for sequence in ((1,2,3,3),(1,3,2),(2,3),(1,2,2,3)):
        oracle=Oracle()
        require([oracle.accept(a,i,i/4) for i in sequence][-1]=='uncached',sequence)
    for offset in (-1e-7,1e-7):
        oracle=Oracle()
        require(oracle.accept(a,1,.25)=='produce' and oracle.accept(a,2,.5+offset)=='uncached'
                and oracle.accept(a,3,.75)=='uncached',offset)
    DEST.mkdir(exist_ok=True,parents=True)
    dump(DEST/'model.csv',results)
    print(len(results),'identity changes, 4 sequences, 2 time perturbations')


def controls():
    test=plugin('E88R')
    verify(test,False)
    records=[]
    for name,args in [('ordinary',[]),('reset',['--reset']),('cut',['--scene','cut']),
                      ('unshared',['--flags','unshared']),('drs',['--flags','drs']),
                      ('switch',['--n','6','--switch']),('jitter',['--flags','jitter'])]:
        folder='E90-'+name
        launch(folder,base=A,test=test,extra=args,expect=None)
        log=(OUT/folder/'check-B.log').read_text(errors='replace')
        require('E88 planar flow' not in log,'unauthorized phase precompute')
        records.append(validate_case(OUT/folder,digest(test)))
    dump(DEST/'negative.csv',records)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--gpu',action='store_true')
    model()
    if p.parse_args().gpu:
        controls()
