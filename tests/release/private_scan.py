#!/usr/bin/env python3
"""Pre-publication private-value scan for V7 Player 1.0.0. It never prints a private value.

The private values come from the git-ignored local files, read the same way as scripts/scan-git-history.py:
  config/test_streams.txt       KEY=<authenticated URL> lines (the URL, its host, user name and password)
  config/forbidden_strings.txt  one value per line (hosts, user names, passwords, profile names, MAC, ...)
Values shorter than 4 characters are skipped (too many accidental matches).

Every value is searched as raw bytes in four forms: as written, ignoring letter case, URL-encoded and UTF-16LE.
Findings name the value only by its label ("forbidden string #3", "TV url") and the place it was found.

Targets (all of them unless --only is given):
  history   every object of the local repository, all refs, reflog and unreachable objects
            (scripts/scan-git-history.py, which also applies its credential-URL patterns)
  commit    every file a 1.0.0 commit would add or change: tracked and untracked files that .gitignore does not
            exclude, read from the working tree
  package   the Lite package: the raw .pkg and every file PkgTool extracts from it
  archive   every member of the source archive (V7-Player-1.0.0-source.tar.xz), read from the archive itself
  assets    every other file in the release asset folder (release notes, SHA256SUMS)

Usage: python3 tests/release/private_scan.py --assets <release asset folder> [--only history,commit,...]
Exit code: 0 clean, 1 findings, 2 no private values configured (nothing to compare against), 3 a target is missing.
"""
import argparse
import importlib.util
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.parse

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))


def load_secrets(config_root):
    spec = importlib.util.spec_from_file_location('scan_git_history', os.path.join(REPO, 'scripts', 'scan-git-history.py'))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod.load_secrets(config_root)


def forms(value):
    text = value.decode('utf-8', 'replace')
    out = {value, urllib.parse.quote(text, safe='').encode(), text.encode('utf-16-le')}
    return [f for f in out if len(f) >= 4]


class Scanner:
    def __init__(self, secrets):
        self.needles = [(label, f, f.lower()) for label, v in secrets.items() for f in forms(v)]
        self.findings = []
        self.items = 0

    def scan(self, where, data):
        self.items += 1
        low = data.lower()
        hit = sorted({label for label, exact, lowered in self.needles if exact in data or lowered in low})
        for label in hit:
            self.findings.append((where, label))


def commit_files():
    def ls(*a):
        out = subprocess.run(['git', '-C', REPO, 'ls-files', '-z', *a], capture_output=True, check=True).stdout
        return set(out.decode('utf-8', 'surrogateescape').split('\0')) - {''}
    return sorted((ls() - ls('--deleted')) | ls('--others', '--exclude-standard'))


def pkgtool(*args):
    tc = os.path.join(REPO, 'toolchain')
    env = dict(os.environ, LD_LIBRARY_PATH=os.path.join(tc, 'openssl-1.1.1', 'lib'), DOTNET_ROLL_FORWARD='Major',
               DOTNET_SYSTEM_GLOBALIZATION_INVARIANT='1')
    return subprocess.run([os.path.join(tc, 'host-bin', 'PkgTool.Core'), *args], env=env, capture_output=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--assets', required=True, help='release asset folder (the .pkg, the source archive, notes, sums)')
    ap.add_argument('--only', default='history,commit,package,archive,assets')
    ap.add_argument('--config-root', default=REPO,
                    help='folder holding config/ (default: this repository). For self-tests only: the history '
                         'target always uses the repository\'s own config/')
    a = ap.parse_args()
    targets = a.only.split(',')
    secrets = load_secrets(os.path.abspath(a.config_root))
    kinds = {}
    for label in secrets:
        kind = 'forbidden_strings.txt' if label.startswith('forbidden string') else 'test_streams.txt'
        kinds[kind] = kinds.get(kind, 0) + 1
    if not secrets:
        print('NO PRIVATE VALUES: config/forbidden_strings.txt and config/test_streams.txt are missing or empty.')
        print('Nothing was compared. Fill in config/forbidden_strings.txt (see docs/release-1.0.0/PUBLISH.md) and rerun.')
        return 2
    print('private values loaded: %d (%s); each searched in 4 forms' %
          (len(secrets), ', '.join('%s %d' % kv for kv in sorted(kinds.items()))))
    sc = Scanner(secrets)
    rc_missing = False
    assets = os.path.abspath(a.assets)
    pkgs = sorted(f for f in os.listdir(assets) if f.endswith('.pkg')) if os.path.isdir(assets) else []
    archives = sorted(f for f in os.listdir(assets) if f.endswith('-source.tar.xz')) if os.path.isdir(assets) else []

    if 'history' in targets:
        r = subprocess.run([sys.executable, '-I', os.path.join(REPO, 'scripts', 'scan-git-history.py'), REPO],
                           capture_output=True, text=True)
        tail = [l for l in r.stdout.splitlines() if l.strip()][-1:] or ['(no output)']
        print('history: exit %d: %s' % (r.returncode, tail[0]))
        if r.returncode == 1:
            for line in r.stdout.splitlines():
                print('  ' + line)
            sc.findings.append(('git history (see above)', 'scan-git-history'))
        elif r.returncode not in (0, 2):
            print(r.stderr[-2000:])
            rc_missing = True

    if 'commit' in targets:
        n0 = sc.items
        for f in commit_files():
            p = os.path.join(REPO, f)
            if os.path.isfile(p) and not os.path.islink(p):
                with open(p, 'rb') as fh:
                    sc.scan('commit: ' + f, fh.read())
                sc.scan('commit: file name ' + f, f.encode('utf-8', 'surrogateescape'))
        print('commit: %d files' % ((sc.items - n0) // 2))

    if 'package' in targets:
        if not pkgs:
            print('package: MISSING: no .pkg in %s' % assets)
            rc_missing = True
        for name in pkgs:
            path = os.path.join(assets, name)
            with open(path, 'rb') as fh:
                sc.scan('package: %s (raw)' % name, fh.read())
            with tempfile.TemporaryDirectory(prefix='v7-private-scan-') as tmp:
                # PkgTool maps the package writable: extract from a private copy (release files are read-only)
                work = os.path.join(tmp, 'package.pkg')
                shutil.copyfile(path, work)
                x = os.path.join(tmp, 'out')
                os.mkdir(x)
                r = pkgtool('pkg_extract', '--passcode', '0' * 32, work, x)
                count = 0
                for root, _, files in os.walk(x):
                    for f in files:
                        with open(os.path.join(root, f), 'rb') as fh:
                            sc.scan('package: %s: %s' % (name, os.path.relpath(os.path.join(root, f), x)), fh.read())
                        count += 1
                print('package: %s: raw + %d extracted files (PkgTool exit %d)' % (name, count, r.returncode))
                if r.returncode != 0 or count == 0:
                    rc_missing = True

    if 'archive' in targets:
        if not archives:
            print('archive: MISSING: no *-source.tar.xz in %s' % assets)
            rc_missing = True
        for name in archives:
            count = 0
            with tarfile.open(os.path.join(assets, name), 'r:xz') as t:
                for m in t:
                    sc.scan('archive: %s: file name' % m.name, m.name.encode('utf-8', 'surrogateescape'))
                    if m.isfile():
                        sc.scan('archive: %s' % m.name, t.extractfile(m).read())
                        count += 1
            print('archive: %s: %d files' % (name, count))

    if 'assets' in targets and os.path.isdir(assets):
        others = [f for f in sorted(os.listdir(assets)) if f not in pkgs and f not in archives
                  and os.path.isfile(os.path.join(assets, f))]
        for f in others:
            with open(os.path.join(assets, f), 'rb') as fh:
                sc.scan('assets: ' + f, fh.read())
            sc.scan('assets: file name ' + f, f.encode())
        print('assets: %d other files: %s' % (len(others), ', '.join(others)))

    print()
    if sc.findings:
        print('FINDINGS (%d): value labels only, never the values' % len(sc.findings))
        for where, label in sc.findings:
            print('  %-28s %s' % (label, where))
        return 1
    if rc_missing:
        print('INCOMPLETE: a target could not be scanned (see above)')
        return 3
    print('CLEAN: none of the %d private values was found in %s' % (len(secrets), ', '.join(targets)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
