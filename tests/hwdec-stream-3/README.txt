HWDG00007 / STREAM-3 — recover internal logs, finish 1080p24 verification

Install separately; insert USB; leave V7-HWDIAG-case.txt unchanged (ignored).
Run ONCE. The screen remains blank. Allow up to15 minutes for the decoder loop,
plus startup/recovery time. The earlier diagnostics ran at about2 verified fps
with heavy verification/logging, so6 minutes was insufficient for1440 frames.
If still open after17 minutes, close via system menu and preserve USB. Do not
repeat or assume that a close-time PS4 error identifies a decoder failure.

First, copy HWDG00006 internal logs under new exclusive USB names:
  <original log>.recovered-by-V7-HWDIAG-HWDG00007-runNNNNNN.log
The original USB/internal files are never overwritten. The old exporter skipped
existing USB filenames, so those older mirrors might be incomplete. If an
internal log contains more bytes than the old USB mirror, or claims full1440/
cleanup/result success, this app exits after recovery without another decoder
run, so the new evidence can be reviewed first. RESULT RECOVERY_ONLY is not a new PASS;
return USB for independent frame/hash/order verification.

Otherwise run the SAME Sintel corpus/settings: 1440 frames, High4.1/ref4/B3,
DPB4/pipeline1, main/Piglet/Gnm/FIX2, native queried mappings and buffer lifetime.
Every visible frame still requires its exact SHA-256 reference and valid
metadata/PTS/DTS/attachment. No software decoder, V7 renderer or mpv/FFmpeg.

Informational log records share writes. Every native BEFORE/AFTER and completed
frame verification remains a synced durability barrier; all records are retained.
Absolute timestamps, progress/ETA every24 frames and phase totals distinguish
Decode/GetPictureInfo, copy, SHA256 and logging IO. API duration excludes logging;
input-to-return latency includes diagnostic gaps and is not display latency.

Bounds: 15-minute cooperative run limit;10-second API-return overrun detection.
These checks run between completed operations; synchronous blocked firmware or
filesystem calls cannot safely be cancelled. No thread cancellation, GPU-memory
free while native work is in flight, kernel patch or decoder-thread change.
The normal exit is requested through initialized SystemService; if exit returns
or persistent logging fails, use ordinary process termination rather than an
infinite blank-screen wait. Last durable operation remains available for review.

Logs: V7-HWDIAG-HWDG00007-runNNNNNN.log; first/last/mismatch I420 pictures beside
that log. Expect STREAM PASS frames=1440, CLEANUP PASS, RESULT PASS and normal
exit, or explicit recovery-only/timeout/error records. Bring USB back to PC.
1080p50/60 and V7 integration stay gated. Timings are not production FPS claims.
