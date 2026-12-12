#!/usr/bin/env python3
"""Fingerprint the inputs to the two recovery packages."""

import hashlib
import json
from pathlib import Path
import subprocess
import sys

REPO = Path(__file__).resolve().parents[2]
TC = REPO / "toolchain"
SDK = TC / "pacbrew/opt/pacbrew/ps4/openorbis"
PPLAY = REPO / "external/pplay-reference"


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def manifest(ffmpeg, generation="NG3F"):
    roots = [REPO / p for p in (
        "CMakeLists.txt", "LICENSE", "NOTICE", "src", "cmake", "assets/icon0.png", "assets/pic1.png",
        "assets/icon0-premium.png", "docs/SOURCE.txt",
        "third_party/inter", "third_party/fonts-fallback", "third_party/fonts-subtitles", "third_party/cacert",
        "third_party/qrcodegen",   # NG27-FIX1: the Stremio sign-in QR code
        "third_party/libwebp",     # NG28: WebP posters (libwebp 1.6.0's decoder)
        "third_party/stb",         # 1.0.0: stb_image v2.34 for the posters (in place of libcross2d's v2.23)
        "tests/gpu-lab", "tests/v7-ng3-recovery/CONSOLE.txt", "tests/v7-ng3-recovery/build_inputs.py",
        "tests/v7-ng3-recovery/verify_package.py", "scripts/build-v7-ng3-recovery.sh",
        "tests/v7-ng4/CONSOLE.txt",
        "tests/v7-ng5/CONSOLE.txt",
        "tests/v7-ng6/CONSOLE.txt", "tests/v7-ng6/verify_guard.py",
        "scripts/build-gpu-lab.sh", "scripts/build-ffmpeg-tls.sh", "scripts/ffmpeg-filters", "scripts/ffmpeg-hwdec",
        "scripts/ffmpeg-patches", "scripts/mpv-ps4",
        "build/v7-hwdec-player-1-media",
        # NG27: the BitTorrent engine (libtorrent 2.0.16 + Boost 1.86 headers, built by scripts/build-libtorrent.sh)
        "scripts/build-libtorrent.sh", "scripts/libtorrent-ps4", "toolchain/libtorrent-ps4",
        "toolchain/downloads/libtorrent-rasterbar-2.0.16.tar.gz", "toolchain/downloads/boost-1.86.0-b2-nodocs.tar.xz",
        # 1.0.0: FreeType / FriBidi / libass with security fixes (scripts/build-media-libs-patched.sh)
        "scripts/build-media-libs-patched.sh", "scripts/media-libs-patches", "toolchain/media-libs-ps4/prefix/lib",
    )]
    roots += [PPLAY / p for p in ("libcross2d", "cmake", "data/ps4/romfs/sce_module", "data/ps4/romfs/sce_sys/about",
                                  "src/media_info.cpp", "src/media_info.h", "src/utility.cpp", "src/utility.h")]
    roots += [SDK / "link.x", *SDK.glob("*.cmake"), *SDK.glob("lib/*.o"), SDK / "cmake", TC / "host-bin",
              TC / "llvm-12.0.1/bin/clang", TC / "llvm-12.0.1/bin/ld.lld", TC / "ninja/ninja", TC / "cmake/bin/cmake",
              TC / "downloads/ffmpeg-5.0.tar.xz", TC / "downloads/libmpv-0.34.1.tar.gz", ffmpeg / ".build-ok", ffmpeg / "include", ffmpeg / "lib"]
    roots += [SDK / "usr/lib" / f"lib{name}.a" for name in
              ("mpv", "ass", "bz2", "freetype", "fribidi", "opus", "png", "curl", "mbedtls", "mbedcrypto", "mbedx509",
               "z", "SDL2")]
    files = {p for root in roots if root.exists()
             for p in ([root] if root.is_file() else root.rglob("*"))
             if p.is_file() and ".git" not in p.parts and "__pycache__" not in p.parts}
    if not (ffmpeg / "lib/libavformat.a").is_file():
        raise SystemExit("FFmpeg prefix is incomplete")
    def name(path):
        if path.is_relative_to(ffmpeg):
            return "ffmpeg/" + path.relative_to(ffmpeg).as_posix()
        return path.relative_to(REPO).as_posix()
    player_version, gpu_version = {"NG3F": ("0.5.3", "01.02"), "NG4": ("0.5.4", "01.03"),
                                   "NG5": ("0.5.5", "01.04"), "NG6": ("0.5.6", None),
                                   "NG7": ("0.5.7", None), "NG8": ("0.5.8", None),
                                   "NG9": ("0.5.9", None), "NG10": ("0.6.2", None),
                                   "NG11": ("0.6.3", None), "NG12": ("0.6.4", None), "NG13": ("0.6.5", None),
                                   "NG13FIX1": ("0.6.7", None), "NG13FIX2": ("0.6.8", None), "NG13FIX3": ("0.6.9", None), "NG14FIX3": ("0.7.0", None), "NG15": ("0.7.1", None), "NG16": ("0.7.2", None), "NG16FIX1": ("0.7.3", None), "NG17": ("0.7.4", None), "NG17FIX1": ("0.7.5", None), "NG17FIX2": ("0.7.6", None), "NG17FIX3": ("0.7.7", None), "NG17FIX4": ("0.7.8", None), "NG18": ("0.7.9", None), "NG18FIX1": ("0.8.0", None), "NG18FIX2": ("0.8.1", None), "NG18FIX3": ("0.8.2", None), "NG18FIX4": ("0.8.3", None), "NG18FIX5": ("0.8.4", None), "NG19": ("0.8.5", None), "NG19FIX1": ("0.8.6", None), "NG20": ("0.8.7", None), "NG20FIX1": ("0.8.8", None), "NG20FIX2": ("0.8.9", None), "NG21": ("0.9.0", None), "NG22": ("0.9.1", None), "NG23": ("0.9.2", None), "NG24": ("0.9.3", None), "NG25": ("0.9.4", None), "NG26": ("0.9.5", None), "NG26FIX1": ("0.9.6", None), "NG26FIX2": ("0.9.7", None), "NG27": ("0.9.8", None), "NG27FIX1": ("0.9.9", None), "NG28": ("0.9.9", None), "NG28FIX1": ("0.9.9", None), "NG28FIX1A": ("0.9.9", None), "NG28FIX1B": ("0.9.9", None), "NG28FIX1S": ("0.9.9", None), "NG28FIX1R": ("0.9.9", None), "NG28FIX1K": ("0.9.9", None), "NG28FIX1K2": ("0.9.9", None), "NG28FIX1K3": ("0.9.9", None)}[generation]
    return {
        "git_head": subprocess.check_output(["git", "-C", REPO, "rev-parse", "HEAD"], text=True).strip(),
        "player": {"version": player_version, "build": "Release",
                   "hwdec": True, "validated": True, "console_test": True},
        "gpu": {"version": gpu_version, "build": "Release",
                "mode": "headless compute, transfer and isolated audio diagnostic" if generation != "NG3F"
                else "headless compute and video diagnostic"} if gpu_version else
               {"version": None, "mode": "not packaged: the player's console test has the GPU stages"},
        "inputs_sha256": {name(p): sha256(p) for p in sorted(files)},
    }


if __name__ == "__main__":
    print(json.dumps(manifest(Path(sys.argv[1]).resolve(), sys.argv[2] if len(sys.argv) > 2 else "NG3F"),
                     sort_keys=True, indent=2))
