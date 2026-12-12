# V7 Player NG13-68200b8ff733

NG13 builds on sealed NG12-ceca445dad03. It changes Player **00.65** only: live sports scheduling and measurements.
Hardware decoding, NG10's GPU motion search, NG11's frame pool, NG12's pacing and every fallback are unchanged. It
uses NG11's FFmpeg prefix, and there are no UI changes. **Nothing in it has run on a PS4**, and neither have NG10-NG12.
Consolidated console plan: [CONSOLE.md](CONSOLE.md).

## What NG9's football runs show (1080p 25 fps, Sports, live)

| Step | Result | What limited it |
|---|---|---|
| play-live-1080 (Double, CPU drawing) | passed: 497 of 497 made pictures at full quality, 0 drops, 1 deadline fallback, load 34 % | nothing; pair p50 72.6 ms on one thread, well inside the 200 ms lookahead |
| play-gpu-live (Match screen, GPU) | **failed**: 197 of 895 at full quality, 20 deadline fallbacks, 40 source pictures shown in place of made ones | see below |

How `play-gpu-live` failed:
- A live session starts with nothing ahead (no priming, by design: no added latency). The GPU's per-session safety
  checks also make 8 pairs and 24 pictures twice in the first ~1.3 s.
- The first deadlines were missed while the threads were 10-43 % busy. The ladder took **3 steps down in 0.66 s** on
  those misses alone ("6 other", "threads had room").
- Climbing back took one step per 6 s, to full quality only at **19.2 s** of 20.
- The GPU motion search was switched off as too slow, which is NG9's finding. NG10 rewrote it and is unmeasured.
- Fast pans and players cost little extra: pair p95 79.8-87.8 ms, and no noticeable waits.
- Throughput is therefore not the bottleneck. Start-up deadlines and the ladder's reaction to them are.

## Changes (each reversible on its own)

| # | Change | File | To undo |
|---|---|---|---|
| 1 | Live warm-up: in the first 2 s of a live session, missed deadlines are counted (stats, Validation) but take no ladder step. Load above 110 % and mpv waits still do. | `enhance/session.{h,cpp}` (`LIVE_WARMUP_SECONDS`) | `LIVE_WARMUP_SECONDS = 0` |
| 2 | NG12's 1 s settle after a step down now also covers deadlines missed while the threads were not busy (load at most 90 %). Pairs planned at the old step still miss theirs. With busy threads, misses count at once. | `enhance/pipeline.cpp` (`lateOnly`) | remove `&& !(settling && lateOnly)` |
| 3 | NG12's even-cadence step (29.97) is **not used for live or sports**. Their step below Match screen stays Double: 25 -> 50, more temporal resolution and about 20 % less work than 25 -> 29.97. Films and series keep NG12's even step. | `Ladder::reset` | `evenStep = true` |
| 4 | Validation: a new "NG13 live" line for each live step (see below). Ladder counters `laddersDown/Up` and `belowSeconds`. | `console_test_screen.cpp`, `pipeline.{h,cpp}` | remove the line |
| 5 | Validation Quick now includes `play-live-720` (720p 25 fps, Sports, Match screen, CPU), about 20 s more. No step or threshold was removed or relaxed. | `console_test_screen.cpp` | remove the ID from `quick` |

The "NG13 live" line gives the sustained part (after the first 5 s) apart from the start:
- full-quality share of the made pictures;
- deadline misses, with the first 5 s counted separately;
- source pictures shown in place of made ones;
- GPU-drawn pictures;
- ladder steps down and up, and the seconds spent below the requested step;
- CPU load;
- processing delay (lookahead).

Cadence is in NG12's rhythm line. GPU work is in the existing GPU lines.

Not changed, with reasons:
- **Lookahead (6 pictures, 200 ms at 25 fps) and the 5 ms live wait:** NG9 shows no sustained misses with these.
  Raising them would add latency.
- **50 -> 59.94 interpolation (play-50fps is 80/20 uneven):** it would roughly double the pairs per second on a CPU
  already 32-34 % busy at 25 fps, without measured GPU help. It is the candidate after the console run.
- **The GPU per-session checks:** these are a safety fallback.

## Verified on the PC (logs in `validation/`)

| Check | Result |
|---|---|
| `tests/v7-ng3/check_filter.sh asan` | 28 cases PASS |
| `tests/v7-ng3/check_filter.sh tsan` (final regression: live sessions, ladder, workers) | 28 cases PASS, no data race reported |

The filter cases include these NG13 checks:
- live and sports keep Double, films keep the even step;
- misses after a step down with idle threads cause one step, and later misses step again;
- with busy threads, misses step at once;
- the ladder counters and time below the requested step;
- a real live session with all workers blocked: 28 misses counted, every original picture shown, no step down
  during warm-up.

Package: `verify_package.py` passed (00.65, the NG13 text, everything NG10-NG12 checks).

**Unmeasured on the console:**
- whether play-gpu-live now keeps full quality after its start;
- whether the warm-up hides a real overload, which the line's misses after 5 s and its ladder counts would show;
- the effect of NG10's GPU search on live.

## Package

`V7-PLAYER-NG13-68200b8ff733.pkg`, SHA-256 `e23bdcbbfff0add576e4b5acde2ef72fabb67b98bbc55645cdab66fb86de0601` (290062336 bytes). Built with
`bash scripts/build-v7-ng3-recovery.sh build/v7-ng13-work/build build/v7-ng11-work/ffmpeg-hw/prefix NG13`. Nothing was
deleted.
