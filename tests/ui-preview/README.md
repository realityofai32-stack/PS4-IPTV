# PC preview of the real V7 interface

Compiles V7's own sources with libcross2d and the system's libmpv, and runs the app offscreen (1920x1080, OpenGL ES 2)
with a scripted controller. Not part of the PS4 package.

    ./fetch-headers.sh                        # once: header packages into toolchain/host-ui (nothing is installed)
    ./build.sh                                # PREVIEW_SAN=1: ASan + UBSan build
    ./session.sh <xtream|stremio|recovery> <script> <outdir> [tr|en] [accent]
    python3 focus_audit.py <xtream|stremio> scripts/audit-*.txt <outdir>

HLS films from real or own files: copy the start of a public test stream with `python3 mirror_hls.py <folder> <master
address> <pieces> <playlist to copy fully> ...` (it uses a generic client name; keep the files on the PC), then
`PREVIEW_PUBLIC_HLS=<folder> ./session.sh public scripts/<public|resume|resume-quick|resume-slow|tracks>.txt <outdir> en`.
`PREVIEW_PUBLIC_DELAY=s` makes every piece take that long (resume-slow needs about 0.9 with the own fMP4 film of
docs/progress-ng3.md). `scripts/live.txt` (xtream) switches live channels quickly. mpv 0.34.1 + FFmpeg 5.0 themselves:
`../v7-ng3/check_mpv.sh <stream> tracks`, then build/ng3-host/mpv/tracks-test (test_tracks.cpp).

Each audit script needs its own source type (Home's tiles differ, so the presses reach other pages with another one):
xtream for audit-xtream, audit-catalog and audit-more, stremio for audit-addon. `./check_streaming.sh` (about 4
minutes) tests playback with failing servers (gap, switch, recovery).

Script commands: `wait <s>`, `press <button> [n]`, `shot <name>`, `check <button>` (audit only), `quit`. Environment:
`PREVIEW_HERO=n`, `KEEP_DATA=1`, `PREVIEW_TIMEOUT=s`. Needs the artwork in build/ui-preview/art, the media in
build/v7-hwdec-player-1-media, and for recovery the HLS files in build/ui-preview/hls. The only changes for the PC are
in a generated copy of src/player/pplay/mpv.cpp (newer mpv). The GPU, text engine and mpv differ from the console's.
