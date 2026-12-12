#!/usr/bin/env bash
# Development headers for the PC preview, extracted into toolchain/host-ui (nothing is installed on the system).
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
mkdir -p "$repo/toolchain/host-ui/debs" "$repo/toolchain/host-ui/root"
cd "$repo/toolchain/host-ui/debs"
apt-get download libsdl2-dev libgles-dev libegl-dev libgl-dev libfreetype-dev libfribidi-dev libcurl4-openssl-dev \
  libmpv-dev libavformat-dev libavcodec-dev libavutil-dev libswresample-dev libavfilter-dev libswscale-dev \
  zlib1g-dev libglm-dev libpng-dev libx11-dev libglvnd-core-dev x11proto-dev
for d in *.deb; do dpkg-deb -x "$d" ../root; done
