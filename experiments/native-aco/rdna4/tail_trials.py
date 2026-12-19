"""Modify only scratch GLSL copies. These variants never change the runtime route."""
from pathlib import Path
import subprocess


def generate(original,folder,mode):
    src=original.read_text()
    if mode in ('LOCAL_MIX','EAGER_COLOR'):
        scratch=folder/'patch'
        dest=scratch/'experiments/native-aco/kernels/tail_compose.comp'
        dest.parent.mkdir(exist_ok=True,parents=True)
        dest.write_text(src)
        subprocess.run(['patch','--batch','-p1','-i',Path(__file__).with_name('tail-trials.patch')],
                       cwd=scratch,check=True)
        src=dest.read_text().replace('#version 460','#version 460\n#define '+mode+' 1')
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
