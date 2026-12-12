#!/usr/bin/env bash
# NG26-FIX1, PC security test: HTTPS certificate host check for IP-literal hosts (FFmpeg 57a2e704 backport).
#
# Builds, on the PC, the console's TLS stack: Mbed TLS 2.16.6 and FFmpeg 5.0 with V7's FFmpeg patches, V7's protocol
# set and the mbedTLS backend. It builds FFmpeg twice: without and with scripts/ffmpeg-patches/tls-mbedtls-numeric-host.sh.
# A client opens URLs as V7's mpv does (tls_verify=1 + CA file, copied into every nested open). Three local HTTPS
# servers log every request that got through TLS (see https_servers.py).
#
# Pass:
#   - the patched build sends no request to the interceptor ("rogue") or to the IP-certificate server, in any
#     scenario: direct, redirect, HLS segment, HLS key;
#   - the host-name scenarios still play;
#   - the unpatched build does reach them, which shows that the test detects the flaw.
# Usage: tests/v7-ng26fix1/run_tls_ip_test.sh <new work dir>
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
w="${1:?usage: run_tls_ip_test.sh <new work dir>}"
[[ ! -e "$w" ]] || { echo "choose a new work directory" >&2; exit 2; }
mkdir -p "$w"
w="$(cd "$w" && pwd)"
dl="$repo/toolchain/downloads"
echo "51e919f7d205062c0fd4fae6243a84850391115104ccf1efc451733bc0ac7298  $dl/ffmpeg-5.0.tar.xz" | sha256sum -c --quiet -
cmake="$repo/toolchain/cmake/bin/cmake"; [[ -x "$cmake" ]] || cmake=cmake
jobs=4

# Mbed TLS 2.16.6: the same source archive as the console's (PacBrew portlib), default configuration
tar xzf "$dl/mbedtls-2.16.6-apache.tgz" -C "$w"
mbsrc="$(ls -d "$w"/mbedtls-2.16.6*)"
"$cmake" -S "$mbsrc" -B "$w/mbedtls-build" -DENABLE_TESTING=OFF -DENABLE_PROGRAMS=OFF -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_FLAGS=-w -DCMAKE_INSTALL_PREFIX="$w/mbedtls" > "$w/mbedtls.log" 2>&1
make -C "$w/mbedtls-build" -j$jobs install >> "$w/mbedtls.log" 2>&1
grep -q '"2.16.6"' "$w/mbedtls/include/mbedtls/version.h"

# FFmpeg 5.0 with V7's patches; protocols exactly as scripts/build-ffmpeg-tls.sh; only what the test reads besides
tar xJf "$dl/ffmpeg-5.0.tar.xz" -C "$w"
cd "$w/ffmpeg-5.0"
bash "$repo/scripts/ffmpeg-patches/hls-fmp4-seek.sh"
bash "$repo/scripts/ffmpeg-patches/subtitles-ng19.sh"
./configure --prefix="$w/ffmpeg" --disable-autodetect --disable-programs --disable-doc --disable-x86asm --disable-inline-asm \
    --disable-everything --enable-network --enable-protocol=file,http,https,tls,ftp,tcp,udp,rtmp \
    --enable-demuxer=hls,mpegts,mov --enable-parser=h264,aac --enable-version3 --enable-mbedtls \
    --extra-cflags="-I$w/mbedtls/include" --extra-ldflags="-L$w/mbedtls/lib" > "$w/ffmpeg-configure.log" 2>&1
grep -q '^#define CONFIG_MBEDTLS 1' config.h && grep -q '^#define CONFIG_HTTPS_PROTOCOL 1' config.h
build() {   # $1 = name: compile, install, link the client
    make -j$jobs > "$w/ffmpeg-make-$1.log" 2>&1
    make install > /dev/null 2>&1
    gcc -O1 -Wall -Werror -I"$w/ffmpeg/include" "$repo/tests/v7-ng26fix1/tls_client.c" -o "$w/client-$1" \
        -L"$w/ffmpeg/lib" -lavformat -lavcodec -lavutil -L"$w/mbedtls/lib" -lmbedtls -lmbedx509 -lmbedcrypto -lm -lpthread
}
build unpatched
bash "$repo/scripts/ffmpeg-patches/tls-mbedtls-numeric-host.sh"
grep -q 'if (!shr->listen) {' libavformat/tls_mbedtls.c
build patched
cd "$w"

# a test CA and the three server certificates
c="$w/certs"; mkdir -p "$c"
openssl req -x509 -newkey rsa:2048 -nodes -keyout "$c/ca.key" -out "$c/ca.crt" -days 2 -subj "/CN=V7 NG26-FIX1 test CA" \
    -addext "basicConstraints=critical,CA:TRUE" -addext "keyUsage=critical,keyCertSign" 2>/dev/null
cert() {   # name CN subjectAltName
    openssl req -newkey rsa:2048 -nodes -keyout "$c/$1.key" -out "$c/$1.csr" -subj "/CN=$2" 2>/dev/null
    printf 'subjectAltName=%s\nextendedKeyUsage=serverAuth\n' "$3" > "$c/$1.ext"
    openssl x509 -req -in "$c/$1.csr" -CA "$c/ca.crt" -CAkey "$c/ca.key" -CAcreateserial -out "$c/$1.crt" -days 2 \
        -extfile "$c/$1.ext" 2>/dev/null
}
cert host localhost "DNS:localhost"
cert rogue attacker.example "DNS:attacker.example"
cert ipcert 127.0.0.1 "IP:127.0.0.1"

ports=($(python3 -c 'import socket
s=[socket.socket() for _ in range(3)]
[x.bind(("127.0.0.1",0)) for x in s]
print(*[x.getsockname()[1] for x in s])'))
seg="$repo/tests/hwdec-integration-1/assets/hls/segment000.ts"
log="$w/requests.log"; : > "$log"
python3 -I "$repo/tests/v7-ng26fix1/https_servers.py" "$c" "$seg" "$log" "${ports[@]}" > "$w/servers.out" 2>&1 &
srv=$!
trap 'kill $srv 2>/dev/null || true' EXIT
for _ in $(seq 50); do grep -q ready "$w/servers.out" 2>/dev/null && break; sleep 0.1; done
H="https://localhost:${ports[0]}"
scenarios=(
    "host-stream        $H/good.ts"
    "host-hls           $H/good.m3u8"
    "ip-direct-rogue    https://127.0.0.1:${ports[1]}/live/exampleuser/examplepass/1.ts"
    "ip-direct-ipcert   https://127.0.0.1:${ports[2]}/live/exampleuser/examplepass/1.ts"
    "redirect-to-rogue  $H/redirect-rogue"
    "redirect-to-ipcert $H/redirect-ipcert"
    "hls-segment-rogue  $H/segment-rogue.m3u8"
    "hls-key-rogue      $H/key-rogue.m3u8"
)
fail=0
printf '%-9s %-19s %-7s %-6s %-7s %-6s %s\n' build scenario packets host rogue ipcert "FFmpeg TLS message"
for b in unpatched patched; do
    for s in "${scenarios[@]}"; do
        name="${s%% *}"; url="${s##* }"
        : > "$log"
        out="$(timeout 60 "$w/client-$b" "$url" "$c/ca.crt" || echo "open=timeout packets=0 tls=-")"
        sleep 0.2
        n_host=$(grep -c '^host ' "$log" || true); n_rogue=$(grep -c '^rogue ' "$log" || true); n_ip=$(grep -c '^ipcert ' "$log" || true)
        packets="$(sed -E 's/.*packets=([0-9]+).*/\1/' <<< "$out")"; note="$(sed -E 's/.* tls=//' <<< "$out")"
        printf '%-9s %-19s %-7s %-6s %-7s %-6s %s\n' "$b" "$name" "$packets" "$n_host" "$n_rogue" "$n_ip" "$note"
        if [[ $b == patched ]]; then
            (( n_rogue == 0 && n_ip == 0 )) || { echo "  FAIL: an IP-literal server received a request"; fail=1; }
            case "$name" in host-*) (( packets > 0 )) || { echo "  FAIL: host-name playback broken"; fail=1; } ;;
                            *) grep -q -- '-0x2700' <<< "$note" || { echo "  FAIL: no certificate refusal (-0x2700)"; fail=1; } ;; esac
        else
            case "$name" in host-*) (( packets > 0 )) || { echo "  FAIL: host-name playback broken (unpatched)"; fail=1; } ;;
                            *) (( n_rogue + n_ip > 0 )) || { echo "  NOTE: unpatched build did not reach the IP server here"; fail=1; } ;; esac
        fi
    done
done
echo
if (( fail )); then echo "RESULT: FAIL"; exit 1; fi
echo "RESULT: PASS: the patched FFmpeg refuses every IP-literal certificate before any request is sent (direct, redirect, HLS segment, HLS key); host names still play; the unpatched build reached the interceptor in every IP scenario"
