"""Rebuild the SDK image and fused tail kernels for the fixed 4K R10 replay."""
import json
import struct
import zipfile
import msgpack


def images(build, out, emu, control=False):
    b = build
    archives = b.HERE/'results'

    def get(archive, path):
        with zipfile.ZipFile(archives/f'round{archive}.zip') as z:
            return z.read('materials/'+path)

    original = '168-image-kernels'
    luma = '269-luma-cache'
    compose = '307-compose-groups'
    tail = '382-evidence'
    source = get(original, 'compile.c').decode()
    source = b.change(source, 'ep.pNext=&bf;', '''VkPhysicalDeviceCooperativeMatrixFeaturesKHR cm={
        .sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR,
        .pNext=&bf,.cooperativeMatrix=VK_TRUE};ep.pNext=&cm;''')
    source = b.change(source, 'VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME,VK_KHR_PUSH',
                      'VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME,VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME,VK_KHR_PUSH')
    (out/'image.c').write_text(source)
    b.exporter(out/'image.c',out/'image-export',emu)
    b.exporter(out/'image.c',out/'reference-export',True)
    icds = {}
    for name, tag in [('public-inline','r362'),('public-spill','r238')]:
        lib = b.ROOT/'obj'/tag/'driver/libvulkan_radeon.so'
        cfg = json.loads((lib.parent/'compile-only.json').read_bytes())
        cfg['ICD']['library_path'] = str(lib)
        icds[name] = out/(name+'.json')
        icds[name].write_text(json.dumps(cfg))
    jobs = {}
    for rid, label in [(748,'cold-259'),(749,'hot-268')]:
        folder = out/str(rid)
        folder.mkdir()
        r = json.loads(get(luma,'kernels.json'))[label]
        (folder/'source.s').write_bytes(get(luma,r['assembly']))
        spv = folder/'mapped.spv'
        b.checked('spirv-as','--target-env','vulkan1.3',folder/'source.s','-o',spv)
        assert b.sha(spv.read_bytes()) == r['spv_sha256']
        cfg,regs = b.compile_body(folder,spv,out/'export',56,['0:2','0:2','0:3','0:3'],b.TOOLS/'icd.json',emu)
        jobs[rid] = b.package(folder,rid,get(luma,'network-root.note'),b.entry_point(r['sets'],56),
                              r['dims'],3+len(r['sets']),regs,cfg,spv,emu)

    m = {job['id']:job for job in json.loads(get(original,'manifest.json'))}
    m[734], = json.loads(get('228-scatter','manifest.json'))
    for i in (730,731,732,733,734,736,751,758,783):
        folder = out/str(i)
        folder.mkdir()
        spv = folder/'mapped.spv'
        if i == 758:
            defines = ['-D'+d for d in ('CACHE_COLUMNS=16','TILE_HEIGHT=8','COLUMN_LOAD=1','BLEND_SHIFT=1',
                                         'PADDED_READS=1','INTERIOR_TILES=1')]
            spv = b.glsl(folder,b.HERE/'kernels/tail_compose.comp',defines,emu,control)
            note, asm = get(tail,'pal.note'), get(tail,'entry.s')
            job = dict(push_bytes=192,tables=['22222','00','3','2','3','0000','2','2'],contract='public-spill')
        elif i == 783:
            with zipfile.ZipFile(b.DIR/'fixtures.zip') as z:
                spv.write_bytes(z.read('783/mapped.spv'))
                note, asm = z.read('783/pal.note'), z.read('783/entry.s')
                job = dict(m[735],body_sha256=b.sha(z.read('783/body.bin')))
        elif i == 751:
            (folder/'source.s').write_bytes(get(compose,'283/kernel.spvasm'))
            b.checked('spirv-as','--target-env','vulkan1.3',folder/'source.s','-o',folder/'raw.spv')
            b.checked('spirv-opt','--target-env=vulkan1.3','-O',folder/'raw.spv','-o',spv)
            note, asm = get(compose,'283/pal.note'),get(compose,'283/entry.s')
            job = dict(m[736],body_sha256=json.loads(get(compose,'jobs.json'))['283']['body'])
        else:
            def read(file):
                return get('228-scatter' if i == 734 else original,f'{i}/{file}')
            spv.write_bytes(read('mapped.spv'))
            note, asm, job = read('pal.note'),read('entry.s'),m[i]
        entry = asm.decode().split('_amdgpu_cs_main:')[1].split('.incbin')[0].strip()
        meta = msgpack.unpackb(note[20:20+struct.unpack_from('<I',note,4)[0]],strict_map_key=False)
        hw = meta['amdpal.pipelines'][0]['.hardware_stages']['.cs']
        args = job['push_bytes'],job['tables'],b.TOOLS/'icd.json' if i == 751 else icds[job['contract']]
        wave = job.get('wave',32)
        cfg,user = b.compile_body(folder,spv,out/'reference-export',*args,True,wave)
        if i != 758:
            assert b.sha((folder/'body.bin').read_bytes()) == job['body_sha256'], i
        regs = user
        if not emu:
            cfg,regs = b.compile_body(folder,spv,out/'image-export',*args,False,wave)
            assert regs == user + 2, (i,regs,user)
        jobs[i] = b.package(folder,i,note,entry,hw['.threadgroup_dimensions'],user,regs,cfg,spv,emu,wave)
    return jobs
