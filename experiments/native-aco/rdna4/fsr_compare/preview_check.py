"""Exercise the packaged OptiScaler DLL through the real NGX exports."""
import argparse
import os
import shutil
import subprocess
from pathlib import Path
from build import DLL,sha
from run import require,rows,images


def exercise(host,plugin,runtime,base,n,hdr,w=3840,h=2160,quality=False,fallback=False,
             hud=False,interpolate=True,real='separate',expect_xefg=False):
    folder=base.resolve()/'OptiScaler/custom/dlssg-to-xefg/dlssg'
    folder.mkdir(parents=True,exist_ok=False)
    for k in ['xe.exe','tokyo.mesh','OptiScaler.ini','D3D12/D3D12Core.dll']:
        (folder/k).parent.mkdir(exist_ok=True)
        shutil.copyfile(host/k,folder/k)
    for k in ['libxess_fg.dll','libxell.dll']:
        shutil.copyfile(runtime/k,folder/k)
    shutil.copyfile(plugin,folder/DLL)
    if not fallback:
        for k in ['amd_fidelityfx_loader_dx12.dll','amd_fidelityfx_framegeneration_dx12.dll']:
            shutil.copyfile(runtime/k,folder.parents[2]/k)
    env={k:v for k,v in os.environ.items() if not k.upper().startswith(('DLSSG_TO_XEFG_','LAB_','GFX12_','STREET_','TEST_','XEFG_'))}
    env.update(TEST_PCI='30032',TEST_W=str(w),TEST_H=str(h),TEST_X=str(w*2//3),TEST_Y=str(h*2//3),
               TEST_FMT='24',TEST_FLAGS='5',TEST_SETTLE_MS='0',GFX12_SCENE='canopy',LAB_COLD='1')
    if hdr:env['LAB_HDR10']='1'
    if hud:env['LAB_HUD']='1'
    if interpolate:env['LAB_INTERPOLATE_UI']='1'
    if real=='shared':env['LAB_SHARED']='1'
    if real=='none':env.update(LAB_NOREAL='1',TEST_FLAGS='4')
    if quality:env.update(LAB_REFERENCE='1',LAB_ZERO='1')
    with (base/'launch.log').open('wb') as log:
        subprocess.run([folder/'xe.exe',folder/DLL,str(n),'8','walk','16','0','verify'],cwd=folder,
                       env=env,stdout=log,stderr=subprocess.STDOUT,timeout=150,check=True)
    data=rows(folder/'host-only.csv')
    log=(folder/Path(DLL).with_suffix('.log')).read_text(errors='replace')
    img=images(data,n if real=='separate' else n-1,8,hud)
    if fallback or expect_xefg:
        require('XeFG fallback' in log and 'Creating XeFG context' in log,log[-600:])
        if hud and not interpolate:
            require('useHUD true' in log and 'ui mode: 0' not in log,log[:1300])
    else:
        require('provider 4.0.2' in log and f'HDR10 {str(hdr).lower()}' in log and
                f'| {n}x | id 1 | reset false | captured {str(n>2).lower()}' in log and
                'fallback' not in log.lower() and 'cancelled' not in log,log[-900:])
        require(any(r[0]=='ui' and 'FSR FG 4.0.2' in r[1] for r in data), 'status not displayed')
        if hud:
            require(f'HUDLess true | UI interpolated | OutputReal {real}' in log,log[-900:])
    for f in range(64,72):
        generated={img['pix',f,k] for k in range(n-1)}
        require(len(generated)==n-1 and img['input',f,0] not in generated and
                (real!='separate' or img['pix',f,n-1]==img['input',f,0]),
                (n,'incorrect outputs',f))
    print(base.name,'OK',sha(plugin),flush=True)
    return data


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for k in ('host','plugin','runtime','out'):
        p.add_argument(k,type=Path)
    a=p.parse_args()
    for n,mode in [(4,'shared'),(2,'shared'),(4,'separate'),(4,'none'),(6,'shared')]:
        exercise(a.host,a.plugin,a.runtime,a.out/f'hud-{n}x-{mode}',n,False,hud=True,real=mode)
    exercise(a.host,a.plugin,a.runtime,a.out/'hud-composite',2,False,hud=True,interpolate=False,expect_xefg=True)
    for n,hdr in [(4,True),(6,False),(2,True),(3,True),(5,True),(6,True),(2,False)]:
        exercise(a.host,a.plugin,a.runtime,a.out/f'{n}x-{int(hdr)}',n,hdr,quality=not hdr)
    exercise(a.host,a.plugin,a.runtime,a.out/'qhd',4,False,2560,1440)
    exercise(a.host,a.plugin,a.runtime,a.out/'fallback',2,False,fallback=True)
