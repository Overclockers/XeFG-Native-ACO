"""Local-only offline inputs. Verify every member before use or restoration."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import zipfile

ROOT=Path(__file__).resolve().parents[3]
FIX=ROOT/'obj/gfx12/fixtures'
PINS=Path(__file__).with_name('v2_assets.sha256')
ARCHIVES=('round168-image-kernels','round228-scatter','round269-luma-cache','round307-compose-groups',
          'round382-evidence','fg-projection-coverage-evidence','fg-phase-reuse-evidence')
DRIVERS=('radv_shader_args','radv_pipeline','radv_nir_lower_descriptors')
GENERIC=('r362/scatter','r362/padded','r430/gate','r623/variants/bias','r458/control',
         'aco-p01/feature8','aco-p01/compose8')


def members():
    yield from ('experiments/native-aco/results/'+s+'.zip' for s in ARCHIVES)
    yield 'experiments/native-aco/rdna3/fixtures.zip'
    yield 'obj/r362/materials/manifest.json'
    for variant in GENERIC+('r529/fullframe',):
        for name in ('mapped.spv','entry.s','pal.note')+(() if variant=='r529/fullframe' else ('body.bin','public.elf')):
            yield 'obj/'+variant+'/'+name
    for tag in ('r238','r362'):
        for name in ('libvulkan_radeon.so','compile-only.json',*(s+'.c' for s in DRIVERS)):
            yield 'obj/'+tag+'/driver/'+name
    for stem in DRIVERS:
        yield 'obj/r238/driver/'+stem+'.o'
    yield 'obj/aco-p01/feature8/custom.s'
    yield 'obj/aco-p01/compose8/stock.s'
    for name in ('AmdExtD3D.h','AmdExtD3DDeviceApi.h','AmdExtD3DCommandListMarkerApi.h',
                 'palPipelineAbi.h','palPipelineAbiMetadata.h'):
        yield 'sdk/'+name


def pins():
    expected={name:h for h,name in (line.split('  ',1) for line in PINS.read_text().splitlines())}
    if sorted(expected)!=sorted(members()):
        raise ValueError('unexpected manifest')
    return expected


def checked(data,key,expected):
    if sha256(data).hexdigest()!=expected[key]:
        raise ValueError(('changed input',key))
    return data


def verify(root):
    expected=pins()
    for key in expected:
        data=checked((root/key).read_bytes(),key,expected)
        if key.endswith('compile-only.json'):
            if json.loads(data)['ICD']['library_path']!='./libvulkan_radeon.so':
                raise ValueError(key)
    print(len(expected),'offline inputs match',root,flush=True)


def pack(root,path):
    verify(root)
    expected=pins()
    path.parent.mkdir(exist_ok=True,parents=True)
    with zipfile.ZipFile(path,'x',compression=zipfile.ZIP_DEFLATED,compresslevel=6) as z:
        for key in sorted(expected):
            z.writestr(key,checked((root/key).read_bytes(),key,expected))
    with zipfile.ZipFile(path) as z:
        for key in expected:
            checked(z.read(key),key,expected)
    print(path,sha256(path.read_bytes()).hexdigest())


def restore(root,path):
    expected=pins()
    with zipfile.ZipFile(path) as z:
        if sorted(z.namelist())!=sorted(expected):
            raise ValueError('missing, duplicate or unexpected member')
        for key in expected:
            checked(z.read(key),key,expected)
        root.mkdir(parents=True,exist_ok=False)
        for key in expected:
            dst=root/key
            dst.parent.mkdir(exist_ok=True,parents=True)
            with dst.open('xb') as f:
                f.write(checked(z.read(key),key,expected))
    verify(root)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=['verify','pack','restore'])
    p.add_argument('--fixtures',type=Path,default=FIX)
    checkout=ROOT.parents[1] if ROOT.parent.name=='obj' and (ROOT/'.git').is_file() else ROOT
    p.add_argument('--archive',type=Path,default=checkout/'bin/offline/native-aco-inputs-v2.zip')
    args=p.parse_args()
    if args.action=='verify':
        verify(args.fixtures)
    else:
        (pack if args.action=='pack' else restore)(args.fixtures,args.archive)
