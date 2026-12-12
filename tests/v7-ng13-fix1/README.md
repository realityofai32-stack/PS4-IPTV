# NG13-FIX1: hardware decoding with the GPU on (Player 00.67)

NG13-FIX1 builds on sealed NG13-68200b8ff733 and fixes one regression. NG14 (00.66) is sealed separately and is
**not** included. The version is 00.67 so it installs over either. Interpolation, pacing, the GPU programs, the
decoder and the UI are unchanged.

## What the NG13 console report shows

`V7-NG13-68200b8ff733-Validation-Report.zip` and `V7-HWDIAG-V7PLAYER-HW3-run000030.log` show the failure:
- Every session with the GPU on fell back to software decoding: `play-gpu-screen-cpu-me`, `play-gpu-screen`,
  `play-gpu-live`, and the user's own episode at start-up.
- The decoder log: `native set-up failed with code -3006`. This is the app's own code: one of the decoder's 4 MB
  input buffers could not be allocated.
- The native trace at each of these moments: `sceKernelAllocateDirectMemory rc=0x80020023` (EAGAIN: out of direct
  memory).
- The amount the decoder had allocated when it failed:
  - with drawing and motion search, `peak_direct_bytes=128188416`: the full 1080p need (149159936) minus five 4 MB
    input buffers;
  - with drawing alone, `144965632`: minus one buffer.

The direct-memory budget:

| | MB |
|---|---|
| Free in one piece before anything was mapped (NG7, NG8 reports) | ~255 |
| 1080p hardware decoder (depth 4, 8 output pictures) | 142.25 |
| GPU drawing | 40 |
| GPU motion search | 16 |
| NG11's frame pool, 24 slots, mapped once and never given back | 72 |
| **Total for a GPU session with the hardware decoder** | **270.25** |

- **Allocation order:** the pool was mapped *after* the drawing's memory. When drawing closed, the pool stayed in the
  middle of the free range: the report shows 142 MB free in one piece, of 183 MB free.
- **Not memory:** the non-GPU sessions decode in hardware, and the GPU stages pass (motion search 17.4 ms).

## Fix (each change can be undone separately)

| # | Change | Where |
|---|---|---|
| 1 | **Budget:** the pool's size is set when it is first mapped, from the free direct memory. It leaves room for the drawing, the motion search, the largest measured decoder session (`DECODER_RESERVE` 144 MB, measured 142.25) and an 8 MB `MARGIN`. At most 24 slots. With fewer than 6, there is no pool, and pictures are copied as before NG11 (an existing fallback). The decoded and made limits keep NG11's 10:14 ratio. On the console's 255 MB: 15 slots (46 MB). | `gpu/frame_pool.{h,cpp}` (`budget`, `limitOf`) |
| 2 | **Order:** the painter checks the driver, then maps the pool, then its own memory. The pool, which stays mapped, lies at one end instead of splitting the free memory. | `gpu/painter.cpp` (`open`) |
| 3 | **Consistency:** the motion search's size used by the budget is the size it maps, and it refuses to map anything else. | `gpu/painter_motion.cpp` (`motionMemoryBytes`) |
| 4 | **Diagnostics:** see below. | `gpu/device*.{h,cpp}`, `hwdec/broker.h`, `hwdec/validated/backend.cpp`, `app.cpp`, console test line |

Diagnostics added:
- The pool's log line gives its slots, the free memory, and what it left for the others.
- When the decoder's memory set-up fails, the log also gives the free direct memory and what the GPU side holds
  (pool size and slots in use).
- The console-test line shows the real slot count.

Not changed:
- The decoder's own sizes and its validated session code.
- The motion search and drawing memory (both proven on the console).
- Validation thresholds.

Cost: the pool has 15 slots instead of 24. When it is full, the existing copy fallback applies (in NG13, the output
slots were already full on the console for about a quarter of the made pictures).

## Checks (PC)

| Check | Result |
|---|---|
| `tests/v7-ng6/check_paint.sh` (final regression) | GPU program unchanged and checked; CPU = GPU bytes; painter, pool and console-test bench PASS under ASan + UBSan and TSan |
| New `ng13fix1()` section, on a simulated device with the console's 255 MB | Budget cases. The pool is mapped first with 15 slots. After drawing and motion search, 153 MB stay for the decoder's 142.25. NG13's 24 slots do not fit. After close, the drawing's memory is given back and the pool stays. With too little memory there is no pool and drawing still works. Without a driver, nothing is mapped. The diagnostic line is checked. |
| `tests/v7-ng11/check_frame_pool.sh` | PASS, ASan + TSan |
| `tests/v7-ng9/check_engine.sh` | 5457 checks PASS, ASan + TSan; the motion search really opens, so it confirms the size check |
| `verify_package.py` | 00.67; the new budget and diagnostic strings are present; NG13's fixed-pool line is gone |

**Not yet seen on a console:** that the decoder now opens with the GPU on. On the console, check that:
- `play-gpu-*` say `hardware`;
- the log shows `frame pool: 15 slots`;
- there is no `-3006`.
