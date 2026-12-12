#!/usr/bin/env python3
"""NG7 cleanup of regenerable V7 build intermediates in build/ (authorized in the NG7 brief). Dry run unless --apply.

    build_cleanup.py <repo> [--apply]

Removes only, outside every sealed checkpoint (build/checkpoint-*), without following symlinks:
  1. pkg_romfs/ staging folders in a folder that holds the .pkg built from them (the files are inside that package);
  2. extracted/ folders in a folder that holds the .pkg they were extracted from (verification re-extraction);
  3. extra copies of a .pkg that are byte-identical (SHA-256) to a copy kept in the same release folder.
Every .pkg (one per distinct content per release folder), log, JSON, ELF, evidence and checkpoint stays.
"""
import hashlib, json, os, shutil, sys

def sha(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for b in iter(lambda: f.read(1 << 22), b""): h.update(b)
    return h.hexdigest()

def size_of(d):
    t = 0
    for r, ds, fs in os.walk(d):
        for f in fs:
            p = os.path.join(r, f)
            if not os.path.islink(p): t += os.path.getsize(p)
    return t

def main():
    repo = os.path.realpath(sys.argv[1]); build = os.path.join(repo, "build"); apply = "--apply" in sys.argv
    assert os.path.isdir(os.path.join(repo, ".git")) and os.path.isdir(build) and not os.path.islink(build)
    out = {"applied": apply, "removed": [], "kept_pkgs": 0}
    pkgs_by_release = {}
    for top in sorted(os.listdir(build)):
        if top.startswith("checkpoint-"): continue   # sealed: never touched
        base = os.path.join(build, top)
        if os.path.islink(base) or not os.path.isdir(base): continue
        for r, ds, fs in os.walk(base):
            ds[:] = [d for d in ds if not os.path.islink(os.path.join(r, d))]
            here_pkgs = [f for f in fs if f.endswith(".pkg") and not os.path.islink(os.path.join(r, f))]
            for d in list(ds):
                if d in ("pkg_romfs", "extracted") and here_pkgs:
                    p = os.path.join(r, d)
                    out["removed"].append({"path": os.path.relpath(p, repo), "bytes": size_of(p),
                                           "why": d + " next to " + here_pkgs[0]})
                    ds.remove(d)
                    if apply: shutil.rmtree(p)
            for f in here_pkgs:
                # the release folder: the nearest ancestor holding CHECKPOINT-ID.txt, else the top folder
                rel = r
                while rel != base and not os.path.isfile(os.path.join(rel, "CHECKPOINT-ID.txt")): rel = os.path.dirname(rel)
                pkgs_by_release.setdefault(rel, []).append(os.path.join(r, f))
    for rel, paths in sorted(pkgs_by_release.items()):
        seen = {}
        # prefer the named copy in packages/, then the shortest path
        for p in sorted(paths, key=lambda p: (os.sep + "packages" + os.sep not in p, len(p), p)):
            h = sha(p)
            if h in seen:
                out["removed"].append({"path": os.path.relpath(p, repo), "bytes": os.path.getsize(p),
                                       "why": "identical copy of " + os.path.relpath(seen[h], repo), "sha256": h})
                if apply: os.remove(p)
            else:
                seen[h] = p; out["kept_pkgs"] += 1
    out["removed_bytes"] = sum(x["bytes"] for x in out["removed"])
    print(json.dumps(out, indent=1))

main()
