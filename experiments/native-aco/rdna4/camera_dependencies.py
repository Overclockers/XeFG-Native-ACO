"""E29 data-flow inventory for the pinned 783. Never authorize a cache hit."""
import argparse
import hashlib
from pathlib import Path
import re

from evidence import dump
from replay import require


def classify(src):
    # A conservative value slice. For vector bitcasts include every input
    # component. Phi control and resource lifetime still need separate checks.
    ops={k:v.split() for k,v in re.findall(r'^\s*(%\w+) = (.+)$',src,re.M)}
    bindings={}
    for key in ('13','17','21','22','23','24','25'):
        pair=[re.search(rf'OpDecorate %{key} {field} (\d+)',src)[1]
              for field in ('DescriptorSet','Binding')]
        bindings['%'+key]='/'.join(pair)
    require(list(bindings.values())==['0/0','0/2','1/0','2/0','3/0','4/0','5/8'],'binding change')
    def slice_of(coord):
        pending=[coord]
        seen=set()
        deps=set()
        constants=set()
        while pending:
            k=pending.pop()
            if k in seen:
                continue
            seen.add(k)
            if k in bindings:
                deps.add(bindings[k])
                continue
            words=ops[k]
            if words[0]=='OpAccessChain' and words[2]=='%8':
                constants.add(int(ops[words[3]][2]))
            elif words[0] not in ('OpVariable','OpLabel','OpConstant','OpConstantTrue','OpConstantFalse'):
                pending.extend(t for t in words[2:] if t.startswith('%'))
        return sorted(deps),sorted(constants)
    result=[]
    for name,words in ops.items():
        if words[0] not in ('OpImageSampleExplicitLod','OpImageFetch'):
            continue
        image,coord=words[2:4]
        if words[0]=='OpImageSampleExplicitLod':
            image=ops[image][2]
        if image not in ('%61','%62'):
            continue
        deps,constants=slice_of(coord)
        result.append(dict(instruction=name,operation=words[0],camera=bindings[ops[image][2]],coord=coord,
                           input_bindings=' '.join(deps),possible_constant_words=' '.join(map(str,constants)),
                           uses_flow='0/0' in deps,uses_scatter='0/2' in deps))
    require(len(result)==24,'expected four pixels, two cameras and three lookups')
    return result


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('assembly',type=Path)
    p.add_argument('--out',type=Path,required=True)
    a=p.parse_args()
    src=a.assembly.read_bytes()
    result=classify(src.decode())
    print('assembly',hashlib.sha256(src).hexdigest())
    dump(a.out,result)
