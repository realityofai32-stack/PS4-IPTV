# NG13-FIX3: log lines off the main thread (Player 00.69)

NG13-FIX3 builds on NG13-FIX2 (00.68), which was tested on the console. NG14 (00.66) is sealed separately and is
**not** included. The following are unchanged:
- the decoder, GPU motion search and GPU drawing;
- FIX1's memory budget and FIX2's start-up fix;
- pacing, frame timing, interpolation quality and the UI.

Evidence: `V7-NG13FIX2-e9ff88a2ef1a-Validation-Report.zip` and `V7-HWDIAG-V7PLAYER-HW3-run000033.log`.

## What the FIX2 recorder found

Every stall of the main loop during sustainable playback falls at the moment the main thread writes a log line:

| Stall (recorder) | Log line at the same moment | Every |
|---|---|---|
| `player` 15.9–17.0 ms, pass 33.3 ms, in every play step | `HW1_PLAYBACK ...` (Playback::update) | 5 s |
| `native` 31.2 / 34.9 ms (GPU steps), 137.7 ms (first manual session, pass 150.5 ms) | `HW3_PROGRESS ...` (v7hw::pump) | 10 s |

For example, in `play-23976-screen` the first picture came at 293.711. The stalls at +5.05 and +10.08 s match the
`HW1_PLAYBACK` lines at 298.766 and 303.788. In the manual session the 137.7 ms stall at +18.31 s matches
`HW3_PROGRESS` at 149.636.

The values in both lines come from what had already been polled. The time was the logger itself:
- each line was written with `fflush`, a synchronous write to /data;
- each line also went through `sceKernelDebugOutText`;
- both ran on the calling thread, under the mutex that the motion threads' log lines also take.

At 59.94 fps there is no slack: one such line means one missed refresh, and a dropped picture later (FIX2 README).

Ruled out by the same recorder:
- mpv property reads and statistics: in `play-gpu-screen`, `player` takes 207 ms in all long passes, and 11 lines
  × about 16.5 ms account for nearly all of it;
- native services: `native` is 0 in every long pass that does not contain `HW3_PROGRESS`.

The remaining long passes are not stalls:
- `video wait` at 24/25/30 fps without smoothing: each picture is shown for several refreshes;
- `draw+swap` at 50 fps;
- the first passes of a file.

`play-start-screen` is still real processor overload at a cold start (load 97 %, 5 steps down); FIX3 does not change it.

## Fix (src/platform/log.cpp)

- **Callers.** A caller formats and redacts the line, keeps it in the recent lines (Settings > Diagnostics), and
  queues it.
- **Writer thread.** One writer thread writes the queued lines in order, flushes once per batch, then does the
  kernel debug output. A slow write only makes the next batch larger.
- **Durability:**
  - `LOG_E` returns only when its line is in the file.
  - `diag::flush()` waits for every line. It runs after each exit-flow step and before the decoder's deliberate
    `_Exit`. `copyLogTo` and `shutdown` flush as well.
  - At most 4096 lines wait. Past that the callers wait; no line is dropped.
  - Before `init` and after `shutdown`, callers write their own lines, as before.
- **Limit.** A fault (crash signal) can lose the lines of the batch in progress, a few milliseconds' worth. The
  lifecycle trace, fsync'd, is the crash record as before.
- **Measurement.** A new line after each play step and each session gives the writer's lines, writes, write+flush
  mean and worst, debug output worst, and the most lines waiting:
  `NG13-FIX3 log writer (own thread): ...`. The FIX2 `main loop` line stays.

## Checks (PC)

| Check | Result |
|---|---|
| `test_log_writer.cpp`, ASan + UBSan and TSan | A drive slowed to 20 ms a write costs the caller 0.17–0.30 ms mean (worst 0.46). An error waits for the file (22–38 ms). 4 threads × 2000 lines are all present in each thread's order. `copyLogTo`, re-init and the writer statistics work. During shutdown under a busy logging thread, nothing is lost and order is kept. The writer still running at process end stops cleanly. |
| `test_loop_watch.cpp` | PASS |
| `verify_package.py` (NG13FIX3) | 00.69; the FIX1, FIX2 and FIX3 markers are present; no test hook; no reference to the FIX2 or NG14 package |
| `scripts/test-host.sh` (final regression) | 391549 + 38 checks, 0 failures |

## Console validation (targeted)

Run Validation → Quick and bring the report ZIP.
- In the `play-*` steps, the `NG13-FIX2 main loop:` lines should no longer list `player ~16 ms` at 5-s intervals or
  `native` at 10 s.
- `play-gpu-screen` should drop clearly fewer than 12 pictures in 60 s.
- The `NG13-FIX3 log writer` line shows the write+flush times that used to stall the main thread.

Also play Rick and Morty for about 1 minute at High quality and bring `log.txt` as well.
