"""Decode PAL .text with LLVM 22 and count static instructions, never GPU cycles."""
from collections import Counter
import csv
import ctypes as c
import hashlib
from pathlib import Path
import re
import struct

HERE=Path(__file__).resolve().parent
ROOT=HERE.parents[2]
OUT=ROOT/'obj/gfx12'
LIB=c.CDLL('libLLVM-22.so')


def disassembler():
    for suffix in ('TargetInfo','Target','TargetMC','Disassembler'):
        getattr(LIB,'LLVMInitializeAMDGPU'+suffix)()
    create=LIB.LLVMCreateDisasmCPUFeatures
    create.restype=c.c_void_p
    create.argtypes=[c.c_char_p]*3+[c.c_void_p,c.c_int,c.c_void_p,c.c_void_p]
    context=create(b'amdgcn-amd-amdpal',b'gfx1201',b'',None,0,None,None)
    if not context:
        raise RuntimeError('missing gfx1201 disassembler')
    dis=LIB.LLVMDisasmInstruction
    dis.restype=c.c_size_t
    dis.argtypes=[c.c_void_p,c.c_void_p,c.c_uint64,c.c_uint64,c.c_char_p,c.c_size_t]
    def instructions(code):
        raw=c.create_string_buffer(code)
        result=c.create_string_buffer(2048)
        pos=0
        while pos<len(code):
            size=dis(context,c.byref(raw,pos),len(code)-pos,pos,result,len(result))
            if not size:
                yield (pos,'<unsupported>')
                return
            yield (pos,result.value.decode().strip())
            pos+=size
    return instructions


def text_section(data):
    if data[:6]!=b'\x7fELF\x02\x01':
        raise ValueError('ELF64 LE required')
    offset=struct.unpack_from('<Q',data,40)[0]
    size,count,strings=struct.unpack_from('<HHH',data,58)
    def header(i):
        return struct.unpack_from('<IIQQQQ',data,offset+i*size)
    start=header(strings)[4]
    for i in range(count):
        name,_,_,_,at,length=header(i)
        if data[start+name:start+name+6]==b'.text\x00':
            code=data[at:at+length]
            pad=struct.pack('<I',0xbf9f0000)*64
            return code[:-len(pad)] if code.endswith(pad) else code
    raise ValueError('ELF .text missing')


def main():
    decode=disassembler()
    directory=OUT/'isa'
    directory.mkdir(exist_ok=True,parents=True)
    inventory=HERE.parent/'results/gfx1201/profile-4k.csv'
    with inventory.open() as f:
        paths={r['id']:HERE.parent/'elf'/(r['kernel']+'.elf') for r in csv.DictReader(f)}
    paths.update({p.parent.name:p for p in sorted((OUT/'images').glob('*/public.elf'))})
    stacked=OUT/'images/645-stacked/645-stacked.elf'
    if stacked.is_file():
        paths['645-stacked']=stacked
    table=[]
    for label,path in paths.items():
        data=path.read_bytes()
        code=text_section(data)
        asm=list(decode(code))
        complete=asm[-1][1]!='<unsupported>'
        if not complete:
            print(label,'incomplete at',hex(asm[-1][0]))
        (directory/(label+'.s')).write_text(''.join(f'{pc:06x}  {op}\n' for pc,op in asm))
        ops=Counter(s.split()[0] for _,s in asm)
        def total(pattern):
            return sum(n for op,n in ops.items() if re.match(pattern,op))
        table.append(dict(variant=label,code_bytes=len(code),complete=complete,instructions=len(asm),
             wmma=total('v_wmma'),dot4=total('v_dot4'),perm=total('v_perm_b32'),
             cross16=total('v_permlanex16_b32'),image_load=total('image_load'),
             image_sample=total('image_sample'),image_gather=total('image_gather'),image_store=total('image_store'),
             lds_read=total('ds_(read|load)'),lds_write=total('ds_(write|store)'),
             barrier=total('s_barrier_signal'),wait_load=total('s_wait_loadcnt'),
             wait_ds=total('s_wait_dscnt'),wait_km=total('s_wait_kmcnt'),
             wait_dep=total('s_waitcnt_depctr'),wait_alu=total('s_wait_alu'),
             sha256=hashlib.sha256(data).hexdigest()))
        if not complete:
            for field in list(table[-1])[3:-1]:
                table[-1][field]=''
    with (directory/'isa.csv').open('w',newline='') as f:
        writer=csv.DictWriter(f,fieldnames=list(table[0]),lineterminator='\n')
        writer.writeheader()
        writer.writerows(table)
    print(sum(r['complete'] for r in table),'of',len(table),'objects fully decoded')


if __name__=='__main__':
    main()
