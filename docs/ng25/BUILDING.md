# Building V7 Player 1.0.0 (Lite and Premium) from source

The source can be this repository or `v7-player/` of the source archive.

## 1. The toolchain

Everything lives under `toolchain/`, which git ignores. On Windows, `scripts/setup-toolchain.ps1` downloads and
checks every part. On Linux, the same parts are unpacked there by hand. These are the versions the releases were
built with (`toolchain/downloads/`):

- **Compilers and build tools:**
  - LLVM/Clang 12.0.1 (`clang-llvm-12.0.1-linux.tar.xz`);
  - CMake 3.31.12;
  - Ninja 1.13.2.
- **The OpenOrbis toolchain:** v0.5.3 for LLVM 12, with create-fself 1.2 and create-gp4 bf8e66e.
- **PacBrew's PS4 packages:** headers, musl, libcxx, SDL2, FFmpeg, libmpv, libass, FreeType, FriBidi, libcurl,
  Mbed TLS, zlib, bzip2, libpng, Opus, libsamplerate, libconfig and their vars. The exact releases are in
  `scripts/source-bundle/third-party-sources.txt`. They are unpacked into `toolchain/pacbrew/`.
- **PkgTool.Core** (`toolchain/host-bin/`): it needs OpenSSL **1.1**. Build `openssl-1.1.1w` into
  `toolchain/openssl-1.1.1`; `cmake/ps4-linux.cmake` points PkgTool at it. Run the build scripts with `LC_ALL=C`.

The source archive's `third-party/` and `recipes/` folders hold every library's source and PacBrew's recipes, for
anyone who rebuilds them.

## 2. FFmpeg with V7's filters and the PS4 decoder wrapper

```
scripts/build-ffmpeg-tls.sh --hwdec --hevc-speed --work-dir=build/ffmpeg-v7
```

The prefix ends up in `<work dir>/prefix`. It contains FFmpeg 5.0 with:

- the Mbed TLS protocols;
- the `v7video` and `v7colour` filters;
- the `h264_ps4` wrapper;
- the patches in `scripts/ffmpeg-patches/`;
- with `--hevc-speed`, the two HEVC decoder speed-ups of `scripts/ffmpeg-patches/hevc-speed-5.0/`. V7 Player 1.0.0 is
  built with them; without the option the prefix is the one of the earlier engineering build NG28FIX1R.

## 3. The packages

```
scripts/build-v7-release.sh build/release-<n> <FFmpeg prefix> both
```

- **What it builds:**
  - libmpv NG23 (`scripts/mpv-ps4/build-libmpv-v7.sh`: PacBrew's libmpv.a with four members rebuilt from mpv
    0.34.1 and V7's patches; every other member is checked byte for byte);
  - both editions, from the same sources.
- **Output:** `packages/V7-Player-Lite-1.0.0.pkg`, `packages/V7-Player-Premium-1.0.0.pkg` and `SHA256SUMS.txt`.
- **Verification:** each package is checked by `tests/v7-ng25/verify_release.py`.
- **One edition only:** use `lite` or `premium` as the last argument. The CMake option is `-DV7_EDITION=lite|premium`.

## 4. The engineering checkpoint (Validation)

```
scripts/build-v7-ng3-recovery.sh build/<new dir> <FFmpeg prefix> NG25
```

This builds the Premium features under IPTV00002, with the Validation suite and its test clips. Its verifier is
`tests/v7-ng3-recovery/verify_package.py`. It also checks that the engine (`src/player/`) differs from NG24's only
in the files NG25 lists.

## 5. Tests

| Suite | Command |
|---|---|
| Host unit tests | `scripts/test-host.sh` |
| The same under ASan + UBSan | `scripts/test-host-sanitize.sh` |
| Downloads, sources, network failures | `scripts/test-download-integration.sh` |
| Subtitle check over HTTP | `tests/v7-ng25/subcheck_http_it.sh` |
| Motion engine pictures against the PC hashes | `tests/v7-ng17/check_ng17.sh <out> <bench media>` |
| Release validation (clean build, allow-list, secrets, versions) | `scripts/verify-ps4iptv.sh` |
| PC preview of the interface | `tests/ui-preview/build.sh`, with `PREVIEW_EDITION=lite V7_TEST_OUT=<dir>` for Lite |

## 6. The Corresponding Source archive

```
scripts/make-source-bundle.sh build/source-<n> --fetch
```

See `NOTICE` for the licences and `docs/SOURCE.txt` for the written offer.
