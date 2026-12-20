"""Verify the files linked by both Windows ACO resource scripts. Python 3.9+."""
import argparse
import hashlib
from pathlib import Path
import re
import struct

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
MANIFEST = HERE / 'resources.sha256'


def check_navi31_tail(path):
    # The gfx12 layout replay doesn't execute the gfx11 PAL prologue. Check
    # the shipped code even when regenerating hashes from a fresh build.
    elf = path.read_bytes()
    shoff, = struct.unpack_from('<Q', elf, 40)
    stride, count = struct.unpack_from('<HH', elf, 58)
    for index in range(count):
        flags, _, offset, size = struct.unpack_from('<4Q', elf, shoff + index * stride + 8)
        if flags & 4 and size:  # SHF_EXECINSTR
            # After the four-instruction PC setup, s_mov_b32 copies X, Y and
            # TG_SIZE from PAL s16/s17/s19 to the ACO inputs s11/s12/s13.
            if struct.unpack_from('<3I', elf, offset + 16) == (0xbe8b0010, 0xbe8c0011, 0xbe8d0013):
                return
            break
    raise ValueError(f'{path.name}: invalid gfx1100 tail workgroup input mapping')


def inventory():
    files = set()
    for name in ('NativeAco.rc', 'NativeAcoNavi31.rc'):
        script = ROOT / 'src' / name
        for line in script.read_text(encoding='utf-8').splitlines():
            if 'RCDATA' not in line:
                continue
            match = re.fullmatch(r'\s*\w+\s+RCDATA\s+"([^"]+)"\s*', line)
            if not match:
                raise ValueError(f'Unexpected resource declaration in {name}: {line}')
            path = (script.parent / match[1]).resolve()
            files.add(path.relative_to(ROOT).as_posix())
    if not files:
        raise ValueError('No native resources found')
    for rid in (758, 759):
        check_navi31_tail(HERE / 'rdna3' / 'elf' / f'{rid}.elf')
    return {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in sorted(files)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--write', action='store_true', help='Regenerate the manifest after reviewing changes')
    args = parser.parse_args()
    files = inventory()
    if args.write:
        MANIFEST.write_bytes(''.join(f'{digest}  {name}\n' for name, digest in files.items()).encode('ascii'))
    rows = MANIFEST.read_text(encoding='ascii').splitlines()
    expected = {name: digest for digest, name in (row.split('  ', 1) for row in rows)}
    if len(expected) != len(rows):
        raise SystemExit('Duplicate resource in manifest')
    mismatches = sorted(name for name in files.keys() | expected.keys() if files.get(name) != expected.get(name))
    if mismatches:
        raise SystemExit('Resource mismatch:\n' + '\n'.join(mismatches))
    print(f'Verified {len(files)} unique GPU resources')


if __name__ == '__main__':
    main()
