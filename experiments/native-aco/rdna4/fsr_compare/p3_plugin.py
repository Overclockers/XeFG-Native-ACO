"""Time P1.3 and both P3 modes using the same staged preview_check runtime."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
from build import DLL, sha
from report import write
from run import metrics, rows, require

SUB = Path('OptiScaler/custom/dlssg-to-xefg/dlssg')
ORDER = ('P1.3','P3','P3-HUD','P3-HUD','P3','P1.3')


def compare(runtime, baseline, preview, out, dest):
    out.mkdir(parents=True, exist_ok=False)
    for arm, binary in zip(('P1.3','P3','P3-HUD'),(baseline,preview,preview)):
        shutil.copytree(runtime, out/arm, ignore=shutil.ignore_patterns('*.csv','*.log'))
        shutil.copyfile(binary, out/arm/SUB/DLL)
        if arm=='P3-HUD':
            with (out/arm/SUB/'OptiScaler.ini').open('a') as settings:
                settings.write('\nFsrStaticHud=1\n')
    env={k:v for k,v in os.environ.items() if not k.upper().startswith((
        'DLSSG_TO_XEFG_','LAB_','GFX12_','STREET_','TEST_','XEFG_','RTXMFG_'))}
    env.update(TEST_PCI='30032',TEST_W='3840',TEST_H='2160',TEST_X='2560',TEST_Y='1440',
               TEST_FMT='24',TEST_FLAGS='5',TEST_SETTLE_MS='0',GFX12_SCENE='walk',
               LAB_INTERPOLATE_UI='1',LAB_HUD='1',LAB_HDR10='1')
    result=[]
    for n in (4,3,5,6):
        for i, arm in enumerate(ORDER):
            d=out/arm/SUB
            key=f'{n}-{i}'
            with (out/(key+'.txt')).open('xb') as log:
                subprocess.run([d/'xe.exe',d/DLL,str(n),'192','walk','16','0','time'],
                               cwd=d,env=env,stdout=log,stderr=subprocess.STDOUT,timeout=90,check=True)
            path=out/(key+'.csv')
            (d/'host-only.csv').rename(path)
            logpath=out/(key+'.log')
            (d/Path(DLL).with_suffix('.log')).rename(logpath)
            log=logpath.read_text(errors='replace')
            require(f'FSR Fields {arm.split("-")[0]} | selected {n}x | HUDLess true' in log and 'HDR10 true' in log
                    and 'fallback' not in log.lower() and 'cancelled' not in log,log[-800:])
            if arm!='P1.3':
                mask=str(arm=='P3-HUD').lower()
                require(f'static HUD mask {mask} | omit midpoint {str(bool(n%2)).lower()}' in log,log[-800:])
            data=rows(path)
            require(not any(r[0] in ('pix','quality','present') for r in data),'unexpected readback')
            m=metrics(data,n,192)
            result.append(dict(n=n,i=i,arm=arm,ms=m['fg']['mean'],first=m['first']['mean'],
                               p95=m['fg']['p95'],binary=sha(d/DLL),trace=sha(path)))
            print(n,i,arm,result[-1]['ms'],flush=True)
    write(dest,result)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('runtime','baseline','preview','out','dest'):
        p.add_argument(name,type=Path)
    a=p.parse_args()
    compare(a.runtime,a.baseline,a.preview,a.out.resolve(),a.dest)
