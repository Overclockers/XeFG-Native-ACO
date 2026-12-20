"""Verify an isolated unpack/build against tracked objects, without any development tree."""
import argparse
from pathlib import Path
import json
from v2_assets import verify, ROOT
from candidate import digest
from replay import require

PINS={'783-quadd':'2d4d122ed93da71fc54d56bff8f861c49266c7fe87b9ebe494dbb8b100fa4516',
      '783-quadflag':'be0d0e8cfcd29663f7517213fb0d4059e8a0dc1c9ebab016697c0813d1610333'}


def run(directory):
    verify(directory/'obj/gfx12/fixtures')
    base=ROOT/'experiments/native-aco'
    expected={p.name:p for p in (base/'rdna3/elf').glob('*.elf')}
    outputs=directory/'obj/rdna3/navi31'
    require(len(expected)==52 and set(expected)=={p.name for p in outputs.glob('*.elf')},'Navi 31 set')
    result={}
    for filename,path in sorted(expected.items()):
        require(path.read_bytes()==(outputs/filename).read_bytes(),filename)
        result['gfx1100/'+filename]=digest(path)
    images=directory/'obj/gfx12/images'
    originals=json.loads((base/'rdna4/images.json').read_bytes())
    variants=('783-control','783-stagedgather','783-quadd','783-quadflag','758-omit1','736-omit1')
    for label in (*variants,'734','745','758','759','783','736'):
        path=images/label
        info=json.loads((path/'manifest.json').read_bytes())
        pin=PINS.get(label) or ('d2feb55261861e9de43ce39c525e74c4345ea151826714703685f8a1b72b5406'
                                  if label=='783-control' else originals[label]['sha256'])
        require(info['sha256']==pin==digest(path/'public.elf'),label)
        if label in variants:
            for f in ['shader.spv' if label=='758-omit1' else 'mapped.spv','body.bin','public.elf','manifest.json']:
                require((path/f).read_bytes()==(images.parent/'recheck-v2'/label/f).read_bytes(),(label,f))
        result['gfx1201/'+label]=pin
    print(json.dumps(result,indent=2))
    return result


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('directory',type=Path)
    p.add_argument('--out',type=Path)
    args=p.parse_args()
    report=run(args.directory)
    if args.out:
        args.out.write_text(json.dumps(report,indent=2)+'\n')
