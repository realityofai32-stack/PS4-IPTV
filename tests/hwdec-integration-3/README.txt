HWDG00013 / V7 H264 Integration 3 — focused transfer correction

Integration2 succeeded at native decoding, sampled pixels and RGB comparison,
but WC Garlic readback cost about66ms per1080p frame (~47MB/s). Movie24 was
not real-time;50/60 tests timed out after971/1022 of1500/1800frames. V7 hardware
playback is not yet ready to enable. CORE's successful codec matrix is retained.

This checkpoint changes only returned picture buffers to CPU-cacheable WB Onion.
The decoder's required GPU work block stays Garlic. Compute/config/ABI, native
lifecycle, input retention, FFmpeg wrapper and existing mpv Piglet YUV renderer
are reused. The already-tested cached NV12->I420 copy reads those completed
picture buffers directly; no66ms WC staging remains. PS4-cast's hardware-tested
CPU renderer documents Onion output buffers (facts studied only, no source
copied); XCloud4 has an Onion output probe. This is not hardware-verified for
this firmware/adapter until the console test; no coherency guarantee is invented.
No cache invalidation hacks, kernel changes or unsafe native calls are introduced.

All47 frames of each short native GOP (pipeline1/main and pipeline4/worker) must match their original full-pixel SHA
references, including buffer reuse and B reordering. Its displayed first frame
must match software RGB. Failure quarantines remaining native scenarios.
Correctness capture happens while playback is paused; unpause follows capture.
No pixel readback or hashing in throughput cases. File export remains after END_FILE.

Thirteen scenarios execute; the two native correctness GOPs run before timing.
The remaining movie24/audio/captions,seek,720p/1080p25/30,30second50/60pipeline4,
policy rejection,returned-error software replay and local HLS tests are the same
integration coverage that2 did not establish at real-time speed. No CORE codec
matrix or HEVC/4K/HDR/OpenGNM/native-memory texture experiment repeats.

Diagnostics retain valid audio-output/drop observations instead of overwriting
them with unavailable values at EOF. An unavailable hwdec-current is not software
fallback; only explicit "no" counts as software selection. All queued events are
drained; warn-level logs and1second sampling reduce instrumentation. Software evidence is explicit selection or, in these controlled H264 fixtures,
forced/refused native output with subsequent video, or non-repeat video output
exceeding24 native frames after the injected error. It never uses blank properties
as proof. Evidence kinds and decoder descriptions are reported; a particular log
message is not required. Audio real-time tests require measured
max absolute A/V sync <=150ms as well as zero observed drops, all expected non-repeat present requests, and
a swap span within5% of nominal duration (loop/lifecycle overhead included). Swap interval p95
and maximum measure CPU swap returns, not scanout/GPU utilization. Regular swaps
use SDL's standard submission path without an extra per-frame glFinish, matching
V7's renderer. Finish remains in correctness readback and graphics teardown.

Install/launch once with USB inserted; allow about5–8minutes. Report smoothness,
quiet audio tone, captions and normal return to the menu or any error. After a
crash or120seconds without progress, relaunch once. Persistent interrupted-native-case /
shared-init / ownership quarantine prevents repeated unsafe native attempts. Prior12/11/10
internal evidence is exported before graphics; each app retains separate state.

Stable V7 and its software playback remain unchanged. This checkpoint does not
enable production hardware decoding or claim real-time support before measurement.
If Onion correctness or throughput fails, preserve results; no unchecked alternate
native mapping or repeat of the full matrix is attempted. Host mocks cannot
establish GPU/CPU coherency; this single physical checkpoint is the required gate
before connecting the adapter to the stable V7 playback/lifecycle.
