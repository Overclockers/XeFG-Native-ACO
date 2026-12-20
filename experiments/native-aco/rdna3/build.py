"""Offline Navi 31 PAL objects and the matching RDNA4 layout emulator."""
import argparse
import json
import os
from pathlib import Path
import re
import struct
import subprocess as sp
import sys
import shutil
import tempfile

import msgpack

DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(DIR.parent))
from mesa import HERE, change, checked, sha
from pal import entry_point

ROOT = HERE.parents[1]
BASE = Path('/opt/xefg/26.3.1')
TOOLS = BASE/'build-dedicated-network/tools'
PUSH = {505:44, 540:52, 541:64, 542:64, 610:64, 611:44, 612:28, 613:64, 623:52, 653:28, 655:28,
        680:16, 740:0, 792:4, **dict.fromkeys(range(530,538),16),
        **dict.fromkeys(range(641,649),32), **dict.fromkeys(range(669,672),48)}


def adapt(name, src):
    # coopMatLoad is layout-aware. Manual A/B construction needs all 16 K values per lane.
    if name == 'flow_patch':
        src = change(src, 'uvec2 bytes=windowData[halfWave][span*span*b+corner];',
                     'uvec4 bytes=pairWords(windowData[halfWave][span*span*b+corner]);')
        src = change(src, 'i<8;i++)\n                pixels[i]=int8_t(bytes[i/4]',
                     'i<P0_COUNT;i++)\n                pixels[i]=int8_t(bytes[(i+P0_START)/4]')
    if name == 'input_window':
        src = change(src, 'dw<2;dw++)', 'dw<P0_COUNT/4;dw++)')
        src = change(src, '4*step+2*(lane/16)+dw', '4*step+P0_START/4+dw')
    if name == 'refine_output':
        src = change(src, 'for(uint i=0;i<8;i++) {', 'for(uint i=0;i<P0_COUNT;i++) {')
        src = change(src, 'A filterTile; B inputTile;', '''A filterTile; B inputTile;
        uvec4 weights16=pairWords(w), last16=pairWords(v), skip16=pairWords(s);''')
        for old, new in [('w','weights16'),('v','last16'),('s','skip16')]:
            # Both the HALF and integer variants read the two activation buffers.
            assert src.count(f'byteOf({old},i)') == (1 if old == 'w' else 2)
            src = src.replace(f'byteOf({old},i)', f'byteOf({new},i+P0_START)')
        src = change(src, 'int byteOf(uvec2 words', 'int byteOf(uvec4 words')
    if name == 'channel_conv':
        src = change(src, 'B b;\n#ifdef UNPACK_BYTES', 'B b;\n    uvec4 full=pairWords(v);\n#ifdef UNPACK_BYTES')
        src = change(src, 'j<8;j++) b[j]=int8_t(v[j/4]', 'j<P0_COUNT;j++) b[j]=int8_t(full[(j+P0_START)/4]')
        src = change(src, 'HA h; HB added;', '''HA h; HB added;
            uvec4 allCoeff=pairWords(coeffWords), allQ=pairWords(q), allSkip=pairWords(skip);''')
        src = change(src, 'j<8;j++) {\n                h[j]=float16_t(int8_t(coeffWords[j/4]',
                     'j<P0_COUNT;j++) {\n                h[j]=float16_t(int8_t(allCoeff[(j+P0_START)/4]')
        for old, new in [('q', 'allQ'), ('skip', 'allSkip')]:
            src = change(src, 'int(int8_t('+old+'[j/4]', 'int(int8_t('+new+'[(j+P0_START)/4]')
    # Match scalar consumers, leaving whole matrix multiply-adds intact.
    patterns = {
        'flow_patch': r'(total)\[(i)\]', 'input_window': r'(total)\[(j)\]',
        'refine_output': r'(sums)\[(j|4\+j)\]',
        'channel_conv': r'(sums\[o\]\[r\]|headSum)\[(j(?:\+4)?)\]',
        'stripe_conv': r'(sums\[r\])\[(j)\]', 'decoder_cells': r'(sums\[r\])\[(j)\]',
        'double_refine': r'(sums\[o\]\[row\])\[(k)\]',
        'pool_stripe': r'(sums\[[0-3]\])\[(j)\]', 'pool_pairs': r'(sums\[o\]\[[0-3]\])\[(j)\]',
        'tail_low_tile': r'(sums\[r(?:\+j)?\])\[(i)\]', 'tail_compose': r'(sums\[r(?:\+j)?\])\[(i)\]',
    }
    if name in patterns:
        # SPLIT is 1 on this route. Do not rewrite reduction stores in the unused variant.
        start = src.index('    uvec2 packed=uvec2(0);') if name == 'stripe_conv' else 0
        tail, n = re.subn(patterns[name], r'P0_READ(\1,\2)', src[start:])
        assert n, name
        src = src[:start] + tail
    else:
        assert name == 'matrix' or 'coopmat<' not in src, name
    if 'coopmat<' in src:
        src = change(src, '#version 460\n', '#version 460\n'+(DIR/'layout.glsl').read_text()+'\n')
    return src


def exporter(src, dest, emu):
    text = src.read_text()
    if not emu:
        text = change(text, '"GFX1201"', '"NAVI31"')
    dest.with_suffix('.c').write_text(text)
    checked('gcc-15', '-O2', '-DXEFG_EXPORT_BINARY', dest.with_suffix('.c'), '-lvulkan', '-o', dest)


def glsl(folder, source, defines, emu, control=False):
    path = folder/'input.comp'
    # Keep the same device check (792) in both gfx1201 arms. The control only
    # changes the layout of the timed shaders, never the runtime or PSO route.
    native_layout = control and source.stem != 'matrix'
    path.write_text(source.read_text() if native_layout else adapt(source.stem, source.read_text()))
    spv = folder/'shader.spv'
    checked('glslangValidator', '-V', '--target-env', 'vulkan1.3', '-Os', '-I'+str(HERE/'kernels'),
            *defines, *(['-DP0_EMULATE=1'] if emu else []), path, '-o', spv, stdout=sp.DEVNULL)
    return spv


def compile_body(folder, spv, exe, push, types, icd, emu, wave=32):
    checked('spirv-val', '--target-env', 'vulkan1.3', spv)
    env = dict(os.environ, VK_DRIVER_FILES=str(icd), AMDGPU_GPU_ID='gfx1201' if emu else 'navi31',
               LD_PRELOAD=str(BASE/'install/lib/libamdgpu_noop_drm_shim.so'),
               MESA_SHADER_CACHE_DISABLE='true', RADV_DEBUG='shaders', VK_LOADER_LAYERS_DISABLE='~implicit~')
    proc = checked(exe, spv, str(push), str(wave), *types, cwd=folder, env=env, capture_output=True)
    (folder/'stats').write_bytes(proc.stdout)
    (folder/'ir').write_bytes(proc.stderr)
    stats = (folder/'stats').read_text()
    ir = (folder/'ir').read_text()
    entry, = [s for s in ir.splitlines() if ' = p_startpgm' in s]
    regs = list(map(int, re.findall(r':s\[(\d+)\]', entry)))
    assert regs == list(range(len(regs))), entry
    cfg = json.loads(sp.check_output([TOOLS/'read-config', folder/'radv.blob']))
    cfg['lds'] = int(re.search(r'^stat:LDS size=(\d+)$', stats, re.M)[1])
    assert all(f'stat:{k}=0\n' in stats for k in ('Scratch size','Spilled SGPRs','Spilled VGPRs')), folder
    body = (folder/'radv.blob').read_bytes()[cfg['offset']:][:cfg['bytes']]
    assert len(body) == cfg['bytes'] and body
    (folder/'body.bin').write_bytes(body)
    return cfg, len(regs)


def package(folder, rid, note, entry, dims, user, regs, cfg, spv, emu, wave=32):
    meta = msgpack.unpackb(note[20:20+struct.unpack_from('<I',note,4)[0]], strict_map_key=False)
    pipe, = meta['amdpal.pipelines']
    hw = pipe['.hardware_stages']['.cs']
    compute = pipe['.compute_registers']
    target = 'gfx1201' if emu else 'gfx1100'
    # For the fixed shaders below, group IDs always form an X, XY or XYZ prefix.
    # RADV appends TG_SIZE immediately after that prefix if the shader requests it.
    axes = (1 if rid in (*range(530,538),542,740) else
            3 if rid in (505,541,611,612,623,*range(641,647),653,655,792) else 2)
    tg_size = rid in (505,541,610,611,612,613,623,*range(641,649),653,655,669,670,671,680,749,758,759)
    assert regs == user + (0 if emu else axes) + int(tg_size), (rid,user,regs,axes,tg_size)
    if not emu:
        # GFX11 appends the enabled group IDs to the PAL user SGPRs. Reserve
        # s0..15 for the incoming root tables and the relocation prologue.
        assert max(user,hw['.user_sgprs']) <= 16, (rid,regs,user)
        assert all(x == 0xffffffff for x in hw['.user_data_reg_map'][16:])
        hw['.user_sgprs'] = 16
        for axis in 'xyz':
            compute[f'.tgid_{axis}_en'] = True
        compute['.tg_size_en'] = True
        entry = entry.replace('s_wait_alu 0','s_nop 2').replace('s_version 0x4009','')
        # The PAL signature always enables XYZ and TG_SIZE. For an XY shader
        # with TG_SIZE, RADV's third argument is s19, never the Z ID in s18.
        inputs = list(range(16,16+axes)) + ([19] if tg_size else [])
        entry += '\n' + '\n'.join(f's_mov_b32 s{user+i}, s{reg}' for i,reg in enumerate(inputs))
    hw.update({'.wavefront_size':wave, '.vgpr_count':cfg['vgpr'], '.vgpr_count_max':cfg['vgpr'],
               '.sgpr_count':max(20,cfg['sgpr']), '.lds_size':cfg['lds'], '.float_mode':cfg['float_mode'],
               '.mem_ordered':bool(cfg['ordered']), '.wgp_mode':bool(cfg['wgp']),
               '.orig_threadgroup_dimensions':dims, '.threadgroup_dimensions':dims})
    hw.pop('.checksum_value',None)
    compute['.tidig_comp_cnt'] = 2 if dims[2]>1 else int(dims[1]>1)
    asm = f'''.text
.p2align 8
.globl _amdgpu_cs_main
.type _amdgpu_cs_main,@function
_amdgpu_cs_main:
{entry}
.incbin "body.bin"
.size _amdgpu_cs_main, .-_amdgpu_cs_main
.fill 64,4,0xbf9f0000
.section .note,"",@note
.p2align 2
.incbin "pal.note"
'''
    def ident(data):
        return list(struct.unpack('<QQ',bytes.fromhex(sha(data))[:16]))
    body = (folder/'body.bin').read_bytes()
    pipe['.shaders']['.compute']['.api_shader_hash'] = ident(spv.read_bytes())
    pipe['.internal_pipeline_hash'] = ident(body+asm.encode()+note+target.encode())
    packed = msgpack.packb(meta, use_bin_type=True)
    (folder/'pal.note').write_bytes(struct.pack('<III',7,len(packed),32)+b'AMDGPU\0\0'+packed+bytes(-len(packed)%4))
    (folder/'entry.s').write_text(asm)
    elf = folder.parent/f'{rid}.elf'
    checked('clang-22','-target','amdgcn-amd-amdpal','-mcpu='+target,'-c','entry.s','-o',elf,cwd=folder)
    print(target, rid, 'VGPR',cfg['vgpr'],'SGPR inputs',user,regs,flush=True)
    return dict(target=target,elf=sha(elf.read_bytes()),body=sha(body),spv=sha(spv.read_bytes()),
                group=dims,user=user,regs=regs,axes=axes,tg_size=tg_size,wave=wave,vgpr=cfg['vgpr'],lds=cfg['lds'])


def network(out, emu, control=False):
    exporter(BASE/'build-dedicated-network/dedicated/export.c',out/'export',emu)
    names = {int(i):s for i,s in re.findall(r'^(\d+) RCDATA "../experiments/native-aco/elf/(.*)\.elf"',
                                              (ROOT/'src/NativeAco.rc').read_text(),re.M)}
    names[740] = 'clear-splat-view'
    manifest = json.loads((HERE/'elf/manifest.json').read_bytes())
    jobs = {}
    for i,push in sorted(PUSH.items()):
        folder = out/str(i)
        folder.mkdir(exist_ok=True)
        if i == 792:
            source, defines, sets, dims = DIR/'matrix.comp', [], [0,4], [32,1,1]
        else:
            rec = manifest[names[i]]
            source,defines,sets,dims = HERE/rec['source'],rec['defines'],rec['sets'],rec['threads']
            assert rec['elf'] == sha((HERE/'elf'/(names[i]+'.elf')).read_bytes())
        spv = glsl(folder,source,defines,emu,control)
        types = [0,0,0,0] if i in (540,542,610,613,623,740,792) else [2,0,0,3 if i==680 else 0]
        cfg,regs = compile_body(folder,spv,out/'export',push,[f'0:{t}' for t in types],TOOLS/'icd.json',emu)
        jobs[i] = package(folder,i,(HERE/'network-root.note').read_bytes(),entry_point(sets,push),dims,
                          2+len(sets)+bool(push),regs,cfg,spv,emu)
    return jobs


if __name__ == '__main__':
    assert __debug__
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--emulate',action='store_true')
    mode.add_argument('--rdna4-control',action='store_true')
    mode.add_argument('--tail-spirv', action='store_true',
                      help='Build and validate 758/759 SPIR-V without Mesa or external fixtures')
    parser.add_argument('--fixtures',type=Path,default=ROOT/'obj/gfx12/fixtures',
                        help='Read development archives and obj/ image inputs from this tree')
    args = parser.parse_args()
    if args.tail_spirv:
        from images import tail_spirv
        for rid in (758, 759):
            folder = ROOT/'obj/rdna3/tail-spirv'/str(rid)
            folder.mkdir(parents=True, exist_ok=True)
            spv = tail_spirv(sys.modules[__name__], folder, rid)
            checked('spirv-val', '--target-env', 'vulkan1.3', spv)
            print(sha(spv.read_bytes()), spv.relative_to(ROOT))
        sys.exit(0)
    gfx12 = args.emulate or args.rdna4_control
    out = ROOT/'obj/rdna3'/('control' if args.rdna4_control else 'emulate' if args.emulate else 'navi31')
    out.mkdir(exist_ok=True,parents=True)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        jobs = network(work,gfx12,args.rdna4_control)
        from images import images
        jobs.update(images(sys.modules[__name__],work,gfx12,args.rdna4_control,args.fixtures.resolve()))
        for i in jobs:
            shutil.copyfile(work/f'{i}.elf',out/f'{i}.elf')
        (out/'manifest.json').write_text(json.dumps(jobs,indent=2)+'\n')
