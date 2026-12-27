"""Reproducibly compile Native ACO padded motion-vector splat ELFs (upstream build-29).

Builds from experiments/native-aco/kernels/splat_padded.comp (GLSL port of
src/shaders/XeFGSplatPadded.hlsl):
  gfx1201 (RDNA4):
    - experiments/native-aco/elf/forward-padded.elf   (INVERTED=0, ID 742)
    - experiments/native-aco/elf/inverted-padded.elf  (INVERTED=1, ID 798)
  gfx1100 (Navi 31):
    - experiments/native-aco/rdna3/elf/742.elf        (INVERTED=0, ID 1742)
    - experiments/native-aco/rdna3/elf/798.elf        (INVERTED=1, ID 1798)

Requires the offline Mesa 26.3.1 RADV/ACO toolchain (XeFG-ACO2 / /opt/xefg/26.3.1)
and the r362 public-inline driver in --fixtures (default obj/rdna4-v2/obj/gfx12/fixtures).
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess

import msgpack

HERE = Path(__file__).resolve().parent
NATIVE_ACO = HERE.parent
KERNELS = NATIVE_ACO / 'kernels'
ELF_DIR = NATIVE_ACO / 'elf'
RDNA3_ELF_DIR = NATIVE_ACO / 'rdna3' / 'elf'
ROOT = NATIVE_ACO.parents[1]

DEFAULT_BASE = Path('/opt/xefg/26.3.1')

ENTRY_GFX12 = """s_version 0x4009
s_getpc_b64 s[0:1]
s_wait_alu 0
s_sext_i32_i16 s1,s1
s_wait_alu 0"""

EXPORT_C = r"""/* Compile-only RADV/ACO binary exporter for gfx1201 or navi31. */
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define VK(call) do { VkResult r=(call); if(r!=VK_SUCCESS){fprintf(stderr,"%s: %d\n",#call,r);return 1;} } while(0)
int main(int argc,char **argv){
    if(argc<5 || argc>68)return 2;
    const char *want_gpu = argv[1];
    VkApplicationInfo app={.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,.apiVersion=VK_API_VERSION_1_3};
    VkInstanceCreateInfo ic={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&app};
    VkInstance inst;VK(vkCreateInstance(&ic,NULL,&inst));uint32_t n=1;VkPhysicalDevice phy;VK(vkEnumeratePhysicalDevices(inst,&n,&phy));if(n!=1)return 2;
    VkPhysicalDeviceDriverProperties dr={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 pr={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,.pNext=&dr};vkGetPhysicalDeviceProperties2(phy,&pr);
    if(dr.driverID!=VK_DRIVER_ID_MESA_RADV || !strstr(pr.properties.deviceName,want_gpu))return 3;
    printf("device=%s\ndriver=%s\n",pr.properties.deviceName,dr.driverInfo);
    VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR ep={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR};
    VkPhysicalDeviceVulkan13Features f13={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,.pNext=&ep};
    VkPhysicalDeviceVulkan12Features f12={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,.pNext=&f13};
    VkPhysicalDeviceFeatures2 f={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,.pNext=&f12};vkGetPhysicalDeviceFeatures2(phy,&f);
    if(!ep.pipelineExecutableInfo || !f13.subgroupSizeControl)return 4;
    float priority=1;VkDeviceQueueCreateInfo q={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,.queueCount=1,.pQueuePriorities=&priority};
    VkPhysicalDeviceMaintenance5FeaturesKHR m5={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR,.maintenance5=VK_TRUE};
    VkPhysicalDevicePipelineBinaryFeaturesKHR bf={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_BINARY_FEATURES_KHR,.pNext=&m5,.pipelineBinaries=VK_TRUE};
    ep.pNext=&bf;
    const char *extensions[]={
        VK_KHR_PIPELINE_BINARY_EXTENSION_NAME,VK_KHR_MAINTENANCE_5_EXTENSION_NAME,
        VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME,VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME};
    VkDeviceCreateInfo dc={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.pNext=&f,.queueCreateInfoCount=1,.pQueueCreateInfos=&q,.enabledExtensionCount=sizeof(extensions)/sizeof(*extensions),.ppEnabledExtensionNames=extensions};
    VkDevice dev;VK(vkCreateDevice(phy,&dc,NULL,&dev));
    VkDescriptorType types[]={VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,VK_DESCRIPTOR_TYPE_SAMPLER};
    VkDescriptorSetLayout sets[8];unsigned set_count=argc-5;if(!set_count || set_count>8)return 5;
    for(unsigned j=0;j<set_count;j++){VkDescriptorSetLayoutBinding bs[64]={0};size_t nb=strlen(argv[5+j]);if(!nb||nb>64)return 5;
    for(unsigned k=0;k<nb;k++){unsigned type=argv[5+j][k]-'0';if(type>4)return 5;bs[k]=(VkDescriptorSetLayoutBinding){k,types[type],1,VK_SHADER_STAGE_COMPUTE_BIT,NULL};}
    VkDescriptorSetLayoutCreateInfo sc={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,.bindingCount=nb,.pBindings=bs};VK(vkCreateDescriptorSetLayout(dev,&sc,NULL,&sets[j]));}
    unsigned push=strtoul(argv[3],NULL,10),wave=strtoul(argv[4],NULL,10);if(push>pr.properties.limits.maxPushConstantsSize || push%4 || (wave && wave!=32 && wave!=64))return 6;
    VkPushConstantRange range={VK_SHADER_STAGE_COMPUTE_BIT,0,push};VkPipelineLayoutCreateInfo lc={.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,.setLayoutCount=set_count,.pSetLayouts=sets,.pushConstantRangeCount=!!push,.pPushConstantRanges=&range};
    VkPipelineLayout layout;VK(vkCreatePipelineLayout(dev,&lc,NULL,&layout));
    FILE *fp=fopen(argv[2],"rb");if(!fp)return 7;fseek(fp,0,SEEK_END);long size=ftell(fp);rewind(fp);if(size<20||size%4)return 7;
    uint32_t *words=malloc(size);if(!words||fread(words,1,size,fp)!=(size_t)size)return 7;fclose(fp);
    VkShaderModuleCreateInfo mc={.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,.codeSize=size,.pCode=words};
    VkShaderModule mod;VK(vkCreateShaderModule(dev,&mc,NULL,&mod));
    VkPipelineShaderStageRequiredSubgroupSizeCreateInfo sg={.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO,.requiredSubgroupSize=wave};
    VkComputePipelineCreateInfo pc={.sType=VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,.flags=VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR|VK_PIPELINE_CREATE_CAPTURE_INTERNAL_REPRESENTATIONS_BIT_KHR,.stage={.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.pNext=wave?&sg:NULL,.stage=VK_SHADER_STAGE_COMPUTE_BIT,.module=mod,.pName="main"},.layout=layout};
    VkPipelineCreateFlags2CreateInfoKHR capture={.sType=VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO_KHR,.flags=pc.flags|VK_PIPELINE_CREATE_2_CAPTURE_DATA_BIT_KHR};pc.pNext=&capture;
    VkPipeline pl;VK(vkCreateComputePipelines(dev,0,1,&pc,NULL,&pl));
    VkPipelineBinaryCreateInfoKHR bi={.sType=VK_STRUCTURE_TYPE_PIPELINE_BINARY_CREATE_INFO_KHR,.pipeline=pl};
    VkPipelineBinaryHandlesInfoKHR hs={.sType=VK_STRUCTURE_TYPE_PIPELINE_BINARY_HANDLES_INFO_KHR};
    PFN_vkCreatePipelineBinariesKHR get=(void*)vkGetDeviceProcAddr(dev,"vkCreatePipelineBinariesKHR");
    PFN_vkGetPipelineBinaryDataKHR fetch=(void*)vkGetDeviceProcAddr(dev,"vkGetPipelineBinaryDataKHR");
    PFN_vkDestroyPipelineBinaryKHR destroy=(void*)vkGetDeviceProcAddr(dev,"vkDestroyPipelineBinaryKHR");
    if(!get||!fetch||!destroy)return 9;
    VK(get(dev,&bi,NULL,&hs));if(hs.pipelineBinaryCount!=1)return 9;
    VkPipelineBinaryKHR handle;hs.pPipelineBinaries=&handle;VK(get(dev,&bi,NULL,&hs));
    VkPipelineBinaryDataInfoKHR di={.sType=VK_STRUCTURE_TYPE_PIPELINE_BINARY_DATA_INFO_KHR,.pipelineBinary=handle};
    VkPipelineBinaryKeyKHR key={.sType=VK_STRUCTURE_TYPE_PIPELINE_BINARY_KEY_KHR};size_t len=0;
    VK(fetch(dev,&di,&key,&len,NULL));if(!len||len>16*1024*1024)return 9;
    void *data=malloc(len);if(!data)return 9;
    VK(fetch(dev,&di,&key,&len,data));
    FILE *out=fopen("radv.blob","wb");if(!out||fwrite(data,1,len,out)!=len||fclose(out))return 9;
    free(data);destroy(dev,handle,NULL);
    VkPipelineExecutableInfoKHR ei={.sType=VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR,.pipeline=pl};
    PFN_vkGetPipelineExecutableStatisticsKHR stats=(void*)vkGetDeviceProcAddr(dev,"vkGetPipelineExecutableStatisticsKHR");
    n=0;VK(stats(dev,&ei,&n,NULL));VkPipelineExecutableStatisticKHR *st=calloc(n,sizeof(*st));
    for(unsigned j=0;j<n;j++)st[j].sType=VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR;
    VK(stats(dev,&ei,&n,st));
    for(unsigned j=0;j<n;j++)if(st[j].format==VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_UINT64_KHR)printf("stat:%s=%llu\n",st[j].name,(unsigned long long)st[j].value.u64);
    PFN_vkGetPipelineExecutableInternalRepresentationsKHR reps=(void*)vkGetDeviceProcAddr(dev,"vkGetPipelineExecutableInternalRepresentationsKHR");
    n=0;VK(reps(dev,&ei,&n,NULL));VkPipelineExecutableInternalRepresentationKHR *rr=calloc(n,sizeof(*rr));
    for(unsigned j=0;j<n;j++)rr[j].sType=VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INTERNAL_REPRESENTATION_KHR;
    VK(reps(dev,&ei,&n,rr));int aco=0;
    for(unsigned j=0;j<n;j++){printf("representation=%s\n",rr[j].name);aco|=!!strstr(rr[j].name,"ACO");}
    vkDestroyPipeline(dev,pl,NULL);vkDestroyShaderModule(dev,mod,NULL);vkDestroyPipelineLayout(dev,layout,NULL);
    for(unsigned j=0;j<set_count;++j)vkDestroyDescriptorSetLayout(dev,sets[j],NULL);
    vkDestroyDevice(dev,NULL);vkDestroyInstance(inst,NULL);free(words);free(st);free(rr);return aco?0:8;
}
"""


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def extract_pal_note(elf_path: Path) -> bytes:
    data = elf_path.read_bytes()
    shoff, = struct.unpack_from('<Q', data, 40)
    shentsize, shnum, shstrndx = struct.unpack_from('<HHH', data, 58)
    str_off, = struct.unpack_from('<Q', data, shoff + shstrndx * shentsize + 24)
    for i in range(shnum):
        sh_name, _, _, _, sh_off, sh_size = struct.unpack_from('<IIQQQQ', data, shoff + i * shentsize)
        end = data.index(b'\0', str_off + sh_name)
        if data[str_off + sh_name:end] == b'.note':
            return data[sh_off:sh_off + sh_size]
    raise RuntimeError(f'Missing .note section in {elf_path}')


def build_exporter(out_dir: Path) -> Path:
    src = out_dir / 'export_splat.c'
    exe = out_dir / 'export_splat'
    src.write_text(EXPORT_C, encoding='utf-8')
    cc = shutil.which('gcc-15') or shutil.which('gcc') or shutil.which('cc')
    subprocess.run([cc, '-O2', str(src), '-lvulkan', '-o', str(exe)], check=True)
    return exe


def compile_glsl(folder: Path, source: Path, inverted: int, rdna4_opt: int = 0, quarters: int = 0) -> Path:
    dst = folder / 'input.comp'
    dst.write_text(source.read_text(encoding='utf-8'), encoding='utf-8')
    spv = folder / 'shader.spv'
    defs = [f'-DINVERTED={inverted}', f'-DQUARTERS={quarters}']
    if rdna4_opt:
        defs.append(f'-DRDNA4_OPT={rdna4_opt}')
    subprocess.run(
        ['glslangValidator', '-V', '--target-env', 'vulkan1.3', '-Os',
         *defs, str(dst), '-o', str(spv)],
        check=True, stdout=subprocess.DEVNULL,
    )
    subprocess.run(['spirv-val', '--target-env', 'vulkan1.3', str(spv)], check=True)
    return spv


def compile_body(folder: Path, spv: Path, exporter: Path, read_config: Path,
                 drm_shim: Path, icd: Path, target: str, wave: int = 32) -> tuple[dict, int]:
    gpu_id = 'gfx1201' if target == 'gfx1201' else 'navi31'
    gpu_match = 'GFX1201' if target == 'gfx1201' else 'NAVI31'
    env = dict(
        os.environ,
        VK_DRIVER_FILES=str(icd),
        AMDGPU_GPU_ID=gpu_id,
        LD_PRELOAD=str(drm_shim),
        MESA_SHADER_CACHE_DISABLE='true',
        RADV_DEBUG='shaders',
        VK_LOADER_LAYERS_DISABLE='~implicit~',
    )
    proc = subprocess.run(
        [str(exporter), gpu_match, str(spv), '40', str(wave), '2', '2', '00'],
        cwd=folder, env=env, capture_output=True, check=True,
    )
    (folder / 'stats').write_bytes(proc.stdout)
    (folder / 'ir').write_bytes(proc.stderr)
    stats = (folder / 'stats').read_text(encoding='utf-8')
    ir = (folder / 'ir').read_text(encoding='utf-8')
    entry, = [s for s in ir.splitlines() if ' = p_startpgm' in s]
    regs = list(map(int, re.findall(r':s\[(\d+)\]', entry)))
    if regs != list(range(len(regs))):
        raise RuntimeError(f'{folder.name}: non-contiguous p_startpgm SGPRs: {entry}')
    for key in ('Scratch size', 'Spilled SGPRs', 'Spilled VGPRs'):
        if f'stat:{key}=0\n' not in stats:
            raise RuntimeError(f'{folder.name}: unexpected {key} != 0')
    cfg = json.loads(subprocess.check_output([str(read_config), str(folder / 'radv.blob')]))
    body = (folder / 'radv.blob').read_bytes()[cfg['offset']:cfg['offset'] + cfg['bytes']]
    if len(body) != cfg['bytes'] or not body:
        raise RuntimeError(f'{folder.name}: invalid body slice')
    (folder / 'body.bin').write_bytes(body)
    return cfg, len(regs)


def package_elf(folder: Path, note_bytes: bytes, spv: Path, cfg: dict,
                target: str, user_regs: int, total_regs: int, wave: int = 32) -> Path:
    sz, = struct.unpack_from('<I', note_bytes, 4)
    meta = msgpack.unpackb(note_bytes[20:20 + sz], strict_map_key=False)
    pipe, = meta['amdpal.pipelines']
    cs = pipe['.hardware_stages']['.cs']
    compute = pipe['.compute_registers']
    if cfg['float_mode'] != cs['.float_mode']:
        raise RuntimeError(f'float_mode mismatch: {cfg["float_mode"]} != {cs[".float_mode"]}')

    entry = ENTRY_GFX12
    if target == 'gfx1100':
        if total_regs != user_regs + 2:
            raise RuntimeError(f'gfx1100 expected {user_regs + 2} SGPR inputs, got {total_regs}')
        if max(user_regs, cs['.user_sgprs']) > 16:
            raise RuntimeError(f'gfx1100 user SGPR overflow: {user_regs}')
        cs['.user_sgprs'] = 16
        for axis in 'xyz':
            compute[f'.tgid_{axis}_en'] = True
        compute['.tg_size_en'] = True
        entry = entry.replace('s_wait_alu 0', 's_nop 2').replace('s_version 0x4009\n', '')
        entry += f'\ns_mov_b32 s{user_regs}, s16\ns_mov_b32 s{user_regs + 1}, s17'
    else:
        if total_regs != user_regs:
            raise RuntimeError(f'gfx1201 expected {user_regs} SGPR inputs, got {total_regs}')

    cs.update({
        '.wavefront_size': wave,
        '.threadgroup_dimensions': [8, 8, 1],
        '.orig_threadgroup_dimensions': [8, 8, 1],
        '.sgpr_count': max(20, cfg['sgpr']) if target == 'gfx1100' else cfg['sgpr'],
        '.vgpr_count': cfg['vgpr'],
        '.vgpr_count_max': cfg['vgpr'],
        '.lds_size': cfg['lds'],
        '.mem_ordered': bool(cfg['ordered']),
        '.wgp_mode': bool(cfg['wgp']),
    })
    cs.pop('.checksum_value', None)
    compute['.tidig_comp_cnt'] = 1

    asm = f""".text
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
"""
    body = (folder / 'body.bin').read_bytes()
    pipe.pop('.internal_pipeline_hash', None)

    def uid(tag: bytes, data: bytes) -> list[int]:
        return list(struct.unpack('<QQ', hashlib.sha256(tag + b'\0' + data).digest()[:16]))

    pipe['.shaders']['.compute']['.api_shader_hash'] = uid(b'public-inline', spv.read_bytes())
    pipe['.internal_pipeline_hash'] = uid(
        b'public-inline-pal',
        msgpack.packb(meta) + asm.encode() + body + target.encode(),
    )
    packed = msgpack.packb(meta, use_bin_type=True)
    (folder / 'pal.note').write_bytes(
        struct.pack('<III', 7, len(packed), 32) + b'AMDGPU\0\0' + packed + bytes(-len(packed) % 4)
    )
    (folder / 'entry.s').write_text(asm, encoding='utf-8')
    clang = shutil.which('clang-22') or shutil.which('clang')
    subprocess.run(
        [clang, '-target', 'amdgcn-amd-amdpal', f'-mcpu={target}',
         '-x', 'assembler', '-c', 'entry.s', '-o', 'public.elf'],
        cwd=folder, check=True,
    )
    return folder / 'public.elf'


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--mesa-base', type=Path, default=DEFAULT_BASE)
    parser.add_argument('--fixtures', type=Path, default=ROOT / 'obj/rdna4-v2/obj/gfx12/fixtures')
    parser.add_argument('--out', type=Path, default=ROOT / 'obj/gfx12/splat-padded-build')
    parser.add_argument('--write', action='store_true', help='Write compiled ELFs into experiments/native-aco')
    args = parser.parse_args()

    out_dir = args.out.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    mesa_base = args.mesa_base.resolve()
    read_config = mesa_base / 'build-dedicated-network/tools/read-config'
    drm_shim = mesa_base / 'install/lib/libamdgpu_noop_drm_shim.so'

    r362_so = args.fixtures.resolve() / 'obj/r362/driver/libvulkan_radeon.so'
    if not r362_so.exists():
        raise FileNotFoundError(f'Missing r362 driver: {r362_so}')
    icd = out_dir / 'r362-icd.json'
    icd.write_text(json.dumps({
        'file_format_version': '1.0.1',
        'ICD': {
            'api_version': '1.4.363',
            'library_arch': '64',
            'library_path': str(r362_so),
        },
    }), encoding='utf-8')

    exporter = build_exporter(out_dir)
    note_734 = extract_pal_note(ELF_DIR / 'sdk-7456.elf')
    source = KERNELS / 'splat_padded.comp'

    # 2 reserved SGPRs + 3 descriptor tables (s2, s3, s4) + 10 push constant DW (s5..s14) = 15
    user_regs = 15
    jobs = [
        ('gfx1201', 0, 64, 1, 0, 'forward-padded', ELF_DIR / 'forward-padded.elf'),
        ('gfx1201', 1, 64, 1, 0, 'inverted-padded', ELF_DIR / 'inverted-padded.elf'),
        ('gfx1201', 0, 64, 1, 1, 'forward-padded-quarters', ELF_DIR / 'forward-padded-quarters.elf'),
        ('gfx1201', 1, 64, 1, 1, 'inverted-padded-quarters', ELF_DIR / 'inverted-padded-quarters.elf'),
        ('gfx1100', 0, 32, 0, 0, 'rdna3-742', RDNA3_ELF_DIR / '742.elf'),
        ('gfx1100', 1, 32, 0, 0, 'rdna3-798', RDNA3_ELF_DIR / '798.elf'),
    ]

    for target, inverted, wave, rdna4_opt, quarters, label, dest in jobs:
        folder = out_dir / label
        if folder.exists():
            shutil.rmtree(folder)
        folder.mkdir(parents=True)
        spv = compile_glsl(folder, source, inverted, rdna4_opt, quarters)
        cfg, total_regs = compile_body(folder, spv, exporter, read_config, drm_shim, icd, target, wave)
        elf = package_elf(folder, note_734, spv, cfg, target, user_regs, total_regs, wave)
        digest = sha256(elf.read_bytes())
        if args.write:
            shutil.copyfile(elf, dest)
        print(
            f'{label:24s} {target} w{wave} INV={inverted} Q={quarters} regs={total_regs} '
            f'sgpr={cfg["sgpr"]:3d} vgpr={cfg["vgpr"]:3d} lds={cfg["lds"]:4d} '
            f'wgp={int(bool(cfg["wgp"]))} bytes={cfg["bytes"]:5d} sha256={digest[:16]}',
            flush=True,
        )


if __name__ == '__main__':
    main()
