"""Compile the isolated layer 0+1 kernel and overlay its single dispatch."""
from pathlib import Path
import json
import shutil


def build():
    from search_pool import BASE, TOOLS, OUT, HERE, pal
    pal.exporter(TOOLS,OUT)
    label='645-fuse1'
    elf=pal.package(TOOLS,OUT,label,[0,1],[2,0,0,0],[128,1,1],32,BASE,HERE/'pool_fusion.comp')
    folder=elf.parent
    cfg=json.loads((folder/(label+'-manifest.json')).read_bytes())
    shutil.copyfile(elf,folder/'public.elf')
    (folder/'manifest.json').write_text(json.dumps(dict(id=645,variant=label,
        sha256=cfg['elf'],config=cfg),indent=2))
    print(label,cfg['vgprs'],cfg['lds'],cfg['elf'],flush=True)


def overlay(source):
    path=source/'src/NetworkPort.cpp'
    text=path.read_text(encoding='utf-8')
    key='args.Bind(list,pool,in?4:3);'
    if text.count(key)!=1:
        raise ValueError(key)
    text=text.replace(key,'''if (i==0 && pool.resource==645)
                {
                    const auto& next=*layers[1];
                    if (dst.channels!=16 || next.channels!=32 || dst.width!=2*next.width ||
                        dst.height!=2*next.height) return Result::Failed;
                    args.words[4]=next.width; args.words[5]=next.height;
                    args.words[6]=next.padded; args.words[7]=next.rows;
                    args.Buffer(3,part.weights[1].Get());
                    args.Buffer(4,part.params[1].Get());
                    args.Buffer(5,next.buffer.Get());
                    args.Bind(list,pool,6);
                    setTable(list,1,input);
                    PROBE_BEGIN(list,"unet",i);
                    PROBE_COUNT_BEGIN(list,1020);
                    dispatch(list,(next.width+14)/15,(next.height+6)/7,1);
                    PROBE_COUNT_END(list);
                    PROBE_END(list);
                    PROBE_TENSOR(list,"unet",dst);
                    PROBE_TENSOR(list,"unet",next);
                    UavBarrier(list);
                    ++i;
                    continue;
                }
                '''+key)
    path.write_text(text,encoding='utf-8')


if __name__=='__main__':
    build()
