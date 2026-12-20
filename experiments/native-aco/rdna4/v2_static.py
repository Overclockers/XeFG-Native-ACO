"""Verify rebuilt kernels and index NIR, ACO IR, ISA, resource and runtime identities."""
import csv
import json
from pathlib import Path
import re
from candidate import OUT, DLL, digest
from evidence import dump, HERE
from replay import require
from traffic_evidence import rebuild
from v2_build import PINS, CASES, resources, verify

DEST=HERE.parent/'results/gfx1201/v2/E91'


def static():
    DEST.mkdir(exist_ok=True,parents=True)
    with (OUT/'isa/isa.csv').open() as f:
        isa={r['variant']:r for r in csv.DictReader(f)}
    variants=sorted(set(PINS)|{'758-omit1','736-omit1','758-control','758-v2dot','758-v2chain',
                               '645-v2ref','646-v2ref','671-v2ref','644-v2ref','540-v2ref'})
    records=[]
    for label in variants:
        folder=OUT/'images'/label
        cfg=json.loads((folder/'manifest.json').read_bytes())
        alternate=OUT/'recheck-v2'/label
        require(cfg==json.loads((alternate/'manifest.json').read_bytes()),label)
        spv='mapped.spv' if label.startswith(('783-','736-')) else 'shader.spv'
        for key,name in [('spv',spv),('body','body.bin'),('sha256','public.elf')]:
            require(cfg[key]==digest(folder/name)==digest(alternate/name),(label,key))
        require(isa[label]['sha256']==cfg['sha256']==PINS.get(label,cfg['sha256']),label)
        if label.startswith('783-'):
            rebuild(label,'recheck-v2')
        raw=(folder/'ir').read_text()
        nir,aco,*_=raw.split('ACO shader stage:')
        values=dict(re.findall(r'^stat:([^=]+)=(\d+)$',(folder/'stats').read_text(),re.M))
        require(all(values[k]=='0' for k in ('Scratch size','Spilled SGPRs','Spilled VGPRs')),label)
        require('GFX1201' in (folder/'stats').read_text().upper() and 'api_subgroup_size: 32' in nir,label)
        config=cfg['config']
        row=dict(label=label,elf=cfg['sha256'],spv=cfg['spv'],body=cfg['body'],ir=digest(folder/'ir'),
                 driver=cfg.get('driver',config.get('compiler')),vgpr=values['VGPRs'],sgpr=values['SGPRs'],
                 lds_pal=config['lds'],scratch=values['Scratch size'],no_contraction=28 if label.startswith('783-') else '',
                 nir_texture=len(re.findall(r'\(texture_handle\)',nir)),
                 aco_wmma=aco.count(' = v_wmma'),aco_dot4=aco.count(' = v_dot4'),
                 aco_image=aco.count(' = image_'),latency=values['Latency'],throughput=values['Inverse Throughput'])
        row.update({k:v for k,v in isa[label].items() if k not in ('variant','sha256')})
        if row['complete']!='True':
            require(label in ('758-skip','758-vote','758-capture','758-counted'),'unknown ISA gap')
            row['complete']='see v2_isa.py true16 audit'
        records.append(row)
    dump(DEST/'kernels.csv',records)
    for name in ('758-v2dot','758-v2chain'):
        require(isa[name]['sha256']==isa['758-omit1']['sha256'] and
                'moved=0 dots=80 wmma=18' in (OUT/'images'/name/'ir').read_text(),name)
    require('E92c ILP=1 dots=80 wmma=18' in (OUT/'images/758-v2ilp/ir').read_text() and
            isa['758-v2ilp']['sha256']!=isa['758-omit1']['sha256'],'inactive ILP experiment')
    print(len(records),'double rebuilds and resource identities checked')


if __name__=='__main__':
    static()
