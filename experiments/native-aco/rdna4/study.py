"""Screen isolated 4K candidates serially. Never install a winner or rewrite resources."""
import argparse
import json
from pathlib import Path
import statistics
import subprocess
import sys

from candidate import OUT, DLL, digest
from replay import require

HERE=Path(__file__).resolve().parent


def screen(folder, name, runtime, host, base):
    build=OUT/name
    cfg=json.loads((build/'build.json').read_bytes())
    plugin=build/'bin'/DLL
    require(cfg['plugin']==digest(plugin) and not cfg['probe'], 'unexpected plugin')
    require(cfg['variants'] or cfg.get('graph') in ('reuse','barriers'),'missing candidate identity')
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
             '--test',plugin,'--runtime',runtime,'--expect','fused-758-plain',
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
    p.add_argument('names',nargs='+')
    a=p.parse_args()
    require(len(a.names)==len(set(a.names)) and all(s.isalnum() for s in a.names),'candidate names')
    a.out.mkdir(parents=True,exist_ok=False)
    failures=0
    for name in a.names:
        try:
            item=screen(a.out,name,a.runtime,a.host,a.base)
        except (ValueError,OSError,KeyError) as error:
            item={'name':name,'status':'failed','error':str(error)}
            failures+=1
        with (a.out/'index.jsonl').open('a') as log:
            log.write(json.dumps(item)+'\n')
        print(name,item['status'],flush=True)
    if failures:
        raise SystemExit(f'{failures} experiment(s) failed')


if __name__=='__main__':
    main()
