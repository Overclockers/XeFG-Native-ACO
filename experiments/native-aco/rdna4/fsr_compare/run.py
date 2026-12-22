"""Cross over native 2x on identical Tokyo input. The two arms never run concurrently."""
import argparse
import csv
import json
import os
from pathlib import Path
import shutil
import statistics
import subprocess
import sys

from build import DLL, HERE, sha
sys.path.insert(0, str(HERE.parent))
from replay import LOADS, check_route, check_schedule, images, metrics, require, rows

SIZES = {'4k': (3840,2160,2560,1440), 'qhd': (2560,1440,1706,960)}
ORDER = ('xe','fsr','fsr','xe','fsr','xe','xe','fsr')


def check_off(data, log):
    require(['DedicatedAco','0'] in data and ['ui','ACO: off'] in data, 'Dedicated ACO still on')
    require(['ui','Generating 2x'] in data and
            ['ui','XeFG 1.3.1 · network port · WMMA (AMD)'] in data, 'unexpected XeFG path')
    require('route phase=1/1 dedicated=false nativeImages=false' in log and
            'gfx1201' in log and '[error]' not in log, 'unexpected off route')


def launch(folder, key, backend, size, load, count, verify, scene='walk', n=2, anchor=False, quality=False, capture=False, fixed_fields=False, *, clean=False, present_fps=None, window=False):
    w,h,x,y = SIZES[size]
    env = {k:v for k,v in os.environ.items() if not k.upper().startswith(
        ('DLSSG_TO_XEFG_', 'RTXMFG_', 'XEFG_', 'GFX12_', 'STREET_', 'LAB_', 'TEST_', 'R6', 'R5', 'R4', 'PICK_', 'DUMP_'))}
    views,passes = LOADS[load]
    env.update(TEST_PCI=str(0x7550), TEST_W=str(w), TEST_H=str(h), TEST_X=str(x), TEST_Y=str(y),
               TEST_FMT='24', TEST_SETTLE_MS='0', STREET_EXTRA_VIEWS=str(views), LAB_COLD='1',
               STREET_PROFILE_OFFSET='0', STREET_PROFILE_SPREAD='1', STREET_DELAY_ITER='0',
               R611_SCHEDULE='cal', R611_NOPROBE='1', GFX12_SCENE=scene)
    if anchor:
        env['LAB_ANCHOR']='1'
    if clean:
        env['LAB_HUD']='1'
    if present_fps is not None:
        require(not verify and anchor and load=='idle' and 24<=present_fps<=500, 'invalid presentation run')
        env['LAB_PRESENT_FPS']=str(present_fps)
        if window:
            env['LAB_PRESENT_WINDOW']='1'
    if fixed_fields:
        env['LAB_FIXED_FIELDS']='1'
    if quality:
        env.update(LAB_REFERENCE='1', LAB_ZERO='1')
    if capture:
        require(quality and verify, 'capture requires the untimed reference replay')
        env['LAB_CAPTURE']='1'
    exe = 'xe' if backend == 'off' else backend
    command = [folder/(exe+'.exe'), folder/DLL, str(n), str(count), 'walk', '16', str(passes),
               'verify' if verify else 'time']
    with (folder/(key+'.txt')).open('xb') as log:
        subprocess.run(command, cwd=folder, env=env, timeout=150, stdout=log, stderr=subprocess.STDOUT, check=True)
    dest = folder/(key+'.csv')
    (folder/'host-only.csv').rename(dest)
    data = rows(dest)
    check_schedule(data,load,n)
    if n>2 or quality:
        require(['experiment',str(int(anchor)),str(int(quality))] in data, 'wrong mode')
    if exe in ('xe','dual'):
        log = folder/(key+'.log')
        (folder/Path(DLL).with_suffix('.log')).rename(log)
        content = log.read_text(errors='replace')
        if backend == 'off':
            check_off(data, content)
        else:
            check_route(data, content, 2 if anchor else n)
    if exe in ('fsr','dual'):
        require(['active','f600000001000002','4.0.2'] in data, 'wrong FSR provider')
    if exe == 'dual':
        require(['fusion','1','1'] in data and anchor,'dual fusion inactive')
    if verify:
        img = images(data,n,count,clean)
        for f in [*range(4), *range(64,64+count)]:
            require(img['pix',f,n-1] == img['input',f,0], 'real frame copy mismatch')
            if f >= 64:
                gen = {img['pix',f,k] for k in range(n-1)}
                require(len(gen)==n-1 and img['input',f,0] not in gen, 'duplicate output')
                if f > 64:
                    require(img['input',f-1,0] not in gen, 'generated frame duplicates previous input')
        return {k:v for k,v in img.items() if k[0]=='input'}
    require(not any(r[0] in ('input','pix') for r in data),'readback during timing')
    if present_fps is not None:
        require(sum(r[0]=='present' for r in data)==n*count,'present count')
        return data
    return metrics(data,n,count)


def stage(build, folder):
    folder.mkdir(parents=True, exist_ok=False)
    pins = json.loads((build/'pins.json').read_text())
    for k, h in pins.items():
        path = folder/k
        path.parent.mkdir(exist_ok=True)
        shutil.copyfile(build/k,path)
        require(sha(path)==h,k)
    shutil.copyfile(build/'pins.json',folder/'pins.json')


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('build',type=Path)
    p.add_argument('out',type=Path)
    p.add_argument('--sizes',nargs='+',choices=SIZES,default=list(SIZES))
    p.add_argument('--loads',nargs='+',choices=['idle','light','heavy','async'],default=['idle','async'])
    p.add_argument('--samples',type=int,default=480)
    p.add_argument('--verify',type=int,default=8)
    args = p.parse_args()
    folder = args.out.resolve()
    stage(args.build,folder)
    with (folder/'runs.csv').open('x',newline='') as file:
        writer = csv.writer(file)
        writer.writerow(['size','load','run','backend','samples','fg_ms','fg_p95','fg_p99','batch_ms','batch_p95','cpu_ms','raw_sha256'])
        for size in args.sizes:
            checks = [launch(folder,f'{size}-verify-{b}',b,size,'idle',args.verify,True) for b in ('xe','fsr')]
            require(checks[0]==checks[1], 'input mismatch')
            print(size, len(checks[0]), 'matching input hashes',flush=True)
            for load in args.loads:
                diffs = []
                for i,b in enumerate(ORDER):
                    key = f'{size}-{load}-{i}-{b}'
                    r = launch(folder,key,b,size,load,args.samples,False)
                    fg = r['fg']['mean']
                    writer.writerow([size,load,i,b,args.samples,fg,r['fg']['p95'],r['fg']['p99'],r['batch']['mean'],
                                     r['batch']['p95'],r['cpu']['mean'],sha(folder/(key+'.csv'))])
                    file.flush()
                    print(key,round(fg,4),flush=True)
                    if i%2:
                        diffs.append((fg-first) * (1 if b=='fsr' else -1))
                    else:
                        first = fg
                print(size,load,'FSR minus XeFG',statistics.mean(diffs),diffs,flush=True)


if __name__ == '__main__':
    main()
