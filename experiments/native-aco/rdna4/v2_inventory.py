"""Record the two original v6 packages, the E95 rebuild and all immutable replay inputs."""
from hashlib import sha256
from pathlib import Path
from zipfile import ZipFile
from candidate import DLL, ROOT, digest
from evidence import dump
from replay import PINS, require
from v2_build import V6, RAW, verify
from v2_e70 import MAIN, A, ORDINARY, HOST, ORIGINAL, U, TRACE, INSTRUMENTED
from v2_final import DEST, FINAL, PROBE
from verify_dll import slots, verify_dll

VERSIONS={
    'preview':('36ab31637c8e6805df8a58d90a6c69751dba43847d230f6b30ad066d1bb4c279',V6),
    'rollback':('d84616f4458f101e8da99aa47a0f8e61a7ec7b21427773524b0546b0bfeac8aa',
                '13a4ac1abd35846e8044382309bc948519909fab0ead596da47238a0d3d1aabf'),
}


def inventory():
    records=[]
    def add(role,path,pin,embedded=''):
        loc=path.resolve().relative_to(MAIN.resolve()).as_posix()
        require(digest(path)==pin,loc)
        records.append(dict(role=role,path=loc,sha256=pin,embedded_dll=embedded))

    add('retained',A,V6)
    add('raw projections',ORIGINAL,RAW)
    add('host',ORDINARY,HOST)
    add('queue host',INSTRUMENTED,TRACE)
    for name,h in PINS.items():
        add('replay input',U/name,h)
    add('offline inputs',MAIN/'bin/offline/native-aco-inputs-v2.zip',
        '43d87afef1ff82ddf1bd1093d1dd8e6074edb7d33a803cdc44945f1bfd905854')
    for name,(pin,embedded) in VERSIONS.items():
        package=MAIN/f'bin/v6-preview/XeFG-ACO-v6-{name}-x64.zip'
        with ZipFile(package) as z:
            require(z.testzip() is None and z.namelist().count(DLL)==1 and
                    sha256(z.read(DLL)).hexdigest()==embedded,name)
        add(name,package,pin,embedded)
    require(verify_dll(A)==254,'unexpected retained resources')
    entries=slots()
    require({1758,1759}.issubset(entries),'Navi 31 tails')
    resources=[dict(slot=i,path=p.relative_to(ROOT).as_posix(),sha256=digest(p))
               for i,p in sorted(entries.items())]
    for role,path,probe in [('rebuild',FINAL,False),('audit',PROBE,True)]:
        cfg=verify(path,probe)
        require(cfg['case']=='v6' and cfg['slots']=={str(r['slot']):r['sha256'] for r in resources},role)
        require(all(digest(Path(p))==h for p,h in cfg['dependencies'].items()),'changed compiler or library')
        add(role,path,cfg['plugin'])
        manifest=path.parents[1]/'build.json'
        add(role+' manifest',manifest,digest(manifest))
        add(role+' frozen source',manifest.parent/'inputs.zip',cfg['archive'])
    DEST.mkdir(parents=True,exist_ok=True)
    dump(DEST/'inventory.csv',records)
    dump(DEST/'resources.csv',resources)
    print(len(records),'files,',len(resources),'slots')


if __name__=='__main__':
    inventory()
