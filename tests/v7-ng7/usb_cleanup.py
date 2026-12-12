#!/usr/bin/env python3
"""NG7 cleanup of V7 files on the USB stick (authorized in the NG7 brief). Dry run unless --apply.

    usb_cleanup.py <usb mount> <repo> [--apply]

Removes only:
  1. V7 export files at the top of the stick (V7-*.txt / .log / .bin / .bak) whose bytes equal the archived copy in
     build/v7-ng7-work/evidence/usb-ng6 (SHA-256 compared file by file, now);
  2. V7-PLAYER-NG6-86977bf88ab7.pkg, if equal to the sealed checkpoint's package (build/checkpoint-v7-ng6);
  3. the superseded media folders validation-media, -ng2, -ng3, -ng4, file by file, each only if an identical copy
     exists in the project (sealed checkpoints or the NG7 evidence), then the emptied folders.
Every path is resolved and must be a regular file (no symlink) directly inside the mount or inside one of the named
folders. Nothing else is touched: PS4/ (the console's screenshots), System Volume Information, unknown files.
validation-media-ng4 is only removed once validation-media-ng7 is on the stick and matches its SHA256SUMS.
"""
import hashlib
import json
import os
import sys

OLD_MEDIA = ["validation-media", "validation-media-ng2", "validation-media-ng3", "validation-media-ng4"]
PKG = "V7-PLAYER-NG6-86977bf88ab7.pkg"


def sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def safe_file(root, path):
    real = os.path.realpath(path)
    return (os.path.islink(path) is False and os.path.isfile(real) and real.startswith(os.path.realpath(root) + os.sep))


def main():
    usb, repo = os.path.realpath(sys.argv[1]), os.path.realpath(sys.argv[2])
    apply = "--apply" in sys.argv
    if not os.path.ismount(usb) or usb in ("/", os.path.expanduser("~")):
        sys.exit(f"{usb} is not a mounted USB stick")
    report = {"usb": usb, "applied": apply, "removed": [], "kept": [], "unresolved": []}
    before = os.statvfs(usb)
    report["free_before"] = before.f_bavail * before.f_frsize
    # what the project holds: size -> sha -> path (only the archive and the sealed checkpoints count)
    archive = {}
    for base in ["build/v7-ng7-work/evidence", "build/checkpoint-v7-ng1", "build/checkpoint-v7-ng2",
                 "build/checkpoint-v7-ng3", "build/checkpoint-v7-ng4", "build/checkpoint-v7-ng5",
                 "build/checkpoint-v7-ng6", "build/v7-ng7-work/validation-media-ng7"]:
        for root, dirs, names in os.walk(os.path.join(repo, base)):
            for n in names:
                p = os.path.join(root, n)
                if os.path.isfile(p) and not os.path.islink(p):
                    archive.setdefault(os.path.getsize(p), []).append(p)
    hashed = {}

    def archived(path):
        size = os.path.getsize(path)
        cands = archive.get(size, [])
        if not cands:
            return None
        h = sha(path)
        for c in cands:
            if c not in hashed:
                hashed[c] = sha(c)
            if hashed[c] == h:
                return c
        return None

    def remove(path, why, copy):
        report["removed"].append({"path": os.path.relpath(path, usb), "bytes": os.path.getsize(path), "why": why,
                                  "archived_copy": os.path.relpath(copy, repo)})
        if apply:
            os.remove(path)

    # 1 + 2: the top of the stick
    for n in sorted(os.listdir(usb)):
        p = os.path.join(usb, n)
        if os.path.isdir(p):
            if n not in OLD_MEDIA and n != "validation-media-ng7":
                report["kept"].append({"path": n, "why": "not a V7 cleanup folder (other data)"})
            continue
        if not n.startswith("V7-") or not safe_file(usb, p):
            report["kept"].append({"path": n, "why": "not a V7 file"})
            continue
        copy = archived(p)
        if copy is None:
            report["unresolved"].append({"path": n, "why": "no identical archived copy: kept"})
        else:
            remove(p, "package of the sealed NG6 checkpoint" if n == PKG else "V7 export, archived", copy)
    # 3: superseded media folders
    ng7 = os.path.join(usb, "validation-media-ng7")
    ng7_ok = False
    if os.path.isfile(os.path.join(ng7, "SHA256SUMS.txt")):
        ng7_ok = True
        for line in open(os.path.join(ng7, "SHA256SUMS.txt")):
            h, rel = line.rstrip("\n").split("  ", 1)
            q = os.path.join(ng7, rel)
            if not (safe_file(ng7, q) and sha(q) == h):
                ng7_ok = False
                break
    report["ng7_media_verified"] = ng7_ok
    for folder in OLD_MEDIA:
        d = os.path.join(usb, folder)
        if not os.path.isdir(d) or os.path.islink(d):
            continue
        if folder == "validation-media-ng4" and not ng7_ok:
            report["kept"].append({"path": folder, "why": "current media until validation-media-ng7 is verified on the stick"})
            continue
        for root, dirs, names in os.walk(d, topdown=False):
            for n in sorted(names):
                p = os.path.join(root, n)
                copy = archived(p) if safe_file(d, p) else None
                if copy is None:
                    report["unresolved"].append({"path": os.path.relpath(p, usb), "why": "no identical archived copy: kept"})
                else:
                    remove(p, "superseded validation media, archived", copy)
            if apply and not os.listdir(root):
                os.rmdir(root)
    after = os.statvfs(usb)
    report["free_after"] = after.f_bavail * after.f_frsize
    report["removed_bytes"] = sum(r["bytes"] for r in report["removed"])
    print(json.dumps(report, indent=1))


main()
