HWDG00011 / V7 H264 Integration 1 — ONE focused console application
Experimental candidate; stable V7 software playback is unchanged.

Install this package once. Keep USB inserted and launch. It automatically tests
V7's existing mpv0.34.1 / FFmpeg5 / Piglet YUV renderer with a CORE-derived native
AVC adapter. Initialization/destruction stay on graphics MAIN. The first native
GOP uses the physically proven main-thread baseline. Later cases exercise a
dedicated codec thread (upstream Moonlight creates the decoder before starting
its decode worker), keeping long native calls away from rendering. This Piglet
thread handoff is experimental until this test. A worker crash/returned error
quarantines worker execution; relaunch resumes remaining cases on MAIN. No
OpenGNM or kernel modifications. Compressed AUs are retained in a
depth+1 WB ring through the native pipeline retirement boundary; output-buffer
acceptance never controls input lifetime.
Expected duration5-8 minutes. Screen shows test, result counts and elapsed time.

Twelve cases: software render reference, native I420/whole-frame correctness and
rendered RGB comparison, movie24 with audio/subtitles, seeking, resolution/stream
switching,25/30fps, sustained pipeline4 sports50/60 rendering, software refusal,
injected returned-error software replay, and local HLS/audio demux. Sports is
synthetic native-rate stress. Pixel samples are separated from timing; full
screen readback occurs only for the first software and native GOP displays.
HLS is LOCAL FILE HLS: external HTTP/TLS/provider integration is not claimed.
Subtitle/audio observations and A/V sync metrics do not establish perceptual
quality. Report whether audio, captions and video looked/sounded correct.

The existing FFmpeg h264_ps4 wrapper and mpv's software replay are reused. No
software fallback is invented inside native decode; isAccepted is output buffer
ownership, never a reason to resend an input AU. Unsupported stream shapes use
software. Main10/HEVC/4K/HDR/experimental GPU imports stay disabled.
CPU copy is bounded SSE NV12 staging -> cached I420 -> the existing GPU YUV
shader, avoiding the CORE suite's slow CPU RGBA conversion/upload.
Direct zero-copy import into Piglet is not claimed from extension names alone.

Before any new graphics initialization, the app recovers available internal
HWDG00010 logs/reports, and audits relevant exports via lookup without calling
native graphics entry points. No USB10 log means the old exact crash operation
is UNKNOWN until fuller evidence exists; do not label it a decoder failure.

After a crash or 120 seconds without progress, close if necessary and relaunch
this SAME app, without reinstalling or moving USB. Completed cases do not
repeat; interrupted cases stay INTERRUPTED and remaining independent work
continues. A blocked SDK or filesystem call cannot be cooperatively cancelled.
An uncertain native return retains resources and exits for process recovery.

Results append internally under /data/V7HWDIAG; per-case exclusive JSON, journal,
raw captures and log are exported to USB. Old records never change. A later
launch exports internal backups. The journal is the same checksummed/torn-write
implementation tested in CORE. Record normal return to the PS4 menu or any
error code; an exit request cannot prove normal termination.

Rendering is prepared ahead of the mpv target and swapped at the target time.
GL finish/render/swap-call timings are CPU observations, not GPU utilization or
confirmed scanout. Nonzero/unavailable drop counters cannot earn a real-time
PASS. No repeated CORE codec matrix, HEVC, 4K, interlace or OpenGNM experiment
is included. Total time depends on fallback and restarts; individual budgets
are bounded, except non-interruptible native/graphics/filesystem calls.

Host consolidation after this session (new output folder):
python3 tests/hwdec-integration-1/collect_results.py USB_OR_CAPTURE NEW_REPORT_DIR
Corrupt/torn journal records and missing reports are reported explicitly.
Source, borrowed ABI headers and linked archive identities namespace resume
state. Rebuilding a different binary cannot silently reuse prior PASS records.
