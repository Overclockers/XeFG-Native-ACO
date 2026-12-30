"""Reproducibly compile the four RDNA4 (gfx1201) Native ACO MotionMap ELFs.

Builds:
  - motion-map-noedge.elf  (wave32, 8x8x1, LDS tile cache, 783 root signature)
  - stem-map-whole.elf     (wave64, 8x16x1, USE_PQ=0 SDR, 783 root signature)
  - stem-map-whole-pq.elf  (wave64, 8x16x1, USE_PQ=1 HDR, 783 root signature)
  - tail-map.elf           (wave32, 128x1x1, WMMA tail+map, 758 root signature)

Requires a Linux/WSL environment with:
  - glslangValidator, spirv-val, clang (AMDGPU target), gcc (with Vulkan headers), python3-msgpack
  - Offline Mesa 26.3.1 RADV/ACO toolchain (default /opt/xefg/26.3.1; see rdna4/README.md)

PAL metadata templates (.note) are extracted directly from the checked-in
feature-pair.elf (783) and tail-pair.elf (758), so no external fixture zips are required.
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
import sys

import msgpack

HERE = Path(__file__).resolve().parent
NATIVE_ACO = HERE.parent
KERNELS = NATIVE_ACO / 'kernels'
ELF_DIR = NATIVE_ACO / 'elf'
ROOT = NATIVE_ACO.parents[1]

DEFAULT_BASE = Path('/opt/xefg/26.3.1')

ENTRY_ASM = """.text
.p2align 8
.globl _amdgpu_cs_main
.type _amdgpu_cs_main,@function
_amdgpu_cs_main:
s_version 0x4009
s_getpc_b64 s[0:1]
s_wait_alu 0
s_sext_i32_i16 s1,s1
s_wait_alu 0
.incbin "body.bin"
.size _amdgpu_cs_main, .-_amdgpu_cs_main
.fill 64,4,0xbf9f0000
.section .note,"",@note
.p2align 2
.incbin "pal.note"
"""

EXPORT_C = r"""/* Compile-only RADV/ACO binary exporter: no queue submission or GPU execution. */
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define VK(call) do { VkResult r=(call); if(r!=VK_SUCCESS){fprintf(stderr,"%s: %d\n",#call,r);return 1;} } while(0)
int main(int argc,char **argv){
    if(argc<4 || argc>68)return 2;
    VkApplicationInfo app={.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,.apiVersion=VK_API_VERSION_1_3};
    VkInstanceCreateInfo ic={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&app};
    VkInstance inst;VK(vkCreateInstance(&ic,NULL,&inst));uint32_t n=1;VkPhysicalDevice phy;VK(vkEnumeratePhysicalDevices(inst,&n,&phy));if(n!=1)return 2;
    VkPhysicalDeviceDriverProperties dr={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 pr={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,.pNext=&dr};vkGetPhysicalDeviceProperties2(phy,&pr);
    if(dr.driverID!=VK_DRIVER_ID_MESA_RADV || !strstr(pr.properties.deviceName,"GFX1201"))return 3;
    printf("device=%s\ndriver=%s\n",pr.properties.deviceName,dr.driverInfo);
    VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR ep={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR};
    VkPhysicalDeviceVulkan13Features f13={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,.pNext=&ep};
    VkPhysicalDeviceVulkan12Features f12={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,.pNext=&f13};
    VkPhysicalDeviceFeatures2 f={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,.pNext=&f12};vkGetPhysicalDeviceFeatures2(phy,&f);
    if(!ep.pipelineExecutableInfo || !f13.subgroupSizeControl)return 4;
    float priority=1;VkDeviceQueueCreateInfo q={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,.queueCount=1,.pQueuePriorities=&priority};
    VkPhysicalDeviceMaintenance5FeaturesKHR m5={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR,.maintenance5=VK_TRUE};
    VkPhysicalDevicePipelineBinaryFeaturesKHR bf={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_BINARY_FEATURES_KHR,.pNext=&m5,.pipelineBinaries=VK_TRUE};
    VkPhysicalDeviceCooperativeMatrixFeaturesKHR cm={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR,.pNext=&bf,.cooperativeMatrix=VK_TRUE};
    ep.pNext=&cm;
    const char *extensions[]={
        VK_KHR_PIPELINE_BINARY_EXTENSION_NAME,VK_KHR_MAINTENANCE_5_EXTENSION_NAME,
        VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME,VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME,VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME};
    VkDeviceCreateInfo dc={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.pNext=&f,.queueCreateInfoCount=1,.pQueueCreateInfos=&q,.enabledExtensionCount=sizeof(extensions)/sizeof(*extensions),.ppEnabledExtensionNames=extensions};
    VkDevice dev;VK(vkCreateDevice(phy,&dc,NULL,&dev));
    VkDescriptorType types[]={VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,VK_DESCRIPTOR_TYPE_SAMPLER};
    VkDescriptorSetLayout sets[8];unsigned set_count=argc-4;if(!set_count || set_count>8)return 5;
    VkSampler sampler;VkSamplerCreateInfo sci={.sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,.minFilter=VK_FILTER_LINEAR,.magFilter=VK_FILTER_LINEAR,.mipmapMode=VK_SAMPLER_MIPMAP_MODE_LINEAR,.addressModeU=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,.addressModeV=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,.addressModeW=VK_SAMPLER_ADDRESS_MODE_REPEAT,.maxAnisotropy=1,.compareOp=VK_COMPARE_OP_NEVER,.maxLod=VK_LOD_CLAMP_NONE};
    VK(vkCreateSampler(dev,&sci,NULL,&sampler));
    for(unsigned j=0;j<set_count;j++){VkDescriptorSetLayoutBinding bs[64]={0};size_t nb=strlen(argv[4+j]);if(!nb||nb>64)return 5;
    for(unsigned k=0;k<nb;k++){unsigned type=argv[4+j][k]-'0';unsigned cnt=1;if(type==5){type=2;cnt=65536;}if(type>4)return 5;bs[k]=(VkDescriptorSetLayoutBinding){k,types[type],cnt,VK_SHADER_STAGE_COMPUTE_BIT,type==4?&sampler:NULL};}
    VkDescriptorSetLayoutCreateInfo sc={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,.bindingCount=nb,.pBindings=bs};VK(vkCreateDescriptorSetLayout(dev,&sc,NULL,&sets[j]));}
    unsigned push=strtoul(argv[2],NULL,10),wave=strtoul(argv[3],NULL,10);if(push>pr.properties.limits.maxPushConstantsSize || push%4 || (wave && wave!=32 && wave!=64))return 6;
    VkPushConstantRange range={VK_SHADER_STAGE_COMPUTE_BIT,0,push};VkPipelineLayoutCreateInfo lc={.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,.setLayoutCount=set_count,.pSetLayouts=sets,.pushConstantRangeCount=!!push,.pPushConstantRanges=&range};
    VkPipelineLayout layout;VK(vkCreatePipelineLayout(dev,&lc,NULL,&layout));
    FILE *fp=fopen(argv[1],"rb");if(!fp)return 7;fseek(fp,0,SEEK_END);long size=ftell(fp);rewind(fp);if(size<20||size%4)return 7;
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
    src = out_dir / 'export.c'
    exe = out_dir / 'export'
    src.write_text(EXPORT_C, encoding='utf-8')
    cc = shutil.which('gcc-15') or shutil.which('gcc') or shutil.which('cc')
    if not cc:
        raise RuntimeError('No C compiler (gcc-15/gcc/cc) found in PATH')
    subprocess.run([cc, '-O2', str(src), '-lvulkan', '-o', str(exe)], check=True)
    return exe


def compile_glsl(folder: Path, source: Path, defines: list[str]) -> Path:
    dst = folder / 'input.comp'
    dst.write_text(source.read_text(encoding='utf-8'), encoding='utf-8')
    spv = folder / 'shader.spv'
    subprocess.run(
        ['glslangValidator', '-V', '--target-env', 'vulkan1.3', '-Os',
         '-I' + str(KERNELS), *defines, str(dst), '-o', str(spv)],
        check=True, stdout=subprocess.DEVNULL,
    )
    subprocess.run(['spirv-val', '--target-env', 'vulkan1.3', str(spv)], check=True)
    return spv


def compile_aco_body(folder: Path, spv: Path, exporter: Path, read_config: Path,
                     drm_shim: Path, icd: Path, push: int, tables: list[str], wave: int) -> dict:
    env = dict(
        os.environ,
        VK_DRIVER_FILES=str(icd),
        AMDGPU_GPU_ID='gfx1201',
        LD_PRELOAD=str(drm_shim),
        MESA_SHADER_CACHE_DISABLE='true',
        RADV_DEBUG='shaders',
        VK_LOADER_LAYERS_DISABLE='~implicit~',
    )
    proc = subprocess.run(
        [str(exporter), str(spv), str(push), str(wave), *tables],
        cwd=folder, env=env, capture_output=True, check=True,
    )
    (folder / 'stats').write_bytes(proc.stdout)
    (folder / 'ir').write_bytes(proc.stderr)
    stats = (folder / 'stats').read_text(encoding='utf-8')
    ir = (folder / 'ir').read_text(encoding='utf-8')
    entry, = [s for s in ir.splitlines() if ' = p_startpgm' in s]
    regs = list(map(int, re.findall(r':s\[(\d+)\]', entry)))
    if regs != list(range(len(regs))):
        raise RuntimeError(f'Non-contiguous p_startpgm SGPRs: {entry}')
    for key in ('Scratch size', 'Spilled SGPRs', 'Spilled VGPRs'):
        if f'stat:{key}=0\n' not in stats:
            raise RuntimeError(f'{folder.name}: unexpected {key} != 0')
    cfg = json.loads(subprocess.check_output([str(read_config), str(folder / 'radv.blob')]))
    body = (folder / 'radv.blob').read_bytes()[cfg['offset']:cfg['offset'] + cfg['bytes']]
    if len(body) != cfg['bytes'] or not body:
        raise RuntimeError(f'{folder.name}: invalid body slice')
    (folder / 'body.bin').write_bytes(body)
    return cfg


def package_elf(folder: Path, note_bytes: bytes, assembly: str, spv: Path,
                config: dict, threads: list[int] | None, wave: int, nul_sep: bool,
                user_data_limit: int | None = None) -> Path:
    sz, = struct.unpack_from('<I', note_bytes, 4)
    meta = msgpack.unpackb(note_bytes[20:20 + sz], strict_map_key=False)
    pipe, = meta['amdpal.pipelines']
    if user_data_limit is not None:
        pipe['.user_data_limit'] = max(pipe.get('.user_data_limit', 0), user_data_limit)
    cs = pipe['.hardware_stages']['.cs']
    if threads is not None:
        cs['.threadgroup_dimensions'] = list(threads)
        cs['.orig_threadgroup_dimensions'] = list(threads)
        cs['.wavefront_size'] = wave
    cs.update({
        '.sgpr_count': config['sgpr'],
        '.vgpr_count': config['vgpr'],
        '.vgpr_count_max': config['vgpr'],
        '.lds_size': config['lds'],
        '.mem_ordered': bool(config['ordered']),
        '.wgp_mode': bool(config['wgp']),
    })
    pre = assembly.split('_amdgpu_cs_main:')[1].split('.incbin')[0].strip().splitlines()
    pipe.pop('.internal_pipeline_hash', None)
    sep = b'\0' if nul_sep else b''

    def uid(tag: bytes, data: bytes) -> list[int]:
        h = hashlib.sha256(tag + sep + data).digest()
        return list(struct.unpack('<QQ', h[:16]))

    pipe['.shaders']['.compute']['.api_shader_hash'] = uid(b'public-inline', spv.read_bytes())
    body = (folder / 'body.bin').read_bytes()
    pipe['.internal_pipeline_hash'] = uid(
        b'public-inline-pal',
        msgpack.packb(meta) + ';'.join(pre).encode() + body,
    )
    packed = msgpack.packb(meta, use_bin_type=True)
    (folder / 'pal.note').write_bytes(
        struct.pack('<III', 7, len(packed), 32) + b'AMDGPU\0\0' + packed + bytes(-len(packed) % 4)
    )
    (folder / 'entry.s').write_text(assembly, encoding='utf-8')
    clang = shutil.which('clang') or shutil.which('clang-22')
    if not clang:
        raise RuntimeError('clang not found in PATH')
    subprocess.run(
        [clang, '-target', 'amdgcn-amd-amdpal', '-mcpu=gfx1201',
         '-x', 'assembler', '-c', 'entry.s', '-o', 'public.elf'],
        cwd=folder, check=True,
    )
    return folder / 'public.elf'


def build_all(out_dir: Path, mesa_base: Path, icd_783: Path, icd_758: Path,
              exporter: Path | None, write_elf: bool, verify: bool) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    if exporter is None:
        exporter = build_exporter(out_dir)
    read_config = mesa_base / 'build-dedicated-network/tools/read-config'
    drm_shim = mesa_base / 'install/lib/libamdgpu_noop_drm_shim.so'

    note_783 = extract_pal_note(ELF_DIR / 'feature-pair.elf')
    note_758 = extract_pal_note(ELF_DIR / 'tail-pair.elf')

    # 783 root signature: s2=set0, s3=set1, s4=set2, s5=set3, s6=set4, s7=set5, s8=spill (b6 at +40 B)
    tables_783 = ['000033333', '2', '2', '2', '2', '111111112', '4']
    tables_758 = ['0', '00', '3', '2', '3', '0000', '24', '2']
    tables_758_hudless = ['0', '00', '3', '2', '5', '0000', '24', '2']
    tail_defs = [
        '-DCACHE_COLUMNS=16', '-DTILE_HEIGHT=8', '-DCOLUMN_LOAD=1',
        '-DBLEND_SHIFT=1', '-DPADDED_READS=1', '-DINTERIOR_TILES=1',
    ]

    targets = [
        dict(
            name='motion-map-noedge',
            source=KERNELS / 'motion_map_noedge.comp',
            defs=['-DINVERTED=1'],
            push=204,
            tables=tables_783,
            wave=32,
            threads=[16, 16, 1],
            note=note_783,
            icd=icd_783,
            prologue='s_mov_b32 s3, s5\ns_mov_b32 s4, s6\ns_add_u32 s5, s8, 40\ns_wait_alu 0',
            round_lds=True,
            force_cu=True,
            nul_sep=False,
        ),
        dict(
            name='motion-map-noedge-forward',
            source=KERNELS / 'motion_map_noedge.comp',
            defs=['-DINVERTED=0'],
            push=204,
            tables=tables_783,
            wave=32,
            threads=[16, 16, 1],
            note=note_783,
            icd=icd_783,
            prologue='s_mov_b32 s3, s5\ns_mov_b32 s4, s6\ns_add_u32 s5, s8, 40\ns_wait_alu 0',
            round_lds=True,
            force_cu=True,
            nul_sep=False,
        ),
        dict(
            name='motion-map-noedge-jitter',
            source=KERNELS / 'motion_map_noedge.comp',
            defs=['-DINVERTED=1', '-DJITTERED=1'],
            push=204,
            tables=tables_783,
            wave=32,
            threads=[16, 16, 1],
            note=note_783,
            icd=icd_783,
            prologue='s_mov_b32 s3, s5\ns_mov_b32 s4, s6\ns_add_u32 s5, s8, 40\ns_wait_alu 0',
            round_lds=True,
            force_cu=True,
            nul_sep=False,
        ),
        dict(
            name='stem-map-whole',
            source=KERNELS / 'stem_map_whole.comp',
            defs=['-DUSE_PQ=0'],
            push=204,
            tables=tables_783,
            wave=64,
            threads=[8, 16, 1],
            note=note_783,
            icd=icd_783,
            prologue='s_mov_b32 s6, s7\ns_add_u32 s7, s8, 40\ns_wait_alu 0',
            round_lds=True,
            force_cu=True,
            nul_sep=False,
        ),
        dict(
            name='stem-map-whole-pq',
            source=KERNELS / 'stem_map_whole.comp',
            defs=['-DUSE_PQ=1'],
            push=204,
            tables=tables_783,
            wave=64,
            threads=[8, 16, 1],
            note=note_783,
            icd=icd_783,
            prologue='s_mov_b32 s6, s7\ns_add_u32 s7, s8, 40\ns_wait_alu 0',
            round_lds=True,
            force_cu=True,
            nul_sep=False,
        ),
        dict(
            name='stem-map-whole-jitter',
            source=KERNELS / 'stem_map_whole.comp',
            defs=['-DUSE_PQ=0', '-DJITTERED=1'],
            push=204,
            tables=tables_783,
            wave=64,
            threads=[8, 16, 1],
            note=note_783,
            icd=icd_783,
            prologue='s_mov_b32 s6, s7\ns_add_u32 s7, s8, 40\ns_wait_alu 0',
            round_lds=True,
            force_cu=True,
            nul_sep=False,
        ),
        dict(
            name='stem-map-whole-pq-jitter',
            source=KERNELS / 'stem_map_whole.comp',
            defs=['-DUSE_PQ=1', '-DJITTERED=1'],
            push=204,
            tables=tables_783,
            wave=64,
            threads=[8, 16, 1],
            note=note_783,
            icd=icd_783,
            prologue='s_mov_b32 s6, s7\ns_add_u32 s7, s8, 40\ns_wait_alu 0',
            round_lds=True,
            force_cu=True,
            nul_sep=False,
        ),
        dict(
            name='tail-map',
            source=KERNELS / 'tail_compose_map.comp',
            defs=tail_defs,
            push=192,
            tables=tables_758,
            wave=32,
            threads=None,
            note=note_758,
            icd=icd_758,
            prologue=None,
            round_lds=False,
            force_cu=False,
            nul_sep=True,
            user_data_limit=46,
        ),
        dict(
            name='tail-map-hudless',
            source=KERNELS / 'tail_compose_map.comp',
            defs=tail_defs + ['-DHUDLESS=1'],
            push=192,
            tables=tables_758_hudless,
            wave=32,
            threads=None,
            note=note_758,
            icd=icd_758,
            prologue=None,
            round_lds=False,
            force_cu=False,
            nul_sep=True,
            user_data_limit=48,
        ),
        dict(
            name='tail-map-scrgb',
            source=KERNELS / 'tail_compose_map.comp',
            defs=tail_defs + ['-DTO_SCRGB=1'],
            push=192,
            tables=tables_758,
            wave=32,
            threads=None,
            note=note_758,
            icd=icd_758,
            prologue=None,
            round_lds=False,
            force_cu=False,
            nul_sep=True,
            user_data_limit=46,
        ),
        dict(
            name='tail-map-hudless-scrgb',
            source=KERNELS / 'tail_compose_map.comp',
            defs=tail_defs + ['-DHUDLESS=1', '-DTO_SCRGB=1'],
            push=192,
            tables=tables_758_hudless,
            wave=32,
            threads=None,
            note=note_758,
            icd=icd_758,
            prologue=None,
            round_lds=False,
            force_cu=False,
            nul_sep=True,
            user_data_limit=48,
        ),
        dict(
            name='tail-map-still',
            source=KERNELS / 'tail_compose_map_still.comp',
            defs=tail_defs,
            push=192,
            tables=tables_758,
            wave=32,
            threads=None,
            note=note_758,
            icd=icd_758,
            prologue=None,
            round_lds=False,
            force_cu=False,
            nul_sep=True,
            user_data_limit=50,
        ),
        dict(
            name='tail-map-still-scrgb',
            source=KERNELS / 'tail_compose_map_still.comp',
            defs=tail_defs + ['-DTO_SCRGB=1'],
            push=192,
            tables=tables_758,
            wave=32,
            threads=None,
            note=note_758,
            icd=icd_758,
            prologue=None,
            round_lds=False,
            force_cu=False,
            nul_sep=True,
            user_data_limit=50,
        ),
        dict(
            name='centre-blend',
            source=KERNELS / 'centre_blend.comp',
            defs=[],
            push=192,
            tables=tables_758,
            wave=32,
            threads=[64, 1, 1],
            note=note_758,
            icd=icd_758,
            prologue=None,
            round_lds=True,
            force_cu=False,
            nul_sep=True,
            user_data_limit=46,
        ),
        dict(
            name='still-ui-grown',
            source=KERNELS / 'still_ui_grown.comp',
            defs=[],
            push=32,
            tables=tables_758,
            wave=32,
            threads=[64, 1, 1],
            note=note_758,
            icd=icd_758,
            prologue='s_mov_b32 s11, s1\ns_load_b256 s[0:7], s[10:11], 0x30\ns_wait_kmcnt 0',
            round_lds=True,
            force_cu=False,
            nul_sep=True,
            user_data_limit=20,
        ),
        dict(
            name='still-ui-detect',
            source=KERNELS / 'still_ui_detect.comp',
            defs=[],
            push=204,
            tables=tables_783,
            wave=64,
            threads=[8, 8, 1],
            note=note_783,
            icd=icd_783,
            prologue='s_mov_b32 s2, s3\ns_mov_b32 s3, s4\ns_mov_b32 s4, s5\ns_add_u32 s5, s8, 40\ns_wait_alu 0',
            round_lds=True,
            force_cu=True,
            nul_sep=False,
        ),
        dict(
            name='panels-detect',
            source=KERNELS / 'panels_detect.comp',
            defs=[],
            push=204,
            tables=tables_783,
            wave=64,
            threads=[8, 8, 1],
            note=note_783,
            icd=icd_783,
            prologue='s_mov_b32 s2, s3\ns_mov_b32 s3, s4\ns_mov_b32 s4, s5\ns_add_u32 s5, s8, 40\ns_wait_alu 0',
            round_lds=True,
            force_cu=True,
            nul_sep=False,
        ),
        dict(
            name='still-ui-known',
            source=KERNELS / 'still_ui_known.comp',
            defs=[],
            push=32,
            tables=tables_758,
            wave=32,
            threads=[64, 1, 1],
            note=note_758,
            icd=icd_758,
            prologue='s_mov_b32 s11, s1\ns_load_b256 s[0:7], s[10:11], 0x30\ns_wait_kmcnt 0',
            round_lds=True,
            force_cu=False,
            nul_sep=True,
            user_data_limit=20,
        ),
        dict(
            name='panels-found',
            source=KERNELS / 'panels_found.comp',
            defs=[],
            push=32,
            tables=tables_758,
            wave=32,
            threads=[64, 1, 1],
            note=note_758,
            icd=icd_758,
            prologue='s_mov_b32 s11, s1\ns_load_b256 s[0:7], s[10:11], 0x30\ns_wait_kmcnt 0',
            round_lds=True,
            force_cu=False,
            nul_sep=True,
            user_data_limit=20,
        ),
    ]

    mismatches = []
    for t in targets:
        folder = out_dir / t['name']
        if folder.exists():
            shutil.rmtree(folder)
        folder.mkdir(parents=True)
        spv = compile_glsl(folder, t['source'], t['defs'])
        cfg = compile_aco_body(
            folder, spv, exporter, read_config, drm_shim, t['icd'],
            t['push'], t['tables'], t['wave'],
        )
        if t['round_lds'] and cfg.get('lds', 0) > 0:
            cfg['lds'] = ((cfg['lds'] + 511) // 512) * 512
        if t['force_cu']:
            cfg['wgp'] = 0
        asm = ENTRY_ASM
        if t['prologue']:
            asm = asm.replace('.incbin "body.bin"', f"{t['prologue']}\n.incbin \"body.bin\"")
        elf = package_elf(
            folder, t['note'], asm, spv, cfg,
            t['threads'], t['wave'], t['nul_sep'],
            t.get('user_data_limit'),
        )
        built_hash = sha256(elf.read_bytes())
        shipped = ELF_DIR / f"{t['name']}.elf"
        if write_elf:
            shutil.copyfile(elf, shipped)
        shipped_hash = sha256(shipped.read_bytes()) if shipped.exists() else None
        status = 'MATCH' if built_hash == shipped_hash else 'DIFF'
        print(
            f"{t['name']:20s} wave{t['wave']} vgpr={cfg['vgpr']:3d} lds={cfg['lds']:4d} "
            f"bytes={cfg['bytes']:5d} sha256={built_hash[:16]} [{status}]",
            flush=True,
        )
        if verify and built_hash != shipped_hash:
            mismatches.append((t['name'], built_hash, shipped_hash))

    if mismatches:
        details = '\n'.join(f'  {n}: built={b} shipped={s}' for n, b, s in mismatches)
        raise SystemExit(f'ELF verification failed:\n{details}')


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--mesa-base', type=Path, default=DEFAULT_BASE,
                        help='Offline Mesa 26.3.1 install root (default: /opt/xefg/26.3.1)')
    parser.add_argument('--fixtures', type=Path, default=ROOT / 'obj/gfx12/fixtures',
                        help='Optional rdna4 v2 fixtures dir (supplies obj/r238/driver/libvulkan_radeon.so for tail-map)')
    parser.add_argument('--icd', type=Path, default=None,
                        help='RADV Vulkan ICD JSON for 783 shaders (default: <mesa-base>/build-dedicated-network/tools/icd.json)')
    parser.add_argument('--tail-icd', type=Path, default=None,
                        help='Optional RADV ICD JSON for tail-map (default: generated from --fixtures r238 driver if present, else --mesa-base libvulkan_radeon.so)')
    parser.add_argument('--exporter', type=Path, default=None,
                        help='Prebuilt RADV binary exporter executable (built automatically if omitted)')
    parser.add_argument('--out', type=Path, default=ROOT / 'obj/gfx12/motion-map-build',
                        help='Output working directory')
    parser.add_argument('--write', action='store_true',
                        help='Overwrite experiments/native-aco/elf/*.elf with built ELFs')
    parser.add_argument('--no-verify', action='store_true',
                        help='Skip byte-for-byte SHA-256 verification against shipped ELFs')
    args = parser.parse_args()

    out_dir = args.out.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    mesa_base = args.mesa_base.resolve()
    icd_783 = (args.icd or (mesa_base / 'build-dedicated-network/tools/icd.json')).resolve()

    if args.tail_icd:
        icd_758 = args.tail_icd.resolve()
    else:
        r238_so = args.fixtures.resolve() / 'obj/r238/driver/libvulkan_radeon.so'
        tail_so = r238_so if r238_so.exists() else (mesa_base / 'install/lib/libvulkan_radeon.so')
        icd_758 = out_dir / 'tail-icd.json'
        icd_758.write_text(json.dumps({
            'file_format_version': '1.0.1',
            'ICD': {
                'api_version': '1.4.363',
                'library_arch': '64',
                'library_path': str(tail_so),
            },
        }), encoding='utf-8')

    build_all(
        out_dir,
        mesa_base,
        icd_783,
        icd_758,
        args.exporter.resolve() if args.exporter else None,
        args.write,
        not args.no_verify,
    )


if __name__ == '__main__':
    main()
