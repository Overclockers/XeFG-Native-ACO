"""Offline SPIR-V experiments for the pinned 8x8 scatter kernel (734)."""
import struct
import subprocess as sp


def fast_group(source):
    # Move the original LDS clear to the slow branch. Save both packed
    # priorities per input and compare every landing to lane 0's translation.
    begin = source.index('OpSelectionMerge %113 None')
    end = source.index('%126 = OpUGreaterThanEqual', begin)
    clear = source[begin:end]
    source = source[:begin] + source[end:]
    source = source.replace('%2 = OpFunction ', '''
%c7 = OpConstant %36 7
%c8 = OpConstant %36 8
%c9 = OpConstant %36 9
%c65 = OpConstant %36 65
%c81 = OpConstant %36 81
%2 = OpFunction ''')
    block = '''
%px = OpAccessChain %85 %10 %111
%py = OpAccessChain %85 %11 %111
OpStore %px %251
OpStore %py %281
%orgx = OpAccessChain %85 %10 %43
%orgy = OpAccessChain %85 %11 %43
%flag = OpAccessChain %85 %10 %c65
%leader = OpIEqual %40 %111 %42
OpSelectionMerge %broadcast None
OpBranchConditional %leader %write %broadcast
%write = OpLabel
OpStore %orgx %217
OpStore %orgy %216
OpStore %flag %42
OpBranch %broadcast
%broadcast = OpLabel
OpControlBarrier %70 %70 %86
%ox = OpLoad %36 %orgx
%oy = OpLoad %36 %orgy
%dx = OpISub %36 %217 %98
%dy = OpISub %36 %216 %99
%sx = OpIEqual %40 %dx %ox
%sy = OpIEqual %40 %dy %oy
%same = OpLogicalAnd %40 %sx %sy
%ok = OpLogicalAnd %40 %same %187
OpSelectionMerge %check None
OpBranchConditional %ok %check %reject
%reject = OpLabel
%old = OpAtomicOr %36 %flag %70 %42 %63
OpBranch %check
%check = OpLabel
OpControlBarrier %70 %70 %86
%bad = OpLoad %36 %flag
%accepted = OpIEqual %40 %bad %42
%maxx = OpISub %36 %107 %c8
%maxy = OpISub %36 %109 %c8
%inx = OpULessThan %40 %ox %maxx
%iny = OpULessThan %40 %oy %maxy
%wide = OpUGreaterThan %40 %107 %c8
%tall = OpUGreaterThan %40 %109 %c8
%fits = OpLogicalAnd %40 %wide %tall
%bounds = OpLogicalAnd %40 %inx %iny
%good = OpLogicalAnd %40 %accepted %bounds
%fast = OpLogicalAnd %40 %good %fits
OpSelectionMerge %fallback None
OpBranchConditional %fast %direct %fallback
%direct = OpLabel
OpBranch %cells
%cells = OpLabel
%i = OpPhi %36 %111 %direct %next %more
%col = OpUMod %36 %i %c9
%row = OpUDiv %36 %i %c9
%x0 = OpExtInst %36 %1 UMax %col %63
%y0 = OpExtInst %36 %1 UMax %row %63
%left = OpISub %36 %x0 %63
%top = OpISub %36 %y0 %63
%right = OpExtInst %36 %1 UMin %col %c7
%bottom = OpExtInst %36 %1 UMin %row %c7
%up = OpIMul %36 %top %c8
%down = OpIMul %36 %bottom %c8
%a = OpIAdd %36 %up %left
%b = OpIAdd %36 %up %right
%c = OpIAdd %36 %down %left
%d = OpIAdd %36 %down %right
%gx = OpIAdd %36 %ox %col
%gy = OpIAdd %36 %oy %row
%gy2 = OpIAdd %36 %gy %109
'''
    # Each of 81 destinations has 1, 2 or 4 contributing pixels. Clamp
    # duplicates at the perimeter. UMax is idempotent, including ties.
    for axis, array, y in [('x','10','gy'),('y','11','gy2')]:
        for sample in 'abcd':
            block += f'%p{axis}{sample} = OpAccessChain %85 %{array} %{sample}\n'
            block += f'%v{axis}{sample} = OpLoad %36 %p{axis}{sample}\n'
        block += f'''
%ab{axis} = OpExtInst %36 %1 UMax %v{axis}a %v{axis}b
%cd{axis} = OpExtInst %36 %1 UMax %v{axis}c %v{axis}d
%value{axis} = OpExtInst %36 %1 UMax %ab{axis} %cd{axis}
%line{axis} = OpIMul %36 %{y} %107
%addr{axis} = OpIAdd %36 %line{axis} %gx
%dest{axis} = OpAccessChain %89 %9 %42 %addr{axis}
%stored{axis} = OpAtomicUMax %36 %dest{axis} %63 %42 %value{axis}
'''
    block += '''
%next = OpIAdd %36 %i %43
%again = OpULessThan %40 %next %c81
OpLoopMerge %done %more Unroll
OpBranchConditional %again %more %done
%more = OpLabel
OpBranch %cells
%done = OpLabel
OpReturn
%fallback = OpLabel
OpControlBarrier %70 %70 %86
'''
    return source.replace('OpBranch %286\n%286 = OpLabel',block+clear+'OpBranch %286\n%286 = OpLabel',1).replace(
        'OpPhi %36 %42 %193 %288 %289','OpPhi %36 %42 %113 %288 %289')


def assemble(src, folder, variant):
    source = '\n'.join(line.strip() for line in src.decode().splitlines())+'\n'
    if variant == '734-fast':
        source = fast_group(source)
        if '%direct = OpLabel' not in source:
            raise ValueError('scatter layout changed')
    elif variant == '734-center':
        # Relocate only the shared window. Nonresident splats keep the
        # original global atomic fallback, even on partial edge groups.
        source = source.replace('%2 = OpFunction ', '%four = OpConstant %36 4\n%2 = OpFunction ')
        source = source.replace('%284 = OpIAdd %36 %282 %68\n%285 = OpIAdd %36 %283 %68', '''
%centerx = OpAccessChain %85 %10 %42
%centery = OpAccessChain %85 %11 %42
%leader = OpIEqual %40 %111 %42
OpSelectionMerge %broadcast None
OpBranchConditional %leader %set %broadcast
%set = OpLabel
OpStore %centerx %217
OpStore %centery %216
OpBranch %broadcast
%broadcast = OpLabel
OpControlBarrier %70 %70 %86
%originx = OpLoad %36 %centerx
%originy = OpLoad %36 %centery
%284 = OpISub %36 %originx %four
%285 = OpISub %36 %originy %four
OpControlBarrier %70 %70 %86
OpSelectionMerge %restored None
OpBranchConditional %leader %reset %restored
%reset = OpLabel
OpStore %centerx %42
OpStore %centery %42
OpBranch %restored
%restored = OpLabel
OpControlBarrier %70 %70 %86''').replace('OpPhi %36 %42 %193 %288 %289','OpPhi %36 %42 %restored %288 %289')
        if '%restored = OpLabel' not in source:
            raise ValueError('scatter layout changed')
    else:
        raise ValueError(variant)
    (folder/'scatter.s').write_text(source)
    sp.run(['spirv-as','--target-env','vulkan1.3','scatter.s','-o','raw.spv'],cwd=folder,check=True)
    sp.run(['spirv-opt','--target-env=vulkan1.3','-O','--loop-unroll','-O','raw.spv','-o','opt.spv'],
           cwd=folder,check=True)
    data=(folder/'opt.spv').read_bytes()
    words=list(struct.unpack(f'<{len(data)//4}I',data))
    loc={}
    i=5
    while i<len(words):
        size,op=divmod(words[i],65536)
        if op==71 and size==4 and words[i+2] in (33,34):
            loc.setdefault(words[i+1],{})[words[i+2]]=i+3
        i+=size
    if sorted(words[p[33]] for p in loc.values())!=[0,1,64]:
        raise ValueError('scatter ABI changed')
    for p in loc.values():
        words[p[34]],words[p[33]]={0:0,1:1,64:2}[words[p[33]]],0
    (folder/'mapped.spv').write_bytes(struct.pack(f'<{len(words)}I',*words))
