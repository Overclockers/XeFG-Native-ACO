"""Build the two-button B kit for the existing YYSLS install, using its exact INI as baseline."""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
import zipfile

from build import ROOT, sha
from p5_yysls import DLL, GAME, HERE, check, settings

NAME='YYSLS-B-4x-Uncapped'
P3='70cc8c8d9658b397785487dbe774e7c2cdb6d17b64f36429ca6b5c1015ccca50'
README="""燕云十六声 · B 方案 · RX 9070 XT
退出游戏，双击 01-Enable-B.cmd，正常启动游戏，使用无边框全屏。
恢复原来的 NvngxFG 和 153 FPS 时，退出游戏后双击 02-Restore.cmd。

B 使用 DLSSG 输入、OptiScaler Flip Meter 输出、FSR Fields P3 和 4×。
关闭 OptiScaler 的 FramerateLimit，保留游戏及显卡驱动自己的设置。
想重新锁帧时，在游戏内把 OptiScaler 限帧改回 153 即可继续用 B。
切换交换链需要重新启动游戏。无需手动采集，不改驱动或注册表。

本包匹配现有 Win64r 安装与本机 Python。两个入口只改 FGInput、FGOutput 和 FramerateLimit。
写入前在游戏目录备份原 INI。恢复入口只还原这三个字段，不覆盖其他画质调整。
files 下包含已验证的 P3 DLL 以及预设好的 B 配置副本，当前安装已经有相同 DLL，无需手动覆盖。
"""

def build_kit(dest):
    base=dest/NAME
    files=base/'files'
    files.mkdir(parents=True,exist_ok=False)
    plugin=ROOT/'obj/mlfg-p0/p3/release/bin'/DLL.name
    check(sha(plugin)==P3==sha(GAME/DLL),'installed plugin differs from the P3 test build')
    ini=(GAME/'OptiScaler.ini').read_bytes()
    mode,preset=settings(ini,'B',0)
    check(mode=='A' and settings(preset,'A',153)[1]==ini,'unexpected baseline')
    (files/'OptiScaler.ini').write_bytes(preset)
    (files/DLL).parent.mkdir(parents=True)
    shutil.copyfile(plugin,files/DLL)
    for src in (ROOT/'LICENSE',ROOT/'NOTICE.md',HERE/'p5_yysls.py'):
        shutil.copyfile(src,files/src.name)
    (base/'README.txt').write_text(README,encoding='utf-8-sig')
    actions=[('01-Enable-B','B --fps 0'),('02-Restore','A --fps 153')]
    for name,args in actions:
        (base/(name+'.cmd')).write_text('@echo off\nsetlocal\nchcp 65001 >nul\n'
            f'python -I -B "%~dp0files\\p5_yysls.py" {args}\nif errorlevel 1 (pause & exit /b 1)\n'
            'timeout /t 3 /nobreak >nul\n',encoding='ascii')
    path=dest/(NAME+'.zip')
    with zipfile.ZipFile(path,'x',compression=zipfile.ZIP_DEFLATED) as z:
        for f in sorted(base.rglob('*')):
            if f.is_file():
                z.write(f,f.relative_to(dest))
    with TemporaryDirectory() as tmp:
        root=Path(tmp)
        with zipfile.ZipFile(path) as z:
            check(z.testzip() is None and len(z.namelist())==8,'bad archive')
            z.extractall(root)
        kit=root/NAME/'files'
        check(sha(kit/DLL)==P3,'DLL mismatch')
        fake=root/'test game'
        (fake/DLL).parent.mkdir(parents=True)
        for f in (DLL,'dxgi.dll','yysls.exe'):
            (fake/f).touch()
        active=fake/'OptiScaler.ini'
        active.write_bytes(ini)
        for (_,args),expected in zip(actions,[(kit/'OptiScaler.ini').read_bytes(),ini]):
            subprocess.run([sys.executable,'-I','-B',kit/'p5_yysls.py',*args.split(),'--game',fake],check=True)
            check(active.read_bytes()==expected,'profile round trip failed')
        check(len(list(fake.glob('*.bak-fields-*')))==2,'missing backups')
    print(path,sha(path))


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('out',type=Path)
    build_kit(parser.parse_args().out.resolve())
