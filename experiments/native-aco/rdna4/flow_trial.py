"""Offline E27/E28. Cache FP32 flow or generate three exact 4x scales together."""
from pathlib import Path
import json
import shutil

HERE=Path(__file__).resolve().parent


def kernel(joint=False):
    from search_pool import BASE, TOOLS, OUT, pal
    label='540-joint' if joint else '540-cache'
    directory=OUT/label
    directory.mkdir(exist_ok=True,parents=True)
    pal.exporter(TOOLS,OUT)
    base=HERE.parent/'kernels/flow_cells.comp'
    defs=([1,2,4],[0,0,0,0],[128,1,1])
    ref=pal.package(TOOLS,OUT,'540-control',*defs,52,BASE,base)
    if ref.read_bytes()!=(HERE.parent/'elf/flow-cells.elf').read_bytes():
        raise ValueError('540 control mismatch')
    src=pal.change(base.read_text(),'#version 460','''#version 460
#extension GL_EXT_buffer_reference : require
layout(buffer_reference,std430,buffer_reference_align=16) buffer Cache { vec4 flow[]; };''')
    src=pal.change(src,'uint coarsePitch;', 'uint coarsePitch; uint operation; Cache stored;')
    src=pal.change(src,'if(twice) {\n        for','if(twice && operation!=2) {\n        for')
    src=pal.change(src,'        vec2 f;', '''        uint index=dst.y*destinationSize.x+dst.x;
        vec4 v;
        if(operation==2) {
            v=stored.flow[index];
        } else {
        vec2 f;''')
    src=pal.change(src,'vec4 v=fma','v=fma')
    src=pal.change(src,')*gains.xxyy;', ''');
        if(operation==1) stored.flow[index]=v;
        }
        v*=gains.xxyy;''')
    if joint:
        # Only for the replay host's explicitly declared 1/4, 2/4, 3/4
        # sequence. Each half conversion follows the actual FP32 multiply.
        src=pal.change(src,'vec4 flow[]','uvec4 flow[]')
        src=pal.change(src,'v=stored.flow[index];','''uvec4 pair=stored.flow[index];
            packedFlow[dst.y*destinationPitch+dst.x]=previousScale==1.0 ? pair.xy : pair.zw;
            continue;''')
        src=pal.change(src,'if(operation==1) stored.flow[index]=v;', '''if(operation==1) {
            precise vec4 last=v*vec4(1.5,1.5,0.5,0.5);
            stored.flow[index]=uvec4(packHalf2x16(v.xy),packHalf2x16(v.zw),
                                        packHalf2x16(last.xy),packHalf2x16(last.zw));
        }''')
    shader=directory/'trial.comp'
    shader.write_text(src)
    elf=pal.package(TOOLS,OUT,label,*defs,64,BASE,shader)
    cfg=json.loads((directory/(label+'-manifest.json')).read_bytes())
    shutil.copyfile(elf,directory/'public.elf')
    (directory/'manifest.json').write_text(json.dumps(dict(id=540,variant=label,
        sha256=cfg['elf'],config=cfg),indent=2))
    print(cfg['elf'])


def overlay(source,joint=False):
    path=source/'src/NetworkPort.cpp'
    text=path.read_text(encoding='utf-8')
    def edit(a,b):
        nonlocal text
        if text.count(a)!=1:
            raise ValueError(a)
        text=text.replace(a,b)
    edit('NativeAco::Pipeline flowCells,', '''ComPtr<ID3D12Resource> exactFlow;
        const void* exactPair = nullptr;
        UINT nextIndex = 0;
        std::array<UINT,13> flowShape{};
        NativeAco::Pipeline flowCells,''')
    edit('setConstants(list, 0, 13, c->data(), 0);','''setConstants(list, 0, 13, c->data(), 0);
                        if (cells && !NativeAco::ReducedSet())
                        {
                            auto* scope = DirectOutput::Scope::current;
                            UINT extra[3]{};
                            std::array<UINT,13> shape{};
                            std::copy_n(c->data(),13,shape.begin());
                            shape[1]=shape[5]=0;
                            const bool eligible = scope && r->nativeImages && r->pair && r->scaled &&
                                shape[6]==960 && shape[7]==540 && scope->outputIndex<3;
                            if (eligible && !r->reuse && scope->outputIndex==0 && r->retimed==2)
                            {
                                if (!port.exactFlow) port.exactFlow=CreateBuffer(960ull*540*16);
                                if (port.exactFlow)
                                {
                                    extra[0]=1;
                                    port.exactPair=r->pair;
                                    port.flowShape=shape;
                                    port.nextIndex=1;
                                }
                            }
                            else if (eligible && r->reuse && r->left && !r->between &&
                                r->pair==port.exactPair && port.nextIndex==scope->outputIndex &&
                                port.flowShape==shape && port.exactFlow)
                            {
                                extra[0]=2;
                                ++port.nextIndex;
                            }
                            if (extra[0])
                            {
                                const auto va=port.exactFlow->GetGPUVirtualAddress();
                                extra[1]=UINT(va);
                                extra[2]=UINT(va>>32);
                                UavBarrier(list,port.exactFlow.Get());
                                static bool logged[3]{};
                                if (!std::exchange(logged[extra[0]],true))
                                    Log::Info("E27 FP32 cache operation {}",extra[0]);
                            }
                            else port.exactPair=nullptr;
                            setConstants(list,0,3,extra,13);
                        }''')
    if joint:
        def replace_in(name,key,body):
            file=source/'src'/name
            data=file.read_text(encoding='utf-8')
            if data.count(key)!=1:
                raise ValueError(key)
            file.write_text(data.replace(key,body),encoding='utf-8')
        replace_in('DirectOutput.h','UINT outputIndex = 0;', '''bool fixedPhases = false;
        ID3D12Resource* flowInputs[6]{};
        UINT outputIndex = 0;''')
        replace_in('FrameGenerator.cpp','direct.outputIndex = frameIndex - 1;', '''direct.outputIndex = frameIndex - 1;
        static const bool offline4x = GetEnvironmentVariableW(L"GFX12_FIXED_PHASES",nullptr,0)!=0;
        direct.fixedPhases = offline4x && frameCount==3 && time==0.0f && timedShare &&
            uhd && tenBit && rw==2560 && rh==1440 && prevSize.x==rw && prevSize.y==rh &&
            flowTime==float(frameIndex)*0.25f && !navi31 && fuseTail;
        direct.flowInputs[0]=params.prev.backBuffer.pResource;
        direct.flowInputs[1]=params.next.backBuffer.pResource;
        direct.flowInputs[2]=params.prev.depth.pResource;
        direct.flowInputs[3]=params.next.depth.pResource;
        direct.flowInputs[4]=params.prev.motionVectors.pResource;
        direct.flowInputs[5]=params.next.motionVectors.pResource;''')
        edit('UINT nextIndex = 0;', '''ID3D12Resource* cacheInputs[6]{};
        UINT nextIndex = 0;''')
        edit('scope && r->nativeImages && r->pair && r->scaled &&',
             'scope && scope->fixedPhases && r->nativeImages && r->pair && r->scaled &&')
        edit('port.flowShape=shape;', '''port.flowShape=shape;
                                    std::copy_n(scope->flowInputs,6,port.cacheInputs);''')
        edit('port.flowShape==shape && port.exactFlow)', '''port.flowShape==shape && port.exactFlow &&
                                std::equal(port.cacheInputs,port.cacheInputs+6,scope->flowInputs))''')
        edit('static bool logged[3]{};', 'static bool jointLogged[3]{};')
        edit('logged[extra[0]]','jointLogged[scope->outputIndex]')
        edit('Log::Info("E27 FP32 cache operation {}",extra[0]);',
             'Log::Info("E28 joint flow phase {} operation {}",scope->outputIndex,extra[0]);')
    path.write_text(text,encoding='utf-8')


if __name__=='__main__':
    import argparse
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--joint',action='store_true')
    kernel(p.parse_args().joint)
