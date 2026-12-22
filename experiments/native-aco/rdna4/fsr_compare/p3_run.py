"""Audit RDNA4 Fields variants against the snapshot reference on the same replay."""
import argparse
import json
import statistics
from pathlib import Path
from field_report import score, verify_assets
from field_run import CASES
from report import write
from run import SIZES, images, launch, require, rows, sha, stage

ARMS = ('fields', 'direct', 'fused', 'edges', 'hud', 'guard')
SAMPLES = 192


def cases():
    for n in (4, 6):
        for scene in CASES:
            yield '4k', n, scene, ARMS
    for n in (3, 5):
        yield '4k', n, 'walk', ARMS[:3]
    for n in (3, 4, 5, 6):
        yield 'qhd', n, 'walk', ARMS[:3]


def order(n):
    # Rotate all variants through every position. No readbacks in timed runs.
    for j in range(len(ARMS)):
        for i, arm in enumerate(ARMS[j:]+ARMS[:j]):
            yield j, i, arm, f'time-{n}-{j}'


def collect(build, root):
    root.mkdir(parents=True, exist_ok=False)
    for arm in ARMS:
        require((build/arm/'variant.txt').read_text() == arm, arm)
        stage(build/arm, root/arm)
    with (root/'manifest.jsonl').open('x') as manifest:
        def record(arm, key, size, n, scene, verify):
            folder = root/arm
            m = launch(folder, key, 'fsr', size, 'idle', 8 if verify else SAMPLES,
                       verify, scene, n, True, verify)
            manifest.write(json.dumps(dict(arm=arm, key=key, sha256=sha(folder/(key+'.csv'))))+'\n')
            manifest.flush()
            print(arm, key, 'checked' if verify else round(m['fg']['mean'], 5), flush=True)
        for n in (4, 6):
            for _, _, arm, key in order(n):
                record(arm, key, '4k', n, 'walk', False)
        for size, n, scene, arms in cases():
            for arm in arms:
                record(arm, f'{size}-{n}-{scene}', size, n, scene, True)


def analyze(root, dest):
    manifest = [json.loads(s) for s in (root/'manifest.jsonl').read_text().splitlines()]
    hashes = {(r['arm'], r['key']): r['sha256'] for r in manifest}
    require(len(hashes) == len(manifest), 'duplicate run')
    pins = {a: verify_assets(root/a) for a in ARMS}

    def read(arm, key, size, n, scene, verify):
        path = root/arm/(key+'.csv')
        require(sha(path) == hashes.pop((arm, key)), path)
        data = rows(path)
        w, h, rw, rh = SIZES[size]
        for tag in [['scene', scene], ['active', 'f600000001000002', '4.0.2'], ['fields', '1'],
                    ['synthesis', '191', str(w//8), str(h//8), '1'], ['experiment', '1', str(int(verify))],
                    ['config', *map(str, (w, h, rw, rh, n)), *['0']*5, str(int(verify)), *['0']*4]]:
            require(tag in data, (path, tag))
        return data

    from run import metrics, check_schedule
    timing, scores, summary = [], [], []
    for n in (4, 6):
        for j, pos, arm, key in order(n):
            data = read(arm, key, '4k', n, 'walk', False)
            check_schedule(data, 'idle', n)
            require(not any(r[0] in ('quality', 'reference', 'pix', 'input') for r in data), 'timing readback')
            m = metrics(data, n, SAMPLES)
            timing.append(dict(n=n, arm=arm, run=j, position=pos, ms=m['fg']['mean'],
                               first=m['first']['mean'], p95=m['fg']['p95'], cpu=m['cpu']['mean']))
    for size, n, scene, arms in cases():
        for arm in arms:
            data = read(arm, f'{size}-{n}-{scene}', size, n, scene, True)
            img = images(data, n, 8, False)
            refs = [r for r in data if r[0] in ('input', 'reference')]
            if arm == 'fields':
                baseline, expected = img, refs
            require(refs == expected and len(refs) == 36+8*(n-1), 'reference mismatch')
            checks = [list(map(int, r[1:])) for r in data if r[0]=='quality']
            require([(r[0], r[1]) for r in checks] == [(f,k) for f in range(64,72)
                    for k in range(1,n+1)], 'missing quality samples')
            for f, k, sse, channels, p99, delta, hud in checks:
                require(channels == SIZES[size][0]*SIZES[size][1]*3, 'extent')
                pix = img['pix', f, k-1]
                if k == n:
                    require(pix == img['input', f, 0] and not sse, 'real frame')
                    continue
                match = pix == baseline['pix', f, k-1]
                require(match or (2*k != n and arm != 'direct'), (size, n, arm, f, k))
                scores.append(dict(size=size,n=n,arm=arm,scene=scene,f=f,k=k,sse=sse,
                                   channels=channels,p99=p99,delta=delta,hud=hud,match=int(match),output=pix))
    require(not hashes, 'unexpected runs')
    for n in (4, 6):
        for arm in ARMS:
            g = [r for r in scores if r['size']=='4k' and r['arm']==arm and r['n']==n]
            off = [r for r in g if 2*r['k'] != n]
            runs = [r for r in timing if r['arm']==arm and r['n']==n]
            avg = {k:round(statistics.mean(r[k] for r in runs),6) for k in ('ms','first','p95','cpu')}
            summary.append(dict(n=n,arm=arm,**avg,psnr=score(g),off=score(off),
                                hud_errors=sum(r['hud'] for r in off),equal=sum(r['match'] for r in g),
                                **{s:score([r for r in off if r['scene']==s]) for s in CASES}))
    dest.mkdir(parents=True,exist_ok=False)
    for name, data in [('scores',scores), ('runs',timing), ('summary',summary), ('manifest',manifest)]:
        write(dest/(name+'.csv'), data)
    (dest/'pins.json').write_text(json.dumps(pins, indent=2))


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('runs', type=Path)
    parser.add_argument('report', type=Path)
    parser.add_argument('--builds', type=Path)
    args = parser.parse_args()
    if args.builds:
        collect(args.builds, args.runs.resolve())
    analyze(args.runs, args.report)
