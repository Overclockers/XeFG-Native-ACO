"""Screen isolated 4K candidates serially. Never install a winner or rewrite resources."""
import argparse
import json
from pathlib import Path
import statistics
import subprocess
import sys

from candidate import OUT, DLL, digest, E26B_DLL, PAIR_TRIALS, paired_trial
from replay import require

HERE=Path(__file__).resolve().parent


def trial_route(cfg, width=None):
    require(not cfg.get('fault'),'fault builds cannot be timed')
    names={v['variant'] for v in cfg['variants'].values()}
    if names.intersection(PAIR_TRIALS):
        paired_trial(cfg)
        require(width is None,'paired trial is 4K only')
        return ['--expect','fused-785-pair']
    if cfg.get('extents'):
        routes={1920:('787','759-1080','1080','1280','720'),3440:('788','759-ultra','1440','2293','960')}
        enabled=cfg['extents']
        require(set(enabled)<=routes.keys() and len(enabled)==len(set(enabled)), 'unknown extent')
        require({routes[w][0]:routes[w][1] for w in enabled}==
                {rid:v['variant'] for rid,v in cfg['variants'].items()},'incorrect extent resources')
        if width is None and len(enabled)==1:
            width=enabled[0]
        require(width in enabled, 'specify --width for a combined build')
        rid,_,*size=routes[width]
        return ['--expect',f'fused-{rid}-plain','--size',str(width),*size]
    require(width is None,'--width requires a protected extent build')
    if names=={'759-1080'}:
        return ['--expect','fused-759-1920','--size','1920','1080','1280','720']
    if names=={'759-ultra'}:
        return ['--expect','fused-759-3440','--size','3440','1440','2293','960']
    require(not names.intersection({'759-1080','759-ultra'}),'unexpected extent combination')
    if cfg.get('paired'):
        require(set(cfg['variants'])=={'784','785','786'},'missing paired kernel')
        return ['--expect','fused-785-pair']
    return ['--expect','fused-758-plain']


def repeat_uncertain(folder, name, runtime, host, base):
    """Append at most one independent confirmation of unresolved E26b loads."""
    from acceptance import timed, primary
    from verify_dll import verify_e26b
    full=folder/(name+'-confirm')
    repeat=folder/(name+'-repeat')
    build=OUT/name
    cfg=json.loads((build/'build.json').read_bytes())
    slot,info=paired_trial(cfg)
    plugin=build/'bin'/DLL
    elf=OUT/'images'/info['variant']/'public.elf'
    require(digest(base)==E26B_DLL and cfg['plugin']==digest(plugin) and not cfg['probe']
            and digest(elf)==info['sha256'],'E26b replay identity changed')
    verify_e26b(base)
    verify_e26b(plugin,experiment=(slot,elf))
    pins,_,report=timed(full,E26B_DLL,cfg['plugin'],3840)
    require(pins['host']==digest(host) and set(report)=={'idle','light','heavy','async'},
            'wrong host or incomplete first confirmation')
    loads=[k for k in pins['loads'] if not report[k]['fg_mean']['repeatable_gain']]
    require(loads and not repeat.exists(),'unneeded or duplicate confirmation')
    cmd=[sys.executable,'-B',HERE/'replay.py','--out',repeat,'--base',base,'--host',host,
         '--test',plugin,'--runtime',runtime,*trial_route(cfg),
         '--samples','480','--verify','480','--loads',*loads]
    with (folder/(name+'-repeat.txt')).open('xb') as log:
        subprocess.run(cmd,stdout=log,stderr=subprocess.STDOUT,check=True)
    final=json.loads((repeat/'summary.json').read_bytes())
    require(set(final)==set(loads),'incomplete confirmation')
    loss=any(v['repeatable_loss'] for s in final.values() for v in s.values())
    status='regression' if loss else 'inconclusive'
    if not loss and all(s['fg_mean']['repeatable_gain'] for s in final.values()):
        primary(full,E26B_DLL,cfg['plugin'],repeat=repeat)
        status='needs-audit'
    return dict(name=name,dll=cfg['plugin'],repeat={k:v['fg_mean'] for k,v in final.items()},status=status)


def screen(folder, name, runtime, host, base, width=None):
    build=OUT/name
    cfg=json.loads((build/'build.json').read_bytes())
    plugin=build/'bin'/DLL
    require(cfg['plugin']==digest(plugin) and not cfg['probe'], 'unexpected plugin')
    require(cfg['variants'] or cfg.get('graph') in ('reuse','barriers'),'missing candidate identity')
    route=trial_route(cfg,width)
    if set(cfg['variants']) in ({'784'},{'785'}):
        from verify_dll import verify_e26b
        slot,info=paired_trial(cfg)
        require(digest(base)==E26B_DLL,'wrong E26b control DLL')
        verify_e26b(base)
        verify_e26b(plugin,experiment=(slot,OUT/'images'/info['variant']/'public.elf'))
    for rid,variant in cfg['variants'].items():
        image=OUT/'images'/variant['variant']
        require(variant['sha256']==digest(image/'public.elf'), 'unexpected kernel')
        stats=dict(line[5:].split('=',1) for line in (image/'stats').read_text().splitlines()
                   if line.startswith('stat:'))
        require(all(int(stats[k])==0 for k in ['Scratch size','Spilled SGPRs','Spilled VGPRs']),
                'spilling candidate')
    record={'name':name,'dll':cfg['plugin'],'graph':cfg.get('graph'),
            'variants':[v['variant'] for v in cfg['variants'].values()]}
    def run(stage,samples,loads):
        dest=folder/(name+'-'+stage)
        cmd=[sys.executable,'-B',HERE/'replay.py','--out',dest,'--base',base,'--host',host,
             '--test',plugin,'--runtime',runtime,*route,
             '--samples',str(samples),'--verify','8' if samples==192 else '480','--loads',*loads]
        if '540-joint' in record['variants']:
            cmd.append('--fixed-phases')
        with (folder/(name+'-'+stage+'.txt')).open('wb') as log:
            proc=subprocess.run(cmd,stdout=log,stderr=subprocess.STDOUT)
        if proc.returncode:
            raise ValueError(f'Failed {name} {stage}, see transcript')
        summary=json.loads((dest/'summary.json').read_bytes())
        record[stage]={k:v['fg_mean'] for k,v in summary.items()}
        return summary
    def regressions(summary):
        return any(s[key]['repeatable_loss'] for s in summary.values()
                   for key in ('batch_mean','batch_p95','first_mean','first_p95','fg_p95'))
    probe=run('screen',192,['idle','async'])
    if regressions(probe) or any(s['fg_mean']['repeatable_loss'] for s in probe.values()):
        return dict(record,status='regression')
    def promising(s):
        d=s['fg_mean']['saved']
        # Both crossover orders must beat the measured A/A envelope before
        # extending a short screening run. Retention still requires all pairs.
        return min(statistics.mean(d[:2]),statistics.mean(d[2:]))>s['fg_mean']['control']
    if not any(promising(s) for s in probe.values()):
        return dict(record,status='inconclusive')
    full=run('confirm',480,['idle','light','heavy','async'])
    if regressions(full) or any(s['fg_mean']['repeatable_loss'] for s in full.values()):
        return dict(record,status='regression')
    # An explicit physical trace, tensor and compatibility checks remain mandatory.
    return dict(record,status='needs-audit' if all(s['fg_mean']['repeatable_gain']
                for s in full.values()) else 'inconclusive')


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--out',required=True,type=Path)
    p.add_argument('--runtime',required=True,type=Path)
    p.add_argument('--host',default=OUT/'host/street.exe',type=Path)
    p.add_argument('--base',default=OUT/'base/bin'/DLL,type=Path)
    p.add_argument('--width',type=int,choices=[1920,3440])
    p.add_argument('--repeat',action='store_true',help='Recheck unresolved loads in an existing E26b study')
    p.add_argument('names',nargs='+')
    a=p.parse_args()
    require(len(a.names)==len(set(a.names)) and all(s.isalnum() for s in a.names),'candidate names')
    if a.repeat:
        require(a.width is None and (a.out/'index.jsonl').is_file(),'expected an existing UHD study')
    else:
        a.out.mkdir(parents=True,exist_ok=False)
    failures=0
    for name in a.names:
        try:
            item=(repeat_uncertain(a.out,name,a.runtime,a.host,a.base) if a.repeat
                  else screen(a.out,name,a.runtime,a.host,a.base,a.width))
        except (ValueError,OSError,KeyError) as error:
            item={'name':name,'status':'failed','error':str(error)}
            failures+=1
        with (a.out/('repeats.jsonl' if a.repeat else 'index.jsonl')).open('a') as log:
            log.write(json.dumps(item)+'\n')
        print(name,item['status'],flush=True)
    if failures:
        raise SystemExit(f'{failures} experiment(s) failed')


if __name__=='__main__':
    main()
