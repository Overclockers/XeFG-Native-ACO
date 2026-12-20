"""Wave32 alternatives for the signed 80-to-16 projection in resource 784."""
import hashlib
import re

WEIGHT_TRIALS = ('linear','ahead','stage')


def trim(src):
    """Drop sign restoration only for the sixteen clamped 0..127 outputs."""
    if not all(k in src for k in ('%5072 = OpConstant %5 127\n','%69 = OpConstant %5 0\n',
                                  '%95 = OpConstant %5 31\n','%347 = OpConstant %5 7\n')):
        raise ValueError('unexpected sign restoration constants')
    def simplify(m):
        _,x,_,_,out=m.groups()
        lower,=re.findall(rf'{x} = OpExtInst %5 %153 SMin (%\d+) %5072\n',src)
        if not re.search(rf'{lower} = OpExtInst %5 %153 SMax %\d+ %69\n',src):
            raise ValueError('expected nonnegative feature')
        return f'{out} = OpCopyObject %5 {x}'
    src,n=re.subn(r'(%\d+) = OpBitwiseAnd %5 (%\d+) %5072\s+'
                  r'(%\d+) = OpShiftRightLogical %5 \2 %95\s+'
                  r'(%\d+) = OpShiftLeftLogical %5 \3 %347\s+'
                  r'(%\d+) = OpBitwiseOr %5 \4 \1\b',simplify,src)
    if n!=16:
        raise ValueError('incomplete 784 sign restoration')
    return src


def project(src, mode):
    # Pinned straight-line block: weights[word][channel / 4][channel % 4].
    # The last word is four signed -128s, not zero padding.
    first, end = src.index('%3774 ='), src.index('%5003 =')
    block = src[first:end].strip()
    if hashlib.sha256(block.encode()).hexdigest() != 'a489de23003712bb6bbc338ae3dce9d6cc102c690af558d1af0040e2af5c024a':
        raise ValueError('unexpected 784 projection')
    if mode in ('dot4', 'dot8'):
        stripe = int(mode[3:]) // 4
        loads = re.split(r'\s+(?=%\d+ = OpAccessChain %3773 %40 )', block)
        if len(loads) != 80:
            raise ValueError('weight count')
        order = [4*w+c for group in range(0,4,stripe) for w in range(20)
                 for c in range(group,group+stripe)]
        return src[:first] + '\n'.join(loads[i] for i in order) + '\n' + src[end:]
    if mode not in ('matrix', 'matrix2', *WEIGHT_TRIALS):
        raise ValueError(mode)
    words = re.findall(r'OpSDot %5 (%\d+)', block)[::16]
    results = re.findall(r'OpConvertSToF %18 (%\d+)', src[end:])[:16]
    # ImagePass requires a full mask (c30 >= 1920 and c31 >= 1080) on
    # this route. The final 8 padded rows skip a whole 16x8 workgroup.
    if ('OpExecutionMode %3 LocalSize 16 8 1' not in src or len(words)!=20
            or words[-1]!='%3646' or results!=re.findall(r'(%\d+) = OpIAdd',block)[-16:]):
        raise ValueError('unexpected 784 geometry or output channels')
    decl = ['%i8 = OpTypeInt 8 1', '%i32 = OpTypeInt 32 1',
            '%ptrByte = OpTypePointer Function %i8', '%ptrInt = OpTypePointer Function %i32',
            '%ptrWeight = OpTypePointer Uniform %18', '%laneVar = OpVariable %67 Input',
            '%matA = OpTypeCooperativeMatrixKHR %i8 %115 %199 %199 %69',
            '%matB = OpTypeCooperativeMatrixKHR %i8 %115 %199 %199 %72',
            '%matC = OpTypeCooperativeMatrixKHR %i32 %115 %199 %199 %325',
            '%ptrA = OpTypePointer Function %matA', '%ptrB = OpTypePointer Function %matB',
            '%ptrC = OpTypePointer Function %matC', '%zero = OpConstant %i32 0']
    local = ['%bufA = OpVariable %ptrA Function', '%bufB = OpVariable %ptrB Function',
             '%bufC = OpVariable %ptrC Function']
    constants = {}
    def const(n):
        if n not in constants:
            constants[n] = f'%pc{n}'
            decl.append(f'%pc{n} = OpConstant %5 {n}')
        return constants[n]
    ops = []
    early=[]
    def emit(expr):
        name = f'%proj{len(ops)+len(early)}'
        ops.append(f'{name} = {expr}')
        return name
    def fragment(which, pair):
        for j in range(8):
            word = pair[j//4]
            if j%4:
                word = emit(f'OpShiftRightLogical %5 {word} {const(8*(j%4))}')
            byte = emit(f'OpSConvert %i8 {word}')
            ptr = emit(f'OpAccessChain %ptrByte %buf{which} {const(j)}')
            ops.append(f'OpStore {ptr} {byte}')
        return emit(f'OpLoad %mat{which} %buf{which}')
    lane = emit('OpLoad %5 %laneVar')
    low = emit(f'OpULessThan %100 {lane} %199')
    def choose(a,b):
        return emit(f'OpSelect %5 {low} {a} {b}')
    def transpose(a,b):
        # Two rows of 16 pixels -> two fragments with eight bytes/lane.
        # The same transpose restores the two sets of eight output channels.
        if mode=='matrix2':
            def swap(v):
                return emit(f'OpGroupNonUniformShuffleXor %5 %115 {v} %199')
            return choose(a,swap(b)), choose(swap(a),b)
        remote = emit(f'OpGroupNonUniformShuffleXor %5 %115 {choose(b,a)} %199')
        return choose(a,remote), choose(remote,b)
    offset = emit(f'OpBitwiseAnd %5 {lane} {const(15)}')
    # Change K order from [0,1 | 2,3] to [0,2 | 1,3] for both operands.
    # The two half-waves then read consecutive groups of 16 dwords.
    linear = mode in WEIGHT_TRIALS
    if linear:
        index = lane
    else:
        half = choose(const(0),const(32))
        index = emit(f'OpIAdd %5 {offset} {half}')
    component = emit(f'OpBitwiseAnd %5 {lane} %115')
    base = emit(f'OpShiftRightLogical %5 {index} %325')
    def weight(w):
        row = emit(f'OpIAdd %5 {base} {const(4*w)}')
        if mode=='stage':
            ptr = emit(f'OpAccessChain %localU32 %localWeights {row} {component}')
            return emit(f'OpLoad %5 {ptr}')
        ptr = emit(f'OpAccessChain %ptrWeight %40 %69 {row} {component}')
        return emit('OpBitcast %5 '+emit(f'OpLoad %18 {ptr}'))
    if mode=='ahead':
        prefetched={w:weight(w) for w in range(0,20,2)}
        early,ops=ops,[]
    if mode=='stage':
        # All 128 invocations reach the barrier before any geometry tests.
        # The first 80 copy one complete vec4 each, including the last word.
        decl.extend(['%wordArray = OpTypeArray %97 %35',
                     '%localArray = OpTypePointer Workgroup %wordArray',
                     '%localVec = OpTypePointer Workgroup %97',
                     '%localU32 = OpTypePointer Workgroup %5',
                     '%localWeights = OpVariable %localArray Workgroup'])
        after='%78 = OpLoad %5 %77'
        if src.count(after)!=1:
            raise ValueError('local invocation IDs')
        stage=f'''
%stageY = OpShiftLeftLogical %5 %78 %41
%stageID = OpIAdd %5 %stageY %76
%stageLive = OpULessThan %100 %stageID %35
OpSelectionMerge %stageDone None
OpBranchConditional %stageLive %stageCopy %stageDone
%stageCopy = OpLabel
%sourceWeight = OpAccessChain %3773 %40 %69 %stageID
%floatWeight = OpLoad %36 %sourceWeight
%uintWeight = OpBitcast %97 %floatWeight
%targetWeight = OpAccessChain %localVec %localWeights %stageID
OpStore %targetWeight %uintWeight
OpBranch %stageDone
%stageDone = OpLabel
OpControlBarrier %325 %325 {const(264)}'''
    sums = [emit('OpCompositeConstruct %matC %zero')]*2
    flags = '|'.join('Matrix'+v+'SignedComponentsKHR' for v in ('A','B','C','Result'))
    for k in range(0,20,4):
        indices=(k,k+2 if linear else k+1)
        a = fragment('A',[prefetched[w] if early else weight(w) for w in indices])
        pixels = [transpose(words[w],words[w+(1 if linear else 2)]) for w in indices]
        for i in range(2):
            b = fragment('B',[p[i] for p in pixels])
            sums[i] = emit(f'OpCooperativeMatrixMulAddKHR %matC {a} {b} {sums[i]} {flags}')
    channels = []
    for acc in sums:
        ops.append(f'OpStore %bufC {acc}')
        row = []
        for j in range(8):
            ptr = emit(f'OpAccessChain %ptrInt %bufC {const(j)}')
            row.append(emit('OpBitcast %5 '+emit(f'OpLoad %i32 {ptr}')))
        channels.append(row)
    for j,(a,b) in enumerate(zip(*channels)):
        for i,v in enumerate(transpose(a,b)):
            ops.append(f'{results[j+8*i]} = OpCopyObject %5 {v}')
    src = src[:first] + '\n'.join(ops) + '\n' + src[end:]
    if early:
        marker='%5415 = OpLabel\n'
        if src.count(marker)!=1:
            raise ValueError('unexpected active 784 block')
        src=src.replace(marker,marker+'\n'.join(early)+'\n')
    if mode=='stage':
        src=src.replace(after,after+stage)
        src=src.replace('"main" %8','"main" %8 %localWeights')
    for key, text in [
        ('OpCapability Shader', '''OpCapability Shader
OpCapability Int8
OpCapability GroupNonUniform
OpCapability GroupNonUniformShuffle
OpCapability CooperativeMatrixKHR'''),
        ('OpExtension "SPV_KHR_integer_dot_product"', 'OpExtension "SPV_KHR_integer_dot_product"\nOpExtension "SPV_KHR_cooperative_matrix"'),
        ('"main" %8', '"main" %laneVar %8'),
        ('OpDecorate %66 BuiltIn WorkgroupId','OpDecorate %laneVar BuiltIn SubgroupLocalInvocationId\nOpDecorate %66 BuiltIn WorkgroupId'),
        ('%3 = OpFunction ', '\n'.join(decl)+'\n%3 = OpFunction '),
        ('%4 = OpLabel\n', '%4 = OpLabel\n'+'\n'.join(local)+'\n')]:
        if src.count(key)!=1:
            raise ValueError(key)
        src = src.replace(key,text)
    return src
