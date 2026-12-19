"""Isolated E19. Preserve both nonlinear boundaries in a single dispatch."""
import json
import shutil


def build():
    from search_pool import BASE, TOOLS, OUT, HERE, pal
    pal.exporter(TOOLS,OUT)
    for label,shader,push,defs in [
            ('648-control',HERE.parent/'kernels/pool_pairs.comp',32,['-DCIN=64','-DCOUT=128','-DCOLUMN_LOAD=1']),
            ('648-fuse4',HERE/'deep_fusion.comp',44,[])]:
        elf=pal.package(TOOLS,OUT,label,[0],[2,0,0,0],[128,1,1],push,BASE,shader,defs)
        if label=='648-control' and elf.read_bytes()!=(HERE.parent/'elf/column-window-3.elf').read_bytes():
            raise ValueError('648 control mismatch')
        folder=elf.parent
        cfg=json.loads((folder/(label+'-manifest.json')).read_bytes())
        shutil.copyfile(elf,folder/'public.elf')
        (folder/'manifest.json').write_text(json.dumps(dict(id=648,variant=label,
            sha256=cfg['elf'],config=cfg),indent=2))
        print(label,cfg['vgprs'],cfg['lds'],cfg['elf'],flush=True)


def overlay(source):
    target=source/'src/NetworkPort.cpp'
    text=target.read_text(encoding='utf-8')
    key='args.Bind(list,pool,in?4:3);'
    if text.count(key)!=1:
        raise ValueError(key)
    text=text.replace(key,'''if (i==3 && pool.resource==648)
                {
                    const auto& next=*layers[4];
                    if (!in || in->channels!=64 || dst.channels!=128 || next.channels!=64 ||
                        dst.width!=next.width || dst.height!=next.height)
                        return Result::Failed;
                    args.words[8]=next.padded;
                    args.words[9]=next.rows;
#ifdef XEFG_LAYER_PROBE
                    args.words[10]=TensorAudit::active;
#endif
                    args.Buffer(4,part.weights[4].Get());
                    args.Buffer(5,part.params[4].Get());
                    args.Buffer(6,next.buffer.Get());
                    args.Bind(list,pool,7);
                    PROBE_BEGIN(list,"unet",i);
                    PROBE_COUNT_BEGIN(list,1023);
                    dispatch(list,(dst.width+13)/14,(dst.height+5)/6,1);
                    PROBE_COUNT_END(list);
                    PROBE_END(list);
                    PROBE_TENSOR(list,"unet",dst);
                    PROBE_TENSOR(list,"unet",next);
                    UavBarrier(list);
                    ++i;
                    continue;
                }
                '''+key)
    target.write_text(text,encoding='utf-8')


if __name__=='__main__':
    build()
