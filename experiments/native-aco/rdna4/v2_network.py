"""E82/E83/E85 atomic layouts. Restricted to the frozen 960x540 offline graph."""
import json
import shutil
import sys
from search_pool import BASE, TOOLS, HERE, OUT, pal
from v2_shaders import once
from v2_isa import audit

SPECS={
    645:('pool_stripe','column-window-0',[0,1],32,['CIN=16','COUT=16','IMAGE=1']),
    646:('pool_stripe','column-window-1',[0],32,['CIN=16','COUT=32']),
    671:('decoder_cells','decoder-padded-9',[0],48,['CHANNELS=16']),
    644:('stripe_conv','column-unet-10',[0],32,['CIN=16','COUT=16','LOWER=-128','ROWS=4']),
}
# For a padded x in 1..960, group the eight even and eight odd positions.
# The halo stays at its original locations. Consumers use the forward map.
PARITY="""uint parityAddress(uint x) {
    if(x==0u || x>960u) return x;
    uint v=x-1u;
    return 1u+(v&~15u)+((v&1u)<<3)+((v&15u)>>1);
}
"""


def transform(rid,src,mode):
    if mode=='ref':
        return src
    if mode in ('even','both'):
        if rid==645:
            src=once(src,'*pitch+dst.x+1)+halfWave]','*pitch+parityAddress(dst.x+1))+halfWave]')
        elif rid==646:
            src=once(src,'*sourcePitch+p.x];','*sourcePitch+parityAddress(p.x)];')
        elif rid==671:
            src=once(src,'*skipPitch+safe.x];','*skipPitch+parityAddress(safe.x)];')
        else:
            raise ValueError(rid)
        src=once(src,'void main() {',PARITY+'void main() {') if rid!=671 else once(
            src,'void fillWindow(uvec2 base) {\n    for(uint n=gl_LocalInvocationIndex;n<blocks*cells;n+=128) {\n        uint b=n/cells;',
            PARITY+'void fillWindow(uvec2 base) {\n    for(uint n=gl_LocalInvocationIndex;n<blocks*cells;n+=128) {\n        uint b=n/cells;')
    if mode in ('lane','both'):
        if rid==671:
            src=once(src,'2*((block*dstRows+p.y+1)*dstPitch+p.x+1)+halfWave',
                     '2*((p.y+1)*dstPitch+1)+(p.x/16)*32+lane')
        elif rid==644:
            src=once(src,'coopMatLoad(column[r],inBytes,2*start,2,gl_CooperativeMatrixLayoutColumnMajor);',
                """uint pos=gl_WorkGroupID.x*16+lane%16+dx;
                uvec2 pair=uvec2(0);
                if(pos>0 && pos<=width && sy>0 && sy<=height) {
                    uint off=pos-1;
                    pair=inBytes[2*(sy*srcPitch+1)+(off/16)*32+halfWave*16+off%16];
                }
                [[unroll]] for(uint k=0;k<8;++k)
                    column[r][k]=int8_t(pair[k/4]>>(8*(k%4)));""")
        else:
            raise ValueError(rid)
    return src


def build(directory,rid,mode):
    shader,reference,sets,push,defs=SPECS[rid]
    defs=defs+['COLUMN_LOAD=1']+(['BLEND_SHIFT=1','PADDED_READS=1'] if rid==671 else [])
    label=f'{rid}-v2{mode}'
    folder=directory/label
    folder.mkdir(exist_ok=False)
    src=folder/'input.comp'
    src.write_text(transform(rid,(HERE.parent/'kernels'/(shader+'.comp')).read_text(),mode))
    elf=pal.package(TOOLS,directory,label,sets,[2,0,0,0],[128,1,1],push,BASE,src,['-D'+d for d in defs])
    if mode=='ref' and elf.read_bytes()!=(HERE.parent/'elf'/(reference+'.elf')).read_bytes():
        raise ValueError(('control mismatch',rid))
    shutil.copyfile(elf,folder/'public.elf')
    info=json.loads((folder/(label+'-manifest.json')).read_bytes())
    rec=dict(id=rid,variant=label,sha256=info['elf'],spv=info['spv'],body=info['body'],
             config=info,isa=audit(folder/'public.elf'))
    (folder/'manifest.json').write_text(json.dumps(rec,indent=2))
    print(label,info['vgprs'],info['lds'],info['elf'],flush=True)
    return folder


if __name__=='__main__':
    jobs=[(rid,'ref') for rid in SPECS]+[(645,'even'),(646,'even'),(671,'even'),
          (671,'lane'),(644,'lane'),(671,'both')]
    if sys.argv[1:]:
        jobs=[(int(s.split('-')[0]),s.split('-')[1]) for s in sys.argv[1:]]
    for d in (OUT,OUT.parent/'recheck-v2'):
        staging=d/'network-export'
        staging.mkdir(exist_ok=True)
        pal.exporter(TOOLS,staging)
        for rid,mode in jobs:
            folder=build(staging,rid,mode)
            dest=d/folder.name
            if dest.exists():
                raise FileExistsError(dest)
            folder.rename(dest)
            for name in ('manifest.json','body.bin','shader.spv','public.elf'):
                if (dest/name).read_bytes()!=(OUT/dest.name/name).read_bytes():
                    raise ValueError((dest,name))
