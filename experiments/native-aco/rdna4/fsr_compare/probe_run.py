"""Compare uninstrumented FSR FG with two independent same-input captures."""
import argparse
from pathlib import Path
import json
from run import require, stage, launch, rows, sha

CORE='amd_fidelityfx_framegeneration_dx12.dll'
PIN='e6843252f58b0341a0d80f6a20bc0d840643ee95bc48c22cac08745344577bb6'
FIELDS=('weights','forward','backward','splat0','splat1','previous','current','native')


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('control','probe','out'):
        p.add_argument(name,type=Path)
    args=p.parse_args()
    folder=args.out.resolve()
    folder.mkdir(parents=True,exist_ok=False)
    for path,variant in [(args.control,'hybrid'),(args.probe,'probe')]:
        require((path/'variant.txt').read_text()==variant and sha(path/CORE)==PIN,variant)
    for n,size in [(6,'4k'),(2,'4k'),(2,'qhd')]:
        for scene in ('canopy','walk','traverse'):
            case=folder/f'{n}-{size}-{scene}'
            for i in range(3):
                dest=case/str(i)
                stage(args.probe if i else args.control,dest)
                launch(dest,'check','fsr',size,'idle',8,True,scene,n,n>2,True)
                log=rows(dest/'check.csv')
                images=[r for r in log if r[0] in ('input','pix','reference','quality')]
                if i==0:
                    base=images
                    continue
                require(images==base,'native output changed')
                digest={name:sha(dest/(name+'.bin')) for name in FIELDS}
                for key,name in [('previous',['input','64','0']),('current',['input','65','0'])]:
                    require([*name,digest[key]] in images,'incorrect RGB snapshot')
                if n==2:
                    require(['pix','65','0',digest['native']] in images,'incorrect native image')
                else:
                    for k in range(1,n):
                        for prefix,tag,index in [('reference','reference',k),('output','pix',k-1)]:
                            filename=f'{prefix}{k}.r10'
                            digest[filename]=sha(dest/filename)
                            require([tag,'65',str(index),digest[filename]] in images,filename)
                if i==1:
                    first=digest
                else:
                    require(first==digest,'capture not repeatable')
            print(n,size,scene,'matches control and repeat',flush=True)
            (case/'verified.json').write_text(json.dumps(first,indent=2))


if __name__=='__main__':
    main()
