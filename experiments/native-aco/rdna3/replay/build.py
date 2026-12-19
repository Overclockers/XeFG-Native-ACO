"""Build the standalone Navi 31 replay from an x64 Visual Studio developer prompt."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
PLUGIN = 'dlssg_to_xefg_intel_is_better.dll'


def build(plugin, tail_test):
    output = ROOT / 'obj' / 'replay' / ('tail' if tail_test else 'standard')
    output.mkdir(parents=True, exist_ok=True)
    for entry, target, name in [('meshVS', 'vs_5_0', 'mesh_vs'), ('meshPS', 'ps_5_0', 'mesh_ps'),
                                ('screenVS', 'vs_5_0', 'screen_vs'), ('postPS', 'ps_5_0', 'post_ps')]:
        subprocess.run(['fxc', '/nologo', '/Ges', '/O3', '/T', target, '/E', entry,
                        '/Fh', name + '.h', '/Vn', name, HERE / 'street.hlsl'], cwd=output, check=True)
    subprocess.run(['cl', '/nologo', '/DUNICODE', '/D_UNICODE', '/D_CRT_SECURE_NO_WARNINGS',
                    '/O2', '/EHsc', '/std:c++20', '/W4', '/I.', '/I', ROOT / 'src',
                    '/I', ROOT / 'third_party/Vulkan-Headers/include', HERE / 'host.cpp',
                    '/Fe:street.exe', '/link', 'd3d12.lib', 'dxgi.lib', 'bcrypt.lib', 'user32.lib'],
                   cwd=output, check=True)
    csc = Path(os.environ['WINDIR']) / 'Microsoft.NET/Framework64/v4.0.30319/csc.exe'
    defines = ['/define:TAIL_TEST'] if tail_test else []
    subprocess.run([csc, '/nologo', '/platform:x64', '/r:System.IO.Compression.FileSystem.dll',
                    '/out:Run-Navi31.exe', *defines, HERE.parent / 'ReplayCheck.cs'], cwd=output, check=True)
    if plugin.resolve() != (output / PLUGIN).resolve():
        shutil.copyfile(plugin, output / PLUGIN)
    rows = (HERE / 'runtime.sha256').read_text(encoding='ascii').splitlines()
    for name in ['street.exe', PLUGIN]:
        rows.append(hashlib.sha256((output / name).read_bytes()).hexdigest() + '  ' + name)
    (output / 'inputs.sha256').write_text('\n'.join(rows) + '\n', encoding='ascii')
    print('Built', output / 'Run-Navi31.exe')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--plugin', type=Path, default=ROOT / 'bin/Release' / PLUGIN)
    parser.add_argument('--tail-test', action='store_true', help='Use with AcoNavi31TailTest=true')
    args = parser.parse_args()
    if not args.plugin.is_file():
        parser.error('Build the plugin first or specify --plugin PATH')
    build(args.plugin, args.tail_test)
