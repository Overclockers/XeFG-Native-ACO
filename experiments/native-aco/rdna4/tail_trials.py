"""Modify only scratch GLSL copies. These variants never change the runtime route."""
from pathlib import Path
import subprocess


def generate(original,folder,mode):
    src=original.read_text()
    if mode in ('1080','ultra'):
        # Generic 508 uses zero extension. Do not rely on padded border memory.
        w,h=(960,540) if mode=='1080' else (1720,720)
        src=src.replace('#version 460','#version 460\n#undef PADDED_READS')
        src=src.replace('width=1280,height=720',f'width={w},height={h}')
        src=src.replace('xy.y<int(height)','xy.x<int(width) && xy.y<int(height)')
        src=src.replace('if(xy.y<int(2*height))','if(xy.x<int(2*width) && xy.y<int(2*height))')
    elif mode in ('LOCAL_MIX','EAGER_COLOR'):
        scratch=folder/'patch'
        dest=scratch/'experiments/native-aco/kernels/tail_compose.comp'
        dest.parent.mkdir(exist_ok=True,parents=True)
        dest.write_text(src)
        subprocess.run(['patch','--batch','-p1','-i',Path(__file__).with_name('tail-trials.patch')],
                       cwd=scratch,check=True)
        src=dest.read_text().replace('#version 460','#version 460\n#define '+mode+' 1')
    elif mode=='octets':
        src=src.replace('uvec4 pixels[]','uvec2 pixels[]')
        src=src.replace('return source.pixels[(p.y+1)*lowPitch+p.x+1];',
            '''if(any(lessThan(p,ivec2(0))) || any(greaterThanEqual(p,dim))) return uvec4(0);
    uint x=uint(p.x);
    uint k=2*((p.y+1)*lowPitch+1)+(x/16)*32+x%16;
    return uvec4(source.pixels[k],source.pixels[k+16]);''')
    elif mode=='block':
        # Cover the 120 x 135 UHD grid in 8 x 3 blocks.
        src=src.replace('ivec2 base=ivec2(gl_WorkGroupID.xy)*ivec2(columns,side);',
            '''uint f=(gl_WorkGroupID.y%3)*120+gl_WorkGroupID.x;
    ivec2 group=ivec2((f/24)*8+f%8,gl_WorkGroupID.y/3*3+(f/8)%3);
    ivec2 base=group*ivec2(columns,side);''')
    elif mode=='equal':
        # For equal finite UNORM endpoints the corresponding delta is zero.
        # Leave the five original fma calls in place, skip only redundant dots.
        src=src.replace('uint k=phase+4*i;', '''if((i==0 && all(equal(c.rgb,d))) ||
           (i==2 && all(equal(a,b))) || (i==3 && all(equal(old,next)))) {
            factor[i]=0.5;
            continue;
        }
        uint k=phase+4*i;''')
    elif mode=='rows':
        src=src.replace('#version 460','#version 460\n#define REUSE_INPUT_ROWS 1')
        src=src.replace('coopMatLoad(weights[ky],taps,','coopMatLoad(weights[ky],filters.taps,')
    elif mode.startswith('pitch'):
        pitch=int(mode[5:])
        if pitch not in (19,20,21,22,23,24):
            raise ValueError(mode)
        src=src.replace('neighborhood[span*extent]',f'neighborhood[{pitch}*extent]')
        src=src.replace('int n=span*offset.y',f'int n={pitch}*offset.y')
        src=src.replace('neighborhood,span*(row+r+t/3)',f'neighborhood,{pitch}*(row+r+t/3)')
    elif mode in ('omit1','omit2','dual','camera','packed','select','weights','joint','loop'):
        left=src.index('    if(c.a>0.5')
        right=src.index('    if(all(equal(c.rgb,d))',left)
        b='texelFetch(projectedB,p,0).rgb'
        if mode=='omit2':
            b='c.a==1. ? a : '+b
        src=src[:left]+'''    vec3 a=texelFetch(projectedA,p,0).rgb;
    vec3 b='''+b+''';
    vec3 d=c.a==1. ? c.rgb : texelFetch(projectedD,p,0).rgb;
    vec3 old=texelFetch(camera0,p,0).rgb;
    vec3 next=texelFetch(camera1,p,0).rgb;
'''+src[right:]
        if mode in ('select','joint'):
            # Keep the exact six-way equality result, including its bypass
            # for unusual coefficients. Avoid divergent returns during DOT4.
            src=src.replace('    if(all(equal(c.rgb,d))', '    bool identical=(all(equal(c.rgb,d))')
            src=src.replace('all(equal(c.rgb,next)))return c.rgb;', 'all(equal(c.rgb,next)));')
            src=src.replace('    return result;', '    return identical ? c.rgb : result;')
        if mode in ('weights','joint','loop'):
            # gl_SubgroupID fixes the output parity for all four iterations.
            # Fetch each original INT8 weight and FP32 parameter once per wave.
            src=src.replace('vec3 color(ivec2 p,uint phase,uvec4 value) {',
                '''struct Mix { ivec4 w[5]; float scale[5]; float bias[5]; };
vec3 color(ivec2 p,uint phase,uvec4 value,Mix params) {''')
            src=src.replace('ivec4 w=mixing[k];','ivec4 w=params.w[i];')
            src=src.replace('fma(scale[k],float(sum),bias[k])','fma(params.scale[i],float(sum),params.bias[i])')
            src=src.replace('    uint phase=gl_SubgroupID;', '''    uint phase=gl_SubgroupID;
    Mix params;
    [[unroll]] for(uint i=0;i<5;i++) {
        uint k=phase+4*i;
        params.w[i]=mixing[k];
        params.scale[i]=scale[k];
        params.bias[i]=bias[k];
    }''').replace('color(xy,phase,tailTile[at])','color(xy,phase,tailTile[at],params)')
            if mode=='loop':
                src=src.replace('for(uint iter=0;iter<4;iter++)','[[dont_unroll]] for(uint iter=0;iter<4;iter++)')
        if mode=='dual':
            src=src.replace('vec3 a=texelFetch(projectedA,p,0).rgb;',
                            'vec4 pa=texelFetch(projectedA,p,0); vec3 a=pa.rgb;')
            src=src.replace('vec3 b=texelFetch(projectedB,p,0).rgb;',
                            'vec3 b=pa.a==1. ? a : texelFetch(projectedB,p,0).rgb;')
        if mode=='packed':
            # E47. Two independent unsigned 16-bit fields in a single dword.
            # Both sources are signed bytes. Bias each by 128 before adding.
            start=src.index('            i16vec4 tl=signedBytes')
            end=src.index('        [[unroll]] for(int j=0;j<4;++j) {\n            ivec2 offset=',start)
            src=src[:start]+'''            const uint mask=0x00ff00ffu;
            uint pixel[4];
            [[unroll]] for(int k=0;k<2;k++) {
                uint tl=((a[word]^0x80808080u)>>(k*8))&mask;
                uint tr=((b[word]^0x80808080u)>>(k*8))&mask;
                uint bl=((c[word]^0x80808080u)>>(k*8))&mask;
                uint br=((d[word]^0x80808080u)>>(k*8))&mask;
                uint top[2]=uint[2](tl*3+tr,tl+tr*3);
                uint bottom[2]=uint[2](bl*3+br,bl+br*3);
                [[unroll]] for(int j=0;j<4;j++) {
                    uint n=j<2 ? top[j%2]*3+bottom[j%2] : top[j%2]+bottom[j%2]*3;
                    uint negative=(~n>>11)&0x00010001u;
                    uint blend=((n+negative*15)>>4)&mask;
                    uint skip=((residual[j][word]^0x80808080u)>>(k*8))&mask;
                    i16vec2 sum=i16vec2(unpack16(blend+skip))-i16vec2(256);
                    uint pair=pack32(u16vec2(clamp(sum,0s,127s)));
                    pixel[j]=(k==0 ? 0u : pixel[j]) | (pair<<(k*8));
                }
            }
            [[unroll]] for(int j=0;j<4;++j) encoded[j][word]=valid[j]?pixel[j]:0u;
        }
'''+src[end:]
        if mode=='camera':
            src=src.replace('    vec3 d=c.a==1. ? c.rgb : texelFetch(projectedD,p,0).rgb;\n','')
            src=src.replace('vec3 next=texelFetch(camera1,p,0).rgb;',
                            '''vec3 next=texelFetch(camera1,p,0).rgb;
    vec3 d=c.a==1. ? c.rgb : c.a>0. ? next : texelFetch(projectedD,p,0).rgb;''')
    elif mode=='plain':
        # Only valid with the four zero-alpha stores from 783.
        left=src.index('    if(c.a>0.5')
        right=src.index('    if(all(equal(c.rgb,d))',left)
        src=src[:left]+'''    vec3 d=texelFetch(projectedD,p,0).rgb;
    vec3 a=texelFetch(projectedA,p,0).rgb;
    vec3 b=texelFetch(projectedB,p,0).rgb;
    vec3 old=texelFetch(camera0,p,0).rgb;
    vec3 next=texelFetch(camera1,p,0).rgb;
'''+src[right:]
    elif mode=='mix16':
        src=src.replace('vec3 color(ivec2 p,uint phase,uvec4 value)',
                        'shared int coeff[16*128];\nvec3 color(ivec2 p,uint phase,uvec4 value,uint at)')
        src=src.replace('[[unroll]] for(int j=0;j<4;j++)sum+=dotPacked4x8EXT(int(value[j]),w[j]);',
                        '''if(i<4) sum=coeff[k*128+at];
        else { [[unroll]] for(int j=0;j<4;j++)sum+=dotPacked4x8EXT(int(value[j]),w[j]); }''')
        src=src.replace('    uint phase=gl_SubgroupID;', '''    FilterTile head;
    coopMatLoad(head,mixing,0,1,gl_CooperativeMatrixLayoutRowMajor);
    [[unroll]] for(uint n=0;n<2;n++) {
        uint pos=gl_SubgroupID*32+n*16;
        InputTile act;
        coopMatLoad(act,tailTile,pos,1,gl_CooperativeMatrixLayoutColumnMajor);
        Accum scores=coopMatMulAdd(head,act,Accum(0));
        coopMatStore(scores,coeff,pos,128,gl_CooperativeMatrixLayoutRowMajor);
    }
    barrier();
    uint phase=gl_SubgroupID;''').replace('color(xy,phase,tailTile[at])','color(xy,phase,tailTile[at],at)')
    else:
        raise ValueError(mode)
    shader=folder/'trial.comp'
    shader.write_text(src)
    return shader
