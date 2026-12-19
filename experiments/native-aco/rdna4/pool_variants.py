"""Isolated layer-0 store and WMMA load-order variants."""
from search_pool import BASE, TOOLS, OUT, HERE, pal
import json
import shutil


def vector_store(src):
    # WMMA puts one pixel in lanes x and x+16. The paired lanes have
    # identical bounds, so an out-of-range lane never supplies an active peer.
    src=pal.change(src,'#version 460','#version 460\n#extension GL_KHR_shader_subgroup_shuffle : require')
    src=pal.change(src,'uvec2 outputData[]','uvec4 outputData[]')
    return pal.change(src,'outputData[2*((block*rows+dst.y+1)*pitch+dst.x+1)+halfWave]=packed;',
        '''uvec2 upper=subgroupShuffleXor(packed,16);
    if(halfWave==0) outputData[(block*rows+dst.y+1)*pitch+dst.x+1]=uvec4(packed,upper);''')


def streaming(src):
    # A two-row window carries exactly the four inputs of each tap.
    # Evict rows only after all three horizontal filter positions have executed.
    start=src.index('        B pixels[4][4];')
    end=src.index('    uvec2 dst=base',start)
    return src[:start]+'''        B rowsIn[2][4];
        [[unroll]] for(uint r=0;r<4;r++) {
            [[unroll]] for(uint xIn=0;xIn<4;xIn++)
                coopMatLoad(rowsIn[r%2][xIn],neighborhood,(2*y+r)*span+xIn,2,
                            gl_CooperativeMatrixLayoutColumnMajor);
            if(r>0) {
                [[unroll]] for(uint xIn=0;xIn<3;xIn++) {
                    A filterTile;
                    coopMatLoad(filterTile,weights,((r-1)*3+xIn)*64,4,gl_CooperativeMatrixLayoutRowMajor);
                    [[unroll]] for(uint j=0;j<4;j++)
                        sums[j]=coopMatMulAdd(filterTile,rowsIn[(r-1+j/2)%2][xIn+j%2],sums[j]);
                }
            }
        }
    }
'''+src[end:]


def main():
    OUT.mkdir(exist_ok=True,parents=True)
    pal.exporter(TOOLS,OUT)
    src=(HERE.parent/'kernels/pool_stripe.comp').read_text()
    for name,body in [('packed',vector_store(src)),('stream',streaming(src)),
                      ('combined',vector_store(streaming(src)))]:
        label='645-'+name
        directory=OUT/label
        directory.mkdir(exist_ok=True)
        path=directory/'trial.comp'
        path.write_text(body)
        elf=pal.package(TOOLS,OUT,label,[0,1],[2,0,0,0],[128,1,1],32,BASE,path,
                        ['-DCIN=16','-DCOUT=16','-DIMAGE=1','-DCOLUMN_LOAD=1'])
        cfg=json.loads((directory/(label+'-manifest.json')).read_bytes())
        shutil.copyfile(elf,directory/'public.elf')
        (directory/'manifest.json').write_text(json.dumps(dict(id=645,variant=label,
            sha256=cfg['elf'],config=cfg),indent=2))
        print(label,cfg['vgprs'],cfg['elf'],flush=True)


if __name__=='__main__':
    main()
