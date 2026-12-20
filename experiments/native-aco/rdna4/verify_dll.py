"""Match every native GPU resource to its numeric RCDATA slot in a measured DLL."""
import argparse
import ctypes as c
import json
from pathlib import Path
import re
import subprocess

from candidate import ROOT, OUT, BASELINE, E26B_DLL, REBASED, REBASED_DLL, digest, paired_trial
from replay import require


def slots():
    src=ROOT/'src'
    defines=dict(re.findall(r'#define\s+(\w+)\s+(\d+)',(src/'NativeAcoImageIds.h').read_text()))
    entries={}
    for rc in ('NativeAco.rc','NativeAcoNavi31.rc'):
        for line in (src/rc).read_text().splitlines():
            if 'RCDATA' not in line:
                continue
            key,file=re.fullmatch(r'\s*(\w+)\s+RCDATA\s+"([^"]+)"\s*',line).groups()
            rid=int(defines.get(key,key))
            require(0<rid<65536 and rid not in entries,('duplicate or invalid slot',rid))
            entries[rid]=(src/file).resolve()
    require(entries,'no RCDATA entries')
    return entries


def verify_dll(path, *, experiment=None):
    entries=slots()
    if experiment is not None:
        rid,file=experiment
        require(rid in entries and file.is_file(),(rid,file))
        entries[rid]=file
    return _verify(path,entries)


def e26b_slots():
    entries=slots()
    # main changed both Navi 31 tails after the E26b experiments. Compare
    # archival DLLs against their original bytes, including these slots.
    for rid in (1758,1759):
        name=entries[rid].relative_to(ROOT).as_posix()
        entries[rid]=subprocess.check_output(['git','show',BASELINE+':'+name],cwd=ROOT)
    return entries


def verify_e26b(path, *, experiment=None):
    """Historical 785 trials also need the exact pre-E65 producer in 784."""
    if experiment is None:
        require(digest(path)==E26B_DLL,'unrecognized E26b control')
    entries=e26b_slots()
    if experiment is None or experiment[0]!=784:
        original=OUT/'images/783-sparse/public.elf'
        pin=json.loads(Path(__file__).with_name('images.json').read_bytes())['783-sparse']['sha256']
        if digest(entries[784])!=pin:
            require(digest(original)==pin,'rebuild the pinned 783-sparse control first')
            entries[784]=original
    if experiment is not None:
        rid,file=experiment
        require(rid in (784,785) and file.is_file(),(rid,file))
        entries[rid]=file
    return _verify(path,entries)


def verify_trial(cfg, plugin, base=None):
    slot,info=paired_trial(cfg)
    elf=OUT/'images'/info['variant']/'public.elf'
    require(info['sha256']==digest(elf) and cfg['plugin']==digest(plugin),'trial identity changed')
    control,check=(REBASED_DLL,verify_dll) if cfg['revision']==REBASED else (E26B_DLL,verify_e26b)
    if base is not None:
        require(digest(base)==control,'wrong paired control DLL')
        check(base)
    return control,check(plugin,experiment=(slot,elf))


def verify_pair_fault(path,elf,missing):
    require(missing in (None,784,785,786),'invalid negative control')
    entries=e26b_slots()
    entries[784]=elf
    return _verify(path,entries,missing)


def _verify(path,entries,missing=None):
    kernel=c.WinDLL('kernel32',use_last_error=True)
    ptr=c.c_void_p
    def bind(name,result,*args):
        fn=getattr(kernel,name)
        fn.argtypes=args
        fn.restype=result
        return fn
    load=bind('LoadLibraryExW',ptr,c.c_wchar_p,ptr,c.c_uint)
    find=bind('FindResourceW',ptr,ptr,ptr,ptr)
    lock=bind('LockResource',ptr,ptr)
    resource=bind('LoadResource',ptr,ptr,ptr)
    size=bind('SizeofResource',c.c_uint,ptr,ptr)
    free=bind('FreeLibrary',c.c_int,ptr)
    # LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE.
    # Do not load imports, execute DllMain, or create a device.
    handle=load(str(path.resolve()),None,0x60)
    if not handle:
        raise c.WinError(c.get_last_error())
    try:
        for rid,file in sorted(entries.items()):
            entry=find(handle,rid,10)
            if rid==missing:
                require(not entry and c.get_last_error()==1814,(rid,'expected missing RCDATA name'))
                continue
            data=file if isinstance(file,bytes) else file.read_bytes()
            require(entry and size(handle,entry)==len(data),(rid,'missing or wrong size'))
            block=resource(handle,entry)
            address=lock(block) if block else None
            require(address and c.string_at(address,len(data))==data,(rid,'RCDATA mismatch'))
    finally:
        free(handle)
    return len(entries)-int(missing is not None)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('dll',type=Path)
    args=p.parse_args()
    print(verify_dll(args.dll),'RCDATA slots match',digest(args.dll))
