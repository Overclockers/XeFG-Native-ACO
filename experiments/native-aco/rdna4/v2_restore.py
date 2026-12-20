"""Recreate missing frozen inputs from the local Mesa sources and SPIR-V assemblies."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import shlex
import struct
import subprocess as sp
import tempfile

import msgpack

ROOT=Path(__file__).resolve().parents[3]
MESA=Path('/opt/xefg/26.3.1')
OBJECTS={
    'radv_shader_args':'2df1cd22d414b0ac5e65ed4296809a637ab1051cff4259f88cf2eddd4a399f5d',
    'radv_pipeline':'9147e8dc0c496395fd0dfb8f29e6abd242c8db8987ec2052634b1f30aa3a90a0',
    'radv_nir_lower_descriptors':'48976d446742f2be8ef517dbdd76420b3124b3ee3ace5fe01708f74e7c14ccc4',
}
# The root table order of the two 8-bit image shaders. Buffer descriptors use
# two 16-byte RADV indices per 32-byte heap entry. Both views of t5 alias.
BINDINGS={
    'feature8':{0:(0,0),8:(0,2),64:(0,4),65:(0,5),66:(0,6),67:(0,7),
                2:(1,0),3:(2,0),4:(3,0),5:(4,0),130:(5,2),131:(5,4),132:(5,6),6:(5,8),192:(6,0)},
    'compose8':{0:(0,0),1:(0,1),2:(0,2),3:(0,3),5:(1,0),6:(1,2),7:(1,4),64:(2,0),
                8:(3,0),9:(4,0),10:(5,0),11:(6,0),12:(7,0)},
}


def save(path,data):
    if path.exists():
        if path.read_bytes()!=data:
            raise ValueError(('conflicting restored input',path))
    else:
        with path.open('xb') as f:
            f.write(data)
    print(path.name,sha256(data).hexdigest(),flush=True)


def objects(fix,tmp):
    build=MESA/'build'
    jobs=json.loads((build/'compile_commands.json').read_bytes())
    directory=fix/'obj/r238/driver'
    for stem,pin in OBJECTS.items():
        src=directory/(stem+'.c')
        original=MESA/'mesa-26.3.1/src/amd/vulkan'/('nir' if stem.endswith('descriptors') else '')/src.name
        job,=[row for row in jobs if (build/row['file']).resolve()==original]
        flags=shlex.split(job['command'])
        for flag in ('-MF','-MQ','-MT'):
            if flag in flags:
                at=flags.index(flag)
                del flags[at:at+2]
        flags=[x for x in flags if x not in ('-MD','-MMD')]
        dest=tmp/(stem+'.o')
        flags[flags.index('-o')+1]=str(dest)
        flags[flags.index(job['file'])]=str(src)
        flags[1:1]=['-iquote',str(original.parent)]
        sp.run(flags,cwd=build,check=True)
        data=dest.read_bytes()
        if sha256(data).hexdigest()!=pin:
            raise ValueError((stem,sha256(data).hexdigest(),pin))
        save(directory/dest.name,data)


def shader(fix,tmp,name):
    folder=fix/'obj/aco-p01'/name
    asm=folder/('custom.s' if name=='feature8' else 'stock.s')
    binary=tmp/'assembled.spv'
    sp.run(['spirv-as','--preserve-numeric-ids','--target-env','vulkan1.3',asm,'-o',binary],check=True)
    raw=binary.read_bytes()
    words=list(struct.unpack(f'<{len(raw)//4}I',raw))
    if name=='compose8':
        # The unmodified module used the producer and bound in the archived
        # disassembly header. spirv-as supplies its own producer by default.
        header=asm.read_text().splitlines()[:5]
        if header[2:4]!=['; Generator: Unknown(30017); 21022','; Bound: 678']:
            raise ValueError(header)
        words[2:4]=[30017<<16|21022,678]
    fields={}
    i=5
    while i<len(words):
        size,opcode=divmod(words[i],65536)
        if not size or i+size>len(words):
            raise ValueError(i)
        if opcode==71 and size==4 and words[i+2] in (33,34):
            fields.setdefault(words[i+1],{})[words[i+2]]=i+3
        i+=size
    mapping=BINDINGS[name]
    bindings=[words[d[33]] for d in fields.values()]
    if sorted(bindings)!=sorted([*mapping]+([5] if name=='compose8' else [])):
        raise ValueError((name,bindings))
    for d in fields.values():
        if words[d[34]]!=0:
            raise ValueError(d)
        words[d[34]],words[d[33]]=mapping[words[d[33]]]
    data=struct.pack(f'<{len(words)}I',*words)
    binary.write_bytes(data)
    sp.run(['spirv-val','--target-env','vulkan1.3',binary],check=True)
    note=(folder/'pal.note').read_bytes()
    length=struct.unpack_from('<I',note,4)[0]
    pipe,=msgpack.unpackb(note[20:20+length],strict_map_key=False)['amdpal.pipelines']
    expected=pipe['.shaders']['.compute']['.api_shader_hash']
    actual=list(struct.unpack('<QQ',sha256(b'public-inline\0'+data).digest()[:16]))
    if actual!=expected:
        raise ValueError((name,actual,expected))
    save(folder/'mapped.spv',data)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--fixtures',type=Path,default=ROOT/'obj/gfx12/fixtures')
    p.add_argument('--only',choices=['objects',*BINDINGS])
    args=p.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        for kind in ([args.only] if args.only else ['objects',*BINDINGS]):
            if kind=='objects':
                objects(args.fixtures.resolve(),Path(directory))
            else:
                shader(args.fixtures.resolve(),Path(directory),kind)
