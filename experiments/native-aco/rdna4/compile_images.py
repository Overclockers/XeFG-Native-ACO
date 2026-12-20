"""Rebuild native GFX1201 image kernels with the offline Mesa 26.3.1 fixture."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import zipfile

import msgpack

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / 'rdna3'))
import build as b

NAMES = {734: 'sdk-7456', 736: 'sdk-7475', 745: 'feature-jitter-sdk-rounding',
         758: 'tail-compose', 759: 'tail-compose-1440', 783: 'feature-wide-fullframe'}
E01 = '7fd353521c5d9a5a6d95817694bd241f62c48044d4e4421328806cbacbab76d5'
RETAINED = {'783-stagedgather':'feature-pair','758-omit1':'tail-pair','736-omit1':'compose-pair',
            '759-ultra':'tail-compose-w3440'}
COMPILERS = {'image-control':'4576d06ffaf287a20e248d274f067fef5041a74d80551b0668664caa3c5ff311',
             'image-v2dot':'e87a89c2a85cfbf1a0d0c171daba26b1223ffd29152906dc1ab1dc3d0b9d76ac',
             'image-v2ilp':'796211a30349cb0ad1949e972adc9191a5bd9e3feb21c8de7cb0d6c42ebb2120',
             'image-v2chain':'fe7f275922b80db409616a361f22a33cf2202d0e24d46a3ffe6ac58358eec5ef',
             'image-narrow':'ebc7de0923b40d21ffecb734a7ebf38482a630d2cb9666c51511a0de89b2e317',
             'image-desc':'79b44cc9bd0766bf0ceb3e1c2485d86871ffefe925540f521fcc63b8949ecfa5',
             'image-words':'f851c3f4098a1d57249c5fb24769f424ad51f847506a47575a1389aba5fb4dc6'}
MATRIX = 'd2feb55261861e9de43ce39c525e74c4345ea151826714703685f8a1b72b5406'


def uid(tag, data):
    return list(struct.unpack('<QQ', hashlib.sha256(tag + b'\0' + data).digest()[:16]))


def reorder(src, order):
    lines = src.splitlines(True)
    ids = [i for i, s in enumerate(lines) if re.search(r'OpImageWrite %(53|54|55|56) ', s)]
    if len(ids) != 16 or sorted(order) != [0, 1, 2, 3]:
        raise ValueError('Unexpected projection stores')
    stores = [lines[i] for i in ids]
    if [int(t.split()[1][1:]) for t in stores] != [56, 55, 54, 53] * 4:
        raise ValueError('Unexpected texture order')
    if any(re.search(r'Op(Label|Branch|ControlBarrier|MemoryBarrier|Return)', line)
           for line in lines[ids[0]:ids[-1]]):
        raise ValueError('Stores must be in a single block')
    for i in reversed(ids):
        del lines[i]
    at = ids[-1] - 15
    lines[at:at] = [s for surface in order for s in stores[surface::4]]
    return ''.join(lines)


def package(folder, note, assembly, spv, config):
    size = struct.unpack_from('<I', note, 4)[0]
    meta = msgpack.unpackb(note[20:20+size], strict_map_key=False)
    pipe, = meta['amdpal.pipelines']
    cs = pipe['.hardware_stages']['.cs']
    if config['float_mode'] != cs['.float_mode'] or cs['.wavefront_size'] != 32:
        raise ValueError('incompatible math mode or wave')
    cs.update({'.sgpr_count': config['sgpr'], '.vgpr_count': config['vgpr'],
               '.vgpr_count_max': config['vgpr'], '.lds_size': config['lds'],
               '.mem_ordered': bool(config['ordered']), '.wgp_mode': bool(config['wgp'])})
    pre = assembly.split('_amdgpu_cs_main:')[1].split('.incbin')[0].strip().splitlines()
    del pipe['.internal_pipeline_hash']
    pipe['.shaders']['.compute']['.api_shader_hash'] = uid(b'public-inline', spv.read_bytes())
    body = (folder/'body.bin').read_bytes()
    pipe['.internal_pipeline_hash'] = uid(b'public-inline-pal',
        msgpack.packb(meta) + ';'.join(pre).encode() + body)
    packed = msgpack.packb(meta, use_bin_type=True)
    (folder/'pal.note').write_bytes(struct.pack('<III', 7, len(packed), 32) +
                                    b'AMDGPU\0\0' + packed + bytes(-len(packed) % 4))
    (folder/'entry.s').write_text(assembly)
    subprocess.run(['clang', '-target', 'amdgcn-amd-amdpal', '-mcpu=gfx1201',
                    '-x', 'assembler', '-c', 'entry.s', '-o', 'public.elf'], cwd=folder, check=True)
    return folder/'public.elf'


def build(fixtures, out, labels):
    pins=json.loads((HERE/'images.json').read_bytes())
    archives = fixtures/'experiments/native-aco/results'
    objects = fixtures/'obj'
    out.mkdir(parents=True, exist_ok=True)

    def read(tag, path):
        with zipfile.ZipFile(archives/f'round{tag}.zip') as z:
            return z.read('materials/' + path)

    code = read('168-image-kernels', 'compile.c').decode()
    code = b.change(code, 'ep.pNext=&bf;', '''VkPhysicalDeviceCooperativeMatrixFeaturesKHR cm={
        .sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR,
        .pNext=&bf,.cooperativeMatrix=VK_TRUE};ep.pNext=&cm;''')
    code = b.change(code, 'VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME,VK_KHR_PUSH',
                    'VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME,VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME,VK_KHR_PUSH')
    if b.sha(code.encode())!=pins['758']['exporter']:
        raise ValueError('unexpected image exporter')
    (out/'export.c').write_text(code)
    b.exporter(out/'export.c', out/'export', True)
    for label in labels:
        if not re.fullmatch(r'(?:736|758|783)-(?:dual|camera|fixed)|783-(?:dualquad|camquad)|(?:758|783)-capture|758-(?:vote|skip|owned|waveskip|interleave|overlap|counted|v2dot|v2chain|v2ilp|v2p21|v2p22|v2p23|v2s21|v2s22|v2s23|v2loop)|734(?:-fast|-center)?|736(?:-omit1)?|745|'
                            r'758(?:-plain|-mix16|-EAGER_COLOR|-LOCAL_MIX|-omit[12]|-octets|-equal|-rows|-block|-packed|-pitch(19|20|24)|-select|-weights|-joint|-loop|-control|-narrow)?|'
                            r'759(?:-1080|-ultra)?|783(?:-[0123]{4}|-early|-pairs|-mark|-prefetch|-neighbors|-omit[12]|-block|-geometry|-compact|-offsets|-sparse|-matrix2?|-dot[48]|-trim|-control|-words|-both|-linear|-ahead|-stage|-gather|-stagedgather|-hoist|-quadd|-rowd|-quadflag)?',label):
            raise ValueError(label)
        rid = int(label.split('-')[0])
        folder = out/label
        folder.mkdir(exist_ok=True)
        spv = folder/'mapped.spv'
        if rid == 734:
            push, tables = 40, ['2','2','00']
            def get(name):
                return read('228-scatter', '734/' + name)
        elif rid==736:
            push, tables = 72, ['22222','000000','3','2','2','2','2','2']
            def get(name):
                return read('168-image-kernels','736/'+name)
        elif rid in (758,759):
            push, tables = 192, ['22222','00','3','2','3','0000','2','2']
            def get(name):
                return read('382-evidence', name)
        else:
            push, tables = 204, ['000033333','2','2','2','2','111111112','4']
            source = objects/('r529/fullframe' if rid == 783 else 'r623/variants/bias')
            def get(name):
                return (source/name).read_bytes()
        if rid in (758,759):
            defs = ['-DCACHE_COLUMNS=16','-DTILE_HEIGHT=8','-DCOLUMN_LOAD=1',
                    '-DBLEND_SHIFT=1','-DPADDED_READS=1','-DINTERIOR_TILES=1']
            shader = HERE.parent/'kernels/tail_compose.comp'
            if rid==759:
                defs.append('-DTAIL_1440P=1')
            if '-' in label:
                from tail_trials import generate
                mode='omit1' if label in ('758-control','758-narrow','758-v2dot','758-v2chain','758-v2ilp') else label.split('-')[1]
                if mode.startswith('v2p'):
                    mode='pitch'+mode[3:]
                if mode in ('v2s21','v2s22','v2s23'):
                    from v2_shaders import once
                    shader=generate(shader,folder,'omit1')
                    pitch=mode[-2:]
                    text=shader.read_text()
                    for old in ('neighborhood[span*extent]', 'int n=span*offset.y',
                                'neighborhood,span*(row+r+t/3)'):
                        text=once(text,old,old.replace('span',pitch))
                    shader.write_text(text)
                elif mode=='v2loop':
                    shader=generate(shader,folder,'omit1')
                    from v2_shaders import once
                    shader.write_text(once(shader.read_text(),'for(uint iter=0;iter<4;iter++)',
                                           '[[dont_unroll]] for(uint iter=0;iter<4;iter++)'))
                elif mode in ('owned','waveskip','interleave','overlap','counted'):
                    from v2_shaders import owned_tail, interleave, counted_tail
                    shader=generate(shader,folder,'omit1')
                    edit=(counted_tail if mode=='counted' else
                          (lambda s: owned_tail(s,mode=='waveskip')) if mode in ('owned','waveskip')
                          else (lambda s: interleave(s,mode)))
                    shader.write_text(edit(shader.read_text()))
                elif mode in ('vote','skip'):
                    from v2_shaders import early_tail
                    shader=generate(shader,folder,'omit1')
                    shader.write_text(early_tail(shader.read_text(),mode))
                elif mode in ('capture','fixed'):
                    from v2_shaders import capture_tail, fixed_tail
                    shader=generate(shader,folder,'omit1')
                    edit=capture_tail if mode=='capture' else fixed_tail
                    shader.write_text(edit(shader.read_text()))
                else:
                    shader=generate(shader,folder,mode)
            spv = b.glsl(folder, shader, defs, False, True)
        elif rid == 734 and '-' in label:
            import scatter
            scatter.assemble(read('228-scatter', 'scatter.spvasm'), folder, label)
        elif rid in (736,783) and '-' in label:
            raw = get('mapped.spv')
            (folder/'base.spv').write_bytes(raw)
            subprocess.run(['spirv-dis','--raw-id',folder/'base.spv','-o',folder/'base.s'],check=True)
            from projection import transform, decode_split
            mode=label.split('-')[1]
            asm=(folder/'base.s').read_text()
            if mode in ('dualquad','camquad'):
                from v2_shaders import dual_quad, camera_quad
                changed=(dual_quad if mode=='dualquad' else camera_quad)(transform(asm,'quadflag'))
            elif mode in ('capture','fixed'):
                from v2_shaders import capture_feature, fixed_marker, fixed_split
                if rid==736:
                    changed=fixed_split(decode_split(asm))
                elif mode=='capture':
                    changed=capture_feature(transform(asm,'stagedgather'))
                else:
                    changed=fixed_marker(transform(asm,'quadflag'))
            else:
                changed=(decode_split(asm,mode=='dual',mode=='camera') if rid==736 else
                         reorder(asm,list(map(int,mode))) if mode.isdigit() else transform(asm,mode))
            (folder/'changed.s').write_text(changed)
            subprocess.run(['spirv-as','--preserve-numeric-ids','--target-env','vulkan1.3',
                            folder/'changed.s','-o',spv],check=True)
        else:
            spv.write_bytes(get('mapped.spv'))
        driver = objects/('r362' if rid == 734 else 'r238')/'driver'
        pinned=pins[str(rid)]
        for name,data in [('entry',get('entry.s')),('pal',get('pal.note')),
                          ('driver',(driver/'libvulkan_radeon.so').read_bytes()),
                          ('source',(HERE.parent/'kernels/tail_compose.comp').read_text().encode()
                              if rid in (758,759) else get('mapped.spv'))]:
            if b.sha(data)!=pinned[name]:
                raise ValueError(f'{label} changed {name}')
        cfg = json.loads((driver/'compile-only.json').read_bytes())
        library=driver/'libvulkan_radeon.so'
        if label in ('783-control','783-words','783-both','783-linear','783-ahead','783-stage',
                     '783-gather','783-stagedgather','783-hoist','783-quadd','783-rowd','783-quadflag',
                     '783-capture','783-fixed','783-dualquad','783-camquad','758-control','758-narrow','758-v2dot','758-v2chain','758-v2ilp'):
            version='image-control' if label.endswith('-control') else 'image-narrow' if rid==758 else 'image-words'
            if label in ('758-v2dot','758-v2chain','758-v2ilp'):
                if (b.sha(spv.read_bytes())!='e60694991fa5214406a068aa2594dcc44378dfd70f1fd562ccd8c83db70b9c9f'
                        or b.sha((out/'758-control/public.elf').read_bytes())!=pins['758-omit1']['sha256']):
                    raise ValueError('E92 needs pinned gfx1201 785 and a byte-identical control')
                version='image-'+label.split('-')[1]
            if label=='783-hoist':
                if b.sha(spv.read_bytes())!=pins['783-stagedgather']['spv']:
                    raise ValueError('descriptor reuse requires the frozen E65 shader')
                version='image-desc'
            library=b.ROOT/'obj/gfx12/images/compiler'/version/'pool-radv.so'
            if b.sha(library.read_bytes())!=COMPILERS[version]:
                raise ValueError('unrecognized experimental image compiler')
            if version in ('image-words','image-desc') and b.sha((out/'783-control/public.elf').read_bytes())!=MATRIX:
                raise ValueError('rebuild and verify the image compiler control first')
            if version=='image-narrow' and b.sha((out/'758-control/public.elf').read_bytes())!=pins['758-omit1']['sha256']:
                raise ValueError('rebuild and verify the tail compiler control first')
        cfg['ICD']['library_path'] = str(library)
        (folder/'icd.json').write_text(json.dumps(cfg))
        config, _ = b.compile_body(folder, spv, out/'export', push, tables, folder/'icd.json', True)
        # The statistics report rounds LDS up to 1 KiB. PAL uses the encoded
        # hardware allocation (256 B units), as in the original image build.
        raw_cfg = json.loads(subprocess.check_output([b.TOOLS/'read-config', folder/'radv.blob']))
        if 'lds' in raw_cfg:
            config['lds'] = raw_cfg['lds']
        elf = package(folder, get('pal.note'), get('entry.s').decode(), spv, config)
        digest = b.sha(elf.read_bytes())
        expected = None
        if '-' not in label:
            expected = b.sha((HERE.parent/'elf'/(NAMES[rid]+'.elf')).read_bytes())
            if expected!=pinned['sha256']:
                raise ValueError(f'Unexpected reference ELF for {rid}')
        elif label == '783-0123':
            expected = E01
        elif label in ('783-control','783-matrix'):
            expected = MATRIX
        elif label=='758-control':
            expected = pins['758-omit1']['sha256']
        elif label=='783-sparse':
            # The archived E26b control still needs the old resource 784.
            expected = pins[label]['sha256']
        elif label in RETAINED:
            expected = b.sha((HERE.parent/'elf'/(RETAINED[label]+'.elf')).read_bytes())
            if expected!=pins[label]['sha256']:
                raise ValueError(f'Unexpected retained ELF for {label}')
        info = dict(id=rid, variant=label, sha256=digest, expected=expected, config=config,
                    spv=b.sha(spv.read_bytes()), body=b.sha((folder/'body.bin').read_bytes()),
                    driver=b.sha(library.read_bytes()),
                    exporter=b.sha((out/'export.c').read_bytes()),
                    entry=b.sha(get('entry.s')), pal=b.sha(get('pal.note')),
                    source=b.sha(shader.read_bytes()) if rid in (758,759) else b.sha(get('mapped.spv')))
        (folder/'manifest.json').write_text(json.dumps(info, indent=2))
        print(label, digest, config['vgpr'], flush=True)
        if expected and digest != expected:
            raise ValueError(f'ELF mismatch for {label}, expected {expected}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--fixtures', type=Path, default=b.ROOT/'obj/gfx12/fixtures')
    parser.add_argument('--out', type=Path, default=b.ROOT/'obj/gfx12/images')
    # E65 also requires image_compiler.py and a known-good 783-control.
    # Keep the original fixture-only invocation usable without that toolchain.
    parser.add_argument('variants', nargs='*', default=['734','736','745','758','759','783','783-0123',
                                                       '783-sparse','758-omit1','736-omit1','759-ultra'])
    args = parser.parse_args()
    if not __debug__:
        raise RuntimeError('Compiler checks require Python assertions')
    build(args.fixtures.resolve(), args.out.resolve(), args.variants)
