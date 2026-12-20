"""Supplement LLVM 22 for GFX12 true16 VOP1 encodings. Fail on any other gap."""
import json
import re
import struct
from isa import disassembler, text_section, OUT, HERE


def decode16(word):
    # aco_assembler.cpp::emit_vop1_instruction, aco_opcodes.py
    if word>>25!=0b0111111 or not word&256:
        raise ValueError(hex(word))
    op=(word>>9)&255
    dest=(word>>17)&255
    src=word&255
    def half(reg):
        return f'v{reg&127}.'+('hi' if reg&128 else 'lo')
    if op==0x66:
        return f'v_swap_b16 {half(dest)}, {half(src)}'
    if op==0x51 and (dest|src)>=128:
        return f'v_cvt_f16_i16_e32 {half(dest)}, {half(src)}'
    if op==10 and dest>=128:
        return f'v_cvt_f16_f32_e32 {half(dest)}, v{src}'
    raise ValueError(hex(word))


def audit(path):
    code=text_section(path.read_bytes())
    decode=disassembler()
    start=0
    supplements=[]
    lines=[]
    while start<len(code):
        for off,op in decode(code[start:]):
            pc=start+off
            if op=='<unsupported>':
                word,=struct.unpack_from('<I',code,pc)
                op=decode16(word)
                supplements.append((hex(pc),hex(word),op))
                lines.append(f'{pc:06x}  {op}\n')
                start=pc+4
                break
            lines.append(f'{pc:06x}  {op}\n')
        else:
            start=len(code)
    if path.name=='public.elf':
        # Every unsupported swap must also be present with both operands in
        # the final post-RA dump. LLVM's original audit output remains intact.
        ir=(path.parent/'ir').read_text()
        for _,_,op in supplements:
            if op.startswith('v_swap_b16'):
                (_,dst,dh,src,sh),=re.findall(r'(v_swap_b16) v(\d+)\.(hi|lo), v(\d+)\.(hi|lo)',op)
                def operand(r,h):
                    return ('hi(' if h=='hi' else '')+'%0:v['+r+('][16:32])' if h=='hi' else '][0:16]')
                target='%0:v['+dst+('][16:32] opsel_hi' if dh=='hi' else '][0:16]')
                if 'v_swap_b16 '+operand(src,sh)+', '+target not in ir:
                    raise ValueError(('ACO operand mismatch',op))
    name=path.parent.name if path.name=='public.elf' else '623'
    print(name,len(lines),len(supplements),supplements[:2],flush=True)
    return dict(instructions=len(lines),bytes=len(code),extensions=supplements)


if __name__=='__main__':
    for path in (OUT/'images/758-capture/public.elf',HERE.parent/'elf/row-refine-fused-half.elf'):
        print(json.dumps(audit(path)))
