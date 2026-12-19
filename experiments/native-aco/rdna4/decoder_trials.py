"""E13, E20. Generate layer-10 controls and matched experimental layouts."""
import json
import shutil


def compile_variants():
    from search_pool import BASE, TOOLS, OUT, HERE, pal
    OUT.mkdir(parents=True,exist_ok=True)
    pal.exporter(TOOLS,OUT)
    control=HERE.parent/'elf/column-unet-10.elf'
    shader=HERE.parent/'kernels/stripe_conv.comp'
    for name,rows in [('control',4),('rows2',2),('rows8',8),('octets',4)]:
        label='644-'+name
        folder=OUT/label
        folder.mkdir(exist_ok=True)
        source=shader
        if name=='octets':
            # Consecutive lanes store eight bytes. The two parts of a pixel
            # are sixteen lanes apart. No changes to the per-row halo.
            source=folder/'trial.comp'
            source.write_text(pal.change(shader.read_text(),
                'outBytes[2*((block*dstRows+top+r+1)*dstPitch+x+1)+halfWave]=packed;',
                'outBytes[2*((top+r+1)*dstPitch+1)+(x/16)*32+lane]=packed;'))
        defs=['-DCIN=16','-DCOUT=16','-DLOWER=-128',f'-DROWS={rows}','-DCOLUMN_LOAD=1']
        elf=pal.package(TOOLS,OUT,label,[0],[2,0,0,0],[128,1,1],32,BASE,source,defs)
        if name=='control' and elf.read_bytes()!=control.read_bytes():
            raise ValueError('644 control mismatch')
        cfg=json.loads((folder/(label+'-manifest.json')).read_bytes())
        shutil.copyfile(elf,folder/'public.elf')
        (folder/'manifest.json').write_text(json.dumps(dict(id=644,variant=label,
            sha256=cfg['elf'],config=cfg),indent=2))
        print(label,cfg['vgprs'],cfg['elf'],flush=True)


def overlay(source,rows):
    if rows not in (2,8):
        raise ValueError(rows)
    target=source/'src/NetworkPort.cpp'
    text=target.read_text(encoding='utf-8')
    key='if (packed || stripe || (NativeAco::ReducedSet() && (column || decoder.Active()))) dispatch'
    if text.count(key)!=1:
        raise ValueError(key)
    text=text.replace(key,'''if (i==10 && column && kernel.columnLoad.resource==644)
                    dispatch(list,(dst.width+15)/16,(dst.height+%d)/%d,1);
                else '''%(rows*4-1,rows*4)+key)
    target.write_text(text,encoding='utf-8')


if __name__=='__main__':
    compile_variants()
