# NG13-FIX2: first-launch freeze and the main loop's stalls (Player 00.68)

NG13-FIX2 builds on NG13-FIX1 (00.67), which was tested on the console. NG14 (00.66) is sealed separately and is
**not** included. The following are unchanged:
- the hardware decoder's validated session code;
- the GPU motion search and GPU drawing;
- FIX1's frame pool budget;
- interpolation, pacing algorithms, thresholds, frame rates and the UI.

Evidence: `V7-NG13FIX1-05f17ebff9ee-Validation-Report.zip` and the decoder logs `V7-HWDIAG-V7PLAYER-HW3-run000031/32.log`.

## 1. First-launch freeze

### What the logs show

- **The run that froze.** `log.prev` ends at `[1.191] extended hardware decoding: depth 4`, in the library stage.
  Its decoder log `run000031.log` is 278 bytes and ends at `HISTORY EXPORT BEGIN`.
- **What it was doing.** At start-up, `start_log()` (`tests/hwdec-suite-1/runtime.inc`) copied every earlier decoder
  log from `/data/PS4IPTV/hwdec` to the USB stick. It ran on the main thread, from `Broker::setEnabled` → `prepare()`
  → `hwi_boot()`, with an fsync every 4 KB.
- **How long that takes.**
  - The stick now holds the 25 logs (6.56 MB) that run 31 had copied before it was closed.
  - Run 32 copied runs 22–30 (3.7 MB) in 5.8 s, about 6 ms per 4 KB write.
  - The time grows with the console's history, and is worst on a new or cleared stick.
  - Run 22 is also 278 bytes, so this had happened before.
- **No decoder call was involved.** No native decoder call had been made when it froze.
- **The next start blamed the wrong step.** It reported `V7 HW3 native module initialization`, turned hardware
  decoding off, and the toast said the app had failed "during hardware-decoded playback".

### Fix

| # | Change | Where |
|---|---|---|
| 1 | The history copy runs on its own thread after the log opens: 64 KB writes, one fsync per file, files already on the stick are never replaced, and an exit stops it after the current write. Its result is logged once from `v7hw::pump`. Older test harnesses keep the old copy (`HWDIAG_EXPORT_AT_START`, default 1). | `hwdec/validated/platform.{c,h}`, `backend.cpp`, `runtime.inc` |
| 2 | Separate crash steps: `V7 HW3 diagnostic log start, before any native call`, then `native module initialization`. | `hwdec/crash_steps.h`, `platform.c` |
| 3 | A run that ended at the log start keeps hardware decoding on (no decoder call was made). A run that ended in module initialization turns it off, and the toast now says "while the hardware decoder was starting" instead of "during playback". | `app/app.{h,cpp}`, strings EN/TR |
| 4 | The Hardware decoding test screen still shows the previous run's step, and adds "has started normally since" once the decoder is usable again in this run. | `hwdec_test_screen.cpp`, strings EN/TR |

## 2. Dropped frames while processing keeps up

### What the reports show

**The drops are periodic.**
- Manual sessions: 12 and 14 drops, with smoothing load 14–15 %.
- In every play step that keeps up, the drops fall in the 5-s window around the 10-s mark (+2/+3 each time).
- The same pattern appears:
  - in NG13's software-decoded session, so it is not the hardware decoder or `HW3_PROGRESS`;
  - in NG7, NG8 and NG9 (about 1 drop each then), so it is not NG12's pacing changes.

**They are main-loop stalls, not clock drift** (`play-gpu-screen`, FIX1):
- 3579 loop passes in 60 s against 3596 refreshes.
- Main loop p99 19.1 ms, worst 83.2 ms; longest swap gap 99.8 ms.
- 92 % of pictures start late, and swap − target has a median of 28.5 ms.
- The audio clock and the app clock agree (59.83 s of media, 3590 frames consumed).

**Mechanism, reproduced with real mpv 0.34.1 on the PC** (`tests/v7-ng3` simulator, 59.94 Hz screen):
- At output rate = screen rate there is no slack. A pass that overruns one refresh repeats a picture, and every
  later picture is one refresh late until mpv drops one.
- Results:

| Injected hitch | Late pictures | mpv drops |
|---|---|---|
| none | 0 % | 0 |
| 20 ms every 3.5 s | 99.9 % | 5 |
| 8 ms every 3.5 s | 99.9 % | 0 |

**What could not yet be identified.** Which part of the pass stalls every 10 s cannot be read from the reports. Code
reading rules out:
- log writes, `HW3_PROGRESS` and statistics polling;
- the refresh meter, downloads and the progress saver (5/15 s);
- the lifecycle trace, SDL's 10-s constants and the speed watch.

No pacing algorithm is changed without that answer.

### This build: the stall recorder (`src/player/loop_watch.{h,cpp}`)

- **What it measures.** Each main-loop pass is timed by part: input, screens, jobs, images, native (decoder
  services), player (mpv events), video render, video target wait, and draw+swap.
- **Which passes it keeps.** Passes longer than 1.5 refreshes are kept, with the time of each part, whether a new
  picture was drawn, and the 8 longest in time order. Recording starts at each file's first picture.
- **Where it reports.**
  - The session log, as `NG13-FIX2 main loop: ...`.
  - The console test, as a new line after each play step's presentation lines.
- **Cost.** One clock read per part. It changes no timing.

### play-start-screen and play-23976-screen (FIX1 report)

| Step | Drops | Of which while processing kept up | Classification |
|---|---|---|---|
| `play-start-screen` | 90 | 0 | Real processing overload at a cold start: load 97 %, 5 ladder steps, 32 waits, pair p95 188 ms |
| `play-23976-screen` | 33 | 14 | Mixed: 14 are presentation drops (the stall above); the rest come during processing waits (load 46–92 %, 2 steps down, 12 waits, pair p95 155 ms) |

## Checks (PC)

| Check | Result |
|---|---|
| `test_history_export.c` (the real `platform.c`) | PASS with ASan + UBSan and with TSan. The start returns in < 1 ms. 5 copied byte for byte, 1 already present and kept, own log and other files skipped, one fsync per file, writes ≤ 64 KB. An exit during the copy waits 2 ms and the copy stops. No stick: no thread. |
| `test_loop_watch.cpp` | PASS with ASan + UBSan. The console's pattern is found, the parts are attributed, the 8 longest are kept in order, nothing is recorded after stop. |
| `verify_package.py` (NG13FIX2) | 00.68. FIX2 markers present, `HISTORY EXPORT BEGIN` gone, no FIX1 or NG14 package reference. |
| `scripts/test-host.sh` (final regression) | 391549 + 38 checks, 0 failures |

## Console validation (targeted)

1. **Install over 00.67.** On the first launch, the library should appear without a freeze.
   - The decoder log should say `HISTORY EXPORT (background thread) done: ...`.
2. **Next launch.** There should be no "turned off" toast, and hardware decoding should stay on.
3. **Validation → Quick, then bring the report ZIP.**
   - Each `play-*` step has an `NG13-FIX2 main loop:` line. It names the part that takes the time of the long
     passes; it is the input for the pacing fix.
4. **Rick and Morty, about 1 minute, High quality.** Bring `log.txt`, which has the same line for that session.
