"""Build one isolated experimental DLL. Never change the shipping resource directory."""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import zipfile

ROOT = Path(__file__).resolve().parents[3]
OUT = ROOT/'obj/gfx12'
DLL = 'dlssg_to_xefg_intel_is_better.dll'
BASELINE = '2e8290e048cbb691be1ff251614fe93f1c1642a5'
# Frozen E25 control plus probe-only projection readback. The original
# slot-replacement studies must not accidentally exercise a newer product route.
CONTROL = 'c1606c16b4936dfcd170ff956dc2248f6690a8a6'
E45D = '0df999f7ed3537711f7753368eca47344bea4f9c'
E26B = '8ff4ab1f94fb4dc55b52007c42fc6a931868abbc'
REBASED = '0a618c337d12ea1b06cc7e8834d500de53ebdb33'
# Historical run manifests identify pre-rebase commits. Recreate their inputs
# from main's history, so an ordinary full clone needs no private backup ref.
ARCHIVE_SOURCES = {
    CONTROL: 'c276939aa9eb801fe344b1ee0ae9b5fff84f03b6',
    E45D: '2d45e984391ec0378beb4c563ff0fd82aae425e7',
    E26B: 'c781826ef29cb30aeb57c2b03e2b265a8b00cc89',
}
NAVI31_FIX = '58c00c3f7ed6e6909355a0ebcf595b1db780f9ac'
REBASED_DLL = 'd3d71ab222ff97dc89d1069064b604774893549f82b045b9b47a860b92f46579'
REBASED_FEATURES = ('783-hoist','783-quadd','783-rowd','783-quadflag')
PAIR_TAILS = ('758-weights','758-select','758-joint','758-loop','758-narrow')
PAIR_FEATURES = ('783-matrix','783-matrix2','783-dot4','783-dot8','783-trim','783-words','783-both',
                 '783-linear','783-ahead','783-stage','783-gather','783-stagedgather')
PAIR_TRIALS = {**dict.fromkeys(PAIR_TAILS,(758,785,'tail-pair')),
               **dict.fromkeys(PAIR_FEATURES+REBASED_FEATURES,(783,784,'feature-pair'))}
E26B_DLL = '1d632e31d79f082388b8374e3ea01a1de3f4e0ae95209f74ed68f860814f7635'


def paired_trial(cfg):
    """Validate the template, actual numeric resource and archived product revision."""
    if (cfg.get('paired') or cfg.get('extents') or cfg.get('graph')
            or cfg.get('fault') or len(cfg['variants'])!=1):
        raise ValueError('Expected an isolated paired build')
    (key,info),=cfg['variants'].items()
    template,slot,_=PAIR_TRIALS[info['variant']]
    if cfg.get('revision')!=(REBASED if info['variant'] in REBASED_FEATURES else E26B):
        raise ValueError('Wrong paired trial revision')
    if key!=str(slot) or info['id']!=template:
        raise ValueError('Unexpected paired resource mapping')
    return slot,info
ELF = {540:'flow-cells', 644:'column-unet-10', 645:'column-window-0', 734:'sdk-7456', 745:'feature-jitter-sdk-rounding',
       648:'column-window-3', 671:'decoder-padded-9', 736:'sdk-7475', 758:'tail-compose', 759:'tail-compose-1440', 783:'feature-wide-fullframe'}


def digest(file):
    return hashlib.sha256(file.read_bytes()).hexdigest()


def archive_source(revision, archive):
    """Export the frozen build inputs, including the original Navi 31 tails."""
    ref=ARCHIVE_SOURCES.get(revision,revision)
    paths=['dlssg-to-xefg.sln','dlssg-to-xefg.vcxproj','src','experiments/native-aco']
    cmd=['archive','--format=zip']
    if ref==revision:
        subprocess.run(['git',*cmd,'-o',archive,ref,'--',*paths],cwd=ROOT,check=True)
        return
    def git(*args):
        return subprocess.check_output(['git',*args],cwd=ROOT)
    changed=git('diff','--name-only',BASELINE,NAVI31_FIX,'--',*paths).decode().splitlines()
    manifest='experiments/native-aco/resources.sha256'
    with zipfile.ZipFile(io.BytesIO(git(*cmd,BASELINE,'--',*changed))) as old:
        restore={p:old.read(p) for p in changed}
    # Preserve the newly added RDNA 4 entries in each historical manifest.
    pins={line.split()[1]:line for line in restore.pop(manifest).splitlines(keepends=True)}
    tails={p.encode() for p in changed if p.endswith('.elf')}
    with zipfile.ZipFile(io.BytesIO(git(*cmd,ref,'--',*paths))) as src, zipfile.ZipFile(archive,'x') as dest:
        for entry in src.infolist():
            name=entry.filename
            data=restore.pop(name) if name in restore else src.read(entry)
            if name==manifest:
                data=b''.join(pins[line.split()[1]] if line.split()[1] in tails else line
                              for line in data.splitlines(keepends=True))
            dest.writestr(entry,data)
    if restore:
        raise ValueError('Missing historical source files: '+str(sorted(restore)))


def build(name, variants, sdk, msbuild, probe=False, fault=None, graph=None, baseline=False, paired=False, specialized=False, control=False, extents=None, dependencies=None, projection_masks=False):
    if not name.isalnum():
        raise ValueError(name)
    paired=paired or specialized
    deps=dependencies.resolve() if dependencies else ROOT
    isolated=bool(set(variants).intersection(PAIR_TRIALS))
    if projection_masks and not (probe and isolated and variants[0] in REBASED_FEATURES):
        raise ValueError('Projection masks require a rebased paired probe')
    trial_fault=(len(variants)==1 and variants[0] in PAIR_FEATURES and not probe
                 and fault in ('missing784','missing785','missing786','decline785','copy'))
    if isolated and (len(variants)!=1 or paired or control or (fault and not trial_fault)
                     or baseline or graph or extents):
        raise ValueError('Use one paired resource in isolation')
    extent_faults={'missing787':1920,'missing788':3440}
    if fault in extent_faults and (not extents or extent_faults[fault] not in extents):
        raise ValueError('Inject a failure only for an enabled extent')
    if extents and (paired or (fault and fault not in extent_faults) or graph or variants or control or baseline):
        raise ValueError('Use dedicated 508 routes separately')
    pair_faults={'missing784':'FEATURE_PAIR','missing785':'TAIL_PAIR','missing786':'COMPOSE_PAIR'}
    if fault in (*pair_faults,'decline785') and not (paired or trial_fault):
        raise ValueError('Use a paired build for projection failure injection')
    if paired:
        import compact
        if variants or (fault and fault not in (*pair_faults,'decline785')) or graph or baseline:
            raise ValueError('The guarded pair route is a complete candidate')
        resources=dict(compact.RESOURCES)
        if specialized:
            resources['783-sparse']=resources.pop('783-omit1')
        variants=list(resources)
    if ('644-octets' in variants)!=('758-octets' in variants):
        raise ValueError('The layer 10 octet layout requires both the producer and the fused tail')
    dual={'783-dual','758-dual','736-dual'}
    if dual.intersection(variants) and set(variants)!=dual:
        raise ValueError('Dual projection certificates require both consumers')
    camera={'783-camera','758-camera','736-camera'}
    if camera.intersection(variants) and set(variants)!=camera:
        raise ValueError('Camera projection certificates require both consumers')
    for mode in ('omit1','omit2'):
        producer=('783-'+mode in variants) or (mode=='omit1' and bool({'783-compact','783-sparse'} & set(variants)))
        if producer!=('758-'+mode in variants or (mode=='omit1' and '758-packed' in variants)):
            raise ValueError('Partial projection storage needs both matching kernels')
    if '758-packed' in variants and set(variants)!={'783-sparse','758-packed','736-omit1'}:
        raise ValueError('Packed interpolation is a guarded sparse-projection trial')
    build_dir = OUT/name
    source = build_dir/'srcroot'
    source.mkdir(parents=True, exist_ok=False)
    aco = Path('experiments/native-aco')
    projects=('dlssg-to-xefg.sln','dlssg-to-xefg.vcxproj')
    revision=BASELINE if baseline else E45D if extents else CONTROL if control or variants or graph or fault else None
    if isolated:
        revision=REBASED if variants[0] in REBASED_FEATURES else E26B
    if revision:
        if baseline and (variants or fault or graph or control):
            raise ValueError('The frozen source cannot be combined with candidate edits')
        archive=build_dir/'baseline.zip'
        archive_source(revision,archive)
        with zipfile.ZipFile(archive) as z:
            z.extractall(source)
    else:
        for filename in projects:
            shutil.copyfile(ROOT/filename, source/filename)
        shutil.copytree(ROOT/'src', source/'src')
        shutil.copytree(ROOT/aco, source/aco, ignore=shutil.ignore_patterns('results','__pycache__'))
    replaced = {}
    if paired:
        compact.overlay(source,specialized)
    if extents:
        import extent_routes
        resources=extent_routes.overlay(source,extents)
        variants=list(resources)
    if graph:
        if fault or variants:
            raise ValueError('Test each graph edit independently')
        target=source/'src/NetworkPort.cpp'
        text=target.read_text(encoding='utf-8')
        if graph=='reuse':
            key='const bool reuseSkips = NativeAco::current == NativeAco::Mode::ReuseTailRows;'
            if text.count(key)!=1:
                raise ValueError(key)
            text=text.replace(key,key[:-1]+' || (r.nativeImages && !NativeAco::ReducedSet() && W==1920 && H==1080);')
        elif graph=='barriers':
            # The first four private pool buffers have a single writer each.
            # Retain the global barrier before the first and after the last pool,
            # all SDK transitions, and the entire decoder barrier sequence.
            key='PROBE_TENSOR(list,"unet",dst);\n\t\t\t\tUavBarrier(list);'
            start=text.index(key,text.index('const bool reuseSkips'))
            text=text[:start]+text[start:].replace(key,key.replace('UavBarrier(list);',
                 'UavBarrier(list, i<3 && !reuseSkips && r.nativeImages && !NativeAco::ReducedSet() ? dst.buffer.Get() : nullptr);'),1)
        target.write_text(text,encoding='utf-8')
    if fault:
        if fault in extent_faults:
            target=source/'src/NativeAco.rc'
            text=target.read_text()
            key=f'ID_ACO_TAIL_COMPOSE_W{extent_faults[fault]} RCDATA'
            line,=[s for s in text.splitlines(True) if s.startswith(key)]
            target.write_text(text.replace(line,''))
        elif fault in pair_faults:
            target=source/'src/NativeAco.rc'
            text=target.read_text()
            line,=[s for s in text.splitlines(True) if s.startswith('ID_ACO_'+pair_faults[fault]+' RCDATA')]
            target.write_text(text.replace(line,''))
        elif fault=='decline785':
            target=source/'src/NetworkPort.cpp'
            text=target.read_text(encoding='utf-8')
            key='if (r.pairProjection && (!pipe.pso || qhd)) return false;'
            if text.count(key)!=1:
                raise ValueError(key)
            target.write_text(text.replace(key,'if (r.pairProjection) return false;'),encoding='utf-8')
        elif fault=='split':
            if sorted(variants)!=['736-omit1','758-omit1','783-omit1']:
                raise ValueError('Use split only with all three E11a kernels')
            target=source/'src/NativeAco.rc'
            text=target.read_text()
            line,=[s for s in text.splitlines(True) if s.startswith('ID_ACO_TAIL_COMPOSE RCDATA')]
            target.write_text(text.replace(line,''))
        elif (variants or probe) and not trial_fault:
            raise ValueError('Use a separate fault control')
        if fault=='missing':
            target=source/'src/NativeAco.rc'
            text=target.read_text()
            line,=[s for s in text.splitlines(True) if s.startswith('ID_ACO_TAIL_COMPOSE_1440 RCDATA')]
            target.write_text(text.replace(line,''))
        elif fault=='copy':
            target=source/'src/NetworkPort.cpp'
            text=target.read_text(encoding='utf-8')
            key='const auto view = finalPass ? OutputView(r, target)'
            if text.count(key)!=1:
                raise ValueError(key)
            target.write_text(text.replace(key,'const auto view = false ? OutputView(r, target)'),encoding='utf-8')
    for variant in variants:
        if not variant or Path(variant).name != variant or variant == '..':
            raise ValueError(variant)
        image = OUT/'images'/variant
        info = json.loads((image/'manifest.json').read_bytes())
        rid = info['id']
        src = image/'public.elf'
        if info['variant'] != variant or digest(src) != info['sha256'] or rid in replaced:
            raise ValueError(variant)
        if variant in ('540-cache','540-joint'):
            import flow_trial
            flow_trial.overlay(source,variant=='540-joint')
        if variant in ('644-rows2','644-rows8'):
            import decoder_trials
            decoder_trials.overlay(source,int(variant[-1]))
        if variant in ('671-fuse10','671-audit10'):
            if probe!=(variant=='671-audit10'):
                raise ValueError('Use 671-audit10 only in the instrumented build')
            import decoder_fusion
            decoder_fusion.overlay(source,probe)
        if variant=='645-fuse1':
            import pool_fusion
            pool_fusion.overlay(source)
        if variant=='645-strips':
            import batch_pool
            batch_pool.overlay(source)
        if variant=='648-fuse4':
            import deep_fusion
            deep_fusion.overlay(source)
        if variant in ('759-1080','759-ultra') and not extents:
            import tail_extent
            tail_extent.overlay(source,variant)
            if probe:
                shutil.copyfile(ROOT/aco/'LayerProbe.h',source/aco/'LayerProbe.h')
        if not paired and variant in ('783-geometry','783-compact','783-offsets','783-sparse','783-dual','783-camera'):
            import projection
            projection.guard(source)
        if isolated:
            template,slot,stem=PAIR_TRIALS[variant]
            if rid!=template:
                raise ValueError('Unexpected PAL template for '+variant)
            rid=slot
        elif paired or extents:
            rid,_,stem=resources[variant]
        else:
            stem=ELF[rid]
        shutil.copyfile(src, source/aco/'elf'/(stem+'.elf'))
        replaced[rid] = info
    if extents and probe:
        shutil.copyfile(ROOT/aco/'LayerProbe.h',source/aco/'LayerProbe.h')
    if projection_masks:
        header=source/aco/'ProjectionAudit.h'
        text=header.read_text()
        anchor='if (!hits) continue;'
        if text.count(anchor)!=1:
            raise ValueError('Projection audit hook changed')
        header.write_text(text.replace(anchor,anchor+'\n'+Path(__file__).with_name('projection_masks.cpp.inc').read_text()))
    flags = ['/I"'+str(deps/'third_party'/s)+'"' for s in ['Vulkan-Headers/include','dxil-spirv']]
    if probe:
        flags.append('/DXEFG_LAYER_PROBE')
    cmd = [msbuild, 'dlssg-to-xefg.sln', '-m:4', '-nologo','-p:Configuration=Release',
           '-p:Platform=x64','-p:SkipDxilSpirv=true', '-p:AcoSdkInclude='+str(sdk.resolve()),
           '-p:DxilSpirvBuild='+str(deps/'obj/dxil-spirv'),
           '-p:IntDir='+(build_dir/'obj').as_posix()+'/',
           '-p:OutDir='+(build_dir/'bin').as_posix()+'/']
    with (build_dir/'msbuild.log').open('wb') as log:
        subprocess.run(cmd, cwd=source, env=dict(os.environ,CL=' '.join(flags)), stdout=log,
                       stderr=subprocess.STDOUT, check=True)
    info = dict(plugin=digest(build_dir/'bin'/DLL), probe=probe, variants=replaced, fault=fault, graph=graph, paired=paired,extents=extents,
                revision=revision or subprocess.check_output(
                    ['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip())
    if projection_masks:
        info['projection_masks']=digest(header)
    (build_dir/'build.json').write_text(json.dumps(info, indent=2))
    print(name, info['plugin'])


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('name')
    p.add_argument('variants', nargs='*')
    p.add_argument('--sdk',type=Path,required=True)
    p.add_argument('--dependencies',type=Path,help='Optional checkout with built dxil-spirv and submodule headers')
    p.add_argument('--msbuild',default='MSBuild.exe')
    p.add_argument('--probe',action='store_true')
    p.add_argument('--projection-masks',action='store_true',help='Count per-thread projection predicates in a separate audit')
    p.add_argument('--baseline',action='store_true')
    p.add_argument('--control',action='store_true',help='E25 control before paired projections')
    p.add_argument('--paired',action='store_true')
    p.add_argument('--specialized',action='store_true',help='Build E45d with an explicit guarded 4K route')
    p.add_argument('--extents',type=int,choices=[1920,3440],nargs='+')
    p.add_argument('--fault',choices=['missing','copy','split','missing784','missing785','missing786','decline785','missing787','missing788'])
    p.add_argument('--graph',choices=['reuse','barriers'])
    build(**vars(p.parse_args()))
