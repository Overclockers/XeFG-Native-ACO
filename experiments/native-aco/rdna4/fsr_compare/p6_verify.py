"""Compare a stock and patched OptiScaler build against the same Streamline runtime."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess

from build import sha
from report import write
from run import require


def compare(template,patched,out,report):
    out.mkdir(parents=True,exist_ok=False)
    exe=template/'p5.exe'
    pins={'host':sha(exe),'stock':sha(template/'dxgi.dll'),'fixed':sha(patched)}
    for path in sorted((template/'Streamline').glob('*.dll')):
        pins[path.name]=sha(path)
    require(pins['stock']!=pins['fixed'] and 'sl.interposer.dll' in pins,'missing control or Streamline')
    result=[]
    for version,proxy in [('stock',template/'dxgi.dll'),('fixed',patched)]:
        work=out/version
        work.mkdir()
        for name in ('D3D12','Streamline','OptiScaler'):
            shutil.copytree(template/name,work/name,ignore=shutil.ignore_patterns('*.log','*.mesh'))
        shutil.copyfile(proxy,work/'dxgi.dll')
        shutil.copyfile(exe,work/'p5.exe')
        for mode in ('normal','test-first','direct'):
            env={k:v for k,v in os.environ.items() if not k.upper().startswith('P6_')}
            if mode=='test-first':
                env['P6_TEST_FIRST']='1'
            if mode=='direct':
                env['P6_DIRECT_FACTORY']='1'
            shutil.copyfile(template/'OptiScaler.ini',work/'OptiScaler.ini')
            host=work/(mode+'.txt')
            with host.open('xb') as log:
                subprocess.run([work/'p5.exe'],cwd=work,env=env,stdout=log,stderr=subprocess.STDOUT,
                               timeout=45,check=True)
            text=host.read_text(errors='replace')
            log=work/(mode+'.log')
            (work/'OptiScaler.log').rename(log)
            data=log.read_text(errors='replace')
            require(all(s in text for s in ('slInit 0','slSetD3DDevice 0','40 presents, resize, Present1 test OK',
                    'P5 chain OK')) and all(s in data for s in ('Flip meter swapchain created',
                    'max generated frames 5, status 0, result 0','Streamline version: 2.14.16',
                    'Hook sl.common:slHookPresent:before - OK')),('unexpected route',log))
            warnings=data.count('Streamline supports only one DXGISwapChain')
            route=re.search(r'Fields P6 queued Present route: ([^,]+)',data)
            path=route[1] if route else 'stock'
            print(version,mode,path,'warnings',warnings,flush=True)
            if version=='fixed':
                require(path==('unchanged' if mode=='direct' else 'SL base') and
                        'Fields P6 queued flips: 1, Present result: 0' in data and warnings==0,log)
            elif mode=='direct':
                require(warnings==0,log)
            else:
                require(warnings>0,log)
            result.append(dict(build=version,mode=mode,route=path,presents=40,resize=1,
                               test_calls=1+int(mode=='test-first'),warnings=warnings))
            pins[version+'-'+mode]=sha(log)
    report.mkdir(parents=True,exist_ok=True)
    write(report/'routes.csv',result)
    (report/'pins.json').write_text(json.dumps(pins,indent=2))


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ('template','patched','out','report'):
        parser.add_argument(name,type=Path)
    a=parser.parse_args()
    compare(a.template.resolve(),a.patched.resolve(),a.out.resolve(),a.report.resolve())
