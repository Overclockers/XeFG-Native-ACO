"""Run the NGX replay with the installed OptiScaler DXGI proxy in an isolated directory."""
import argparse
import csv
import os
from pathlib import Path
import shutil
import subprocess
from build import DLL, sha
from run import images, require, rows

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ('host','plugin','runtime','out'):
        p.add_argument(k,type=Path)
    p.add_argument('--n',type=int,default=4,choices=range(2,7))
    p.add_argument('--no-ffx-input',action='store_true')
    p.add_argument('--expect-mismatch',action='store_true')
    p.add_argument('--toggle',action='store_true',help='Click Fields after phase one every other sampled frame')
    p.add_argument('--static-hud',action='store_true',help='Start P3 with static HUD protection enabled')
    p.add_argument('--toggle-hud',nargs=2,type=Path,metavar=('OFF','ON'),
                   help='Toggle HUD after phase one and check whole batches against two steady runs')
    p.add_argument('--start-xe',action='store_true',help='Read a saved off setting at startup')
    p.add_argument('--game-inputs',action='store_true',help='Use HDR flag and separate real output as in YYSLS')
    p.add_argument('--flip-batch',action='store_true',help='Replay Flip Meter NGX calls in one list, without Present')
    p.add_argument('--cadence',choices=['yaw','fastyaw'],help='Capture generated and true image strips at constant angular velocity')
    p.add_argument('--dxgi-reference',type=Path,help='Enable DXGI spoofing and compare to this non-spoofed run')
    a=p.parse_args()
    if a.flip_batch and (not a.game_inputs or a.toggle or a.toggle_hud or a.cadence or a.start_xe):
        p.error('--flip-batch needs steady --game-inputs')
    if a.toggle_hud and (a.toggle or a.static_hud or a.start_xe or a.n<3):
        p.error('HUD switching requires steady Fields starting with HUD protection off at 3x-6x')
    out=a.out.resolve()
    opti=out/'OptiScaler'
    plugin=opti/'custom/dlssg-to-xefg/dlssg'
    plugin.mkdir(parents=True,exist_ok=False)
    for name in ('xe.exe','D3D12/D3D12Core.dll'):
        (out/name).parent.mkdir(exist_ok=True)
        shutil.copyfile(a.host/name,out/name)
    shutil.copyfile(a.host/'tokyo.mesh',plugin/'tokyo.mesh')
    shutil.copyfile(a.plugin,plugin/DLL)
    shutil.copyfile(a.runtime.parent/'dxgi.dll',out/'dxgi.dll')
    for name in ('amd_fidelityfx_loader_dx12.dll','amd_fidelityfx_framegeneration_dx12.dll',
                 'amd_fidelityfx_upscaler_dx12.dll','libxess_fg.dll','libxell.dll'):
        shutil.copyfile(a.runtime/name,opti/name)
    # The host enumerates the adapter by its physical vendor/device pair.
    (out/'OptiScaler.ini').write_text(f"""[Log]
LogToFile=true
LogLevel=1
[Spoofing]
Dxgi={str(bool(a.dxgi_reference)).lower()}
[FrameGen]
FGInput={'DLSSG' if a.flip_batch else 'NvngxFG'}
FGOutput={'FlipMeter' if a.flip_batch else 'auto'}
FGNvngxReplacement=dlssg-to-xefg
[FlipMeter]
InterpolationCount={a.n-1}
[Inputs]
EnableFfxInputs={str(not a.no_ffx_input).lower()}
[DLSSG]
OverrideInterpolationCount={a.n-1}
[Plugin.dlssg-to-xefg]
DedicatedAco=1
NetworkPort=1
UiInterpolation=1
FsrStaticHud={int(a.static_hud)}
{'FsrFieldsMfg=0' if a.start_xe else ''}
""")
    env={k:v for k,v in os.environ.items() if not k.upper().startswith(('DLSSG_TO_XEFG_','LAB_','GFX12_','STREET_','TEST_','XEFG_'))}
    env.update(TEST_PCI='30032',TEST_W='3840',TEST_H='2160',TEST_X='2560',TEST_Y='1440',
               TEST_FMT='24',TEST_FLAGS='5',TEST_SETTLE_MS='0',GFX12_SCENE='canopy',LAB_COLD='1',
               LAB_INTERPOLATE_UI='1',LAB_HUD='1',LAB_SHARED='1')
    if a.game_inputs:
        del env['LAB_SHARED']
        env['LAB_HDR10']='1'
    if a.flip_batch:
        env.update(LAB_FLIP_BATCH='1',LAB_NOREAL='1',TEST_FLAGS='4')
    if a.cadence:
        require(a.game_inputs and not a.toggle,'cadence requires fixed backend, separate real frame')
        env.update(LAB_REFERENCE='1',LAB_ZERO='1',LAB_CADENCE='1',GFX12_SCENE=a.cadence)
    if a.toggle:
        env['LAB_FIELDS_TOGGLE']='1'
    if a.toggle_hud:
        env['LAB_HUD_TOGGLE']='1'
    if a.dxgi_reference:
        reference=rows(a.dxgi_reference/'host-only.csv')
        env['LAB_OPTI_LUID']=reference[0][0].split('luid=')[1]
    with (out/'launch.log').open('wb') as log:
        subprocess.run([out/'xe.exe',plugin/DLL,str(a.n),'8','walk','16','0','verify'],
                       cwd=out,env=env,stdout=log,stderr=subprocess.STDOUT,timeout=120,check=True)
    if a.dxgi_reference:
        with (out/'host-only.csv').open(encoding='utf-8',errors='replace') as f:
            data=list(csv.reader(f))
        require(data[-1]==['DONE'] and data[0][0].startswith('adapter=10de:') and
                data[0][0].endswith('luid='+env['LAB_OPTI_LUID']),data[0])
        print(data[0][0])
    else:
        data=rows(out/'host-only.csv')
    proxy=(out/'OptiScaler.log').read_text(errors='replace')
    require('OptiScaler v' in proxy and 'InitFfxDx12_FG' in proxy,'proxy inactive')
    log=(plugin/Path(DLL).with_suffix('.log')).read_text(errors='replace')
    if a.expect_mismatch:
        require('wrong provider' in log and 'Creating XeFG context' in log, log[-900:])
    elif a.start_xe and a.n>2 and not a.toggle:
        require('provider 4.0.2' not in log and 'Creating XeFG context' in log,log[:900])
    else:
        require('provider 4.0.2' in log and f'| {a.n}x | id 1 | reset false | captured {str(a.n>2).lower()}' in log
                and 'fallback' not in log.lower() and 'cancelled' not in log,log[-900:])
        require(any(r[0]=='ui' and 'FSR FG 4.0.2' in r[1] for r in data),'missing status')
    if a.toggle:
        require([r[1] for r in data if r[0]=='fieldsMenu']==['1' if a.start_xe else '0','0' if a.start_xe else '1']*2,'menu writes')
        require(log.count('Creating XeFG context')==int(a.n>2) and log.count('provider 4.0.2')==1,'context churn')
        require('XeFG fallback' not in log and 'batch cancelled' not in log,log[-800:])
        for f in range(64,72):
            start=data.index(['fieldsFrame',str(f)])
            line=next(r[1] for r in data[start:] if r[0]=='ui')
            xe=a.n>2 and (a.start_xe != (f%4 in (1,2)))
            require(('XeFG selected' if xe else 'FSR FG 4.0.2') in line,(f,line))
    if a.flip_batch:
        require('UI interpolated | OutputReal none' in log and
                [(int(r[1]),int(r[2])) for r in data if r[0]=='batchSubmit']==[(f,a.n-1) for f in range(72)]
                and not any(r[0]=='submit' for r in data),'wrong Flip Meter submission contract')
    outputs=a.n if a.game_inputs and not a.flip_batch else a.n-1
    img=images(data,outputs,8,True)
    if a.toggle_hud:
        require([r[1] for r in data if r[0]=='hudMenu']==['1','0']*2,'HUD switch writes')
        off,on=[images(rows(folder/'host-only.csv'),outputs,8,True) for folder in a.toggle_hud]
        require(off!=on,'HUD toggle controls have identical outputs')
        for k,v in img.items():
            ref=on if k[1]>=64 and k[1]%4 in (1,2) else off
            require(v==ref[k],('HUD changed within a batch',k))
    if a.dxgi_reference:
        require(img==images(reference,outputs,8,True),'DXGI changed images')
    for f in range(64,72):
        gen={img['pix',f,k] for k in range(a.n-1)}
        if a.game_inputs and not a.flip_batch:
            require(img['pix',f,a.n-1]==img['input',f,0],('real frame changed',f))
        if a.toggle and a.n>2 and f%2:
            require(gen=={img['input',f,0]},('stale history',f))
            continue
        require(len(gen)==a.n-1 and img['input',f,0] not in gen,('incorrect outputs',f))
    print(out.name,'OK',sha(a.plugin),sha(out/'dxgi.dll'))

if __name__=='__main__':
    main()
