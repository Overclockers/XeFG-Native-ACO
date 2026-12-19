"""E30 standalone three-phase layout and equal-work single-phase replay proxy."""
import json
import shutil


def build():
    from search_pool import BASE, TOOLS, OUT, HERE, pal
    pal.exporter(TOOLS,OUT)
    for label,defines in [('645-stacked',['-DSTACKED=1']),('645-strips',[])]:
        elf=pal.package(TOOLS,OUT,label,[0,1],[2,0,0,0],[128,1,1],32,BASE,HERE/'batch_pool.comp',defines)
        folder=elf.parent
        cfg=json.loads((folder/(label+'-manifest.json')).read_bytes())
        # Only the proxy has the descriptor and extent contract of the replay.
        if label=='645-strips':
            shutil.copyfile(elf,folder/'public.elf')
            (folder/'manifest.json').write_text(json.dumps(dict(id=645,variant=label,
                sha256=cfg['elf'],config=cfg),indent=2))
        print(label,cfg['vgprs'],cfg['lds'],cfg['elf'],flush=True)


def overlay(source):
    path=source/'src/NetworkPort.cpp'
    text=path.read_text(encoding='utf-8')
    key='dispatch(list,(dst.width+15)/16,(dst.height+tileHeight-1)/tileHeight,dst.channels/(channelWaves*blocksPerWave*16));'
    if text.count(key)!=1:
        raise ValueError(key)
    path.write_text(text.replace(key,'''if (pool.resource==645)
                {
                    if (i!=0 || in || dst.width!=960 || dst.height!=540 || dst.channels!=16)
                        return Result::Failed;
                    dispatch(list,60,45,1);
                }
                else '''+key),encoding='utf-8')


if __name__=='__main__':
    build()
