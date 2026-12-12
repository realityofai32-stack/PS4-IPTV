#!/usr/bin/env bash
# V7 Player 1.0.0: the publishable kits of one release, from scripts/build-v7-release.sh's output and
# scripts/make-source-bundle.sh's archive (docs/release-1.0.0/MAINTENANCE.md, PUBLISH.md):
#   github-release-<v>/    V7-Player-Lite-<v>.pkg, V7-Player-<v>-source.tar.xz, SHA256SUMS, RELEASE-NOTES.md (from
#                          docs/releases/v<v>.md, links made absolute for the release page). Never a Premium file.
#   patreon-premium-<v>/   V7-Player-Premium-<v>.zip (the package, SHA256SUMS, INSTALL.txt, LICENSE.txt, NOTICE.txt;
#                          Patreon accepts .zip but not .pkg) and its .sha256; zip-content/ the same files unpacked
# Nothing is uploaded. <new kits dir> must not exist.
# Usage: scripts/make-release-kits.sh <release dir> <source bundle dir> <new kits dir>
set -euo pipefail
export LC_ALL=C
[[ $# == 3 ]] || { echo "usage: $0 <release dir> <source bundle dir> <new kits dir>" >&2; exit 2; }
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
rel="$(realpath "$1")"; src="$(realpath "$2")"; out="$(realpath -m "$3")"
[[ ! -e "$out" ]] || { echo "the kits directory exists already: $out" >&2; exit 2; }
version="$(sed -n 's/^set(APP_VERSION "\([0-9.]*\)")$/\1/p' "$repo/CMakeLists.txt")"
lite="$rel/packages/V7-Player-Lite-$version.pkg"
premium="$rel/packages/V7-Player-Premium-$version.pkg"
archive="$src/V7-Player-$version-source.tar.xz"
notes="$repo/docs/releases/v$version.md"
for f in "$lite" "$premium" "$archive" "$notes"; do [[ -f "$f" ]] || { echo "missing: $f" >&2; exit 2; }; done
(cd "$rel/packages" && sha256sum -c --quiet SHA256SUMS.txt)
(cd "$src" && sha256sum -c --quiet "V7-Player-$version-source.tar.xz.sha256")
epoch="$(cat "$rel/build-epoch.txt")"

gh="$out/github-release-$version"
mkdir -p "$gh"
cp "$lite" "$archive" "$gh/"
(cd "$gh" && sha256sum "V7-Player-Lite-$version.pkg" "V7-Player-$version-source.tar.xz" > SHA256SUMS)
python3 -I - "$notes" "$gh/RELEASE-NOTES.md" <<'PY'
import re, sys
base = 'https://github.com/realityofai32-stack/PS4-IPTV/blob/main/'
text = open(sys.argv[1]).read()
# relative links of docs/releases/ (../x, ../../x) become absolute: the release page has no folder of its own
text = re.sub(r'\]\((\.\./)+([^)#]+)(#[^)]*)?\)', lambda m: '](' + base + 'docs/' * (m.group(0).count('../') == 1)
              + m.group(2) + (m.group(3) or '') + ')', text)
text = re.sub(r'`(docs/[^`]+\.md)`', lambda m: '[' + m.group(1) + '](' + base + m.group(1) + ')', text)
open(sys.argv[2], 'w').write(text)
PY
! grep -q 'Premium.*\.pkg\|\.zip' <(ls "$gh") || { echo "a Premium file is in the GitHub kit" >&2; exit 1; }

pt="$out/patreon-premium-$version"
z="$pt/zip-content"
mkdir -p "$z"
cp "$premium" "$z/"
(cd "$z" && sha256sum "V7-Player-Premium-$version.pkg" > SHA256SUMS)
sed "s/@VERSION@/$version/g" "$repo/scripts/release-kit/INSTALL-Premium.txt" > "$z/INSTALL.txt"
cp "$repo/LICENSE" "$z/LICENSE.txt"
cp "$repo/NOTICE" "$z/NOTICE.txt"
# the same bytes for the same files: fixed times and order, no extra attributes
touch -d "@$epoch" "$z"/*
(cd "$z" && zip -q -X -D "$pt/V7-Player-Premium-$version.zip" V7-Player-Premium-$version.pkg SHA256SUMS INSTALL.txt \
    LICENSE.txt NOTICE.txt)
(cd "$pt" && sha256sum "V7-Player-Premium-$version.zip" > "V7-Player-Premium-$version.zip.sha256")
mkdir "$out/zip-check"
(cd "$out/zip-check" && unzip -q "$pt/V7-Player-Premium-$version.zip" && sha256sum -c --quiet SHA256SUMS \
    && cmp LICENSE.txt "$repo/LICENSE" && cmp NOTICE.txt "$repo/NOTICE")
rm -r "${out:?}/zip-check"
printf 'GitHub kit:  %s\n' "$gh"; (cd "$gh" && cat SHA256SUMS)
printf 'Patreon kit: %s\n' "$pt"; cat "$pt/V7-Player-Premium-$version.zip.sha256"; cat "$z/SHA256SUMS"
