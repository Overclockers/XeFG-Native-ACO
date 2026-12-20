"""Run from the x64 VS developer prompt."""
from pathlib import Path
import argparse
import subprocess
from candidate import ROOT, OUT
from replay import REPLAY

HERE = Path(__file__).resolve().parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--out', type=Path, default=OUT/'host')
parser.add_argument('--dependencies',type=Path,default=ROOT)
parser.add_argument('--trace-queues',action='store_true',help='Separate diagnostic host, never for Release timing')
args=parser.parse_args()
output = args.out.resolve()
if args.trace_queues and output==OUT/'host':
    parser.error('Choose a distinct --out for the instrumented host')
output.mkdir(parents=True, exist_ok=True)
for entry, target, name in [('meshVS','vs_5_0','mesh_vs'),('meshPS','ps_5_0','mesh_ps'),
                            ('screenVS','vs_5_0','screen_vs'),('postPS','ps_5_0','post_ps'),
                            ('main','cs_5_0','traffic_cs')]:
    src = HERE/'traffic.hlsl' if entry=='main' else REPLAY/'street.hlsl'
    subprocess.run(['fxc','/nologo','/Ges','/O3','/D','GFX1201_REPLAY=1','/T',target,'/E',entry,
                    '/Fh',name+'.h','/Vn',name,src], cwd=output,check=True)
subprocess.run(['cl','/nologo','/DUNICODE','/D_UNICODE','/D_CRT_SECURE_NO_WARNINGS',
                '/DGFX1201_REPLAY',*(['/DGFX1201_TRAFFIC_TRACE'] if args.trace_queues else []),
                '/O2','/EHsc','/std:c++20','/W4','/I.','/I',ROOT/'src',
                '/I',args.dependencies.resolve()/'third_party/Vulkan-Headers/include',REPLAY/'host.cpp',
                '/Fe:street.exe','/link','d3d12.lib','dxgi.lib','bcrypt.lib','user32.lib'],
               cwd=output,check=True)
