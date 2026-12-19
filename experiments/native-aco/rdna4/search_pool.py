"""Generate and statically screen 645 variants with the same ISA/dispatch ABI."""
import itertools
import json
from pathlib import Path
import shutil
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0,str(HERE.parent))
import pal

BASE=Path('/opt/xefg/26.3.1')
TOOLS=BASE/'build-dedicated-network/tools'
OUT=HERE.parents[2]/'obj/gfx12/images'


def variant(source,pad,parity,flat):
    if not flat:
        source=pal.change(source,'#define UNIFORM_IMAGE_POOL','// No group uniformity test')
    if pad:
        # Keep all 340 producer loads and uniformity votes. Only physical
        # row pitch changes, never the activation coordinate or tile shape.
        source=pal.change(source,'shared uvec4 neighborhood[srcBlocks*plane];',
                          f'const uint pitchLds={34+pad}u;\nshared uvec4 neighborhood[pitchLds*10];')
        source=pal.change(source,'n-offset%span+splitColumn(offset%span)',
                          '(offset/span)*pitchLds+splitColumn(offset%span)')
        source=pal.change(source,'neighborhood[n]=packed;',
                          'neighborhood[(offset/span)*pitchLds+offset%span]=packed;')
        source=source.replace('b*plane+(2*y+dy)*span+', '(2*y+dy)*pitchLds+')
    if parity:
        source=pal.change(source,'#define A coopmat', '#define PARITY_LDS 1\n#define A coopmat')
    return source


def main():
    OUT.mkdir(parents=True,exist_ok=True)
    pal.exporter(TOOLS,OUT)
    src=HERE.parent/'kernels/pool_stripe.comp'
    defs=['-DCIN=16','-DCOUT=16','-DIMAGE=1','-DCOLUMN_LOAD=1']
    results=[]
    for pad,parity,flat in itertools.product((0,1,2,4,6), (0,1), (1,0)):
        label=f'645-p{pad}e{parity}f{flat}'
        folder=OUT/label
        folder.mkdir(exist_ok=True)
        shader=folder/'pool.comp'
        shader.write_text(variant(src.read_text(),pad,parity,flat))
        elf=pal.package(TOOLS,OUT,label,[0,1],[2,0,0,0],[128,1,1],32,BASE,shader,defs)
        if not pad and not parity and flat and elf.read_bytes()!=(HERE.parent/'elf/column-window-0.elf').read_bytes():
            raise ValueError('645 baseline mismatch')
        shutil.copyfile(elf,folder/'public.elf')
        cfg=json.loads((folder/(label+'-manifest.json')).read_text())
        counts={k:int(v) for k,v in (l[5:].split('=',1) for l in
                (folder/'stats').read_text().splitlines() if l.startswith('stat:')) if v.isdecimal()}
        rec=dict(id=645,variant=label,sha256=cfg['elf'],config=cfg,stats=counts)
        (folder/'manifest.json').write_text(json.dumps(rec,indent=2))
        results.append(rec)
        print(label,cfg['vgprs'],cfg['lds'],counts['Instructions'],counts['Latency'],flush=True)
    (OUT/'pool-search.json').write_text(json.dumps(results,indent=2))


if __name__=='__main__':
    main()
