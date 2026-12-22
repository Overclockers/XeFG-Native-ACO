"""Build the opt-in RDNA4 fields test DLL without modifying Release or any game."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
from build import ROOT,HERE,GFX,DLL,sha
from probe_codegen import generate


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('out',type=Path)
    p.add_argument('--p3',action='store_true',help='Enable validated HUD-less input and skip unused odd midpoints')
    p.add_argument('--sdk',type=Path,default=Path('F:/code/OptiScaler/external/FidelityFX-SDK-v2/Kits/FidelityFX'))
    p.add_argument('--vs',type=Path,default=Path('G:/Environment/VS2026'))
    p.add_argument('--aco',type=Path,default=GFX/'fixtures/sdk')
    args=p.parse_args()
    out=args.out.resolve()
    out.mkdir(parents=True,exist_ok=True)
    bat=args.vs/'VC/Auxiliary/Build/vcvars64.bat'
    res=subprocess.check_output(['cmd.exe','/d','/c','call',str(bat),'>','nul','&&','set'])
    env={k.upper():v for k,v in (s.split('=',1) for s in res.decode('mbcs').splitlines() if '=' in s and not s.startswith('='))}
    generate(env['INCLUDE'],out)
    for name in (['field_cs','field_clean_cs'] if args.p3 else ['field_cs']):
        subprocess.run([shutil.which('fxc',path=env['PATH']),'/nologo','/Ges','/O3','/T','cs_5_0','/E','main',
                        *(['/DFIELD_CLEAN=1'] if name=='field_clean_cs' else []),
                        '/Fh',name+'.h','/Vn',name,HERE/'field.hlsl'],cwd=out,env=env,check=True)
    cmd=[args.vs/'MSBuild/Current/Bin/amd64/MSBuild.exe','dlssg-to-xefg.sln','-m:4','-nologo',
         '-p:Configuration=Release','-p:Platform=x64','-p:SkipDxilSpirv=true',
         '-p:AcoSdkInclude='+str(args.aco.resolve()),'-p:DxilSpirvBuild='+str(ROOT/'obj/dxil-spirv'),
         '-p:IntDir='+(out/'obj').as_posix()+'/', '-p:OutDir='+(out/'bin').as_posix()+'/']
    env['CL']=f'/DFSR_FIELDS_PREVIEW /D_WINDOWS /I"{out}" /I"{args.sdk.resolve()}"'
    if args.p3:
        env['CL']+=' /DFSR_FIELDS_P3 /DFIELD_CLEAN=1'
    with (out/'build.log').open('wb') as log:
        subprocess.run(cmd,cwd=ROOT,env=env,stdout=log,stderr=subprocess.STDOUT,check=True)
    plugin=out/'bin'/DLL
    print(plugin,sha(plugin))


if __name__=='__main__':
    main()
