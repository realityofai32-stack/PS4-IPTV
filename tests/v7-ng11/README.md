# V7 Player NG11-c36d8a1d492e

Builds on sealed NG10-48bd4051ab80 (Player 00.62) for the base PS4 (firmware 13.02): Player **00.63** only. NG11 removes
frame copies between the decoder, the GPU and the screen. Nothing else changed: no UI, settings or Validation steps;
the GPU programs (paint.cl, motion.cl), the CPU paths, the speed guards and every fallback are NG10's.
**Nothing in it has run on a PS4.** NG10's console run is also still pending, so neither NG10's GPU motion search nor
this checkpoint has a measured console speed. Start with [CONSOLE.md](CONSOLE.md).

## The copies (from NG9's console logs, 1080p, CPU time)

| copy | per frame | NG11 |
|---|---|---|
| decoder NV12 (Onion) -> FFmpeg I420 frame | ~1.37 ms, every source frame | **kept** (mpv and the CPU paths need I420), but its target is now a frame-pool slot |
| FFmpeg frame -> painter's memory ("copy in"), GPU drawing and GPU search | ~1.33 ms, every source frame | **removed** for decoder frames in the pool: the GPU reads the slot where it is |
| painter's result -> the shown FFmpeg frame ("copy out") | ~1.33 ms, ~55 pictures/s at Match screen | **removed** for pictures whose frame is in the pool: the GPU draws into it |
| mpv's texture upload | in mpv_render_context_render | kept (mpv 0.34 has no direct rendering on this GL) |

Not done: the GPU reading the decoder's own NV12 surface (XCloud4-style direct surface access). It would need the
decoder's output buffers held past `v7hw_copy` while mpv and the GPU still use the picture, which could stall the
decoder (all outputs held -> fault -> software decoding). The I420 copy is needed by mpv and the CPU anyway.

## Design

- `src/player/gpu/frame_pool.{h,cpp}`: 24 slots of 3.19 MB in Onion memory the GPU and CPU both see (76.5 MB, mapped
  once on the first GPU-drawing open, **never unmapped** because FFmpeg and mpv may hold frames anywhere, on any
  thread). Each slot holds a 4:2:0 picture in the painter's own plane layout, so the painter recognises a pool frame
  by its addresses (`find`). A limit per kind (decoder frames 10, processing frames 14) means neither kind can starve
  the other. Slots are handed out only while a painter that uses the pool is open (counted per open). A slot the GPU
  may still write after a hang is quarantined forever.
- `src/player/gpu/frame_pool_av.cpp`: FFmpeg frames on the slots. These are the video processing's output and
  filtered frames (through `enhance::Control`'s frame factory, used by `VideoSession::makeFrame`), and the hardware
  decoder's frames (`v7hw_buffer`). A slot comes back when the last AVBufferRef is released.
- `scripts/ffmpeg-hwdec/ps4dec.c` + `v7hw_bridge.h`: an optional, weak `v7hw_buffer` hook. With it the decoder
  attaches the app's buffer after `ff_decode_frame_props`; without it, or when no slot is free, it calls
  `ff_get_buffer` as before. FFmpeg was rebuilt (`build/v7-ng11-work/ffmpeg-hw/prefix`). Compared with NG8/NG10's
  prefix only `ps4dec.o` differs; every other object is byte-identical.
- The painter: a source in the pool is read in place (`takeFrame` -> `FRAMES + slot`, no copy, no cache entry).
  A picture whose frame is in the pool is drawn into it, except a compared picture, which still uses the painter's
  memory so the CPU can draw into the frame. If the GPU stops early, the CPU draws the whole picture there, as
  before. The motion search's `pad` reads pool sources in place too.
- Fallback everywhere: no pool, a full pool, another size, or software decoding all give the NG10 path with its
  copies.
- Reversible on its own: remove the two lines in `app.cpp` (`setFramePool`, `useFramePoolForPictures`) and
  everything uses the NG10 path. The FFmpeg hook does nothing without the app's function.

## Measurements added to Validation (no new steps)

- `gpu-draw`: after NG9's comparison, **"NG11 in place"** draws 40 or more pictures with both sources and the output in
  pool frames. Every picture is compared byte for byte with the CPU's, and the step reports GPU ms per picture in
  place against with copies. The step fails if any picture differs or none was drawn in place.
- `play-gpu-*` steps: **"NG11 copies"** line: sources read in place versus copied in, pictures drawn into their frame
  versus copied out, decoder and processing frames given a slot or not, and the pool's peak use.
- Unchanged and still useful: `HW3_PROGRESS copy_avg_ms` (the decoder copy, now into Onion slots) and
  "drawing ended ... copy in / copy out".

## Verified on the PC (logs in the checkpoint's `validation/`)

| check | result |
|---|---|
| `tests/v7-ng6/check_paint.sh` (ASan+UBSan, TSan): pool slots, limits, layout, quarantine, counted enable; drawing from pool sources into pool outputs, mixed with ordinary frames, every picture equal to the CPU's; hang while drawing in place; the in-place measurement | 11,988 / 11,980 checks, 0 failures |
| `tests/v7-ng9/check_engine.sh` (ASan+UBSan, TSan): + GPU motion search on pool sources (no copy, same vectors) | 5,457 checks, 0 failures, both |
| `tests/v7-ng11/check_frame_pool.sh` (ASan+UBSan, TSan): FFmpeg frames on slots, properties, last reference released on another thread, decoder hook and its limit | 24 checks, 0 failures, both |
| `tests/v7-ng9/check_motion.sh` with `validation-media-ng7`: GPU kernels vs PairMotion | 32 pairs, 0 differences |
| package: `verify_package.py` NG11 rules (00.63, hook symbol, the FFmpeg stamp of this `ps4dec.c`, the measurement texts) | 29 integrity checks passed |

The simulated GPU's times are not console times. **Unmeasured on the console:** the CPU time saved, whether 10 and 14
slots are enough (the "without a slot" counts will show), whether the extra 76.5 MB of direct memory affects anything
(on top of the decoder's own direct memory; if the pool can't be mapped, the painter logs it and copies as before), and Onion
coherence for GPU writes into frames the CPU wrote before (the NG9 path relied on the same bus for GPU reads of CPU
writes and CPU reads of GPU writes).

## Package and files

`V7-PLAYER-NG11-c36d8a1d492e.pkg`, SHA-256 `761e660f0f590d2258df1c72bdf7d2c4bcfcc995187ef6779cf8131bc01f3fe0` (290062336 bytes), built with
`bash scripts/build-v7-ng3-recovery.sh build/v7-ng11-work/build build/v7-ng11-work/ffmpeg-hw/prefix NG11`. Its FFmpeg
prefix comes from `scripts/build-ffmpeg-tls.sh --hwdec --work-dir=<new folder>`. Nothing was deleted: NG10's
checkpoint, its FFmpeg prefix (NG8's) and every earlier package and checkpoint are unchanged. `build/v7-ng11-work/`
holds the FFmpeg prefix (keep it: the package is built with it), the package build and the regression logs.
