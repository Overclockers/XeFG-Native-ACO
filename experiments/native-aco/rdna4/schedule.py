"""E34/E35: re-link an isolated compiler from the frozen dedicated-network build.
No ninja build, Mesa checkout edits, installation or GPU submission.
"""
from pathlib import Path
import json
import shlex
import shutil
import subprocess as sp
import sys

from search_pool import BASE, TOOLS, OUT, HERE, pal

BUILD=TOOLS.parent
SRC=BASE/'mesa-26.3.1/src/amd/compiler'
HASHES={'aco_scheduler.cpp':'ca7d3650de880f5186be23ce392d1ffa278d323bf121ceb2b18f66286ede44fc',
        'aco_optimizer.cpp':'f9dab2e34e31acb7e6484cf04ec9d2178d73e2faff9b93e69e2f1cf948bbc07b',
        'aco_scheduler_ilp.cpp':'23b65c0692695ccb634fa383b56fd0413a407103528ca4d21c6e4099a607a57e'}
PATCHES={
    'control':('aco_scheduler_ilp.cpp',[]),
    'ssa-control':('aco_optimizer.cpp',[]),
    'image-control':('aco_optimizer.cpp',[]),
    'image-narrow':('aco_optimizer.cpp',[
        ('   validate_opt_ctx(ctx, true);\n}\n\n} // namespace aco',
         '   validate_opt_ctx(ctx, true);\n'+(HERE/'narrow_bytes.cpp.inc').read_text()+'\n}\n\n} // namespace aco')]),
    'image-words':('aco_optimizer.cpp',[
        ('      /* combine expanded operands to new vector */',
         (HERE/'packed_words.cpp.inc').read_text()+'\n      /* combine expanded operands to new vector */')]),
    'ssa-reuse':('aco_optimizer.cpp',[
        ('   validate_opt_ctx(ctx, true);\n}\n\n} // namespace aco',
         '   validate_opt_ctx(ctx, true);\n'+(HERE/'wmma_pass.cpp.inc').read_text()+'\n}\n\n} // namespace aco')]),
    # E36. Influence placement before wait insertion. Leave ACO's wait
    # generation and hazard checks untouched, including LDS and VMEM hazards.
    'wait':('aco_scheduler_ilp.cpp',[
        ('cycle_info.latency = 20;', 'cycle_info.latency = ctx.program->gfx_level == GFX12 ? 40 : 20;'),
        ('cycle_info.latency = 320;', 'cycle_info.latency = ctx.program->gfx_level == GFX12 ? 160 : 320;')]),
    'wmma':('aco_scheduler_ilp.cpp',[
        ('   return cycle_info;', '''   if (ctx.program->gfx_level == GFX12 &&
       instr->opcode == aco_opcode::v_wmma_i32_16x16x16_iu8)
      cycle_info.latency = 32;
   return cycle_info;''')]),
    'lds':('aco_scheduler.cpp',[('#define LDS_WINDOW_SIZE     64','#define LDS_WINDOW_SIZE     128'),
                                ('#define LDS_MAX_MOVES       32','#define LDS_MAX_MOVES       64')]),
    'compact':('aco_scheduler.cpp',[('#define LDS_WINDOW_SIZE     64','#define LDS_WINDOW_SIZE     32'),
                                    ('#define LDS_MAX_MOVES       32','#define LDS_MAX_MOVES       16')])
}


PATCHES['image-desc']=('aco_optimizer.cpp',PATCHES['image-words'][1]+[
    ('   validate_opt_ctx(ctx, true);\n}\n\n} // namespace aco',
     '   validate_opt_ctx(ctx, true);\n'+(HERE/'descriptor_reuse.cpp.inc').read_text()+'\n}\n\n} // namespace aco')])

PATCHES['image-v2dot']=('aco_optimizer.cpp',[
    ('   validate_opt_ctx(ctx, true);\n}\n\n} // namespace aco',
     '   validate_opt_ctx(ctx, true);\n'+(HERE/'v2_dot.cpp.inc').read_text()+
     '\n   validate_opt_ctx(ctx, true);\n}\n\n} // namespace aco')])
PATCHES['image-v2chain']=('aco_optimizer.cpp',[
    ('   validate_opt_ctx(ctx, true);\n}\n\n} // namespace aco',
     '   validate_opt_ctx(ctx, true);\n'+(HERE/'v2_chain.cpp.inc').read_text()+
     '\n   validate_opt_ctx(ctx, true);\n}\n\n} // namespace aco')])


PATCHES['image-v2ilp']=('aco_scheduler_ilp.cpp',[
    ('   Program* program;', '   Program* program;\n   bool paired_tail = false;'),
    ('   SchedILPContext ctx = {program};\n\n   for (Block& block : program->blocks) {',
     '''   SchedILPContext ctx = {program};
   const char* gpu = getenv("AMDGPU_GPU_ID");
   if (program->gfx_level == GFX12 && program->wave_size == 32 &&
       program->workgroup_size == 128 && gpu && !strcmp(gpu, "gfx1201")) {
      unsigned dots = 0, matrices = 0;
      for (const Block& block : program->blocks)
         for (const auto& p : block.instructions) {
            dots += p->opcode == aco_opcode::v_dot4_i32_iu8;
            matrices += p->opcode == aco_opcode::v_wmma_i32_16x16x16_iu8;
         }
      ctx.paired_tail = dots == 80 && matrices == 18;
      fprintf(stderr, "E92c ILP=%u dots=%u wmma=%u\\n", unsigned(ctx.paired_tail), dots, matrices);
   }

   for (Block& block : program->blocks) {'''),
    ('   return cycle_info;', '''   // Change only the cost of a ready DOT4. ACO retains its dependency
   // graph, all memory ordering, wait generation and hardware checks.
   if (ctx.paired_tail && instr->opcode == aco_opcode::v_dot4_i32_iu8)
      cycle_info.latency = 16;
   return cycle_info;''')])


def link(name, objects=TOOLS):
    folder=OUT/'compiler'/name
    folder.mkdir(exist_ok=True,parents=True)
    filename,edits=PATCHES[name]
    original=SRC/filename
    text=original.read_text()
    if pal.sha(text.encode())!=HASHES[filename]:
        raise ValueError(original)
    for old,new in edits:
        text=pal.change(text,old,new)
    source=folder/filename
    source.write_text(text)
    db=json.loads((BUILD/'compile_commands.json').read_bytes())
    job,=[row for row in db if (BUILD/row['file']).resolve()==original]
    flags=shlex.split(job['command'])
    if flags[0]!='/usr/bin/g++-15' or flags[-1]!=job['file']:
        raise ValueError('unexpected compiler')
    # Strip Ninja dependency outputs. Both temporary objects live in obj/gfx12.
    flags=flags[:flags.index('-MD')]
    # __FILE__ is embedded in assertion strings. Match the frozen compiler's
    # logical source name even in a fresh V2 checkout. No input is read there.
    if name.startswith('image-'):
        canonical='/mnt/f/code/XeFG-Native-ACO/obj/rdna4-lab/obj/gfx12/images'
        flags.append(f'-ffile-prefix-map={OUT}={canonical}')
    obj=folder/(filename+'.o')
    pal.checked(*flags,'-I'+str(SRC),'-c',source,'-o',obj,cwd=BUILD)
    target='src/amd/vulkan/libvulkan_radeon.so'
    cmd=shlex.split(sp.check_output(['ninja','-t','commands',target],cwd=BUILD,text=True).splitlines()[-1])
    if cmd[:3]!=['/usr/bin/g++-15','-o',target]:
        raise ValueError('unexpected linker')
    cmd[2]=str(folder/'pool-radv.so')
    for fn in ['radv_shader_args','radv_pipeline','radv_nir_lower_descriptors']:
        key=target+'.p/'+('nir_' if 'nir' in fn else '')+fn+'.c.o'
        cmd[cmd.index(key)]=str(objects/(fn+'.o'))
    # The explicit object resolves scheduler symbols before the thin archive.
    cmd.insert(cmd.index('src/amd/compiler/libaco.a'),str(obj))
    pal.checked(*cmd,cwd=BUILD)
    shutil.copy2(TOOLS/'read-config',folder/'read-config')
    icd=json.loads((TOOLS/'icd.json').read_text())
    icd['ICD']['library_path']=str(folder/'pool-radv.so')
    (folder/'icd.json').write_text(json.dumps(icd))
    return folder


def main(names):
    OUT.mkdir(exist_ok=True,parents=True)
    pal.exporter(TOOLS,OUT)
    control=HERE.parent/'elf/column-window-0.elf'
    results=[]
    for name in names:
        tools=link(name)
        label='645-aco-'+name
        elf=pal.package(tools,OUT,label,[0,1],[2,0,0,0],[128,1,1],32,BASE,
                        HERE.parent/'kernels/pool_stripe.comp',
                        ['-DCIN=16','-DCOUT=16','-DIMAGE=1','-DCOLUMN_LOAD=1'])
        folder=elf.parent
        cfg=json.loads((folder/(label+'-manifest.json')).read_text())
        identical=elf.read_bytes()==control.read_bytes()
        if name in ('control','ssa-control') and not identical:
            raise ValueError('control compiler changed 645')
        rec=dict(id=645,variant=label,sha256=cfg['elf'],config=cfg,identical=identical)
        shutil.copyfile(elf,folder/'public.elf')
        (folder/'manifest.json').write_text(json.dumps(rec,indent=2))
        results.append(rec)
        print(name,identical,cfg['vgprs'],cfg['body'],flush=True)
    report=OUT/'scheduler.json'
    prior=json.loads(report.read_bytes()) if report.is_file() else []
    merged={r['variant']:r for r in prior+results}
    report.write_text(json.dumps(list(merged.values()),indent=2))


if __name__=='__main__':
    main(sys.argv[1:] or [k for k in PATCHES if not k.startswith('image-')])
