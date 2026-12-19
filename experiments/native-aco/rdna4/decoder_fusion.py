"""E18: fused layer 9 + 10 with a 30 x 14 output tile. Offline only."""
from pathlib import Path
import json
import shutil


def shader(src,audit=False):
    # Even padded input origin: 36x20 interpolated pixels, 32x16 layer-9
    # pixels, then 30x14 layer-10 pixels. Clamp only memory addresses of
    # padded reads. Both quantizations and the original skip remain in place.
    src=src[:src.index('void main()')]
    def edit(old,new):
        nonlocal src
        if src.count(old)!=1:
            raise ValueError(old)
        src=src.replace(old,new)
    edit('tileRows=16/blocks,span=18,plane=span*(tileRows+2)',
         'tileRows=18,span=36,plane=span*(tileRows+2)')
    edit('layout(set=0,binding=5,std430) writeonly buffer Diagnostic { uvec4 boundary[]; };',
         '''layout(set=0,binding=5,std430) readonly buffer Filter10 { uint weights10[]; };
layout(set=0,binding=6,std430) readonly buffer Params10 { float affine10[]; };
layout(set=0,binding=7,std430) writeonly buffer Diagnostic { uvec2 layer9[]; };
shared uvec2 stage9[2][512];''')
    start=src.index('#ifdef PACKED_INPUT\n// A lane')
    end=src.index('#ifdef COLUMN_LOAD\nshared uvec4',start)
    src=src[:start]+src[end:]
    src=src.rstrip().removesuffix('#endif').rstrip()+'\n'
    edit('uvec2 cell=uvec2((n%cells)%9,(n%cells)/9);',
         'uvec2 cell=uvec2((n%cells)%18,(n%cells)/18);')
    edit('uvec2 lo=base/2+cell;','uvec2 lo=base/2+cell-1;')
    edit('padded=min(padded,uvec2(lowWidth,lowHeight)+1);',
         'padded=uvec2(clamp(ivec2(padded),ivec2(0),ivec2(lowWidth,lowHeight)+1));')
    edit('uvec2 padded=base+cell*2+uvec2(j%2,j/2);',
         'uvec2 padded=base+cell*2+uvec2(j%2,j/2)-2;')
    edit('uvec2 safe=min(padded,uvec2(width,height)+1);',
         'uvec2 safe=uvec2(clamp(ivec2(padded),ivec2(0),ivec2(width,height)+1));')
    start=src.index('            if(auditPitch!=0')
    end=src.index('\n            }',start)+len('\n            }')
    src=src[:start]+src[end:]
    if audit:
        edit('#version 460','#version 460\n#extension GL_EXT_buffer_reference : require')
        edit('layout(push_constant) uniform Geometry {','''layout(buffer_reference,std430,buffer_reference_align=16)
writeonly buffer UpBoundary { uvec4 pixels[]; };
layout(push_constant) uniform Geometry {''')
        edit('uint skipPitch,skipRows,auditPitch,auditRows;',
             'uint skipPitch,skipRows,auditPitch,auditRows; UpBoundary up;')
        edit('window[ix]=encoded[j];','''window[ix]=encoded[j];
            if(auditPitch!=0 && valid[j] && local.x>=3 && local.x<33 && local.y>=3 && local.y<17) {
                uvec2 dst=base+local-2;
                up.pixels[dst.y*auditRows+dst.x]=encoded[j];
            }''')
    return src+(Path(__file__).with_name('decoder_fusion.glsl')).read_text()


def build(audit=False):
    from search_pool import BASE, TOOLS, OUT, HERE, pal
    pal.exporter(TOOLS,OUT)
    src=HERE.parent/'kernels/decoder_cells.comp'
    defs=['-DCHANNELS=16','-DCOLUMN_LOAD=1','-DBLEND_SHIFT=1','-DPADDED_READS=1']
    for name in (('audit10',) if audit else ('control','fuse10')):
        label='671-'+name
        folder=OUT/label
        folder.mkdir(exist_ok=True)
        path=src
        if name!='control':
            path=folder/'trial.comp'
            path.write_text(shader(src.read_text(),audit))
        elf=pal.package(TOOLS,OUT,label,[0],[2,0,0,0],[128,1,1],56 if audit else 48,BASE,path,defs)
        if name=='control' and elf.read_bytes()!=(HERE.parent/'elf/decoder-padded-9.elf').read_bytes():
            raise ValueError('671 control mismatch')
        cfg=json.loads((folder/(label+'-manifest.json')).read_bytes())
        shutil.copyfile(elf,folder/'public.elf')
        (folder/'manifest.json').write_text(json.dumps(dict(id=671,variant=label,
            sha256=cfg['elf'],config=cfg),indent=2))
        print(label,cfg['vgprs'],cfg['lds'],cfg['elf'],flush=True)


def overlay(source,diagnostic=False):
    path=source/'src/NetworkPort.cpp'
    text=path.read_text(encoding='utf-8')
    key='a.Bind(list,decoder.Active() ? decoder : column ? kernel.columnLoad'
    if text.count(key)!=1:
        raise ValueError(key)
    text=text.replace(key,'''if (i==9 && decoder.Active() && decoder.resource==671)
                {
                    const auto& out10=*layers[10];
                    if (out10.padded!=dst.padded || out10.rows!=dst.rows || out10.channels!=16 ||
                        dst.channels!=16 || !skip || out10.width!=dst.width || out10.height!=dst.height)
                        return Result::Failed;
                    a.words[10]=audit ? dst.padded : 0;
                    a.Buffer(2,out10.buffer.Get());
                    a.Buffer(5,part.weights[10].Get());
                    a.Buffer(6,part.params[10].Get());
                    a.Buffer(7,dst.buffer.Get());
                    a.Bind(list,decoder,8);
                    PROBE_BEGIN(list,"unet",i);
                    PROBE_COUNT_BEGIN(list,1169);
                    dispatch(list,(dst.width+29)/30,(dst.height+13)/14,1);
                    PROBE_COUNT_END(list);
                    PROBE_END(list);
                    PROBE_TENSOR_IF(audit,list,"unet",dst);
                    PROBE_TENSOR(list,"unet",out10);
                    UavBarrier(list);
                    ++i;
                    continue;
                }
                '''+key)
    if diagnostic:
        text=text.replace('a.words[10]=audit ? dst.padded : 0;', '''a.words[10]=audit ? dst.padded : 0;
                    a.words[11]=audit ? intermediate.padded : 0;
                    if (audit) {
                        const auto addr=intermediate.buffer->GetGPUVirtualAddress();
                        a.words[12]=UINT(addr);
                        a.words[13]=UINT(addr>>32);
                    }''')
        text=text.replace('PROBE_TENSOR_IF(audit,list,"unet",dst);',
                          '''PROBE_TENSOR_IF(audit,list,"up",intermediate);
                    PROBE_TENSOR_IF(audit,list,"unet",dst);''')
    path.write_text(text,encoding='utf-8')


if __name__=='__main__':
    import argparse
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--audit',action='store_true')
    build(parser.parse_args().audit)
