"""Offline experiments on the four plain-projection stores of the pinned 783."""
import re


def prefetch(src):
    # Hoist the two always-executed camera samples for each pixel to the
    # block before its conditional motion reprojection. Do not speculate any
    # fetch that was previously conditional. spirv-val checks SSA dominance.
    lines=src.splitlines(True)
    groups=[(817,833,890),(1290,1305,1361),(1766,1781,1837),(2202,2216,2271)]
    for motion,*samples in groups:
        def index(i):
            return next(k for k,line in enumerate(lines) if line.lstrip().startswith(f'%{i} = '))
        start=index(motion)
        target=max(k for k in range(start) if 'OpSelectionMerge' in lines[k])
        packet=[]
        for sample in samples:
            end=index(sample)+1
            ops=lines[end-3:end]
            if [s.split()[2] for s in ops]!=['OpSampledImage','OpCompositeConstruct','OpImageSampleExplicitLod']:
                raise ValueError(ops)
            packet.extend(ops)
            del lines[end-3:end]
        lines[target:target]=packet
    return ''.join(lines)


def transform(src, mode):
    if mode=='prefetch':
        return prefetch(src)
    start = src.index('       %2279 = OpCompositeConstruct')
    end = src.index('       %2319 = OpIEqual', start)
    block = src[start:end].splitlines(True)
    if len(block)!=36 or [line.split()[1] for line in block if 'OpImageWrite' in line] != [
            '%56','%55','%54','%53']*4:
        raise ValueError('unexpected projection layout')
    code=src[:start]+src[end:]
    # Each result is clamped before it reaches the store. No arithmetic or
    # NoContraction decoration is changed. All four pixels still feed the CNN.
    for i,anchor in enumerate([897,1368,1844,2278]):
        part=block[i*9:i*9+9]
        offset=code.index('\n',code.index(f'%{anchor} = OpExtInst %18 %153 NClamp'))+1
        if mode=='mark':
            offset=code.index('       %2319 = OpIEqual')
            # u3 is projectedC. Alpha=1 is the existing consumer's exact
            # four-equal certificate. Only test equality BEFORE UNORM conversion.
            # This experiment must be isolated: a plain 736 fallback cannot
            # consume missing stores. Neither path is a production replacement.
            lines=[part[0], *part[1::2]]
            v=[s.split()[0] for s in part[1::2]]
            tag=f'%p{i}_'
            for j in [0,1,3]:
                lines += [f'{tag}cmp{j} = OpFOrdEqual %rgbEqual {v[2]} {v[j]}\n',
                          f'{tag}all{j} = OpAll %100 {tag}cmp{j}\n']
            lines += [f'{tag}ab = OpLogicalAnd %100 {tag}all0 {tag}all1\n',
                      f'{tag}yes = OpLogicalAnd %100 {tag}ab {tag}all3\n',
                      f'{tag}alpha = OpSelect %18 {tag}yes %208 %666\n',
                      f'{tag}c = OpCompositeInsert %36 {tag}alpha {v[2]} 3\n',
                      part[6].replace(v[2],tag+'c'),
                      f'OpSelectionMerge {tag}join None\n',
                      f'OpBranchConditional {tag}yes {tag}join {tag}writes\n',
                      f'{tag}writes = OpLabel\n', part[2],part[4],part[8],
                      f'OpBranch {tag}join\n',f'{tag}join = OpLabel\n']
            part=lines
        elif mode=='pairs':
            # Issue each store as soon as that sample has been clamped.
            for j in [1,2,3,4]:
                rgb=part[2*j-1].split()[-2]
                pos=code.index('\n',code.index(rgb+' = Op'))+1
                insert=part[2*j-1]+part[2*j]
                if j==3:
                    insert=part[0]+insert
                code=code[:pos]+insert+code[pos:]
            continue
        elif mode!='early':
            raise ValueError(mode)
        code=code[:offset]+''.join(part)+code[offset:]
    if mode=='mark':
        code=code.replace('%100 = OpTypeBool','%100 = OpTypeBool\n%rgbEqual = OpTypeVector %100 4')
    if re.findall(r'OpDecorate .* NoContraction',code)!=re.findall(r'OpDecorate .* NoContraction',src):
        raise ValueError('rounding annotations changed')
    return code
