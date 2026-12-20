"""E88 offline-only fixed sequence. Store each future flow in its own plane."""
from pathlib import Path
import json
import shutil
from v2_shaders import once


def shader(src):
    src=once(src,'#version 460','''#version 460
#extension GL_EXT_buffer_reference : require
layout(buffer_reference,std430,buffer_reference_align=8) buffer Planes { uvec2 flow[]; };''')
    src=once(src,'uint coarsePitch;', 'uint coarsePitch; uint operation; Planes cache;')
    src=once(src,'if(twice) {\n        for','if(twice && operation!=2) {\n        for')
    src=once(src,'        vec2 f;', '''        uint at=dst.y*destinationSize.x+dst.x;
        uint size=destinationSize.x*destinationSize.y;
        if(operation==2) {
            packedFlow[dst.y*destinationPitch+dst.x]=cache.flow[at+(previousScale==1.0?0u:size)];
            continue;
        }
        vec2 f;''')
    return once(src,')*gains.xxyy;', ''');
        if(operation==1) {
            precise vec4 third=v*vec4(1.5,1.5,0.5,0.5);
            cache.flow[at]=uvec2(packHalf2x16(v.xy),packHalf2x16(v.zw));
            cache.flow[at+size]=uvec2(packHalf2x16(third.xy),packHalf2x16(third.zw));
        }
        v*=gains.xxyy;''')


def overlay(root):
    from flow_trial import overlay as historical
    historical(root,True)
    port=root/'src/NetworkPort.cpp'
    src=port.read_text(encoding='utf-8')
    # The original host opt-in remains compulsory. Verify both scale words on
    # every dispatch, even when all descriptors happen to be unchanged.
    src=once(src,'const bool eligible = scope && scope->fixedPhases &&',
             '''const UINT phase=scope ? scope->outputIndex : 3;
                            constexpr UINT prevBits[]={0x3f000000,0x3f800000,0x3fc00000};
                            constexpr UINT nextBits[]={0x3fc00000,0x3f800000,0x3f000000};
                            const bool eligible = scope && scope->fixedPhases && phase<3 &&
                                (*c)[1]==prevBits[phase] && (*c)[5]==nextBits[phase] &&''')
    src=once(src,'++port.nextIndex;', '''if (++port.nextIndex==3) port.exactPair=nullptr;''')
    src=once(src,'E28 joint flow phase','E88 planar flow phase')
    port.write_text(src,encoding='utf-8')


def build():
    from search_pool import BASE, TOOLS, HERE, OUT, pal
    from v2_isa import audit
    original=HERE.parent/'kernels/flow_cells.comp'
    for directory in (OUT,OUT.parent/'recheck-v2'):
        stage=directory/'phase-export'
        stage.mkdir(exist_ok=False)
        pal.exporter(TOOLS,stage)
        for label,push in [('540-v2ref',52),('540-planar',64)]:
            folder=stage/label
            folder.mkdir()
            src=folder/'trial.comp'
            src.write_text(shader(original.read_text()) if push==64 else original.read_text())
            elf=pal.package(TOOLS,stage,label,[1,2,4],[0,0,0,0],[128,1,1],push,BASE,src)
            if push==52 and elf.read_bytes()!=(HERE.parent/'elf/flow-cells.elf').read_bytes():
                raise ValueError('540 control mismatch')
            shutil.copyfile(elf,folder/'public.elf')
            cfg=json.loads((folder/(label+'-manifest.json')).read_bytes())
            rec=dict(id=540,variant=label,sha256=cfg['elf'],spv=cfg['spv'],body=cfg['body'],
                     config=cfg,isa=audit(folder/'public.elf'))
            (folder/'manifest.json').write_text(json.dumps(rec,indent=2))
            folder.rename(directory/label)
            for key in ('manifest.json','shader.spv','body.bin','public.elf'):
                if (directory/label/key).read_bytes()!=(OUT/label/key).read_bytes():
                    raise ValueError((label,key))
            print(label,cfg['elf'],flush=True)


if __name__=='__main__':
    build()
