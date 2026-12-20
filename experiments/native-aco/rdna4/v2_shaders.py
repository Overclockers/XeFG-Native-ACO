"""Offline diagnostic and lossless 2x2 layouts. No product branch changes."""
import re


def once(src,old,new):
    if src.count(old)!=1:
        raise ValueError(('unexpected source shape',old))
    return src.replace(old,new)


def capture_feature(src):
    # Start with E65. Preserve unquantized predicates in the otherwise-zero
    # alpha of A/B/C. Always materialize the original D for this audit.
    for i in range(4):
        pos=2279+i*8
        for tex,offset,ref in ((56,1,3),(55,3,5)):
            t=f'%audit{i}_{tex}_'
            old=f'OpImageWrite %{tex} %{pos} %{pos+offset} NonPrivateTexel'
            src=once(src,old,f'''{t}eq = OpFOrdEqual %rgbEqual %{pos+offset} %{pos+ref}
{t}all = OpAll %100 {t}eq
{t}alpha = OpSelect %18 {t}all %208 %666
{t}word = OpCompositeInsert %36 {t}alpha %{pos+offset} 3
OpImageWrite %{tex} %{pos} {t}word NonPrivateTexel''')
        t=f'%p{i}_'
        old=(f'OpSelectionMerge {t}join None\nOpBranchConditional {t}yes {t}join {t}writes\n'
             f'{t}writes = OpLabel\n               OpImageWrite %53 %{pos} %{pos+7} NonPrivateTexel\n'
             f'OpBranch {t}join\n{t}join = OpLabel')
        src=once(src,old,f'OpImageWrite %53 %{pos} %{pos+7} NonPrivateTexel')
    return src


def capture_tail(src):
    # Extra shared storage is probe-only. Each lane owns a fixed subpixel in
    # four cells. After the barrier, one lane stores all four masks per cell.
    src=once(src,'shared uvec4 tailTile[128];','''shared uvec4 tailTile[128];
shared uint observed[512];
uint bitEq(vec3 a,vec3 b) { return uint(all(equal(floatBitsToUint(a),floatBitsToUint(b)))); }''')
    src=once(src,'vec3 color(ivec2 p,uint phase,uvec4 value) {',
             'vec3 color(ivec2 p,uint phase,uvec4 value,uint cell) {')
    src=once(src,'color(xy,phase,tailTile[at])','color(xy,phase,tailTile[at],at)')
    src=once(src,'vec3 d=c.a==1. ? c.rgb : texelFetch(projectedD,p,0).rgb;',
             'vec3 d=texelFetch(projectedD,p,0).rgb;')
    anchor='    vec3 next=texelFetch(camera1,p,0).rgb;'
    src=once(src,anchor,anchor+'''
    uint pre=uint(texelFetch(projectedA,p,0).a==1.) |
             uint(texelFetch(projectedB,p,0).a==1.)<<1 | uint(c.a==1.)<<2;
    uint srv=bitEq(a,b) | bitEq(b,c.rgb)<<1 | bitEq(c.rgb,d)<<2;
    uint cam=bitEq(a,old) | bitEq(b,next)<<1 | bitEq(c.rgb,old)<<2 | bitEq(d,next)<<3 |
             bitEq(c.rgb,next)<<4 | bitEq(d,old)<<5 | bitEq(a,next)<<6 | bitEq(b,old)<<7;
    bool same=all(equal(c.rgb,d)) && all(equal(c.rgb,a)) && all(equal(c.rgb,b)) &&
              all(equal(c.rgb,old)) && all(equal(c.rgb,next));
    observed[phase*128+cell]=0x71000000u | pre | (srv<<3) | (cam<<6) | (uint(same)<<14);''')
    src=once(src,'if(keepTail!=0u && xy.y<int(height))imageStore(tailOutput,xy,pixel);','')
    return src.rstrip()[:-1]+'''    barrier();
    if(keepTail!=0u) imageStore(tailOutput,base+ivec2(ix%16,ix/16),
        uvec4(observed[ix],observed[ix+128],observed[ix+256],observed[ix+384]));
}
'''


def fixed_marker(src):
    # Exactly one marker per quad, stored at even-even C. Other alpha lanes
    # retain their original zero. E69 already has the all-lane store predicate.
    for i in range(1,4):
        pos=2279+i*8
        src=once(src,f'%p{i}_c = OpCompositeInsert %36 %quadAlpha %{pos+5} 3',
                 f'%p{i}_c = OpCopyObject %36 %{pos+5}')
    return src


def fixed_tail(src):
    return once(src,'vec3 d=c.a==1. ? c.rgb : texelFetch(projectedD,p,0).rgb;',
                '''float flag=texelFetch(projectedC,p & ivec2(-2),0).a;
    vec3 d=flag==1. ? c.rgb : texelFetch(projectedD,p,0).rgb;''')


def dual_quad(src):
    # E74. Independent quad decisions for B and D. A marker is replicated
    # across the quad, so neither consumer needs a second lookup of A.
    lines=[]
    stores=[]
    for i in range(4):
        p=2279+8*i
        for slot,offset in [(56,1),(55,3)]:
            store=f'               OpImageWrite %{slot} %{p} %{p+offset} NonPrivateTexel\n'
            src=once(src,store,'')
            if slot==55:
                stores.append(store)
        lines.append(f'%abEq{i} = OpFOrdEqual %rgbEqual %{p+1} %{p+3}\n%abHit{i} = OpAll %100 %abEq{i}\n')
    lines+=['%ab01 = OpLogicalAnd %100 %abHit0 %abHit1\n',
            '%ab23 = OpLogicalAnd %100 %abHit2 %abHit3\n',
            '%abOk = OpLogicalAnd %100 %ab01 %ab23\n',
            '%abTag = OpSelect %18 %abOk %208 %666\n']
    for i in range(4):
        p=2279+8*i
        lines.append(f'%markedA{i} = OpCompositeInsert %36 %abTag %{p+1} 3\n'
                     f'OpImageWrite %56 %{p} %markedA{i} NonPrivateTexel\n')
    lines+=['OpSelectionMerge %abEnd None\nOpBranchConditional %abOk %abEnd %abWrite\n',
            '%abWrite = OpLabel\n',*stores,'OpBranch %abEnd\n%abEnd = OpLabel\n']
    marker='OpSelectionMerge %p3_join None'
    return once(src,marker,''.join(lines)+marker)


def camera_quad(src):
    # E75. Use E65's same-position, LOD 0 camera1 texel (set 2) only when the
    # whole group has an exact D match. C wins if both sources qualify.
    src=once(src,'%3 = OpFunction ','%cameraTag = OpConstant %18 0.666666687\n%3 = OpFunction ')
    lines=[]
    for i,fetch in enumerate((884,1355,1831,2265)):
        if src.count(f'%{fetch} = OpImageFetch %36 %61 ')!=1:
            raise ValueError(fetch)
        lines+=[f'%cam{i} = OpCompositeInsert %36 %666 %{fetch} 3\n',
                f'%testCam{i} = OpFOrdEqual %rgbEqual %cam{i} %{2286+8*i}\n',
                f'%hitCam{i} = OpAll %100 %testCam{i}\n']
    lines+=['%cam01 = OpLogicalAnd %100 %hitCam0 %hitCam1\n',
            '%cam23 = OpLogicalAnd %100 %hitCam2 %hitCam3\n',
            '%allCam = OpLogicalAnd %100 %cam01 %cam23\n',
            '%skipCam = OpLogicalOr %100 %skipD3 %allCam\n',
            '%camAlpha = OpSelect %18 %allCam %cameraTag %666\n',
            '%quadAlpha = OpSelect %18 %skipD3 %208 %camAlpha']
    src=once(src,'%quadAlpha = OpSelect %18 %skipD3 %208 %666',''.join(lines))
    return once(src,'OpBranchConditional %skipD3 ','OpBranchConditional %skipCam ')


def fixed_split(src):
    # Use the original C load for the colour. Read metadata only at even-even.
    match=re.search(r'%384 = Op\w+ (%\d+) ',src)
    if not match:
        raise ValueError('missing 736 coordinates')
    vec=match[1]
    ty=re.search(rf'{vec} = OpTypeVector (%\d+) 2\b',src)[1]
    signed=re.search(rf'{ty} = OpTypeInt 32 ([01])',src)[1]=='1'
    scalar='-2' if signed else '4294967294'
    src=once(src,'%2 = OpFunction ',f'''%even = OpConstant {ty} {scalar}
%even2 = OpConstantComposite {vec} %even %even
%2 = OpFunction ''')
    return once(src,'%alphaCert = OpCompositeExtract %167 %386 3',f'''%anchor = OpBitwiseAnd {vec} %384 %even2
%top = OpImageFetch %195 %385 %anchor Lod %152
%alphaCert = OpCompositeExtract %167 %top 3''')


def early_tail(src,mode):
    # Four waves cover one 32x16 tile. A wave owns one subpixel for
    # 128 cells. All 128 lanes vote before any convolution or group return.
    src=once(src,'#version 460','#version 460\n#extension GL_KHR_shader_subgroup_vote : require')
    equality='all(equal(c.rgb,d)) && all(equal(c.rgb,a)) && all(equal(c.rgb,b)) && all(equal(c.rgb,old)) && all(equal(c.rgb,next))'
    begin=src.index('    vec4 c=texelFetch(projectedC,p,0);')
    end=src.index('    if('+equality+')return c.rgb;',begin)
    fetch=src[begin:end]
    src=once(src,'vec3 color(ivec2 p,uint phase,uvec4 value) {','''shared uint votes[4];
bool identical(ivec2 p,out vec3 original) {
'''+fetch+'    original=c.rgb;\n    return '+equality+''';
}
vec3 color(ivec2 p,uint phase,uvec4 value,bool same) {''')
    src=once(src,'if('+equality+')return c.rgb;','if(same)return c.rgb;')
    block='''    uint slot=gl_SubgroupID;
    ivec2 parity=ivec2(slot&1u,slot>>1);
    bool hits[4];
    vec3 saved[4];
    bool ready=true;
    [[unroll]] for(uint j=0;j<4;++j) {
        uint k=j*32+gl_SubgroupInvocationID;
        ivec2 pos=2*(base+ivec2(k%16,k/16))+parity;
        hits[j]=identical(pos,saved[j]);
        ready=ready && hits[j];
    }
    bool allWave=subgroupAll(ready);
    if(gl_SubgroupInvocationID==0u) votes[slot]=uint(allWave);
    barrier();
    bool allTile=(votes[0]&votes[1]&votes[2]&votes[3])!=0u;
'''
    if mode=='skip':
        block+='''    if(allTile && keepTail==0u) {
        [[unroll]] for(uint j=0;j<4;++j) {
            uint k=j*32+gl_SubgroupInvocationID;
            ivec2 pos=2*(base+ivec2(k%16,k/16))+parity;
            imageStore(destination,pos,vec4(saved[j],1.0));
        }
        return;
    }
'''
    # Grid 120x135 exactly covers UHD, so every sample above is valid.
    anchor='    int ix=int(gl_LocalInvocationIndex);'
    src=once(src,anchor,anchor+'\n'+block)
    return once(src,'color(xy,phase,tailTile[at])',
                'color(xy,phase,tailTile[at],allTile || hits[iter])')


def owned_tail(src,skip):
    # The interpolation halo still has cross-wave readers. Both barriers
    # before WMMA remain unconditional. After them wave w owns rows 2w,2w+1.
    if skip:
        src=early_tail(src,'vote')
        start=src.index('    uint slot=gl_SubgroupID;')
        end=src.index('#ifdef PIXEL_WINDOW',start)
        src=src[:start]+src[end:]
        src=once(src,'shared uint votes[4];','')
    src=once(src,'shared uvec4 tailTile[128];','')
    start=src.index('#ifdef PAIR_OUTPUT\n    [[unroll]]')
    end=src.index('        imageStore(destination,base+ivec2(col,row+r+int(upper)),pixel);',start)
    src=src[:start]+src[start:end].split('\n',1)[1]
    src+='''        ivec2 own=base+ivec2(col,row+r+int(upper));
        if(keepTail!=0u) imageStore(tailOutput,own,pixel);
        [[unroll]] for(uint s=0;s<4;++s) {
            ivec2 p=2*own+ivec2(s&1u,s>>1);
            imageStore(destination,p,vec4(color(p,s,pixel'''+(',hits[s]' if skip else '')+'''),1.0));
        }
    }
}
'''
    if skip:
        src=once(src,'    Accum sums[outputRows];','''    ivec2 center=base+ivec2(col,row+int(halfWave));
    bool hits[4];
    vec3 saved[4];
    bool ready=true;
    [[unroll]] for(uint j=0;j<4;++j) {
        hits[j]=identical(2*center+ivec2(j&1u,j>>1),saved[j]);
        ready=ready && hits[j];
    }
    if(subgroupAll(ready) && keepTail==0u) {
        [[unroll]] for(uint j=0;j<4;++j)
            imageStore(destination,2*center+ivec2(j&1u,j>>1),vec4(saved[j],1.0));
        return;
    }
    Accum sums[outputRows];''')
    return src


def interleave(src,mode):
    # Only independent chains move. Keep every chain's four DOT4s in order.
    begin=src.index('    float factor[5];')
    end=src.index('    precise vec3 cd=',begin)
    sums='    int sums[5]=int[5](0,0,0,0,0);\n'
    for j in range(4):
        for i in (0,2,3,1,4):
            sums+=f'    sums[{i}]+=dotPacked4x8EXT(int(value[{j}]),mixing[phase+{4*i}][{j}]);\n'
    factor='    float factor[5];\n'
    for i in (0,2,3,1,4):
        k=f'phase+{4*i}'
        factor+=f'    precise float z{i}=fma(scale[{k}],float(sums[{i}]),bias[{k}]);\n'
        factor+=f'    factor[{i}]=1./(1.+exp2(-1.44269502*z{i}));\n'
    if mode=='overlap':
        src=src[:begin]+factor+src[end:]
        marker='    vec3 old=texelFetch(camera0,p,0).rgb;'
        return once(src,marker,sums+marker)
    return src[:begin]+sums+factor+src[end:]


def counted_tail(src):
    # Diagnostic sibling only. Export one vote for each cell through the
    # existing tail view, including the lanes taking the fast return.
    src=early_tail(src,'skip')
    src=once(src,'if(keepTail!=0u && xy.y<int(height))imageStore(tailOutput,xy,pixel);','')
    return once(src,'    if(allTile && keepTail==0u) {','''    if(keepTail!=0u)
        imageStore(tailOutput,base+ivec2(ix%16,ix/16),uvec4(0x78ab1234u,uint(allTile),uint(ix),0u));
    if(allTile) {''')
