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
