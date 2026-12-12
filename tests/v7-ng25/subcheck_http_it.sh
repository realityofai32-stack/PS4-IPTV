#!/usr/bin/env bash
# NG25, PC: builds and runs tests/v7-ng25/subcheck_http_it.cpp against tests/v7-ng25/serve_films.py (loopback only),
# with the app's HTTP client and the system's libcurl.so.4 (headers from the PacBrew sysroot, as
# scripts/test-download-integration.sh). The films: NG24's layouts (tests/v7-ng24/mkv_layouts.py), or a folder given.
#   tests/v7-ng25/subcheck_http_it.sh [<layouts folder>]
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
layouts="$(realpath "${1:-$repo/build/v7-ng24-work/layouts}")"
out="$repo/build/host-tests-linux"
inc="$out/curl-include"
mkdir -p "$out/tmp" "$inc"
ln -sfn "$repo/toolchain/pacbrew/opt/pacbrew/ps4/openorbis/usr/include/curl" "$inc/curl"
# zlib 1.3.1 headers of the same sysroot and the system's libz.so.1: the scan's zlib branch (ContentCompression 0), as
# on the console
zinc="$out/zlib-include"
mkdir -p "$zinc"
ln -sfn "$repo/toolchain/pacbrew/opt/pacbrew/ps4/openorbis/usr/include/zlib.h" "$zinc/zlib.h"
ln -sfn "$repo/toolchain/pacbrew/opt/pacbrew/ps4/openorbis/usr/include/zconf.h" "$zinc/zconf.h"
libz="$(ls /usr/lib/x86_64-linux-gnu/libz.so.1 /usr/lib64/libz.so.1 /usr/lib/libz.so.1 2>/dev/null | head -1 || true)"
[[ -n "$libz" ]] || { echo "libz.so.1 not found" >&2; exit 1; }
libcurl="$(ls /usr/lib/x86_64-linux-gnu/libcurl.so.4 /usr/lib64/libcurl.so.4 /usr/lib/libcurl.so.4 2>/dev/null | head -1 || true)"
[[ -n "$libcurl" ]] || { echo "libcurl.so.4 not found" >&2; exit 1; }
s="$repo/src"
"${CXX:-g++}" -std=c++17 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-missing-field-initializers -pthread \
    -I "$s" -I "$inc" -I "$zinc" -o "$out/subcheck_http_it" "$repo/tests/v7-ng25/subcheck_http_it.cpp" \
    "$s/app/subtitle_check_service.cpp" "$s/player/subtitle_check.cpp" "$s/media/mkv_subscan.cpp" \
    "$s/network/netguard.cpp" "$s/network/http.cpp" "$s/network/http_policy.cpp" "$s/network/jobs.cpp" \
    "$s/player/tracks.cpp" "$s/platform/fs.cpp" "$s/platform/log.cpp" "$s/platform/redact.cpp" "$s/platform/clock.cpp" \
    "$s/core/json.cpp" "$s/core/utf8.cpp" "$s/i18n/i18n.cpp" "$s/i18n/strings_en.cpp" "$s/i18n/strings_tr.cpp" \
    "$libcurl" "$libz"
portfile="$(mktemp "$out/tmp/films-port.XXXXXX")"
: > "$portfile"
python3 -I "$repo/tests/v7-ng25/serve_films.py" "$layouts" "$portfile" &
server=$!
trap 'kill "$server" 2>/dev/null || true; rm -f -- "$portfile"' EXIT
for _ in $(seq 50); do [[ -s "$portfile" ]] && break; sleep 0.1; done
[[ -s "$portfile" ]] || { echo "film server did not start" >&2; exit 1; }
PS4IPTV_TEST_TMP="$out/tmp" "$out/subcheck_http_it" "$layouts" "$(cat "$portfile")"
