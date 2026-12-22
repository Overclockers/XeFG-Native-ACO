"""P4 standalone, full-display DX12 replay. Esc aborts the trial. No changes to the game."""
import argparse
import math
import os
from pathlib import Path
import subprocess
import time

from run import require, stage


def capture(build, dest, tool, n, plan, frames, fps):
    require(tool.is_file(), tool)
    require((build/'flip-meter.txt').is_file() and (build/'variant.txt').read_text()=='owned',
            'requires build.py --fields --experiment owned --flip-meter')
    require(plan and not set(plan)-set('SLIEUD') and 8<=frames and frames*len(plan)<=8192, 'invalid plan')
    require(plan[0]=='S','start with a software warm-up block')
    require(fps==0 or 24<=fps<=500, 'invalid cap')
    stage(build, dest)
    env={k:v for k,v in os.environ.items() if not k.upper().startswith(
        ('DLSSG_TO_XEFG_', 'RTXMFG_', 'XEFG_', 'GFX12_', 'STREET_', 'LAB_', 'TEST_', 'R6', 'R5', 'R4', 'PICK_', 'DUMP_'))}
    env.update(TEST_PCI='30032',TEST_W='3840',TEST_H='2160',TEST_X='2560',TEST_Y='1440',
               TEST_FMT='24',TEST_SETTLE_MS='0',GFX12_SCENE='walk',LAB_ANCHOR='1',LAB_PRESENT_WINDOW='1',
               LAB_P4_GATE='1',LAB_P4_PLAN=plan,LAB_PRESENT_FPS=str(fps))
    command=[dest/'fsr.exe','unused.dll',str(n),str(frames*len(plan)),'walk','16','0','time']
    with (dest/'host.log').open('xb') as h,(dest/'presentmon.log').open('xb') as log:
        app=subprocess.Popen(command,cwd=dest,env=env,stdout=h,stderr=subprocess.STDOUT)
        monitor=None
        try:
            deadline=time.monotonic()+20
            while not (dest/'ready.flag').exists():
                require(app.poll() is None and time.monotonic()<deadline,'replay not ready, see host.log')
                time.sleep(.025)
            pid, rate=map(int,(dest/'ready.flag').read_text().split())
            require(pid==app.pid and 24<=rate<=500, 'invalid capture gate')
            seconds=math.ceil(frames*len(plan)*n/rate)+4
            monitor=subprocess.Popen([tool,'--process_id',str(app.pid),'--session_name',f'FieldsP4_{app.pid}',
                '--qpc_time','--no_track_input','--no_console_stats','--output_file',dest/'display.csv',
                '--timed',str(seconds),'--terminate_after_timed','--terminate_on_proc_exit'],cwd=dest,stdout=log,stderr=subprocess.STDOUT,
                creationflags=subprocess.CREATE_NO_WINDOW)
            time.sleep(1.0)
            require(monitor.poll() is None,'capture not running, see presentmon.log')
            (dest/'start.flag').touch(exist_ok=False)
            result=app.wait(timeout=15+frames*len(plan)*n/24)
            code=monitor.wait(timeout=seconds+5)
            require(result==0,'replay stopped, see host.log and host-only.csv')
            require(code==0 and (dest/'display.csv').is_file(),'capture failed, see presentmon.log')
        finally:
            for proc in (app,monitor):
                if proc is not None and proc.poll() is None:
                    proc.terminate()
                    proc.wait(timeout=5)
                    if proc is monitor:
                        subprocess.run(['logman','stop',f'FieldsP4_{app.pid}','-ets'],capture_output=True)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('build',type=Path)
    p.add_argument('output',type=Path)
    p.add_argument('--tool',type=Path,default=Path(os.environ.get('ProgramFiles','C:/Program Files'))/'AMD/CNext/CNext/PresentMon-x64.exe')
    p.add_argument('--n',type=int,choices=range(3,7),default=4)
    p.add_argument('--fps',type=int,default=0,help='0 = 96 percent of current refresh, rounded down')
    p.add_argument('--plan',default='SLIEEILS')
    p.add_argument('--frames',type=int,default=80,help='base frames per block')
    a=p.parse_args()
    capture(a.build.resolve(),a.output.resolve(),a.tool.resolve(),a.n,a.plan,a.frames,a.fps)
    print(a.output/'display.csv')
