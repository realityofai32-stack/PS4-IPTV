#!/usr/bin/env bash
# 1.0.0: serves the README's demonstration source (mock_source.py, English names) to the console on the local
# network, so console screenshots show invented channels and openly licensed artwork, never a real provider.
# Usage: tests/ui-preview/console-demo.sh [PC address]   (default: this PC's first network address)
# Stop with Ctrl+C. Nothing is written to the console except the source you add there yourself.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"; repo="$(cd "$here/../.." && pwd)"
art="$repo/build/ui-preview/art"; port=18777
video="${PREVIEW_VIDEO:-$repo/build/v7-hwdec-player-1-media/01 Movie 1080p24 AAC.mp4}"
host="${1:-$(ip -4 -o addr show scope global | awk '$2 !~ /^(docker|br-|veth|virbr)/ {split($4, a, "/"); print a[1]; exit}')}"
[[ -n "$host" ]] || { echo "no network address found; give it as the first argument" >&2; exit 1; }
[[ -f "$art/CREDITS.txt" && -f "$video" ]] || { echo "missing $art or $video" >&2; exit 1; }
cat <<EOF
Demonstration source on http://$host:$port (Ctrl+C stops it). On the console, in V7 Player:
  Xtream Codes source:  server http://$host:$port   user name u   password p   name: Demo TV
  Stremio add-on:       http://$host:$port/a/manifest.json   (name: Open Films)
If the console cannot connect, allow TCP port $port in this PC's firewall.
EOF
export MOCK_HOST="$host" PREVIEW_DEMO_NAMES=en
exec python3 -I "$here/mock_source.py" "$port" "$art" "$video"
