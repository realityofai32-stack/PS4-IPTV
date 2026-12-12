#!/usr/bin/env python3
"""NG26 storage cleanup of build/ (authorized in the NG26 brief, section 6). Dry run unless --apply.

    storage_cleanup.py <repo> <sha256 list of build/ and validation-input/ files> <report.json> [--apply]

The list is `sha256sum` output for every file over 1 MB (find build validation-input -size +1M). Removes single
files only (os.unlink: no folder is removed recursively, no symlink is followed), outside every kept place:
  1. duplicates: a file byte-identical to one that stays - in a kept place, or else the copy with the shortest path.
     At removal time both are hashed again; the file is skipped unless they still match and the twin is a regular file;
  2. NG26's own experiment dumps: raw .y / .yuv / .rgb pictures this phase's PC evaluations wrote (their measurements
     are in build/v7-ng26-work/INTERPOLATION-FINDINGS.md and the subtitle-match logs; the baseline run gt3-base and
     the final subtitle match stay).
Kept places (never removed): validation-input/, build/checkpoint-*, any folder or file named for console or USB
evidence, every FFmpeg prefix, the mpv / libass / media inputs the tests and builds use, NG26's release-2 and final-1.
Older phases' raw dumps are only listed ("decision") - they need those phases' experimental builds to be remade.
"""
import collections, hashlib, json, os, sys

KEEP_PREFIX = (
    'validation-input/', 'build/checkpoint-',
    'build/v7-ng20fix1-work/ffmpeg-hw/prefix/',
    'build/v7-ng23-work/src/mpv-0.34.1/', 'build/media-it/', 'build/host-ass/', 'build/v7-ng20-host/mpv-net/',
    'build/v7-ng22-work/benchmedia/', 'build/v7-ng7-work/validation-media-ng7/',
    'build/v7-ng26-work/release-2/', 'build/v7-ng26-work/final-1/', 'build/v7-ng26-work/evidence-ng25-console/',
    'build/v7-hwdec-player-1-media/', 'build/v7-ng21-work/audio-mpv/',
)
RAW_EXT = ('.y', '.yuv', '.rgb')
NG26_SCRATCH = ('build/v7-ng26-work/gt2-base/', 'build/v7-ng26-work/gt3-VO6/', 'build/v7-ng26-work/gt3-VO9/',
                'build/v7-ng26-work/gt3-vo4/', 'build/v7-ng26-work/gt3-voracle/', 'build/v7-ng26-work/gt3-x/',
                'build/v7-ng26-work/submatch/', 'build/v7-ng26-work/submatch2/')


def is_kept(p):
    if p.startswith(KEEP_PREFIX) or '/ffmpeg-hw/prefix/' in p or '/prefix/lib/' in p:
        return True
    return any('evidence' in x or x.startswith('console') or 'stick' in x for x in p.split('/'))


def raw_source_or_capture(p):
    parts = p.split('/')
    return 'console' in parts[-1] or any(x in ('footage', 'media-src', 'src', 'cap') for x in parts)


def sha(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for b in iter(lambda: f.read(1 << 22), b''):
            h.update(b)
    return h.hexdigest()


def main():
    repo = os.path.realpath(sys.argv[1])
    listing, report = sys.argv[2], sys.argv[3]
    apply = '--apply' in sys.argv[4:]
    os.chdir(repo)
    assert os.path.isdir('.git') and os.path.isdir('build') and not os.path.islink('build')
    groups = collections.defaultdict(list)
    for line in open(listing):
        h, p = line.rstrip('\n').split('  ', 1)
        groups[h].append(p)
    plan = []   # (class, path, twin or None, sha)
    decision = []
    for h, paths in groups.items():
        keepers = sorted(p for p in paths if is_kept(p))
        rest = sorted((p for p in paths if not is_kept(p)), key=lambda p: (p.count('/'), p))
        if keepers:
            plan += [('duplicate', p, keepers[0], h) for p in rest]
            continue
        # the copy that stays: never an NG26 scratch dump when another copy is not one (the twin is never removed)
        rest.sort(key=lambda p: (p.startswith(NG26_SCRATCH), p.count('/'), p))
        plan += [('duplicate', p, rest[0], h) for p in rest[1:]]
        p = rest[0]
        if len(rest) > 1:
            continue   # it is the twin of the copies removed above: it stays
        if p.endswith(RAW_EXT) and p.startswith('build/v7-') and not raw_source_or_capture(p):
            if p.startswith(NG26_SCRATCH):
                plan.append(('ng26-scratch', p, None, h))
            else:
                decision.append(p)
    out = {'applied': apply, 'removed': [], 'skipped': [], 'decision': [], 'bytes_removed': 0}
    for cls, p, twin, h in sorted(plan, key=lambda x: x[1]):
        if os.path.islink(p) or not os.path.isfile(p) or os.path.realpath(p) != os.path.join(repo, p):
            out['skipped'].append({'path': p, 'why': 'not a regular file at its own path'})
            continue
        size = os.path.getsize(p)
        if cls == 'duplicate':
            if not apply:
                ok = os.path.isfile(twin) and not os.path.islink(twin)
            else:
                ok = (os.path.isfile(twin) and not os.path.islink(twin) and os.path.realpath(twin) != os.path.realpath(p)
                      and sha(p) == h and sha(twin) == h)
            if not ok:
                out['skipped'].append({'path': p, 'why': 'its twin is missing or no longer identical', 'twin': twin})
                continue
        if apply:
            os.unlink(p)
        out['removed'].append({'class': cls, 'path': p, 'bytes': size, 'sha256': h, 'twin': twin})
        out['bytes_removed'] += size
    for p in sorted(decision):
        if os.path.isfile(p) and not os.path.islink(p):
            out['decision'].append({'path': p, 'bytes': os.path.getsize(p)})
    with open(report, 'w') as f:
        json.dump(out, f, indent=1)
    by = collections.Counter()
    for r in out['removed']:
        by[r['class']] += r['bytes']
    print(f"{'removed' if apply else 'would remove'}: {len(out['removed'])} files, {out['bytes_removed'] / 2**30:.2f} GiB "
          f"({', '.join(f'{k} {v / 2**30:.2f} GiB' for k, v in by.items())}); skipped {len(out['skipped'])}; "
          f"left for a decision: {len(out['decision'])} files, "
          f"{sum(d['bytes'] for d in out['decision']) / 2**30:.2f} GiB")


if __name__ == '__main__':
    main()
