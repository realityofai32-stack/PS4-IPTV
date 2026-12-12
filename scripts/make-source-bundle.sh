#!/usr/bin/env bash
# NG25: the Corresponding Source of a V7 Player release (GPL-3.0 section 1 and 6), one archive published next to the
# packages (docs/SOURCE.txt, docs/ng25/LICENSING.md):
#   v7-player/          this repository's working tree as built (tracked and new files; git-ignored build output,
#                       toolchains and downloads left out), with BUILD-STATE.txt (commit, changed files). 1.0.0
#                       audit: only the top-level entries in SOURCE_TOP below; anything else at the top (console
#                       reports in validation-input/, test leftovers, design mock-ups) is not source and is left out,
#                       listed in <output>/left-out.txt
#   pplay/              pPlay at the commit V7 builds against (external/pplay-reference: libcross2d and libconfig in it)
#   third-party/        the source archives of every library linked into the packages
#                       (scripts/source-bundle/third-party-sources.txt, each checked by SHA-256)
#   recipes/            PacBrew's build recipes (PKGBUILDs and patches) at the pinned commits (with --fetch)
#   MANIFEST.txt        every file's SHA-256
# Usage: scripts/make-source-bundle.sh <new output directory> [--fetch]
#   SOURCE_BUNDLE_CACHE=<dir>  another folder to take archives from (only when their SHA-256 matches)
#   SOURCE_BUNDLE_RECIPES=<dir>  NG26: an earlier bundle's recipes/ (the archives named for the pinned commits, each
#                                checked with unzip -t) instead of downloading them
#   --fetch  download what toolchain/downloads does not hold (public upstream archives, checked by SHA-256) and the
#            recipes; without it the bundle is made from local files only and lists what is missing (then it is
#            not complete and the script exits 3)
# Nothing is overwritten or deleted: the output directory must not exist.
set -euo pipefail
export LC_ALL=C
[[ $# == 1 || ( $# == 2 && "$2" == --fetch ) ]] || { echo "usage: $0 <new output directory> [--fetch]" >&2; exit 2; }
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
out="$(realpath -m "$1")"
fetch="${2:-}"
[[ ! -e "$out" ]] || { echo "the output directory exists already: $out" >&2; exit 2; }
version="$(sed -n 's/^set(APP_VERSION "\([0-9.]*\)")$/\1/p' "$repo/CMakeLists.txt")"
[[ -n "$version" ]] || { echo "APP_VERSION not found" >&2; exit 1; }
name="V7-Player-$version-source"
root="$out/$name"
mkdir -p "$root/v7-player" "$root/pplay" "$root/third-party" "$root/recipes"

# 1. this repository: what git tracks or would track (deleted files left out), never ignored files, and of those only
#    the source's own top-level entries (a new top-level folder must be added here on purpose)
SOURCE_TOP=".github .gitattributes .gitignore CMakeLists.txt CONTRIBUTING.md LICENSE NOTICE README.md SECURITY.md
            assets cmake config docs scripts src tests third_party"
(cd "$repo" && git ls-files -z --cached --others --exclude-standard) > "$out/files.z"
python3 -I - "$repo" "$out/files.z" "$root/v7-player" "$SOURCE_TOP" "$out/left-out.txt" <<'PY'
import os, re, shutil, sys
repo, listing, dest, top, left_out = sys.argv[1:6]
top = set(top.split())
every = sorted({n for n in open(listing, 'rb').read().decode().split('\0') if n})
names = [n for n in every if n.split('/', 1)[0] in top]
left = [n for n in every if n.split('/', 1)[0] not in top]
with open(left_out, 'w') as f:
    f.write(''.join(n + '\n' for n in left))
if left:
    print(f'not source, left out: {len(left)} files under ' + ', '.join(sorted({n.split("/", 1)[0] for n in left})))
secret = re.compile(r'(^|/)(\.env[^/]*|[^/]*\.(key|p12|pfx|keystore)|id_(rsa|ed25519)[^/]*|credentials[^/]*|'
                    r'\.claude/settings\.local\.json)$', re.I)
flagged = [n for n in names if secret.search(n)]
if flagged:
    sys.exit('refusing: files that may hold secrets: ' + ', '.join(flagged))
# the private values the repository's leak scanner knows (config/test_streams.txt, config/forbidden_strings.txt:
# git-ignored, never copied): no bundled file may contain one; the value itself is never printed
import importlib.util
spec = importlib.util.spec_from_file_location('scan', os.path.join(repo, 'scripts', 'scan-git-history.py'))
scan = importlib.util.module_from_spec(spec)
spec.loader.exec_module(scan)
secrets = scan.load_secrets(repo)
if not secrets:
    print('note: no config/test_streams.txt or config/forbidden_strings.txt here: private values not checked')
copied = 0
for n in names:
    src = os.path.join(repo, n)
    if os.path.islink(src) or not os.path.isfile(src):
        continue   # deleted in the working tree, or a link
    target = os.path.join(dest, n)
    os.makedirs(os.path.dirname(target), exist_ok=True)
    if secrets:
        data = open(src, 'rb').read()
        hit = [k for k, v in secrets.items() if v in data]
        if hit:
            sys.exit(f'refusing: {n} contains a private value ({hit[0]})')
    shutil.copy2(src, target)
    copied += 1
print(f'v7-player: {copied} files')
PY
{
    echo "V7 Player $version source, made $(date -u +%Y-%m-%dT%H:%MZ)"
    echo "commit $(git -C "$repo" rev-parse HEAD) on $(git -C "$repo" rev-parse --abbrev-ref HEAD)"
    echo "working tree changes against that commit (included as they are):"
    git -C "$repo" status --porcelain --untracked-files=all | python3 -I -c '
import sys
top = set(sys.argv[1].split())
for line in sys.stdin:
    path = line[3:].rstrip("\n").split(" -> ")[-1].strip("\"")
    if path.split("/", 1)[0] in top:
        sys.stdout.write("  " + line)' "$SOURCE_TOP"
} > "$root/v7-player/BUILD-STATE.txt"

# 2. pPlay at the commit V7 uses
pplay="$repo/external/pplay-reference"
commit="$(git -C "$pplay" rev-parse HEAD)"
git -C "$pplay" archive --format=tar --prefix="pplay-$commit/" HEAD | tar -x -C "$root/pplay"
git -C "$pplay" status --porcelain | sed 's/^/  /' > "$root/pplay/LOCAL-CHANGES.txt"
echo "pplay: $commit"

# 3. third-party source archives
missing=()
while IFS='|' read -r lib file sha url; do
    lib="$(echo $lib)"; file="$(echo $file)"; sha="$(echo $sha)"; url="$(echo $url)"
    [[ -z "$lib" || "$lib" == \#* ]] && continue
    local_copy="$repo/toolchain/downloads/$file"
    if [[ -n "${SOURCE_BUNDLE_CACHE:-}" && -f "$SOURCE_BUNDLE_CACHE/$file" ]] && ! [[ -f "$local_copy" ]]; then
        local_copy="$SOURCE_BUNDLE_CACHE/$file"   # e.g. an earlier bundle's third-party/ (checked like any other)
    fi
    if [[ -f "$local_copy" ]] && echo "$sha  $local_copy" | sha256sum -c --quiet - 2>/dev/null; then
        cp "$local_copy" "$root/third-party/$file"
    elif [[ "$fetch" == --fetch ]]; then
        got=0
        for u in $url; do   # the first address that gives the archive with this SHA-256
            if curl -fsSL --connect-timeout 30 --max-time 900 --retry 2 -A "source-bundle" -o "$root/third-party/$file.part" "$u" \
                    && echo "$sha  $root/third-party/$file.part" | sha256sum -c --quiet - 2>/dev/null; then
                mv "$root/third-party/$file.part" "$root/third-party/$file"
                got=1
                break
            fi
            echo "not from $u: trying the next address" >&2
        done
        ((got)) || { echo "no address gave $file with SHA-256 $sha" >&2; exit 1; }
    else
        missing+=("$lib (${url%% *})")
        continue
    fi
    echo "third-party: $lib"
done < "$repo/scripts/source-bundle/third-party-sources.txt"
cp "$repo/scripts/source-bundle/third-party-sources.txt" "$root/third-party/SOURCES.txt"

# 4. PacBrew's recipes at the pinned commits
recipes_ok=0
if [[ -n "${SOURCE_BUNDLE_RECIPES:-}" ]]; then
    recipes_ok=1
    for recipe in ps4-openorbis-portlibs-d6a523a5a4a7b86846d91134d40a34357721a273.zip \
                  ps4-openorbis-16f27e38760ea21eaf1187d0edbf4342c4a44021.zip; do
        if [[ -f "$SOURCE_BUNDLE_RECIPES/$recipe" ]] && unzip -tq "$SOURCE_BUNDLE_RECIPES/$recipe" > /dev/null; then
            cp "$SOURCE_BUNDLE_RECIPES/$recipe" "$root/recipes/$recipe"
            echo "recipes: $recipe (from $SOURCE_BUNDLE_RECIPES)"
        else
            recipes_ok=0
        fi
    done
fi
if [[ "$recipes_ok" == 1 ]]; then
    :
elif [[ "$fetch" == --fetch ]]; then
    for pair in "ps4-openorbis-portlibs d6a523a5a4a7b86846d91134d40a34357721a273" \
                "ps4-openorbis 16f27e38760ea21eaf1187d0edbf4342c4a44021"; do
        set -- $pair
        curl -fsSL --max-time 300 --retry 2 -A "source-bundle" -o "$root/recipes/$1-$2.zip" \
            "https://github.com/PacBrew/$1/archive/$2.zip"
        echo "recipes: $1 $2"
    done
else
    missing+=("PacBrew recipes (https://github.com/PacBrew/ps4-openorbis-portlibs d6a523a5, https://github.com/PacBrew/ps4-openorbis 16f27e38)")
fi

cat > "$root/README.txt" <<EOF
V7 Player $version - Corresponding Source (both editions, Lite and Premium, are built from it)

v7-player/     the program, its build scripts, its patches to mpv, FFmpeg and libtorrent, and its tests
               (build: v7-player/docs/ng25/BUILDING.md; the editions: v7-player/docs/ng25/EDITIONS.md)
pplay/         pPlay $commit: libcross2d (with libconfig) and the playback base V7 builds on
third-party/   the exact source archives of the linked libraries (SOURCES.txt: where each comes from, its SHA-256)
recipes/       PacBrew's recipes that built the PS4 libraries (PKGBUILDs and their patches)
MANIFEST.txt   the SHA-256 of every file here
Licences: v7-player/LICENSE (GPL-3.0-or-later) and v7-player/NOTICE.
EOF
if ((${#missing[@]})); then
    printf 'NOT COMPLETE: missing (run again with --fetch):\n' > "$root/MISSING.txt"
    printf '  %s\n' "${missing[@]}" >> "$root/MISSING.txt"
fi
(cd "$root" && find . -type f ! -name MANIFEST.txt -print0 | sort -z | xargs -0 sha256sum > MANIFEST.txt)
tar -C "$out" --sort=name --owner=0 --group=0 --numeric-owner -cJf "$out/$name.tar.xz" "$name"
(cd "$out" && sha256sum "$name.tar.xz" > "$name.tar.xz.sha256")
printf '%s (%s)\n' "$out/$name.tar.xz" "$(du -h "$out/$name.tar.xz" | cut -f1)"
if ((${#missing[@]})); then
    cat "$root/MISSING.txt" >&2
    exit 3
fi
