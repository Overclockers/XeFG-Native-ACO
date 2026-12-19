"""Compile Network port shaders with the isolated Mesa build produced by build.py."""
import argparse
import json
import os
import re
import shutil
import struct
import subprocess
from pathlib import Path

import msgpack
from mesa import CC, HERE, change, checked, sha

# Raw buffers live in a contiguous array of eight SSBO descriptors. Four independent
# tables point at the SDK's native SRVs and UAV. Types 0, 2, 3 are defined in compile.c.
LAYOUT = """
    if (count != 4) return 5;
    VkDescriptorSetLayout sets[5];
    unsigned set_count = 5;
    VkDescriptorSetLayoutBinding raw[8];
    for (unsigned i = 0; i < 8; ++i)
        raw[i] = (VkDescriptorSetLayoutBinding){i, types[0], 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    for (unsigned i = 0; i < set_count; ++i) {
        VkDescriptorSetLayoutCreateInfo sc = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = i ? 1 : 8, .pBindings = i ? &bs[i-1] : raw};
        VK(vkCreateDescriptorSetLayout(dev, &sc, NULL, &sets[i]));
    }
"""


def exporter(native, out):
    code = (native / "export.c").read_text()
    start = code.index("    VkDescriptorSetLayout sets[3];")
    end = code.index("    unsigned push=", start)
    (out / "export.c").write_text(change(code, code[start:end], LAYOUT))
    checked(CC, "-O2", "-DXEFG_EXPORT_BINARY", out/"export.c", "-lvulkan", "-o", out/"export")


def entry_point(sets, push):
    # Preserve the root tables before moving them to the compact RADV SGPR sequence.
    ops = ["s_mov_b64 s[8:9], s[2:3]", "s_mov_b64 s[10:11], s[4:5]",
           "s_mov_b32 s12, s6", "s_getpc_b64 s[0:1]", "s_wait_alu 0",
           "s_sext_i32_i16 s1, s1"]
    for reg, table in enumerate(sets, 2):
        ops.append(f"s_mov_b32 s{reg}, s{7+table}" if table else f"s_add_u32 s{reg}, s12, 80")
    if push:
        ops.append(f"s_add_u32 s{2+len(sets)}, s12, 16")
    ops.append("s_wait_alu 0")
    return "\n".join(ops)


def package(native, out, name, sets, types, dims, push, base, source, defines=()):
    directory = out/name
    directory.mkdir(exist_ok=True)
    spv = directory/"shader.spv"
    checked("glslangValidator","-V","--target-env","vulkan1.3","-Os",
            "-I"+str(HERE/"kernels"),*defines,source,"-o",spv)
    checked("spirv-val", "--target-env", "vulkan1.3", spv)
    env = dict(os.environ, VK_DRIVER_FILES=str(native/"icd.json"), AMDGPU_GPU_ID="gfx1201",
               LD_PRELOAD=str(base/"install/lib/libamdgpu_noop_drm_shim.so"),
               MESA_SHADER_CACHE_DISABLE="true", RADV_DEBUG="shaders")
    with (directory/"stats").open("w") as stats, (directory/"ir").open("w") as ir:
        checked(out/"export", spv, str(push), "32", *[f"0:{t}" for t in types],
                cwd=directory, env=env, stdout=stats, stderr=ir)
    ir = (directory/"ir").read_text()
    stats = (directory/"stats").read_text()
    entry, = [l for l in ir.splitlines() if " = p_startpgm" in l]
    regs = list(map(int, re.findall(r":s\[(\d+)\]", entry)))
    used = 2 + len(sets) + bool(push)
    if regs == list(range(used+1)):
        extra = re.search(r"%(\d+):s\[" + str(used) + r"\]", entry)[1]
        if re.search("%" + extra + r":s\[", ir.replace(entry, "")):
            raise ValueError("kernel uses TG_SIZE")
    elif regs != list(range(used)):
        raise ValueError(entry)
    cfg = json.loads(subprocess.check_output([native/"read-config", directory/"radv.blob"]))
    body = (directory/"radv.blob").read_bytes()[cfg["offset"]:cfg["offset"]+cfg["bytes"]]
    (directory/"body.bin").write_bytes(body)
    note = (HERE/"network-root.note").read_bytes()
    metadata = msgpack.unpackb(note[20:20+struct.unpack_from("<I", note, 4)[0]], strict_map_key=False)
    pipeline, = metadata["amdpal.pipelines"]
    hw = pipeline[".hardware_stages"][".cs"]
    if hw[".user_data_reg_map"][2:7] != [52,53,54,55,0x10000002]:
        raise ValueError("unexpected spill or descriptor table mapping")
    lds = int(re.search(r"^stat:LDS size=(\d+)$", stats, re.M)[1])
    if any(int(re.search("^stat:"+k+r"=(\d+)$", stats, re.M)[1]) for k in ("Scratch size", "Spilled SGPRs", "Spilled VGPRs")):
        raise ValueError("kernel requires scratch")
    hw.update({".wavefront_size":32, ".vgpr_count":cfg["vgpr"], ".vgpr_count_max":cfg["vgpr"],
               ".sgpr_count":max(13,cfg["sgpr"]), ".lds_size":lds, ".float_mode":cfg["float_mode"],
               ".mem_ordered":bool(cfg["ordered"]), ".wgp_mode":bool(cfg["wgp"]),
               ".orig_threadgroup_dimensions":dims, ".threadgroup_dimensions":dims})
    hw.pop(".checksum_value", None)
    pipeline[".compute_registers"][".tidig_comp_cnt"] = 2 if dims[2]>1 else int(dims[1]>1)
    asm = """.text
.p2align 8
.globl _amdgpu_cs_main
.type _amdgpu_cs_main,@function
_amdgpu_cs_main:
""" + entry_point(sets, push) + """
.incbin "body.bin"
.size _amdgpu_cs_main, .-_amdgpu_cs_main
.fill 64,4,0xbf9f0000
.section .note,"",@note
.p2align 2
.incbin "packed.note"
"""
    def ident(data):
        return list(struct.unpack("<QQ", bytes.fromhex(sha(data))[:16]))
    pipeline[".shaders"][".compute"][".api_shader_hash"] = ident(spv.read_bytes())
    pipeline[".internal_pipeline_hash"] = ident(body+asm.encode()+note)
    packed = msgpack.packb(metadata, use_bin_type=True)
    (directory/"packed.note").write_bytes(struct.pack("<III",7,len(packed),32)+b"AMDGPU\0\0"+packed+bytes(-len(packed)%4))
    (directory/"entry.s").write_text(asm)
    elf = directory/(name+".elf")
    checked("/usr/bin/clang-22", "-target", "amdgcn-amd-amdpal", "-mcpu=gfx1201",
            "-c", "entry.s", "-o", elf, cwd=directory)
    manifest = dict(target="gfx1201",mesa="26.3.1",wave=32,threads=dims,lds=lds,vgprs=cfg["vgpr"],
                    sgprs=cfg["sgpr"],entry=entry,sets=sets,elf=sha(elf.read_bytes()),spv=sha(spv.read_bytes()),
                    body=sha(body),compiler=sha((native/"pool-radv.so").read_bytes()))
    (directory/(name+"-manifest.json")).write_text(json.dumps(manifest, indent=2)+"\n")
    return elf
