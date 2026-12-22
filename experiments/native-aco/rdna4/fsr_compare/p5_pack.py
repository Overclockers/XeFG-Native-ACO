"""Produce the local A/B kit and check a round trip with a temporary copy of the game INI."""
import argparse
from pathlib import Path
import shutil
from tempfile import TemporaryDirectory
import zipfile

from p5_yysls import DLL, GAME, HERE, check, switch

NAME='FSR-Fields-P5-YYSLS'
README="""FSR Fields P5    |    燕云十六声    |    4K 160 Hz

本机测试工具，需要现有 Python、OptiScaler、P3 插件和 AMD PresentMon。
只切换 OptiScaler.ini 的 FGInput 和 FGOutput，切换前在游戏目录保留带时间戳的备份。
不替换 DLL，不改注册表，不启动游戏。请使用普通用户权限，先完整解压。

1. 当前是 A。启动游戏，保持 4×、153 FPS，关闭菜单并选好固定场景。
2. 双击 Capture.cmd，6 秒内切回游戏，匀速转镜头至少 20 秒。结果在 captures 目录中。
3. 完全退出游戏，双击 B-FlipMeter.cmd。启动游戏并保持无边框全屏，重复步骤 2。
4. 完全退出后双击 A-Nvngx.cmd 可切回原路径。若游戏卡住，请先退出游戏再切换。
5. Status.cmd 读取配置和最近日志，游戏重启后进入实机场景再检查。

A 为 NvngxFG + auto，由游戏的 Streamline 负责出帧。
B 为 DLSSG + FlipMeter，由 OptiScaler 负责出帧。两者复用同一个 P3 插件。
B 要求现有配置已经是 4×、153 FPS、启用 FSR Fields 和 UI 插值。保持两轮画质选项一致。
若 B 的 last_generation 不是 Fields 4x，或 frame_index_4x 不是 true，就不能确认目标路径生效。
last_limit_us 在 4×、153 FPS 下预期为 26144。切菜单、失去焦点或退出游戏可能改变最后记录。
profile_consistent 只核对采集首尾的日志及前台状态，不能确认每次驱动通知都成功。
对比 summary.json 的 jitter_ms、p99_ms、missing、above_10ms 以及主观转镜头体验。
允许撕裂时 DisplayedTime 表示显示事件间隔，不能据此计算面板实际完整帧数。
"""

def pack(root,game):
    folder=root/NAME
    folder.mkdir(parents=True,exist_ok=False)
    shutil.copyfile(HERE/'p5_yysls.py',folder/'p5_yysls.py')
    for name,action in [('A-Nvngx','A'),('B-FlipMeter','B'),('Status','status'),('Capture','capture')]:
        (folder/(name+'.cmd')).write_text('@echo off\nchcp 65001 >nul\nsetlocal\nset "PYTHONUTF8=1"\n'
             f'python -I -B "%~dp0p5_yysls.py" {action}\npause\n',encoding='ascii')
    (folder/'README.txt').write_text(README,encoding='utf-8-sig')
    with TemporaryDirectory() as td:
        fake=Path(td)
        (fake/DLL).parent.mkdir(parents=True)
        for file in ('yysls.exe','dxgi.dll',DLL):
            (fake/file).touch()
        src=(game/'OptiScaler.ini').read_bytes()
        ini=fake/'OptiScaler.ini'
        ini.write_bytes(src)
        switch(fake,'B')
        switch(fake,'A')
        check(src==ini.read_bytes(),'INI round trip failed')
    path=folder.with_suffix('.zip')
    with zipfile.ZipFile(path,'x',compression=zipfile.ZIP_DEFLATED) as archive:
        for file in sorted(folder.iterdir()):
            archive.write(file,NAME+'/'+file.name)
    with zipfile.ZipFile(path) as archive:
        check(archive.testzip() is None and len(archive.namelist())==6,'archive mismatch')
    print(path)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('out',type=Path)
    args=parser.parse_args()
    pack(args.out,GAME)
