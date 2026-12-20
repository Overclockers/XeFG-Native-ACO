"""V2-only builds from a frozen export. Never mutate shipping files or old trials."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import zipfile

from candidate import ROOT, OUT, DLL, archive_source, digest
from replay import require
from verify_dll import slots, _verify

REV = 'a97e6707505901e6d861746fcb3d67430c26286e'
V6 = 'b02915ef7c7ce3093d55004782f122f74ed29821a139769f57c657c70a026399'
RAW = '35efc74fdbdec546edbea0d260d929059b39a479df07df5bbdab0324f8c431e1'
PINS = {
    '783-stagedgather': '7bfe01662f4d8861e54c5ef755c84a2ba1a6c590328765624af277386df6210d',
    '783-quadd': '2d4d122ed93da71fc54d56bff8f861c49266c7fe87b9ebe494dbb8b100fa4516',
    '783-quadflag': 'be0d0e8cfcd29663f7517213fb0d4059e8a0dc1c9ebab016697c0813d1610333',
    '783-capture': 'd605c2c7f6605bb2aa4a7abe943d6996a7e4193415498743427ab7cfa5ef1024',
    '758-capture': '9a344ceea8954a46b242a20dc69e47222e43079180ecbd9f25e019f812d754c8',
    '783-fixed': 'cbbb0b8aa331b2c7f65027f06e12e0bf602ce978514b4cb9c2fde154de6bb127',
    '758-fixed': '011a473e99dc21c210135b0992040362fff4e277b0703e821d4092c06761c1a7',
    '736-fixed': 'b9e698957fb03241a920f37955dee1823871445fbe0e4879577c1fb1cea52e4c',
    '758-vote': '65455aa590fdefad89088b21ec202c68d5cd13b972ed4af8ebfaff493fd94425',
    '758-skip': '42eddb829ca4dde9351e28b97a266819881643ed2203e21e37d9a68bc91022f7',
}
CASES = {'v6': {}, 'E67': {784:'783-quadd'}, 'E69': {784:'783-quadflag'}}
CASES.update(E71={784:'783-capture',785:'758-capture'},
             E73={784:'783-fixed',785:'758-fixed',786:'736-fixed'})
TEMPLATE = {784:783, 785:758, 786:736}
CASES.update(E77={785:'758-vote'},E78={785:'758-skip'})
PINS.update({
    '783-dualquad':'c7cccb15ccd3024f3bdc07039ec8aa81f35d67018d7f278b4ec73317242878dc',
    '758-dual':'97a6f6e5d893588a78d5befeb4138891c3f387fdcbdc757ef73569e12a3d4f39',
    '736-dual':'014f907182c358ba493bd1b374fd1c98dbec10cfacbb934a5b391383b47892e5',
    '783-camquad':'744aca2bf609154ee8deffe99b44c1304f8a3c91a168542e4e82979b0551ba62',
    '758-camera':'7cf1ad535f80d55e961e1cab860f0a95ade12a6c8055e09478024d7af0894c9c',
    '736-camera':'b9b5d965af1e839a185d828d77828ea5c1f98bb68e5f2ea32788e2a69f02b267',
})
CASES.update(E74={784:'783-dualquad',785:'758-dual',786:'736-dual'},
             E75={784:'783-camquad',785:'758-camera',786:'736-camera'})
PINS.update({
    '758-owned':'a50060347c96e09975970c29c02a6d6bf3923498a36d7a9641529e926e6502dc',
    '758-waveskip':'b5b6043e07ea5d7539f28876c1b89e1f70680253f2323623883318d91a479d1b',
    '758-interleave':'6ad98a6870a4272d5571cb2d0236741a5b91e5bf5cc213b92459ac508b00fc1d',
    '758-overlap':'7fb1231728b7e73b55e3655ee004d424cfd5c74fc5806c96ee9169e6149258d7',
    '758-counted':'8cb8682a897a4627ffce40ac573f57072fae9da358d89613da5dea506a3b448b',
})
CASES.update(E79a={785:'758-owned'},E79b={785:'758-waveskip'},
             E80a={785:'758-interleave'},E80b={785:'758-overlap'},E78c={785:'758-counted'})
PINS.update({
    '645-v2even':'2f0235e1fb890b203986a3426d9725dd584274450926b55b15d1fd167ef3de65',
    '646-v2even':'87b81facc389d6cf763712ae8dc4b87e92a0a5849e1f99fb0bf2cc31e2530241',
    '671-v2even':'a25d971100a27c5eaf92eb6b993246a3690218d11baabf038f9d66c1181d3ff9',
    '671-v2lane':'3b0f275276c9f31bae3351c7294fd6c128d9eebcb349f85e6bac68bae4fd50ac',
    '644-v2lane':'ed834a790c6d76af254b0c4e00dd406a35fcff0f905be97ebf886071ed45586f',
    '671-v2both':'0b01384306466ac9796cf0dd2b564ebd4ffc540d61172753cf720ae22687cccf',
})
TEMPLATE.update({k:k for k in (645,646,671,644)})
CASES.update(E82={645:'645-v2even',646:'646-v2even',671:'671-v2even'},
             E83={671:'671-v2lane',644:'644-v2lane'})
CASES['E85']={**CASES['E82'],**CASES['E83'],671:'671-v2both'}
PINS['540-planar']='8d1c2030566ba33086ebef7734c46767637f287ee7270cfe906298447580b1af'
TEMPLATE[540]=540
CASES['E88']={540:'540-planar'}
PINS['758-v2ilp']='6fb18ad74bf4d11bda59598ddd05f73f9c458ca4de1e3510ef974611054ac4a1'
CASES['E92c']={785:'758-v2ilp'}
PINS.update({
    '758-v2p21':'20ad30aecdab04a0c2d904c6fd634d06af09bed620f7e6c43cafc8a06e54ea87',
    '758-v2p22':'32c5d83166fe528bb8e23d8c2a5d922512247e41f704f95aae6bd073e3ccc14f',
    '758-v2p23':'8d52c7c5eb8e17aad47256990d5c762775209c587daa0cb4569e18a7c8138c49',
    '758-v2loop':'f8faee842dbfef26ee2816ba6c3d4f2b7d38472a1dd23ea8de9eb19d68b996f7',
})
# Earlier v2p labels used the historical unpaired alpha protocol. Keep the
# negative artifacts indexed, but forbid building a paired DLL from them.
CASES.update(E93d={785:'758-v2loop'})
PINS.update({
    '758-v2s21':'ce36e7eaefcb4ad93ca392adf3f49148e50bd125875f3b70f14bfe7308c718fb',
    '758-v2s22':'3532cb0069c9cb31bcdfd1d32947ec12ba9b7b743b2146673751bfc3c60a0058',
    '758-v2s23':'af0dd872c9f32bdf237e7435ff554dc39a8f0b69d366358dd82bd452abb65b01',
})
CASES.update(E93e={785:'758-v2s21'},E93f={785:'758-v2s22'},E93g={785:'758-v2s23'})


def resources(case):
    entries = slots()
    require(len(entries)==254 and digest(entries[784])==PINS['783-stagedgather'], 'wrong anchor')
    result = {}
    for slot, label in CASES[case].items():
        first, second = (OUT/d/label for d in ('images','recheck-v2'))
        info = json.loads((first/'manifest.json').read_bytes())
        if label.startswith('758-v2s'):
            original=(OUT/'images/758-omit1/trial.comp').read_text()
            for key in ('neighborhood[span*extent]', 'int n=span*offset.y',
                        'neighborhood,span*(row+r+t/3)'):
                require(original.count(key)==1,'unexpected pitch anchor')
                original=original.replace(key,key.replace('span',label[-2:]))
            require(all((folder/'trial.comp').read_text()==original for folder in (first,second)),
                    'pitch trial changed another expression')
        require(info==json.loads((second/'manifest.json').read_bytes()) and
                info['id']==TEMPLATE[slot] and info['variant']==label and info['sha256']==PINS[label],
                ('template, rebuild or pin mismatch', label))
        spv='shader.spv' if slot in (785,645,646,671,644,540) else 'mapped.spv'
        for key, name in [('sha256','public.elf'),('spv',spv),('body','body.bin')]:
            require(digest(first/name)==digest(second/name)==info[key], (label,key))
        entries[slot]=first/'public.elf'
        result[str(slot)]=info
    return entries,result


def verify(plugin, probe):
    cfg = json.loads((plugin.parents[1]/'build.json').read_bytes())
    require(cfg['revision']==REV and cfg['probe'] is probe and cfg['plugin']==digest(plugin)
            and cfg['schema']==2 and cfg['fault'] is None, 'wrong V2 build')
    entries,expected = resources(cfg['case'])
    require(cfg['variants']==expected and cfg['slots']=={str(k):digest(v) for k,v in entries.items()},
            'wrong V2 resource set')
    require(_verify(plugin,entries)==254, 'missing slot')
    return cfg


def build(name,case,dependencies,sdk,msbuild,probe,fault,audit=False):
    require(name.isalnum(),name)
    require((not audit or probe) and (case not in ('E71','E78c') or audit),'capture requires V2 probe')
    folder=OUT/name
    folder.mkdir(parents=True,exist_ok=False)
    source=folder/'srcroot'
    archive_source(REV,folder/'inputs.zip')
    with zipfile.ZipFile(folder/'inputs.zip') as z:
        z.extractall(source)
    entries,variants=resources(case)
    if audit:
        from v2_probe import overlay
        overlay(source)
    if case=='E88':
        from v2_flow import overlay
        overlay(source)
    for slot,original in slots().items():
        target=source/original.relative_to(ROOT)
        require(digest(target)==digest(original),('changed frozen input',slot))
        if slot in CASES[case]:
            shutil.copyfile(entries[slot],target)
    if fault=='decline785':
        file=source/'src/NetworkPort.cpp'
        old=b'if (r.pairProjection && (!pipe.pso || qhd)) return false;'
        src=file.read_bytes()
        require(src.count(old)==1,'guard moved')
        file.write_bytes(src.replace(old,b'if (r.pairProjection) return false;'))
    elif fault=='copy':
        file=source/'src/NetworkPort.cpp'
        old=b'const auto view = finalPass ? OutputView(r, target)'
        src=file.read_bytes()
        require(src.count(old)==1,'direct view guard moved')
        file.write_bytes(src.replace(old,b'const auto view = false ? OutputView(r, target)'))
    deps=dependencies.resolve()
    flags=['/I"'+str(deps/'third_party'/s)+'"' for s in ['Vulkan-Headers/include','dxil-spirv']]
    if probe:
        flags.append('/DXEFG_LAYER_PROBE')
    cmd=[str(msbuild),'dlssg-to-xefg.sln','-m:4','-nologo','-p:Configuration=Release',
         '-p:Platform=x64','-p:SkipDxilSpirv=true','-p:AcoSdkInclude='+str(sdk.resolve()),
         '-p:DxilSpirvBuild='+str(deps/'obj/dxil-spirv'),
         '-p:IntDir='+(folder/'obj').as_posix()+'/', '-p:OutDir='+(folder/'bin').as_posix()+'/']
    with (folder/'msbuild.log').open('xb') as log:
        subprocess.run(cmd,cwd=source,env=dict(os.environ,CL=' '.join(flags)),stdout=log,
                       stderr=subprocess.STDOUT,check=True)
    plugin=folder/'bin'/DLL
    require(_verify(plugin,entries)==254,'resource validation failed')
    require((b'PortProfileBegin' in plugin.read_bytes())==probe,'instrumentation mismatch')
    inputs=[msbuild,*sdk.glob('*.h'),*(deps/'obj/dxil-spirv/lib/Release').glob('*.lib')]
    cfg=dict(schema=2,case=case,revision=REV,archive=digest(folder/'inputs.zip'),probe=probe,
             plugin=digest(plugin),variants=variants,fault=fault,command=cmd,CL=flags,
             dependencies={str(p):digest(p) for p in sorted(inputs)},
             slots={str(k):digest(v) for k,v in entries.items()})
    if audit:
        cfg['audit']={str(p.relative_to(source)):digest(p) for p in
                      [source/'src/NetworkPort.cpp',source/'src/FrameGenerator.cpp',source/'src/DirectOutput.h',
                       *(source/'experiments/native-aco').glob('*.h')]}
    (folder/'build.json').write_text(json.dumps(cfg,indent=2))
    print(name,cfg['plugin'],flush=True)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('name')
    p.add_argument('case',choices=CASES)
    p.add_argument('--dependencies',type=Path,required=True)
    p.add_argument('--sdk',type=Path,default=OUT/'fixtures/sdk')
    p.add_argument('--msbuild',type=Path,required=True)
    p.add_argument('--probe',action='store_true')
    p.add_argument('--audit',action='store_true')
    p.add_argument('--fault',choices=['decline785','copy'])
    build(**vars(p.parse_args()))
