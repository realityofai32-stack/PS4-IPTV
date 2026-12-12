# V7 Player NG15 (00.71): one playback configuration

NG13-FIX3 (00.69) is the base: it is the build the console validated (`play-gpu-screen` 1080p24 → Match screen,
0 drops). NG14's reconstruction is not in it (00.70: 49 drops and 3 steps down on the same step, at most +0.07 dB).
NG14, its tests and its console evidence are archived under `build/v7-ng15-work/` (`evidence-ng14fix3/`,
`archived-tests/`); every sealed checkpoint is untouched.

## The configuration (fixed, no settings)

| | Choice | Evidence |
|---|---|---|
| Decoder | PS4 hardware H.264, extended mode only where a stream needs it, at the console's proven depth (4) | 1080p50 0 drops with it; 1080p film fails on the processor at any quality |
| Software decoding | only for other formats, or after the decoder's crash guard / speed watch | |
| Motion | NG13's engine at High (`PLAYBACK_QUALITY`), GPU drawing and GPU motion search | FIX3 0 drops at High with the GPU |
| Above 720p | smoothing only with the GPU (`MAX_PROCESSOR_PIXELS`); otherwise the original cadence and the reason | CPU-only 1080p film failed at every quality; 720p25 0 drops on the processor |
| Buffering | Balanced | |
| Modes | Off, 60 FPS (the 59.94 Hz grid), Match screen (default) | |
| Removed | the quality ladder and FPS reduction, Double, High/Medium/Low, decoder/GPU/extended/stability settings, the 50 fps decoder trial | |

Crash guards stay. Without a setting they apply to the build that saw the crash (`guardBuild`); the next build tries
again. Missed pictures are counted, never hidden by a lower rate.

## Diagnostics

- No automatic copies: no decoder log history export, no USB mirror, no lifecycle trace copies, no results copy.
- At each start only this build's files are kept (`platform/diag_retention.h`); log and trace names carry the build.
- One ZIP on request: Settings > Diagnostics > Export diagnostics, or the Validation's end / Square
  (`app/diagnostics_export.h`).
- `-DPS4IPTV_ENGINEERING=OFF` (consumer release): no Validation suite, benches, test clips or verbose lines (built
  and checked: no `makeConsoleTest`, no bench text in the executable; Export diagnostics stays).

## Validation (what changed)

Playback steps play the product configuration and are judged on what reached the screen (`bench::judge`): new
pictures a second after the first 5 s against the cadence asked for; where every refresh should be new, the share of
one-refresh gaps (a repeat shows as a two-refresh gap); drops; pictures the smoothing missed (a source picture shown
instead, outside cuts); off-rhythm pictures; freezes over 250 ms; A/V over 80 ms; GPU share; hardware decoding.
Pairs of identical source pictures (still scenes, animation on twos) are counted apart (`stillPairs`): repeating them
is right.

New: `ref60-native` (1080p59.94 played as is), `ref60-interp` (the same scene at 29.97 → 60 FPS), `ref60-quality`
(the made pictures against the native ones between them). Media: `make_reference_media.sh` (V7's own synthetic
scene: panning fractal, fast box, turning wheel, still caption). PC (`check_reference.sh`, ASan + UBSan):

| at | PSNR | repeat nearer | gain | blocks > 20 levels | detail | caption |
|---|---|---|---|---|---|---|
| 2 s | 32.27 dB | 21.69 | +10.58 | 0.43 % | 0.935 | 39.7 dB |
| 5 s | 31.26 dB | 22.75 | +8.51 | 0.64 % | 0.931 | 40.0 dB |
| 10 s | 28.31 dB | 22.24 | +6.07 | 0.81 % | 0.959 | 36.4 dB |

Floors: 0.5 dB under the PC, ≥ 5 dB over repeating, ≤ 1.5 % broken blocks, detail ≥ 0.88, caption ≥ 30 dB; the
hash proves the console made the PC's pixels. `motion-quality` keeps only the film at High (hash `a941bc05…`, FIX3's).

Quick (12 steps, about 10 minutes) is the default session. Retired from the suite: the Double, ladder, CPU-search,
decoder-trial and duplicate live steps; `gpu-draw` / `gpu-motion` moved to Full (playback checks its first GPU
pictures itself; pixel equality alone proves nothing about smoothness).

## Console session

1. Install `V7-PLAYER-NG15-….pkg` over V7 (IPTV00002). Keep `/data/PS4IPTV`.
2. The USB stick needs `validation-media-ng7` with the two new files (`SHA256SUMS-NG15-additions.txt`).
3. Start V7, Settings > Advanced > Validation, Cross (Quick). Do not touch the controller until it ends.
4. Watch `ref60-interp` and `play-gpu-screen`: judder, ghosts around the box, a wobbling caption?
5. The report `V7-NG15-…-Validation-Report.zip` is on the stick at the end.
