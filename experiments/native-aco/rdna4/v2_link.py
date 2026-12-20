"""Relink one V2 resource set against the exact Release or probe objects."""
import argparse
import json
import os
from pathlib import Path
import subprocess
from candidate import OUT, DLL, digest
from replay import require
from v2_build import CASES, resources, verify
from verify_dll import _verify

MSVC = Path('G:/Environment/VS2026/VC/Tools/MSVC/14.51.36231')
KITS = Path('G:/Windows Kits/10')
SDK = '10.0.26100.0'
RC = KITS/'bin'/SDK/'x64/rc.exe'
LINK = MSVC/'bin/HostX64/x64/link.exe'
LIB = [MSVC/'lib/x64', KITS/'Lib'/SDK/'um/x64', KITS/'Lib'/SDK/'ucrt/x64']
OBJECTS = 'WaveMatrix NetworkPort RealVendor D3D12OnVk Exports FrameGenerator Log Plugin Timing XeFG XeFGLoader'.split()


def link(name,case,probe=False,source=None,missing=None):
    require(name.isalnum(),name)
    require(case!='E88','planar phase experiment needs matching source overlay')
    require(missing is None or (case=='v6' and not probe and missing in (784,785,786)),
            'invalid missing-resource control')
    src=OUT/(source or ('E70P' if probe else 'E70A'))
    cfg=verify(src/'bin'/DLL,probe)
    require(case not in ('E71','E78c') or (probe and cfg.get('audit')), 'diagnostics only')
    def local_input(p):
        return OUT/'fixtures/sdk'/Path(p).name if p.endswith('.h') else Path(p)
    require(cfg['case']=='v6' and all(digest(local_input(p))==h for p,h in cfg['dependencies'].items()),
            'stale dependency or unexpected control')
    entries,variants=resources(case)
    out=OUT/name
    out.mkdir(exist_ok=False)
    (out/'bin').mkdir()
    plugin=out/'bin'/DLL
    obj=[src/'obj'/(s+'.obj') for s in OBJECTS]
    navi=src/'obj/NativeAcoNavi31.res'
    inputs=[*obj,navi,LINK,RC]
    hashes={str(p):digest(p) for p in inputs}
    rc=out/'NativeAco.rc'
    res=out/'NativeAco.res'
    # Use explicit numeric slots and absolute names. The unchanged Navi31
    # resource is linked separately, just as in the original project.
    rc.write_text(''.join(f'{i} RCDATA "{p.as_posix()}"\n' for i,p in entries.items() if i<1000 and i!=missing))
    cmd1=[str(RC),'/D','_UNICODE','/D','UNICODE','/l0x0409','/nologo','/fo'+str(res),str(rc)]
    deps=next(Path(p).parent for p in cfg['dependencies'] if p.endswith('dxil-converter.lib'))
    libs=('d3d12 dxgi dxil-spirv-c-static dxil-converter spirv-module glslang-spirv-builder llvm-bc '
          'bc-decoder dxbc-spirv dxil-utils dxil-debug kernel32 user32 gdi32 winspool comdlg32 '
          'advapi32 shell32 ole32 oleaut32 uuid odbc32 odbccp32').split()
    cmd2=[str(LINK),'/ERRORREPORT:QUEUE','/OUT:'+str(plugin),'/NOLOGO','/LIBPATH:'+str(deps),
          *(s+'.lib' for s in libs),'/MANIFEST',"/MANIFESTUAC:level='asInvoker' uiAccess='false'",
          '/manifest:embed','/DEBUG','/PDB:'+str(plugin.with_suffix('.pdb')),'/SUBSYSTEM:WINDOWS',
          '/OPT:REF','/OPT:ICF','/LTCG:incremental','/LTCGOUT:'+str(out/'candidate.iobj'),
          '/TLBID:1','/DYNAMICBASE','/NXCOMPAT','/IMPLIB:'+str(plugin.with_suffix('.lib')),
          '/MACHINE:X64','/PDBALTPATH:%_PDB%','/DLL',str(navi),str(res),*map(str,obj)]
    with (out/'link.log').open('xb') as log:
        for cmd in (cmd1,cmd2):
            env=dict(os.environ,LIB=';'.join(map(str,LIB)),
                     PATH=os.pathsep.join([str(RC.parent),str(LINK.parent),os.environ['PATH']]))
            subprocess.run(cmd,cwd=out,env=env,
                           stdout=log,stderr=subprocess.STDOUT,check=True)
    require(_verify(plugin,entries,missing)==254-int(missing is not None) and (b'PortProfileBegin' in plugin.read_bytes())==probe,
            'relinked image mismatch')
    cfg.update(case=case,plugin=digest(plugin),variants=variants,slots={str(k):digest(v) for k,v in entries.items()},
               objects=hashes,link=[cmd1,cmd2],parent=digest(src/'build.json'))
    if missing is not None:
        cfg['fault']='missing'+str(missing)
        del cfg['slots'][str(missing)]
    (out/'build.json').write_text(json.dumps(cfg,indent=2))
    if missing is None:
        verify(plugin,probe)
    print(name,cfg['plugin'],flush=True)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('name')
    p.add_argument('case',choices=CASES)
    p.add_argument('--probe',action='store_true')
    p.add_argument('--source')
    p.add_argument('--missing',type=int,choices=[784,785,786])
    link(**vars(p.parse_args()))
