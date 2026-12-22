"""Local YYSLS A/B switch and optional PresentMon capture. No DLL installation."""
import argparse
from collections import Counter
import csv
import ctypes
from datetime import datetime
import hashlib
import json
import math
import os
from pathlib import Path
import re
from statistics import mean
import subprocess
import tempfile
import time

GAME=Path('E:/Games/yysls/yysls_medium/Engine/Binaries/Win64r')
DLL=Path('OptiScaler/custom/dlssg-to-xefg/dlssg/dlssg_to_xefg_intel_is_better.dll')
PROFILES={'A':('NvngxFG','auto'),'B':('DLSSG','FlipMeter')}
KEYS=('framegen.fginput','framegen.fgoutput')
FIXED={'framegen.enabled':'true','framegen.fgnvngxreplacement':'dlssg-to-xefg',
       'flipmeter.interpolationcount':'3','dlssg.overrideinterpolationcount':'3',
       'plugin.dlssg-to-xefg.fsrfieldsmfg':'true','plugin.dlssg-to-xefg.uiinterpolation':'true'}
LIMIT='framerate.frameratelimit'
HERE=Path(__file__).resolve().parent


def check(ok,message):
    if not ok:
        raise ValueError(message)


def game_pid():
    listing=subprocess.check_output(['tasklist.exe','/FI','IMAGENAME eq yysls.exe','/FO','CSV','/NH'])
    ids=[int(r[1]) for r in csv.reader(listing.decode('mbcs',errors='replace').splitlines())
         if r and r[0].lower()=='yysls.exe']
    check(len(ids)<=1,'检测到多个游戏进程，无法确定目标')
    return ids[0] if ids else None


def settings(raw,mode=None,fps=None,*,read_limit=False):
    # Update value bytes only. Preserve comments, other sections, encoding and line endings.
    lines=raw.splitlines(keepends=True)
    observed={}
    section=''
    for i,line in enumerate(lines):
        line=line.removeprefix(b'\xef\xbb\xbf')
        if m:=re.match(rb'\s*\[([^]]+)\]',line):
            section=m[1].decode('ascii','replace').strip().lower()
        elif m:=re.match(rb'\s*([\w.-]+)\s*=\s*([^;#\s]+)',line):
            key=section+'.'+m[1].decode().lower()
            if key not in (*KEYS,*FIXED,LIMIT):
                continue
            check(key not in observed,'配置项重复 '+key)
            observed[key]=m[2].decode().lower()
            if (mode and key in KEYS) or (fps is not None and key==LIMIT):
                start,end=m.span(2)
                value=f'{fps:.6f}' if key==LIMIT else PROFILES[mode][KEYS.index(key)]
                lines[i]=line[:start]+value.encode()+line[end:]
    if fps is not None:
        check(LIMIT in observed and fps in (0,153),'请检查 FramerateLimit 配置')
    value=observed.get(LIMIT,'auto')
    limit=0.0 if value=='auto' else float(value)
    if read_limit:
        return limit
    if mode=='B':
        for key,expected in FIXED.items():
            check(observed.get(key)==expected,'请核对测试前提 '+key+' = '+expected)
        if fps is None:
            check(limit==153,'请先确认输出限帧为 153 FPS')
    route=tuple(observed.get(key) for key in KEYS)
    profile=next((k for k,v in PROFILES.items() if tuple(s.lower() for s in v)==route),None)
    check(profile,'当前配置不属于测试的 A 或 B，已保留原设置')
    return profile,b''.join(lines)


def switch(game,mode,fps=None):
    check(not game_pid(),'请先正常退出 yysls.exe')
    ini=game/'OptiScaler.ini'
    check((game/'yysls.exe').is_file() and (game/DLL).is_file() and (game/'dxgi.dll').is_file(),
          '缺少游戏或现有插件')
    original=ini.read_bytes()
    old,changed=settings(original,mode,fps)
    if fps is not None:
        check(settings(changed,read_limit=True)==fps,'限帧设置校验失败')
        print('OptiScaler 限帧',str(fps)+' FPS' if fps else '关闭')
    if changed==original:
        print('已经是',mode,PROFILES[mode])
        return
    check(settings(changed)[0]==mode,'新配置校验失败')
    stamp=datetime.now().strftime('%Y%m%d-%H%M%S-%f')
    backup=game/('OptiScaler.ini.bak-fields-'+old+'-'+stamp)
    with backup.open('xb') as stream:
        stream.write(original)
    print('备份',backup)
    with tempfile.NamedTemporaryFile(dir=game,delete=False) as f:
        tmp=Path(f.name)
        f.write(changed)
    try:
        check(not game_pid() and ini.read_bytes()==original,'游戏已启动或设置已变化，取消切换')
        os.replace(tmp,ini)
    finally:
        tmp.unlink(missing_ok=True)
    print('已切换至',mode,PROFILES[mode],'其他设置保持原值')


def evidence(proxy,plugin):
    # Keep the last route transition. Prior captures do not prove the final backend.
    route='unknown'
    for line in plugin.splitlines():
        if 'XeFG fallback' in line or 'Creating XeFG context' in line or 'selected by menu XeFG' in line or 'batch cancelled' in line:
            route='XeFG / fallback'
        elif 'FSR Fields' in line and ('| selected ' in line or 'reset true | captured false' in line or
                                      'selected by menu' in line or ' | 4x |' not in line and ' | id ' in line):
            route='waiting'
        elif 'FSR Fields' in line and '| 4x |' in line and 'reset false | captured true | phase count 3' in line:
            route='Fields 4x'
    def last(pattern):
        matches=re.findall(pattern,proxy,re.I)
        return matches[-1] if matches else ''
    meter=last(r'FlipMeterSwapChain::ApplyConfig Flip meter mode: (\d+), generated frames: (\d+), [^\r\n]*?status: (\d+), result: (\w+)')
    return dict(input=last(r'FrameGen.FGInput: (\w+)'),output=last(r'FrameGen.FGOutput: (\w+)'),
                last_generation=route,chain_created='Flip meter swapchain created' in proxy,
                last_meter_config=meter,frame_index_4x=bool(meter and meter[:3]==('1','3','0') and
                    re.fullmatch(r'(?:0x)?0+',meter[3],re.I)),
                last_limit_us=last(r'FPS limit through [^:\r\n]+: (\d+) us'),
                logged_meter_errors=proxy.count('Flip meter present failed'))


def logs(game):
    paths=[game/'OptiScaler.log',(game/DLL).with_suffix('.log')]
    data=[p.read_text(errors='replace') for p in paths]
    result=evidence(*data)
    raw=(game/'OptiScaler.ini').read_bytes()
    result.update(ini=settings(raw)[0],configured_fps=settings(raw,read_limit=True),
                  log_mtime=[datetime.fromtimestamp(p.stat().st_mtime).isoformat() for p in paths],
                  plugin_sha256=hashlib.sha256((game/DLL).read_bytes()).hexdigest())
    result['matches_profile']=matches_profile(result)
    return result


def matches_profile(data):
    if data['last_generation']!='Fields 4x':
        return False
    # Some driver sessions never log a transition when the limiter starts at zero.
    if data['configured_fps']==0:
        if data['last_limit_us'] not in ('','0'):
            return False
    elif data['configured_fps']!=153 or data['last_limit_us']!='26144':
        return False
    if data['ini']=='A':
        return data['input']=='NvngxFG' and not data['chain_created']
    return (data['input']=='DLSSG' and data['output']=='FlipMeter' and
            data['chain_created'] and data['frame_index_4x'])


def summarize(trace,pid):
    check(trace and {r['ProcessID'] for r in trace}=={str(pid)},'PresentMon 进程不匹配')
    chains=Counter(r['SwapChainAddress'] for r in trace)
    chain,count=chains.most_common(1)[0]
    check(count>=120 and count>=len(trace)*.9,'主交换链样本不足或发生切换')
    rows=[r for r in trace if r['SwapChainAddress']==chain]
    series=[None if r['DisplayedTime'] in ('','NA') else float(r['DisplayedTime']) for r in rows]
    values=[v for v in series if v is not None]
    check(len(values)>=120 and all(math.isfinite(v) and v>0 for v in values),'有效显示样本不足')
    diffs=[abs(a-b) for a,b in zip(series,series[1:]) if a is not None and b is not None]
    check(diffs,'缺少相邻显示样本')
    return dict(chains=chains,main_chain=chain,present_modes=Counter(r['PresentMode'] for r in rows),
                displayed=len(values),missing=count-len(values),mean_ms=round(mean(values),4),
                jitter_ms=round(mean(diffs),4),p99_ms=sorted(values)[math.ceil(.99*len(values))-1],
                above_10ms=sum(v>10 for v in values),below_6_25ms=sum(v<6.25 for v in values))


def capture(game):
    tool=Path(os.environ['ProgramFiles'])/'AMD/CNext/CNext/PresentMon-x64.exe'
    pid=game_pid()
    check(pid and tool.is_file(),'需要启动游戏并安装 AMD PresentMon')
    print('请在 6 秒内切回游戏，保持同一场景匀速转动镜头 20 秒。',flush=True)
    time.sleep(6)
    def foreground():
        user=ctypes.windll.user32
        user.GetForegroundWindow.restype=ctypes.c_void_p
        active=ctypes.c_ulong()
        user.GetWindowThreadProcessId(ctypes.c_void_p(user.GetForegroundWindow()),ctypes.byref(active))
        return active.value==pid
    check(foreground(),'游戏未在前台，本次未采集')
    start=logs(game)
    label=start['ini']+'-'+(str(start['configured_fps']) if start['configured_fps'] else 'uncapped')
    out=HERE/'captures'/(label+datetime.now().strftime('-%Y%m%d-%H%M%S'))
    out.mkdir(parents=True,exist_ok=False)
    dest=out/'present.csv'
    session=f'FieldsP5_{os.getpid()}'
    with (out/'monitor.log').open('wb') as f:
        proc=subprocess.Popen([tool,'--process_id',str(pid),'--session_name',session,'--qpc_time',
            '--no_track_input','--no_console_stats','--output_file',dest,'--timed','20',
            '--terminate_after_timed','--terminate_on_proc_exit'],stdout=f,stderr=subprocess.STDOUT,
            creationflags=subprocess.CREATE_NO_WINDOW)
        deadline=time.monotonic()+32
        focused=True
        try:
            while proc.poll() is None:
                focused=focused and foreground()
                check(time.monotonic()<deadline,'采集超时')
                time.sleep(.25)
        finally:
            if proc.poll() is None:
                proc.terminate()
                proc.wait(timeout=5)
                subprocess.run(['logman','stop',session,'-ets'],capture_output=True)
    check(proc.returncode==0 and dest.is_file(),'采集失败，检查 '+str(out/'monitor.log'))
    with dest.open(encoding='utf-8-sig',newline='') as f:
        result=summarize(list(csv.DictReader(f)),pid)
    result.update(start=start,end=logs(game),foreground=focused)
    result['profile_consistent']=focused and all(result['end'][k]==start[k] for k in ('ini','configured_fps')) and all(
        r['matches_profile'] for r in (start,result['end']))
    (out/'summary.json').write_text(json.dumps(result,indent=2),encoding='utf-8')
    print(out)
    print(json.dumps(result,indent=2))
    if not focused:
        print('采集时失去焦点，请勿将该轮用于对比。')


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=['A','B','status','capture'])
    p.add_argument('--game',type=Path,default=GAME)
    p.add_argument('--fps',type=int,choices=[0,153])
    a=p.parse_args()
    try:
        if a.action=='status':
            print('当前配置和最近日志，日志可能来自上一次运行')
            print(json.dumps(logs(a.game),indent=2))
        elif a.action=='capture':
            capture(a.game)
        else:
            switch(a.game,a.action,a.fps)
    except (OSError,ValueError,subprocess.SubprocessError) as error:
        raise SystemExit(str(error))
