"""Verify the files linked by both Windows ACO resource scripts. Python 3.9+."""
import argparse
import hashlib
from pathlib import Path
import re

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
MANIFEST = HERE / 'resources.sha256'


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
