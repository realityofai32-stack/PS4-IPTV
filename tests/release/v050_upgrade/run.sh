#!/usr/bin/env bash
# 1.0.0 release audit: does V7 Player 1.0.0 keep everything V7 Player v0.5.0 (tag v0.5.0 = 615f598, the last public
# release, IPTV00002 like Lite) stored? Builds v0.5.0's own store code (from git, its host-test source list) into
# writer_v050, which writes a data folder with every value away from its default; builds this tree's store code
# (its host-test source list) into reader_current, which reads, checks, saves and checks again.
#   tests/release/v050_upgrade/run.sh <new work dir>
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
here="$repo/tests/release/v050_upgrade"
work="$(realpath -m "$1")"
[[ ! -e "$work" ]] || { echo "exists: $work" >&2; exit 2; }
mkdir -p "$work/v050" "$work/data"
git -C "$repo" archive 615f598 src scripts/test-host.sh tests/host/stb_impl.cpp | tar -x -C "$work/v050"
sources() {   # the "$s/....cpp" files a test-host.sh compiles, under the given src root
    /usr/bin/grep -o -E '"\$s/[a-z0-9_/]+\.cpp"' "$1" | tr -d '"' | sed "s|\\\$s/|$2/|" | sort -u
}
flags=(-std=c++17 -O1 -w -pthread -I "$repo/external/pplay-reference/libcross2d/include")
mapfile -t old < <(sources "$work/v050/scripts/test-host.sh" "$work/v050/src")
mapfile -t new < <(sources "$repo/scripts/test-host.sh" "$repo/src")
g++ "${flags[@]}" -I "$work/v050/src" -o "$work/writer_v050" "$here/writer_v050.cpp" "${old[@]}" "$work/v050/tests/host/stb_impl.cpp"
g++ "${flags[@]}" -I "$repo/src" -o "$work/reader_current" "$here/reader_current.cpp" "${new[@]}" "$repo/tests/host/stb_impl.cpp"
"$work/writer_v050" "$work/data/"
cp -r "$work/data" "$work/data-as-v050-wrote-it"
"$work/reader_current" "$work/data/"
