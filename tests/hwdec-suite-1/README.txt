V7 HW VALIDATION SUITE — HWDG00009 core / HWDG00010 experimental GPU
Install both packages once. USB inserted. Run CORE first, then GPU companion.
Optional USB file V7-HWDIAG-SUITE-1-options.txt containing advanced=1 enables
all core experimental cases without controller input. Otherwise core starts
after 15 seconds; SQUARE enables experimental AVC tests and HEVC query.
Experimental features default off. The separate GPU companion is opt-in by launch.
Expected total time 20-35 minutes, longer if hardware is slow; progress and ETA on TV.
No network, V7 playback, FFmpeg software decoder or shader-compiler patches are used.

After a crash or 90 seconds with no progress, close if needed and RELAUNCH THE SAME
app. Do not reinstall or move USB. The interrupted test is marked INTERRUPTED and
quarantined; completed tests are retained and independent tests continue.
Cooperative limits do NOT cancel a blocked synchronous native/filesystem call.
A passive watchdog records overdue observations, never frees active GPU memory.
If process initialization itself repeatedly fails, it is quarantined and reports
are exported instead of retrying an unsafe setup indefinitely.

Every scenario has a durable BEGIN/result journal record in /data/V7HWDIAG.
Native setup, correctness and teardown retain durable call breadcrumbs. Throughput
uses periodic progress/batch boundaries, with no CPU pixel readback or SHA per frame.
Correctness tests validate selected WHOLE frames (first pictures, middle, last), plus
all-picture metadata, identity, order and timestamps. They do not hash every frame.
Throughput and pacing tests never claim full-pixel verification of every frame.

Thirty H264 matrix fixtures:720/1080 x24/25/30/50/60 x low/medium/high bitrate.
Baseline/Main/High and refs1/2/4 are distributed across the bitrate matrix.
Measured encoded bitrates, SPS, per-picture SHA and source/license are in manifest.
Sintel is licensed movie footage, frame-rate converted for TV cadence. Native-rate
50/60fps motion uses a clearly synthetic sports stress pattern, not real sports TV.
Extra experimental tests cover higher refs, AVC1440/2160, MBAFF, Reset/IDR seeking,
empty-AU recovery and pipeline4. The MBAFF fixture marks25fps source frames
interlaced; it is a coded-format probe, not a deinterlacing/50-field-motion test. Decoder/queue/memory recreation occurs per session;
resolution/stream switching is tested through that safe recreation, not guessed
in-place sequence handling. Stability tests process7200 movie and7200 sports frames.

Queries, decoder creation, decoded-pixel correctness and rendering are distinct.
HEVC Main8 uses the upstream Moonlight DX32-byte extra config, CTU alignment and
extended output ABI, and only proceeds when PS4 Pro is confirmed. Main10 query is
not Main10 decode support. Main10 output, HDR10 output and codecs without credible
PS4 hardware evidence are explicitly SKIP. No guessed format values or HDR ABI.
Core compares scalar CPU transfer with bounded XCloud-derived SSE4.1 staging
and SSE2 BT.709 conversion. These are independently pixel-tested on the host.
Core uses proven precompiled pPlay/Piglet UI shaders and CPU NV12->RGBA rendering.
The GPU companion uses pinned OpenGNM and Moonlight DX shaders for direct NV12
texture binding, correct pitch, GPU conversion, EOP completion and VideoOut.

Reports: V7-HWDIAG-HWDG0000[9|10]-runNNNNNN.log and exclusive .summary.json/.txt,
journal-before/final exports, pictures and passive-watchdog traces. Internal
append-only backups survive missing USB and are exported on later launches.
No completed case repeats automatically. No files are deleted or overwritten.

PASS applies to the named test scope only. GPU utilization is not measured;
process CPU time and native allocation sizes are recorded where available.
Rendering timing includes transfer/conversion/submission/flip, not photon latency.
Process CPU deltas cover setup/decoding/cleanup; decode-loop elapsed time is a
separate interval. RSS is reported in native units, never guessed as megabytes.
A non-returning exit request does not prove normal shutdown: report whether each
app returned to the PS4 menu without an error. Return USB after BOTH apps finish.
Stable V7 software playback remains unchanged; all production HW paths stay off.
