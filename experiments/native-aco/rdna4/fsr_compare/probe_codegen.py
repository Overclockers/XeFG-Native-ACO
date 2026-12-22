"""Generate an ordinary forwarding ID3D12GraphicsCommandList from the build SDK."""
from pathlib import Path
import re


def generate(include, out):
    header=next(Path(d)/'d3d12.h' for d in include.split(';') if (Path(d)/'d3d12.h').exists())
    text=header.read_text()
    members=[]
    for base in ['Object','DeviceChild','CommandList','GraphicsCommandList']:
        block=text.split('ID3D12'+base+' : public ')[1].split('};')[0]
        block=re.sub(r'\b_[A-Za-z0-9_]+_(?:\((?:[^()]|\([^()]*\))*\))?', '', block)
        block=' '.join(block.split())
        for result,name,params in re.findall(r'virtual (\w+) STDMETHODCALLTYPE (\w+)\((.*?)\) = 0;',block):
            if name in ('ResourceBarrier','Dispatch','SetPipelineState'):
                continue
            args=[] if params.strip()=='void' else [
                re.search(r'(\w+)\s*(?:\[[^\]]*\])?$', p).group(1) for p in params.split(',')]
            members.append(f'{result} STDMETHODCALLTYPE {name}({params}) override '
                           f'{{ return cmd->{name}({", ".join(args)}); }}')
    if len(members)!=54:
        raise RuntimeError(f'Unexpected D3D12 SDK methods: {len(members)}')
    (out/'forward_list.h').write_text('\n'.join(members)+'\n')
