"""Build the frozen image compiler and its experimental GFX12 optimizer."""
import hashlib
from pathlib import Path
import argparse
from schedule import link


def build(fixtures, versions):
    objects=fixtures/'obj/r238/driver'
    for name,expected in {
        'radv_shader_args':'2df1cd22d414b0ac5e65ed4296809a637ab1051cff4259f88cf2eddd4a399f5d',
        'radv_pipeline':'9147e8dc0c496395fd0dfb8f29e6abd242c8db8987ec2052634b1f30aa3a90a0',
        'radv_nir_lower_descriptors':'48976d446742f2be8ef517dbdd76420b3124b3ee3ace5fe01708f74e7c14ccc4',
    }.items():
        src=objects/(name+'.o')
        if hashlib.sha256(src.read_bytes()).hexdigest()!=expected:
            raise ValueError(src)
    for version in versions:
        folder=link(version,objects)
        print(version,hashlib.sha256((folder/'pool-radv.so').read_bytes()).hexdigest(),flush=True)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--fixtures',type=Path,default=Path(__file__).resolve().parents[3]/'obj/gfx12/fixtures')
    names=['image-control','image-words','image-narrow']
    parser.add_argument('--versions',choices=names+['image-desc','image-v2dot','image-v2chain','image-v2ilp'],default=names,nargs='+')
    args=parser.parse_args()
    build(args.fixtures.resolve(),args.versions)
