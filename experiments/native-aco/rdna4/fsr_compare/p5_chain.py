"""Build and run a hidden swap chain with the same isolated runtime as the NGX test."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess

from build import HERE
from run import require

def probe(source, out, vcvars):
    out.mkdir(parents=True,exist_ok=False)
    for name in ('dxgi.dll','OptiScaler.ini','OptiScaler','D3D12'):
        if (source/name).is_dir():
            shutil.copytree(source/name,out/name,ignore=shutil.ignore_patterns('*.log','*.mesh'))
        else:
            shutil.copyfile(source/name,out/name)
    env=subprocess.check_output(['cmd.exe','/d','/c','call',str(vcvars),'>','nul','&&','set'])
    env={k.upper():v for line in env.decode('mbcs').splitlines() if '=' in line and not line.startswith('=')
         for k,v in [line.split('=',1)]}
    subprocess.run([shutil.which('cl',path=env['PATH']),'/nologo','/std:c++20','/EHsc','/O2',
                    HERE/'p5_chain.cpp',HERE/'agility.cpp','/Fe:p5.exe','/link',
                    'd3d12.lib','dxgi.lib','user32.lib'],env=env,cwd=out,check=True)
    with (out/'host.log').open('wb') as log:
        subprocess.run([out/'p5.exe'],cwd=out,stdout=log,stderr=subprocess.STDOUT,timeout=35,check=True)
    proxy=(out/'OptiScaler.log').read_text(errors='replace')
    require('Flip meter swapchain created' in proxy and 'Flip meter caps:' in proxy
            and 'P5 chain OK' in (out/'host.log').read_text(),'missing proxy or driver, inspect OptiScaler.log')
    print('OptiScaler Flip Meter chain OK')

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('source',type=Path)
    p.add_argument('out',type=Path)
    p.add_argument('--vcvars',type=Path,default=Path('G:/Environment/VS2026/VC/Auxiliary/Build/vcvars64.bat'))
    a=p.parse_args()
    probe(a.source.resolve(),a.out.resolve(),a.vcvars)
