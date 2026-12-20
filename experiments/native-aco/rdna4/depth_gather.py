"""Replace the interior 2x2 stencil's twenty depth loads with four gathers."""
import re


def component(x, y):
    # OpImageGather returns (bottom left, bottom right, top right, top left).
    return ((3,2),(0,1))[y][x]


def stencil(x, y, corner, dx, dy):
    # The left gather covers [x0-1,x0], the right one [x1,x1+1].
    # At zero displacement both pixels use the same outer sample.
    u,v=corner%2,corner//2
    return component(x if dx else u,y if dy else v)


def gather(src):
    lines=src.splitlines()
    definitions={s.split()[0]:i for i,s in enumerate(lines) if ' = Op' in s}
    reads=[(i,*m.groups()) for i,s in enumerate(lines)
           if (m:=re.fullmatch(r'\s*(%\d+) = OpImageFetch %36 %59 (%\d+) Lod %69',s))]
    expected=[485,498,504,510,513,1042,1048,1054,1057,1060,1515,1521,1524,1530,1533,
              1969,1972,1975,1978,1981]
    if [int(v[1:]) for i,v,p in reads]!=expected:
        raise ValueError('unexpected 784 depth stencil')
    first=reads[0][0]
    coords=set()
    def need(var):
        pos=definitions[var]
        if pos<first or pos in coords:
            return
        line=lines[pos]
        if line.split()[2] not in ('OpBitwiseOr','OpIAdd','OpConvertUToF','OpConvertFToS',
                                   'OpFAdd','OpFMul','OpExtInst','OpCompositeConstruct'):
            raise ValueError('non-arithmetic stencil dependency '+line)
        coords.add(pos)
        for arg in re.findall(r'%\d+',line.split(' = ')[1]):
            need(arg)
    for _,_,p in reads:
        need(p)
    # Use the original integer conversions, including all FP rounding points.
    # Query the actual depth SRV size for normalized sampling. Restrict the
    # fast path to a full interior in BOTH the logical and physical extents.
    code=[lines[i] for i in sorted(coords)]
    code.extend('''%dgSize = OpImageQuerySizeLod %9 %59 %69
%dgWidth = OpCompositeExtract %5 %dgSize 0
%dgHeight = OpCompositeExtract %5 %dgSize 1
%dgW = OpExtInst %5 %153 UMin %dgWidth %426
%dgH = OpExtInst %5 %153 UMin %dgHeight %429
%dgDX = OpISub %5 %1041 %483
%dgDY = OpISub %5 %1514 %484
%dgAdjX = OpULessThanEqual %100 %dgDX %72
%dgAdjY = OpULessThanEqual %100 %dgDY %72
%dgX0 = OpSGreaterThan %100 %483 %69
%dgY0 = OpSGreaterThan %100 %484 %69
%dgRight = OpIAdd %5 %1041 %72
%dgBottom = OpIAdd %5 %1514 %72
%dgX1 = OpULessThan %100 %dgRight %dgW
%dgY1 = OpULessThan %100 %dgBottom %dgH
%dgX = OpLogicalAnd %100 %dgX0 %dgX1
%dgY = OpLogicalAnd %100 %dgY0 %dgY1
%dgInside = OpLogicalAnd %100 %dgX %dgY
%dgAdj = OpLogicalAnd %100 %dgAdjX %dgAdjY
%dgOk = OpLogicalAnd %100 %dgInside %dgAdj
OpSelectionMerge %dgJoin None
OpBranchConditional %dgOk %dgFast %dgSlow
%dgFast = OpLabel
%dgStepX = OpIEqual %100 %dgDX %72
%dgStepY = OpIEqual %100 %dgDY %72
%dgSampler = OpSampledImage %815 %59 %63
%dgWF = OpConvertUToF %18 %dgWidth
%dgHF = OpConvertUToF %18 %dgHeight'''.splitlines())
    for axis,lo,hi,dim in [('X','%483','%dgRight','W'),('Y','%484','%dgBottom','H')]:
        for side,c in enumerate((lo,hi)):
            n=f'%dg{axis}Pos{side}'
            code.extend([f'{n}f = OpConvertUToF %18 {c}',f'{n} = OpFDiv %18 {n}f %dg{dim}F'])
    for i in range(4):
        code.append(f'%dgUV{i} = OpCompositeConstruct %195 %dgXPos{i%2} %dgYPos{i//2}')
        code.append(f'%dgTap{i} = OpImageGather %36 %dgSampler %dgUV{i} %69')
        for j in range(4):
            code.append(f'%dgT{i}_{j} = OpCompositeExtract %18 %dgTap{i} {j}')
    def select(axis,a,b):
        if a==b:
            return a
        out=f'%dgSel{len(code)}'
        code.append(f'{out} = OpSelect %18 %dgStep{axis} {a} {b}')
        return out
    fast=[]
    for i in range(4):
        x,y=i%2,i//2
        fast.append(f'%dgT{i}_{component(1-x,1-y)}')
        for corner in range(4):
            def row(dy):
                a,b=[f'%dgT{corner}_{stencil(x,y,corner,dx,dy)}' for dx in (1,0)]
                return select('X',a,b)
            fast.append(select('Y',row(1),row(0)))
    code.extend(['OpBranch %dgJoin','%dgSlow = OpLabel'])
    phis=[]
    remove=set(coords)
    for (i,v,_),replacement in zip(reads,fast):
        get=lines[i+1].split()
        if get[1:]!=['=','OpCompositeExtract','%18',v,'0'] or len(re.findall(rf'{v}\b',src))!=2:
            raise ValueError('unexpected consumer of '+v)
        remove.update([i,i+1])
        code.extend([lines[i],f'%dgSlow{i} = OpCompositeExtract %18 {v} 0'])
        phis.append(f'{get[0]} = OpPhi %18 {replacement} %dgFast %dgSlow{i} %dgSlow')
    code.extend(['OpBranch %dgJoin','%dgJoin = OpLabel',*phis])
    result=lines[:first]+code+[s for i,s in enumerate(lines) if i>=first and i not in remove]
    return ('\n'.join(result)+'\n').replace('OpCapability Shader\n','OpCapability Shader\nOpCapability ImageQuery\n')
