#!/usr/bin/env python3
"""NG18-FIX3: fetch V7's reports from the console over FTP (GoldHEN's FTP server, port 2121): read only.

When the USB export fails (2026-12-06: 134 MB reports, every USB copy refused) the console still keeps every report in
V7's data folder, <data>/reports/ = /user/data/PS4IPTV/reports/ as the FTP server shows it. This script only lists and
downloads (LIST, SIZE, RETR); it never writes, renames or deletes anything on the console.

Every file is checked: its size against the console's listing, its SHA-256 against reports/INDEX.txt (written by V7
since NG18-FIX3; older reports have no line there), and a ZIP's structure (every entry's CRC). A file that already
exists here with the same bytes is skipped; one with other bytes is never overwritten.

  fetch-reports-ftp.py --host 192.0.2.10 --list
  fetch-reports-ftp.py --host 192.0.2.10                    # every report not yet here -> build/console-reports/
  fetch-reports-ftp.py --host 192.0.2.10 --latest 2 --logs  # the newest two, plus logs, results and journal
  fetch-reports-ftp.py --host 192.0.2.10 --name V7-...zip
  fetch-reports-ftp.py --host 192.0.2.10 --backup-data       # NG28: V7's whole data folder -> build/console-backups/

NG28: --backup-data copies V7's data folder (settings, sources, the Stremio sign-in, favorites, progress, history,
reports) into build/console-backups/PS4IPTV-<time>/ with SHA256SUMS.txt, before an app is deleted and installed again.
downloads/ and cache/ are left out (films, posters: large) unless --with-downloads. The copy holds the account's sign-in
and source addresses: it stays on this PC (build/ is never committed or published).

The console: GoldHEN running with its FTP server on (GoldHEN settings), on the same network as this PC. The console's
address: PS4 Settings > Network > View Connection Status.
"""

import argparse
import ftplib
import hashlib
import os
import sys
import time
import zipfile

FOLDERS = ["/user/data/PS4IPTV/", "/data/PS4IPTV/"]


def listing(ftp, path):
    """[(name, size, is_dir)] of a folder (unix-style LIST, as GoldHEN sends it)."""
    lines = []
    ftp.retrlines("LIST " + path, lines.append)
    out = []
    for line in lines:
        parts = line.split(None, 8)
        if len(parts) < 9 or parts[8] in (".", ".."):
            continue
        out.append((parts[8], int(parts[4]), parts[0].startswith("d")))
    return out


def read_index(ftp, folder):
    """{name: (bytes, sha256)} from reports/INDEX.txt ("<name> <bytes> <sha> saved" lines)."""
    lines = []
    try:
        ftp.retrlines("RETR " + folder + "reports/INDEX.txt", lines.append)
    except ftplib.error_perm:
        return {}
    index = {}
    for line in lines:
        parts = line.split()
        if len(parts) >= 4 and parts[3] == "saved":
            index[parts[0]] = (int(parts[1]), parts[2].lower())
    return index


def sha256_of(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def fetch(ftp, remote, size, local):
    """Downloads remote to local via local.part; returns (ok, note). Never overwrites a different local file."""
    if os.path.exists(local):
        if os.path.getsize(local) == size:
            return True, "already here"
        return False, "a different file of this name is already here (kept, not overwritten)"
    os.makedirs(os.path.dirname(local) or ".", exist_ok=True)
    part = local + ".part"
    with open(part, "wb") as out:
        ftp.retrbinary("RETR " + remote, out.write, 1 << 20)
        out.flush()
        os.fsync(out.fileno())
    got = os.path.getsize(part)
    if got != size:
        return False, "short download: %d of %d bytes (kept as %s)" % (got, size, part)
    os.rename(part, local)
    return True, "downloaded"


def check(local, expected):
    notes = []
    ok = True
    sha = sha256_of(local)
    if expected:
        if os.path.getsize(local) != expected[0] or sha != expected[1]:
            ok = False
            notes.append("DIFFERS from INDEX.txt (%d bytes, %s)" % expected)
        else:
            notes.append("SHA-256 = INDEX.txt")
    else:
        notes.append("no INDEX.txt line (older report)")
    if local.endswith(".zip"):
        try:
            with zipfile.ZipFile(local) as z:
                bad = z.testzip()
            if bad:
                ok = False
                notes.append("ZIP entry damaged: " + bad)
            else:
                notes.append("ZIP ok")
        except zipfile.BadZipFile as e:
            ok = False
            notes.append("not a valid ZIP: %s" % e)
    return ok, sha, notes


def backup(ftp, folder, out, with_downloads):
    """NG28: every file under folder -> out (read only on the console), SHA256SUMS.txt; returns the failures."""
    os.makedirs(out)
    failures = 0
    sums = []
    todo = [""]
    while todo:
        sub = todo.pop(0)
        for name, size, is_dir in listing(ftp, folder + sub):
            rel = sub + name
            if is_dir:
                if not with_downloads and rel in ("downloads", "cache"):
                    print("     %s/ left out (--with-downloads to include)" % rel)
                    continue
                todo.append(rel + "/")
                continue
            ok, note = fetch(ftp, folder + rel, size, os.path.join(out, rel))
            failures += 0 if ok else 1
            if ok:
                sums.append("%s  %s" % (sha256_of(os.path.join(out, rel)), rel))
            print("%s %s: %s" % ("OK  " if ok else "FAIL", rel, note))
    with open(os.path.join(out, "SHA256SUMS.txt"), "w") as f:
        f.write("\n".join(sums) + "\n")
    print("backup of %s: %d file(s) in %s; %d failure(s). It holds your sign-in: keep it private."
          % (folder, len(sums), out, failures))
    return failures


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default=os.environ.get("V7_PS4_HOST"), help="the console's IP address (or V7_PS4_HOST)")
    ap.add_argument("--port", type=int, default=2121)
    ap.add_argument("--out", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "build",
                                                  "console-reports"))
    ap.add_argument("--list", action="store_true", help="list the console's reports only")
    ap.add_argument("--latest", type=int, default=0, help="only the newest N reports (by name order within a build)")
    ap.add_argument("--name", action="append", default=[], help="this report (repeatable)")
    ap.add_argument("--logs", action="store_true", help="also logs/, the results file and the journal (as they are now)")
    ap.add_argument("--backup-data", action="store_true",
                    help="NG28: copy V7's whole data folder into build/console-backups/PS4IPTV-<time>/ (nothing else)")
    ap.add_argument("--with-downloads", action="store_true", help="with --backup-data: downloads/ and cache/ too")
    args = ap.parse_args()
    if not args.host:
        ap.error("--host is required (the console's address)")

    ftp = ftplib.FTP()
    ftp.connect(args.host, args.port, timeout=30)
    ftp.login()
    ftp.voidcmd("TYPE I")
    folder = None
    for f in FOLDERS:
        try:
            reports = [e for e in listing(ftp, f + "reports/") if not e[2]]
            folder = f
            break
        except ftplib.error_perm:
            continue
    if folder is None:
        sys.exit("no V7 data folder on the console (tried %s)" % ", ".join(FOLDERS))
    if args.backup_data:
        root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "build", "console-backups")
        out = os.path.abspath(os.path.join(root, "PS4IPTV-" + time.strftime("%Y%m%d-%H%M%S")))
        failures = backup(ftp, folder, out, args.with_downloads)
        ftp.quit()
        return 1 if failures else 0
    index = read_index(ftp, folder)
    reports = [r for r in reports if r[0].endswith(".zip")]
    print("console %s:%d, %sreports/: %d report(s), INDEX.txt lines: %d" % (args.host, args.port, folder, len(reports),
                                                                           len(index)))
    for name, size, _ in reports:
        print("  %12d  %s%s" % (size, name, "" if name in index else "  (no INDEX line)"))
    if args.list:
        return 0

    chosen = reports
    if args.name:
        chosen = [r for r in reports if r[0] in args.name]
        missing = set(args.name) - {r[0] for r in chosen}
        if missing:
            print("not on the console: " + ", ".join(sorted(missing)))
    elif args.latest > 0:
        chosen = sorted(reports, key=lambda r: r[0])[-args.latest:]
    out = os.path.abspath(args.out)
    failures = 0
    for name, size, _ in chosen:
        ok, note = fetch(ftp, folder + "reports/" + name, size, os.path.join(out, name))
        if ok:
            ok, sha, notes = check(os.path.join(out, name), index.get(name))
            note += "; " + "; ".join(notes) + "; sha256 " + sha
        failures += 0 if ok else 1
        print("%s %s: %s" % ("OK  " if ok else "FAIL", name, note))
    if args.logs:
        extra = [("logs/", e) for e in listing(ftp, folder + "logs/") if not e[2]]
        extra += [("", e) for e in listing(ftp, folder) if not e[2] and (e[0].endswith("-results.txt")
                                                                       or e[0].endswith("-journal.txt"))]
        for sub, (name, size, _) in extra:
            # logs change while V7 runs: a fresh copy per fetch, in a folder of its own
            local = os.path.join(out, "console-state", sub, name)
            if os.path.exists(local):
                os.rename(local, local + ".old")
            ok, note = fetch(ftp, folder + sub + name, size, local)
            failures += 0 if ok else 1
            print("%s %s%s: %s" % ("OK  " if ok else "FAIL", sub, name, note))
    ftp.quit()
    print("into %s; %d failure(s)" % (out, failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
