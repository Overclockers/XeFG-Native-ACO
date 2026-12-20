"""Offline experiments on the four plain-projection stores of the pinned 783."""
import re


# E45 is a single offline geometry. Keep all subpixel offsets, motion and time
# data dynamic. Never specialize the fast-math division by replacing its result.
GEOMETRY={0:0,1:0,4:0,5:0,8:3840,9:2160,10:965249161,11:972208598,
          12:2560,13:1440,16:2560,17:1440,28:1920,29:1080,34:0,35:0,
          36:960,37:540,38:3840,39:2160,48:0}


def specialize(src, geometry=GEOMETRY):
    constants=dict(re.findall(r'(%\d+) = OpConstant %\d+ (\d+)',src))
    indices={p:int(constants[idx]) for p,idx in re.findall(r'(%\d+) = OpAccessChain %84 %8 (%\d+)',src)}
    decl=[]
    seen=set()
    def replace(match):
        dst,ptr=match.groups()
        i=indices.get(ptr)
        if i not in geometry:
            return match[0]
        if i not in seen:
            decl.append(f'%shape{i} = OpConstant %5 {geometry[i]}')
            seen.add(i)
        return f'{dst} = OpCopyObject %5 %shape{i}'
    src=re.sub(r'(%\d+) = OpLoad %5 (%\d+)',replace,src)
    if seen!=set(geometry):
        raise ValueError('missing feature constants')
    return src.replace('%3 = OpFunction ','\n'.join(decl)+'\n%3 = OpFunction ')


def guard(source):
    # Reject the isolated test if any specialization precondition is false.
    # It must never run on a different geometry, including another input mode.
    target=source/'src/NetworkPort.cpp'
    text=target.read_text(encoding='utf-8')
    key='auto& pipeline = fullFrame ? port.fullFrameFeature'
    if text.count(key)!=1:
        raise ValueError(key)
    cond=' && '.join(f'(*featureConstants)[{k}]=={v}u' for k,v in GEOMETRY.items())
    text=text.replace(key,'''if (fullFrame && !('''+cond+''')) {
            r.failed=true;
            Log::Error("E45 incompatible feature geometry");
            return;
        }
        '''+key)
    target.write_text(text,encoding='utf-8')


def decode_split(src,dual=False,camera=False):
    """Paired E11a fallback. Never load the missing D texel on a C=D hit."""
    old='%391 = OpImageFetch %195 %390 %384 Lod %152'
    if src.count(old)!=1:
        raise ValueError('unexpected 736 projected D load')
    if camera:
        # Move the unconditional camera-1 lookup ahead of D without changing
        # its coordinates or the order of any floating-point operations.
        first=src.index('        %405 = OpBitcast')
        last=src.index('        %416 = OpCompositeExtract',first)
        block=src[first:last]
        src=src[:first]+src[last:]
        return src.replace(old,block+'''%aCert = OpCompositeExtract %167 %386 3
%copyD = OpFOrdGreaterThan %155 %aCert %170
%fromC = OpFOrdEqual %155 %aCert %168
OpSelectionMerge %complete None
OpBranchConditional %copyD %useCopy %readD
%useCopy = OpLabel
%copied = OpSelect %195 %fromC %386 %415
OpBranch %complete
%readD = OpLabel
%texelD = OpImageFetch %195 %390 %384 Lod %152
OpBranch %complete
%complete = OpLabel
%391 = OpPhi %195 %copied %useCopy %texelD %readD''')
    if dual:
        key='%401 = OpImageFetch %195 %400 %384 Lod %152'
        if src.count(key)!=1:
            raise ValueError('unexpected 736 projected B load')
        src=src.replace(key,'''%alphaAB = OpCompositeExtract %167 %396 3
%matchB = OpFOrdEqual %155 %alphaAB %168
OpSelectionMerge %completeAB None
OpBranchConditional %matchB %copyA %readB
%copyA = OpLabel
OpBranch %completeAB
%readB = OpLabel
%texelB = OpImageFetch %195 %400 %384 Lod %152
OpBranch %completeAB
%completeAB = OpLabel
%401 = OpPhi %195 %396 %copyA %texelB %readB''')
    return src.replace(old,'''%alphaCert = OpCompositeExtract %167 %386 3
%matchD = OpFOrdEqual %155 %alphaCert %168
OpSelectionMerge %complete None
OpBranchConditional %matchD %copyC %readD
%copyC = OpLabel
OpBranch %complete
%readD = OpLabel
%texelD = OpImageFetch %195 %390 %384 Lod %152
OpBranch %complete
%complete = OpLabel
%391 = OpPhi %195 %386 %copyC %texelD %readD''')


def neighbors(src):
    """Reuse a peer depth lookup only when both integer coordinates agree."""
    src=src.replace('OpExtension "SPV_KHR_integer_dot_product"',
                    '''OpCapability GroupNonUniform
OpCapability GroupNonUniformBallot
OpCapability GroupNonUniformShuffle
OpExtension "SPV_KHR_integer_dot_product"''')
    src=src.replace('OpEntryPoint GLCompute %3 "main"','OpEntryPoint GLCompute %3 "main" %laneIndex')
    src=src.replace('OpDecorate %721 NoContraction','''OpDecorate %laneIndex BuiltIn SubgroupLocalInvocationId
OpDecorate %721 NoContraction''')
    src=src.replace('%3 = OpFunction ','''%laneIndex = OpVariable %67 Input
%sameCoord = OpTypeVector %100 2
%3 = OpFunction ''')
    for src_id,dst_id in [(504,1048),(513,1057),(1524,1972),(1533,1978)]:
        old=f'%{dst_id} = OpImageFetch %36 %59 %{dst_id+1} Lod %69'
        if src.count(old)!=1:
            raise ValueError(old)
        tag=f'%g{dst_id}_'
        src=src.replace(old,f'''{tag}me = OpLoad %5 %laneIndex
{tag}mask = OpGroupNonUniformBallot %97 %115 %5377
{tag}peer = OpBitwiseXor %5 {tag}me %72
{tag}valid = OpGroupNonUniformBallotBitExtract %100 %115 {tag}mask {tag}peer
{tag}index = OpSelect %5 {tag}valid {tag}peer {tag}me
{tag}xy = OpGroupNonUniformShuffle %9 %115 %{src_id+1} {tag}index
{tag}value = OpGroupNonUniformShuffle %36 %115 %{src_id} {tag}index
{tag}match = OpIEqual %sameCoord {tag}xy %{dst_id+1}
{tag}ok = OpAll %100 {tag}match
OpSelectionMerge {tag}join None
OpBranchConditional {tag}ok {tag}hit {tag}miss
{tag}hit = OpLabel
OpBranch {tag}join
{tag}miss = OpLabel
{tag}fetch = OpImageFetch %36 %59 %{dst_id+1} Lod %69
OpBranch {tag}join
{tag}join = OpLabel
%{dst_id} = OpPhi %36 {tag}value {tag}hit {tag}fetch {tag}miss''')
    return src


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


def grouped_d(src, width):
    """Keep each C.a bit. Only skip D when every pixel in the group can skip."""
    if width not in (2,4) or src.count('OpImageWrite %53 ')!=4:
        raise ValueError('unexpected projection group')
    writes=[]
    for i in range(4):
        coord=2279+i*8
        store=f'               OpImageWrite %53 %{coord} %{coord+7} NonPrivateTexel'
        old=(f'OpSelectionMerge %p{i}_join None\n'
             f'OpBranchConditional %p{i}_yes %p{i}_join %p{i}_writes\n'
             f'%p{i}_writes = OpLabel\n{store}\nOpBranch %p{i}_join\n%p{i}_join = OpLabel\n')
        if src.count(old)!=1 or src.count(f'%p{i}_join')!=4:
            raise ValueError(f'changed D block {i}')
        writes.append(store)
        new=''
        if len(writes)==width:
            condition=f'%p{i-width+1}_yes'
            for j in range(i-width+2,i+1):
                new+=f'%skipD{j} = OpLogicalAnd %100 {condition} %p{j}_yes\n'
                condition=f'%skipD{j}'
            new+=old.replace(f'%p{i}_yes',condition).replace(store,'\n'.join(writes))
            writes=[]
        src=src.replace(old,new)
    return src


def shared_marker(src):
    """E69: if any pixel needs D, store and consume the original D for all four."""
    marker='OpSelectionMerge %p3_join None\n'
    if src.count(marker)!=1 or src.count('OpBranchConditional %skipD3 ')!=1:
        raise ValueError('expected the single E67 branch')
    block='%quadAlpha = OpSelect %18 %skipD3 %208 %666\n'
    for i in range(4):
        coord=2279+8*i
        alpha=f'%p{i}_alpha = OpSelect %18 %p{i}_yes %208 %666\n'
        write=(f'%p{i}_c = OpCompositeInsert %36 %p{i}_alpha %{coord+5} 3\n'
               f'               OpImageWrite %54 %{coord} %p{i}_c NonPrivateTexel\n')
        if src.count(alpha+write)!=1:
            raise ValueError(f'unexpected C writer {i}')
        src=src.replace(alpha+write,'')
        block+=write.replace(f'%p{i}_alpha','%quadAlpha')
    return src.replace(marker,block+marker)


def transform(src, mode):
    if mode=='quadflag':
        return shared_marker(transform(src,'quadd'))
    if mode in ('hoist','quadd','rowd'):
        shader=transform(src,'stagedgather')
        return shader if mode=='hoist' else grouped_d(shader,4 if mode=='quadd' else 2)
    if mode in ('gather','stagedgather'):
        from depth_gather import gather
        return gather(transform(src,'stage' if mode=='stagedgather' else 'both'))
    from feature_trials import WEIGHT_TRIALS
    if mode in WEIGHT_TRIALS:
        from feature_trials import project, trim
        return trim(project(transform(src,'sparse'),mode))
    if mode in ('trim','words','both','control'):
        from feature_trials import trim
        shader=transform(src,'sparse' if mode=='trim' else 'matrix')
        return trim(shader) if mode in ('trim','both') else shader
    if mode in ('matrix','matrix2','dot4','dot8'):
        from feature_trials import project
        return project(transform(src,'sparse'),mode)
    if mode=='camera':
        # E10a. An implicit coordinate needs no extra surface. Only use the
        # camera at the very same pixel on an exact pre-UNORM RGB match.
        src=transform(src,'sparse').replace('%3 = OpFunction ',
            '%cameraTag = OpConstant %18 0.666666687\n%3 = OpFunction ')
        for i,fetch in enumerate((884,1355,1831,2265)):
            t=f'%p{i}_'
            old=f'{t}alpha = OpSelect %18 {t}yes %208 %666'
            if src.count(old)!=1 or src.count(f'%{fetch} = OpImageFetch %36 %61 ')!=1:
                raise ValueError('camera projection IDs changed')
            src=src.replace(old,f'''{t}rgb = OpCompositeInsert %36 %666 %{fetch} 3
{t}exact = OpFOrdEqual %rgbEqual {t}rgb %{2286+8*i}
{t}matches = OpAll %100 {t}exact
{t}omit = OpLogicalOr %100 {t}yes {t}matches
{t}fallback = OpSelect %18 {t}matches %cameraTag %666
{t}alpha = OpSelect %18 {t}yes %208 {t}fallback''')
            src=src.replace(f'OpBranchConditional {t}yes ',f'OpBranchConditional {t}omit ')
        return src
    if mode=='dual':
        # E46. Independent B=A and D=C certificates. The older E11b
        # requires both equalities before it is allowed to omit either.
        src=transform(src,'sparse')
        for i in range(4):
            a,b,pos=2280+8*i,2282+8*i,2279+8*i
            pattern=rf'OpImageWrite %56 %{pos} %{a} NonPrivateTexel\s+OpImageWrite %55 %{pos} %{b} NonPrivateTexel'
            tag=f'%ab{i}_'
            src,n=re.subn(pattern,f'''{tag}test = OpFOrdEqual %rgbEqual %{a} %{b}
{tag}eq = OpAll %100 {tag}test
{tag}mark = OpSelect %18 {tag}eq %208 %666
{tag}color = OpCompositeInsert %36 {tag}mark %{a} 3
OpImageWrite %56 %{pos} {tag}color NonPrivateTexel
OpSelectionMerge {tag}join None
OpBranchConditional {tag}eq {tag}join {tag}write
{tag}write = OpLabel
OpImageWrite %55 %{pos} %{b} NonPrivateTexel
OpBranch {tag}join
{tag}join = OpLabel''',src)
            if n!=1:
                raise ValueError('unexpected A/B projection pair')
        return src
    if mode in ('offsets','sparse'):
        # E45c/d leave flow-grid arithmetic dynamic, including the FDivs.
        limited={i:GEOMETRY[i] for i in (0,1,4,5,28,29,34,35,48)}
        return specialize(src if mode=='offsets' else transform(src,'omit1'),limited)
    if mode in ('geometry','compact'):
        return specialize(src if mode=='geometry' else transform(src,'omit1'))
    if mode=='block':
        # 240 x 68 -> 30 x 17 blocks of 8 x 4 groups. Keep each even/odd
        # producer pair adjacent. This is a permutation only on the UHD grid.
        old='%73 = OpLoad %5 %71'
        if src.count(old)!=1 or src.count('%70 = OpLoad %5 %68')!=1:
            raise ValueError('unexpected 783 group coordinates')
        src=src.replace('%3 = OpFunction ','''%grid = OpConstant %5 240
%eight = OpConstant %5 8
%four = OpConstant %5 4
%thirtyTwo = OpConstant %5 32
%3 = OpFunction ''')
        return src.replace('%70 = OpLoad %5 %68','%gx = OpLoad %5 %68').replace(old,
            '''%gy = OpLoad %5 %71
%gy4 = OpUMod %5 %gy %four
%offset = OpIMul %5 %gy4 %grid
%flat = OpIAdd %5 %offset %gx
%block = OpUDiv %5 %flat %thirtyTwo
%x0 = OpIMul %5 %block %eight
%lx = OpUMod %5 %flat %eight
%70 = OpIAdd %5 %x0 %lx
%y0 = OpISub %5 %gy %gy4
%line = OpUDiv %5 %flat %eight
%ly = OpUMod %5 %line %four
%73 = OpIAdd %5 %y0 %ly''')
    if mode=='neighbors':
        return neighbors(src)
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
        if mode in ('mark','omit1','omit2'):
            offset=code.index('       %2319 = OpIEqual')
            # u3 is projectedC. Alpha=1 is the existing consumer's exact
            # four-equal certificate. Only test equality BEFORE UNORM conversion.
            # This experiment must be isolated: a plain 736 fallback cannot
            # consume missing stores. Neither path is a production replacement.
            lines=[part[0], *part[1::2]]
            v=[s.split()[0] for s in part[1::2]]
            tag=f'%p{i}_'
            for j in [0,1,3]:
                ref=0 if mode=='omit2' and j==1 else 2
                lines += [f'{tag}cmp{j} = OpFOrdEqual %rgbEqual {v[ref]} {v[j]}\n',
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
            if mode!='mark':
                # For omit1 store A,B,C and represent D=C when equal. For
                # omit2 store A,C and encode both B=A and D=C in one bit.
                # Only the matching isolated 758 consumer can decode this.
                lines=[s for s in lines if s!=part[2] and (mode!='omit1' or s!=part[4])]
                lines.insert(5,part[2])
                if mode=='omit1':
                    lines.insert(6,part[4])
                saved=tag+('all3' if mode=='omit1' else 'all1')
                lines=[s.replace(tag+'ab '+tag+'all3',saved+' '+tag+'all3') for s in lines]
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
    if mode in ('mark','omit1','omit2'):
        code=code.replace('%100 = OpTypeBool','%100 = OpTypeBool\n%rgbEqual = OpTypeVector %100 4')
    if re.findall(r'OpDecorate .* NoContraction',code)!=re.findall(r'OpDecorate .* NoContraction',src):
        raise ValueError('rounding annotations changed')
    return code
