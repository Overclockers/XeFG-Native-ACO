"""Build one isolated experimental DLL. Never change the shipping resource directory."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[3]
OUT = ROOT/'obj/gfx12'
DLL = 'dlssg_to_xefg_intel_is_better.dll'
ELF = {540:'flow-cells', 645:'column-window-0', 734:'sdk-7456', 745:'feature-jitter-sdk-rounding',
       758:'tail-compose', 759:'tail-compose-1440', 783:'feature-wide-fullframe'}


def digest(file):
    return hashlib.sha256(file.read_bytes()).hexdigest()


def build(name, variants, sdk, msbuild, probe=False):
    if not name.isalnum():
        raise ValueError(name)
    build_dir = OUT/name
    source = build_dir/'srcroot'
    source.mkdir(parents=True, exist_ok=False)
    for filename in ('dlssg-to-xefg.sln','dlssg-to-xefg.vcxproj'):
        shutil.copyfile(ROOT/filename, source/filename)
    shutil.copytree(ROOT/'src', source/'src')
    aco = Path('experiments/native-aco')
    shutil.copytree(ROOT/aco, source/aco, ignore=shutil.ignore_patterns('results','__pycache__'))
    replaced = {}
    for variant in variants:
        if not variant or Path(variant).name != variant or variant == '..':
            raise ValueError(variant)
        image = OUT/'images'/variant
        info = json.loads((image/'manifest.json').read_bytes())
        rid = info['id']
        src = image/'public.elf'
        if info['variant'] != variant or digest(src) != info['sha256'] or rid in replaced:
            raise ValueError(variant)
        if variant=='540-cache':
            import flow_trial
            flow_trial.overlay(source)
        shutil.copyfile(src, source/aco/'elf'/(ELF[rid]+'.elf'))
        replaced[rid] = info
    flags = ['/I'+str(ROOT/'third_party'/s) for s in ['Vulkan-Headers/include','dxil-spirv']]
    if probe:
        flags.append('/DXEFG_LAYER_PROBE')
    cmd = [msbuild, 'dlssg-to-xefg.sln', '-m:4', '-nologo','-p:Configuration=Release',
           '-p:Platform=x64','-p:SkipDxilSpirv=true', '-p:AcoSdkInclude='+str(sdk.resolve()),
           '-p:DxilSpirvBuild='+str(ROOT/'obj/dxil-spirv'),
           '-p:IntDir='+(build_dir/'obj').as_posix()+'/',
           '-p:OutDir='+(build_dir/'bin').as_posix()+'/']
    with (build_dir/'msbuild.log').open('wb') as log:
        subprocess.run(cmd, cwd=source, env=dict(os.environ,CL=' '.join(flags)), stdout=log,
                       stderr=subprocess.STDOUT, check=True)
    info = dict(plugin=digest(build_dir/'bin'/DLL), probe=probe, variants=replaced,
                revision=subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip())
    (build_dir/'build.json').write_text(json.dumps(info, indent=2))
    print(name, info['plugin'])


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('name')
    p.add_argument('variants', nargs='*')
    p.add_argument('--sdk',type=Path,required=True)
    p.add_argument('--msbuild',default='MSBuild.exe')
    p.add_argument('--probe',action='store_true')
    build(**vars(p.parse_args()))
