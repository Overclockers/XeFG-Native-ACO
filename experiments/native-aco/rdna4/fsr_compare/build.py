"""Build the two offline hosts with identical Street shaders and Agility runtime."""
from pathlib import Path
import argparse
import hashlib
import json
import os
import shutil
import subprocess

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
REPLAY = HERE.parents[1] / 'rdna3/replay'
GFX = ROOT / 'obj/rdna4-v2/obj/gfx12'
DLL = 'dlssg_to_xefg_intel_is_better.dll'


def sha(p):
    with p.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def fusion_shaders(call, out):
    # Use this project's actual padded XeFG projection on the reversed-Z fixture.
    # Change only register numbers and the depth convention, in the build directory.
    path = ROOT/'src/shaders/XeFGSplatPadded.hlsl'
    text = path.read_text()
    for old,new in [('register(t0)','register(t3)'), ('register(t1)','register(t4)'),
                    ('register(u0)','register(u1)'), ('(1.0 - depth)','depth')]:
        if text.count(old)!=1:
            raise ValueError(f'Check XeFG projection source: {old}')
        text = text.replace(old,new)
    (out/'project.hlsl').write_text(text)
    def compile_shader(path,entry,name,dual=0):
        call(['fxc','/nologo','/Ges','/O3','/D',f'DUAL_MID={dual}','/T','cs_5_0','/E',entry,
              '/Fh',name+'.h','/Vn',name,path])
    call(['dxc','-T','cs_6_0','-E','main','-O3','-Fh','fusion_project.h','-Vn',
          'fusion_project',out/'project.hlsl'])
    compile_shader(HERE/'fusion.hlsl','clearField','fusion_clear')
    for dual in (0,1):
        compile_shader(HERE/'fusion.hlsl','main',f'compose{dual}',dual)
    (out/'fusion_cs.h').write_text('#if DUAL_MID\n#include "compose1.h"\n#define fusion_cs compose1\n'
                                   '#else\n#include "compose0.h"\n#define fusion_cs compose0\n#endif\n')


def build():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('out', type=Path)
    variant = parser.add_mutually_exclusive_group()
    variant.add_argument('--refine', action='store_true', help='Use depth-tested inverse motion search')
    variant.add_argument('--splat', action='store_true', help='Forward-project the current motion field')
    variant.add_argument('--fusion', action='store_true', help='XeFG padded projection and single/dual inference')
    variant.add_argument('--hybrid', action='store_true', help='FSR FG at 2x, add XeFG projection at 3x to 6x')
    variant.add_argument('--probe', action='store_true', help='Isolated FSR 4.0.2 resource validation')
    variant.add_argument('--fields', action='store_true', help='GPU reconstruction from FSR 4.0.2 fields')
    parser.add_argument('--flip-meter',action='store_true',help='Build the independent P4 display replay with the OptiScaler AMD extension header')
    parser.add_argument('--experiment',choices=['direct','batch','visibility','fused','edges','hud','guard','owned','clean'])
    parser.add_argument('--opti', type=Path, default=Path('F:/code/OptiScaler'))
    parser.add_argument('--vcvars', type=Path, default=Path('G:/Environment/VS2026/VC/Auxiliary/Build/vcvars64.bat'))
    parser.add_argument('--runtime', type=Path, default=GFX/'E96/confirm-u2')
    parser.add_argument('--plugin', type=Path, default=GFX/'E96F/bin'/DLL)
    args = parser.parse_args()
    if args.experiment and not args.fields:
        parser.error('--experiment requires --fields')
    if args.flip_meter and not args.fields:
        parser.error('--flip-meter requires --fields')
    extra=['FIELD_DIRECT=1'] if args.experiment and args.experiment!='clean' else []
    if args.experiment in ('batch','visibility','fused','edges','hud','clean'):
        extra.append('FIELD_'+args.experiment.upper()+'=1')
    if args.experiment=='guard':
        extra.extend(['FIELD_EDGES=1','FIELD_HUD=1'])
    if args.experiment=='owned':
        extra.extend(['FIELD_FUSED=1','FIELD_OWNED=1'])
    standalone=args.hybrid or args.probe or args.fields
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    sdk = args.opti.resolve()/'external/FidelityFX-SDK-v2/Kits/FidelityFX'
    env = os.environ.copy()
    if not shutil.which('cl'):
        res = subprocess.check_output(['cmd.exe', '/d', '/c', 'call', str(args.vcvars), '>', 'nul', '&&', 'set'])
        env = {k.upper(): v for k, v in (s.split('=', 1) for s in res.decode('mbcs').splitlines()
                                        if '=' in s and not s.startswith('='))}
    def call(cmd):
        cmd[0] = shutil.which(cmd[0], path=env['PATH']) or cmd[0]
        subprocess.run(cmd, cwd=out, env=env, check=True)

    pins = {name: h for h, name in (line.split() for line in (REPLAY/'runtime.sha256').read_text().splitlines())}
    files = {k: args.runtime/k for k in pins if k != 'master.dll'}
    if standalone:
        files = {'tokyo.mesh': args.runtime/'tokyo.mesh'}
    else:
        files[DLL] = args.plugin
    pins[DLL] = '255038607d8118c5ce7fe0189a4be6c65ef32eb26c73852e2d4c50b47fd77138'
    files['D3D12/D3D12Core.dll'] = args.opti/'external/directx_agility_sdk/lib/D3D12Core.dll'
    for k in ('loader', 'framegeneration'):
        name = f'amd_fidelityfx_{k}_dx12.dll'
        files[name] = sdk/'signedbin'/name
    if args.probe or args.fields:
        pins['amd_fidelityfx_framegeneration_dx12.dll']='e6843252f58b0341a0d80f6a20bc0d840643ee95bc48c22cac08745344577bb6'
    (out/'D3D12').mkdir()
    for k, original in files.items():
        shutil.copyfile(original, out/k)
        if k in pins and sha(out/k) != pins[k]:
            raise ValueError(f'Unexpected asset: {k}')
    for entry, target, name in [('meshVS','vs','mesh_vs'), ('meshPS','ps','mesh_ps'),
                                ('screenVS','vs','screen_vs'), ('postPS','ps','post_ps'), ('main','cs','traffic_cs')]:
        source = HERE.parent/'traffic.hlsl' if entry == 'main' else REPLAY/'street.hlsl'
        call(['fxc','/nologo','/Ges','/O3','/D','GFX1201_REPLAY=1','/T',target+'_5_0','/E',entry,
              '/Fh',name+'.h','/Vn',name,source])
    flags = [f'REFINE={int(args.refine)}',f'SPLAT={int(args.splat)}']
    for entry,name in [('main','anchor_cs')] + ([('clearField','clear_cs'),('project','project_cs')] if args.splat else []):
        call(['fxc','/nologo','/Ges','/O3','/D',flags[0],'/D',flags[1],'/T','cs_5_0','/E',entry,
              '/Fh',name+'.h','/Vn',name,HERE/'anchor.hlsl'])
    hosts = ('fsr','xe','dual') if args.fusion else ('fsr','xe')
    if standalone:
        hosts = ('fsr',)
    if args.probe or args.fields:
        from probe_codegen import generate
        generate(env['INCLUDE'],out)
    if args.fields:
        call(['fxc','/nologo','/Ges','/O3','/T','cs_5_0','/E','main',
              *['/D'+flag for flag in extra],'/Fh','field_cs.h','/Vn','field_cs',HERE/'field.hlsl'])
    if args.fusion or args.hybrid or args.probe:
        fusion_shaders(call,out)
    for name in hosts:
        call(['cl','/nologo','/D_WINDOWS','/DUNICODE','/D_UNICODE','/D_CRT_SECURE_NO_WARNINGS','/DGFX1201_REPLAY','/DMIDPOINT_REPLAY',
              *(['/DFSR4_COMPARE'] if name in ('fsr','dual') else []), *['/D'+f for f in flags],
              *(['/DFUSION_REPLAY'] if args.fusion or standalone else []),
              *(['/DHYBRID_REPLAY'] if standalone else []), '/DDUAL_MID='+str(int(name=='dual')),
              *(['/DMLFG_FIELDS'] if args.fields else []),
              *(['/DFIELDS_METER','/I',args.opti.resolve()/'OptiScaler/hooks'] if args.flip_meter else []),
              *['/D'+flag for flag in extra],
              *(['/DMLFG_PROBE'] if args.probe else []),
              '/O2','/EHsc','/std:c++20','/I.',
              '/I',sdk,'/I',ROOT/'src','/I',ROOT/'third_party/Vulkan-Headers/include',
              REPLAY/'host.cpp', HERE/'agility.cpp', '/Fe:'+name+'.exe','/link','d3d12.lib','dxgi.lib','bcrypt.lib','user32.lib','dxguid.lib'])
    kind=next((k for k in ('fields','probe','hybrid','fusion','splat','refine') if getattr(args,k)),'base')
    (out/'variant.txt').write_text(args.experiment or kind)
    names = [*files, *(name+'.exe' for name in hosts), 'variant.txt']
    if args.flip_meter:
        (out/'flip-meter.txt').write_text(sha(args.opti.resolve()/'OptiScaler/hooks/AmdExtFlipMeter.h'))
        names.append('flip-meter.txt')
    (out/'pins.json').write_text(json.dumps({k: sha(out/k) for k in names}, indent=2))


if __name__ == '__main__':
    build()
