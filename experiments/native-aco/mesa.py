"""Isolated Mesa compiler and gfx1201 export tools (shared PAL infrastructure)."""
import hashlib
import json
import os
import re
import shlex
import subprocess
from pathlib import Path


HERE = Path(__file__).resolve().parent
LIB = "src/amd/vulkan/libvulkan_radeon.so"
CC, CXX = "/usr/bin/gcc-15", "/usr/bin/g++-15"


def checked(*cmd, cwd=None, **options):
    return subprocess.run(cmd, cwd=cwd, check=True, **options)


def change(code, old, new):
    if code.count(old) != 1:
        raise ValueError("unexpected Mesa or fixture source near " + old)
    return code.replace(old, new)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def compiler(src, build, out, toolkit):
    if not (build / "compile_commands.json").exists():
        checked(
            "meson",
            "setup",
            build,
            src,
            "--buildtype=release",
            "-Dvulkan-drivers=amd",
            "-Dgallium-drivers=",
            "-Dplatforms=",
            "-Dglx=disabled",
            "-Degl=disabled",
            "-Dgbm=disabled",
            "-Dopengl=false",
            "-Dllvm=disabled",
            "-Damd-use-llvm=false",
            "-Dvideo-codecs=",
            "-Dbuild-tests=false",
            "-Dtools=drm-shim",
            env=dict(os.environ, CC=CC, CXX=CXX),
        )
    checked("ninja", "-C", build, "-j12", LIB)
    db = json.loads((build / "compile_commands.json").read_text())
    link = shlex.split(
        subprocess.check_output(
            ["ninja", "-t", "commands", LIB], cwd=build, text=True
        ).splitlines()[-1]
    )
    if link[:3] != [CXX, "-o", LIB]:
        raise ValueError("unexpected Mesa link compiler")
    link[2] = str(out / "pool-radv.so")

    def compile_c(original, source, target, link_object=False):
        (row,) = [r for r in db if (build / r["file"]).resolve() == original]
        args = shlex.split(row["command"])
        if args[0] != CC:
            raise ValueError("unexpected Mesa C compiler")
        obj = args[args.index("-o") + 1]
        args = args[: args.index("-o")]
        for flag in ("-MQ", "-MF", "-MT"):
            if flag in args:
                idx = args.index(flag)
                del args[idx : idx + 2]
        args = [a for a in args if a not in ("-MD", "-MMD")]
        checked(
            *args,
            "-I" + str(original.parent),
            *(["-c"] if link_object else []),
            source,
            "-o",
            target,
            cwd=build,
        )
        if link_object:
            link[link.index(obj)] = str(target)

    vk = src / "src/amd/vulkan"
    for name in (
        "radv_shader_args.c",
        "nir/radv_nir_lower_descriptors.c",
        "radv_pipeline.c",
    ):
        original = vk / name
        s = original.read_text()
        if name.startswith("nir"):
            s = change(
                s,
                "nir_imm_int(b, state->address32_hi)",
                "get_scalar_arg(b, 1, state->args->descriptors[15])",
            )
        elif name == "radv_pipeline.c":
            s = change(
                s,
                "if (compiler_info->key.mitigate_smem_with_null_prt)",
                "if (stage->stage != MESA_SHADER_COMPUTE && compiler_info->key.mitigate_smem_with_null_prt)",
            )
        else:
            s = change(
                s,
                "if (!info->inline_push_constant_mask)",
                "if (info->stage == MESA_SHADER_COMPUTE || !info->inline_push_constant_mask)",
            )
            s = change(
                s,
                "uint32_t mask = info->desc_set_used_mask;",
                """
            ac_add_arg(&state->args->ac, AC_ARG_SGPR, 1, AC_ARG_VALUE, NULL);
            ac_add_arg(&state->args->ac, AC_ARG_SGPR, 1, AC_ARG_VALUE, &state->args->descriptors[15]);
            state->args->num_user_sgprs += 2;
            uint32_t mask = info->desc_set_used_mask;""",
            )
        patched = out / original.name
        patched.write_text(s)
        compile_c(original, patched, patched.with_suffix(".o"), True)
    checked(*link, cwd=build)
    header = json.loads(
        (src.parent / "install/share/vulkan/icd.d/radeon_icd.x86_64.json").read_text()
    )
    header["ICD"]["library_path"] = str(out / "pool-radv.so")
    (out / "icd.json").write_text(json.dumps(header))
    code = (toolkit / "compile.c").read_text()
    code = change(
        code,
        "ep.pNext=&bf;",
        """VkPhysicalDeviceCooperativeMatrixFeaturesKHR mat={
        .sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR,
        .pNext=&bf,.cooperativeMatrix=VK_TRUE}; ep.pNext=&mat;""",
    )
    code = change(
        code,
        "VK_KHR_MAINTENANCE_5_EXTENSION_NAME,",
        "VK_KHR_MAINTENANCE_5_EXTENSION_NAME,VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME,",
    )
    (out / "export.c").write_text(code)
    checked(
        CC,
        "-O2",
        "-DXEFG_EXPORT_BINARY",
        out / "export.c",
        "-lvulkan",
        "-o",
        out / "export",
    )
    compile_c(
        vk / "radv_pipeline_cache.c",
        toolkit / "profile/hot_config.c",
        out / "read-config",
    )



if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser()
    parser.add_argument("toolkit",type=Path)
    parser.add_argument("--base",type=Path,default=Path("/opt/xefg/26.3.1"))
    parser.add_argument("--build-dir",type=Path)
    args = parser.parse_args()
    build = args.build_dir or args.base/"build-dedicated-network"
    native = build/"tools"
    native.mkdir(parents=True,exist_ok=True)
    compiler(args.base/"mesa-26.3.1",build,native,args.toolkit)
