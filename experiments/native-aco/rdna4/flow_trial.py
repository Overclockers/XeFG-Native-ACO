"""Isolated E27 experiment. Keep the unscaled FP32 flow for a single real pair."""
from pathlib import Path
import json
import shutil

HERE=Path(__file__).resolve().parent


def kernel():
    from search_pool import BASE, TOOLS, OUT, pal
    label='540-cache'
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
    shader=directory/'trial.comp'
    shader.write_text(src)
    elf=pal.package(TOOLS,OUT,label,*defs,64,BASE,shader)
    cfg=json.loads((directory/(label+'-manifest.json')).read_bytes())
    shutil.copyfile(elf,directory/'public.elf')
    (directory/'manifest.json').write_text(json.dumps(dict(id=540,variant=label,
        sha256=cfg['elf'],config=cfg),indent=2))
    print(cfg['elf'])


def overlay(source):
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
    path.write_text(text,encoding='utf-8')


if __name__=='__main__':
    kernel()
