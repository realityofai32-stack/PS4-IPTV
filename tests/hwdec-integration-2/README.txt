HWDG00012 / V7 H264 Integration 2 — one corrected integration checkpoint

HWDG00011 repeatedly stopped inside AllocateComputeQueue before decoder
creation. Its module inventory proves GnmDriver was absent. CORE explicitly
loaded it after Piglet and before VdecCore/Vdecwrap/Videodec2. This app restores
that exact prerequisite and independently confirms the loaded module handle.
Every subsequent dependency must succeed; otherwise no queue call is allowed.
This corrects an observed integration omission; physical success is not assumed.

The existing HWDG00011 Session, FFmpeg bridge, bounded SSE NV12->cached I420
copy and Piglet shader UI sources are reused unchanged. Same prebuilt mpv0.34.1,
FFmpeg5 h264_ps4 wrapper, application profile, queue0/0, memory mappings and
frame ownership rules. No alternate queue IDs, firmware patches, OpenGNM,
native-memory texture import, HEVC,4K or production V7 changes.

Same twelve integration cases (the CORE codec matrix is NOT repeated):
software render reference; native sampled I420 and full-screen RGB comparison;
movie24 with quiet procedural audio/captions; seek/reset; stream/resolution
switches;720p30/1080p25/30;30second pipeline4 1080p50/60 rendered streams;
software policy refusal; injected returned-error software replay; local HLS.
Main creates/deletes native resources; first native GOP uses main decode,
later cases exercise the existing experimental codec worker. No worker Decode
was reached in11; its automatic worker quarantine was not evidence of a worker
failure. This version records the shared initialization boundary separately.

Interrupted native initialization through CreateDecoder, or an uncertain return,
quarantines ALL remaining native scenarios on relaunch, marking them SKIP.
It does not march through more scenarios calling the same failing queue API.
Completed scenarios and interrupted results are preserved. A blocked synchronous
native/GL/IO operation cannot be safely cancelled; process restart retains
uncertain GPU-visible resources. There is no blind native retry.

The11 software reference returned EOF but rendered only one frame and recorded
44 drops, during a roughly3second synchronous capture/export. That was not a
real-time PASS. Here a single correctness capture is retained in RAM, compared
there, and exported via the owner actor only AFTER END_FILE/decoder cleanup.
Throughput tests have no framebuffer readback and no per-frame hashing.
The rejected sub-fonts-dir option is removed. mpv's fixed config-dir=/app0/assets
uses its actual0.34.1 fonts-directory discovery; no private config is loaded.

Keep USB inserted; install/launch once, allow about5–8minutes. Observe smoothness,
quiet audio tone and captions; record normal menu return or any error. After a
crash or120seconds without progress, relaunch the SAME application once. Do not
close while progress continues. Remaining native tests are skipped if their
shared initialization failed. No need to reinstall or swap packages.

Before graphics, internal11/10 evidence (including11's primary journal) is
exported to USB with exclusive names. This app's own journal is separate; all
old checkpoints/data remain untouched. Results and breadcrumbs are kept in
/data/V7HWDIAG and exported to USB incrementally. USB captures/screenshots are
for correctness, not GPU utilization/confirmed scanout or perceptual A/V proof.
External network/IPTV/Stremio playback remains uncertified by local-file tests.

collect_results.py USB_CAPTURE NEW_REPORT_FOLDER merges this package's reports.
Do not label capability queries, skipped scenarios or host mocks as hardware
support. Stable V7 software playback and experimental production defaults stay
unchanged. No commit, push, publication or unsafe system modifications.
