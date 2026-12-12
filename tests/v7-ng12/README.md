# V7 Player NG12-ceca445dad03

NG12 builds on sealed NG11-c36d8a1d492e for the base PS4 (firmware 13.02). It changes Player **00.64** only, focused
on frame pacing. NG11's frame pool, GPU drawing, GPU motion search, hardware decoding, FFmpeg build (the NG11 prefix,
unchanged) and every fallback stay as they were. There are no UI changes.
**Nothing in NG12 has run on a PS4.** NG10's and NG11's console runs are also still pending. See
[CONSOLE.md](CONSOLE.md).

## What NG9's console run shows (`evidence/ng9-physical` in NG10's checkpoint)

| Step | Output to mpv | Swap gaps 1 / 2 refreshes | Cause |
|---|---|---|---|
| play-23976-screen, play-pitch-1080, play-gpu-screen | 59.94 | 98.9-99.6 / 0.4-0.6 % | even (Match screen works) |
| **play-start-screen**, **play-av-hole** | **48** | 75.7 / 23.2, 81.5 / 17.9 % | the ladder stepped down to Double: 24 -> 48 on 59.94 Hz is uneven |
| **play-gpu-live** (part of it) | 50 | 94.3 / 5.4 % | down to Double for 6-19 s: 25 -> 50 is uneven |
| play-live-1080 (user chose Double) | 50 | 79.9 / 19.9 % | the user's Double on 25 fps; not changed |

**Startup drops (play-start-screen, 34 drops, 7.1 %).** The log gives this order of events:
- The screen's rate was unknown when the first video began (`refresh=0.000`). The refresh meter had restarted on
  every idle gap, so the UI drawing before the video never completed its two windows.
- At 3.8 s into the video the rate was found. Output jumped from 48 (the fallback) to 59.94 pictures a second, about
  twice the work per pair, on a cold first run (pairs 230-280 ms).
- Waits and drops followed at 5 s. Then the ladder took **4 steps in 0.74 s**, each on "6 points from drops". Those
  were the tail of the same stall. The ladder ended on Double (48, uneven) for the rest of the run. play-23976-screen
  (2 steps in 0.23 s) and play-av-hole (3 steps in 0.5 s) show the same cascade.

**"Late at render start" is not changed.** NG7 showed on the PC that it measures mpv's hand-over at one picture per
refresh, not judder (`tests/v7-ng7/FINDINGS.md` section 2). NG3's simulation rejected a refresh-choosing frame pacer
(`docs/progress-ng3.md`). The 59.94 Hz steps are already even, so the presentation loop is untouched. No added
latency: nothing waits longer than before.

## Changes (each reversible on its own)

| # | Change | File | To undo |
|---|---|---|---|
| 1 | The ladder's step down from Match screen ("Double") shows half the screen's rate where twice the source's is uneven. 23.976/24/25 fps on 59.94 Hz gives 29.97, every picture exactly two refreshes. 29.97/30 fps (Double = 59.94) and 25 on 50 Hz stay Double. The user's own Double is unchanged. Cost: 23.976 the same pictures as Double, 24/25 at most 1.25x (Match screen about 2x). | `enhance/pipeline.{h,cpp}` (`Settings::evenStep`, `halfScreenStep`), `session.cpp` | remove `s.evenStep = true` in `Ladder::reset` |
| 2 | The refresh meter skips idle gaps and hitches instead of starting again, so UI drawing before a video counts. Two whole windows of one rate must still agree. | `enhance/refresh.h` | restore the reset |
| 3 | For 1 s after a step **down**, mpv's drops add no points (they belong to the stall that caused it). Waits for pictures, load and missed deadlines still step down at once. Steps up are unchanged, and no threshold changed. | `enhance/pipeline.cpp` (`SETTLE_SECONDS`) | `SETTLE_SECONDS = 0` |
| 4 | Validation: a new "NG12 rhythm" line for each playing step. It gives swap return minus mpv's target (p5/p50/p95), and the pictures whose display interval is 3/4 refresh or more away from their timestamps' interval. Drops and skips count here. The line also says whether the screen rate was known when the video began. It is labelled as **app swap returns on the CPU clock, not HDMI scanout**. Neither V7 nor libmpv can see the TV's real output. | `hwdec/validated/pacing.cpp`, `console_test_screen.cpp` | remove the line |

Dropped pictures are counted as before (mpv's counter). No validation threshold was changed.

## Verified on the PC (logs in the checkpoint's `validation/`)

| Check | Result |
|---|---|
| Real mpv 0.34.1 + FFmpeg 5.0 + v7video, simulated 59.94 Hz screen (`tests/v7-ng3/test_pacing.cpp`, new mode 3) | 23.976: Double 75.0/25.0 % (NG9 console: 75.7/23.2) -> even step **0/100 %**, 30.00/s, 0 drops. 25 fps: 80.1/19.9 % (console: 79.9/19.9) -> **0/100 %**, 0 drops. Match screen 23.976 and 29.97 even step: 100 % one-refresh, 0 drops |
| `tests/host/test_enhance.cpp` (new: even step for 23.976/24/25 on 59.94, the cases that stay Double, meter with idle gaps) | in the host suite |
| `tests/v7-ng3/check_filter.sh asan` (new: ladder rungs, settle after a step down, waits during it, no settle after a step up) | 27 filter cases PASS |
| `tests/v7-ng4/test_pacing.cpp` (new: rhythm and offset numbers) | PASS |
| Final regression `scripts/test-host.sh` (4 jobs) | 391,549 + 38 checks, 0 failures |
| Package: `verify_package.py` (00.64, NG12 texts, NG11's frame pool and FFmpeg stamp) | 29 integrity checks |

**Not measured on the console:**
- whether the meter now knows the rate before the first video;
- whether the ladder still steps where it must, and keeps higher steps where it can;
- whether 29.97 even pictures look smoother than 48 uneven ones to the user;
- the real HDMI timing.

The PC's CPU never steps down on its own: the even step was forced (mode 3) to measure it.

## Package

`V7-PLAYER-NG12-ceca445dad03.pkg`, SHA-256 `8342692db5f57a8a972f7eabe1845ad5ab7658a10424883bd682e12ac06bf475` (290062336 bytes). Built with
`bash scripts/build-v7-ng3-recovery.sh build/v7-ng12-work/build build/v7-ng11-work/ffmpeg-hw/prefix NG12`. Nothing was
deleted. `build/v7-ng12-work/` holds the package build, the regression logs and a host mpv build for the harness.
