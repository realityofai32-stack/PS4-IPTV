HWDG00006 — isolated 1080p24 H.264 movie / sustained correctness test

Install this separate app and launch with USB inserted. Keep the old USB
configuration unchanged: it is ignored. Allow several minutes; logs are synced
around every native operation. Blank window and normal exit are expected.
Normal exit alone does not mean PASS. Preserve USB on any crash or failure.

Sintel movie excerpt, source seconds 6..36, re-encoded 1920x1080 at24fps,
High4.1/CABAC/ref4/B3, no B pyramid, coded1920x1088/crop8, BT.709 limited.
720 real-content frames, replayed twice without overwriting compressed input:
1440 AU submissions / 60 nominal video seconds in one decoder session.
Piglet + explicit GnmDriver + FIX2 modules, queue0/0, pipeline1, DPB4.
Eight owned output buffers; native queried capacities retained; mapped metadata
margin added. No V7 engine, mpv, FFmpeg or software fallback in the application.

Each output must have valid native metadata/PTS/DTS/attachment and known buffer
ownership. All visible Y/U/V pixels are hashed with SHA-256 against the exact
host-decoded frame. Both bounded1080/1088 NV12 storage-height interpretations
are considered; matching hashes resolve the layout, which must remain stable.
Detect missing/duplicate/error pictures; drain delayed B frames; delete decoder,
release queue and every direct-memory block before normal SystemService exit.
SPS-derived optional fields may be omitted; immutable bitstream SPS and exact
pixel hashes establish geometry. Contradictory populated metadata still fails.
The native IDR flag is advisory: physical13.02 returned0 for a bitstream-verified
IDR with bit-perfect pixels. Bitstream NAL types are recorded independently.

USB/internal log: V7-HWDIAG-HWDG00006-runNNNNNN.log
First/last verified visible I420 pictures are saved beside the log as
.frameNNNNNN-1920x1080.yuv (3110400 bytes; Y stride1920, U/V stride960).
Expected SHA-256 hashes and input provenance: assets/manifest.json in package.
Look for STREAM PASS frames=1440, CLEANUP PASS, RESULT PASS and normal exit.
A successful exit ends with BEFORE sceSystemServiceLoadExec(exit), no AFTER.
Elapsed time includes synchronous logs, IO and hashing, so it does not establish
real-time24fps playback. No audio or video presentation is exercised.

Return USB to PC for analysis. 1080p50/60 sports tests follow only after this
physical24fps correctness/stability gate passes. V7 integration remains gated.

STREAM-2 corrects only the crop-validation units in the earlier test.
Physical13.02 returned bottom crop8 pixels for coded1088/visible1080. The old
check compared that to SPS syntax4 chroma units and stopped after one bit-exact
picture. This app expects8 pixels. All corpus bytes, frame hashes, initialization,
profile, allocations and decoder arguments remain unchanged. No50/60 test yet.

Per-call synchronous Decode/Flush durations exclude diagnostic IO; input-to-API-
return latency includes intervening diagnostic gaps and is not display latency.
Total loop time includes all verification/logging. Clock reads are measurement
bookkeeping within the existing durable call envelope. No real-time FPS claim.
