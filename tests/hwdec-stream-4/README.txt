HWDG00008 / STREAM-4 — short correctness, sustained decoding, explicit shutdown

Install separately; USB inserted. Run ONCE. No V7 Player changes or software fallback.
Leave the old V7-HWDIAG-case.txt unchanged; it is ignored. Default is mode=validate.
The screen remains blank. Expect about one minute, not the earlier long SHA test.
If still open after THREE MINUTES, record the elapsed time and any PS4 error code,
close via system menu, preserve USB and return it for review. Do not repeat.

First recover HWDG00006 and HWDG00007 internal logs to NEW exclusive USB aliases.
If fuller internal evidence or a prior full success summary is recovered, exit
without another decode test (RESULT RECOVERY_ONLY). Return USB for review.

Default validate:
  1. First closed GOP: 47 H.264 frames, exact pixel SHA256 for every picture,
     full metadata/order/timestamp checks, first/last I420 images, empty Flush,
     DeleteDecoder, ReleaseComputeQueue and all direct mappings freed.
  2. Fresh decoder/queue using the SAME initialized modules and native settings.
     All1440 frames (60s video), decoded as fast as possible. Every frame still
     checks buffer bounds, picture metadata, timestamps, attachment and exact
     display order/uniqueness/count. No pixel readback, SHA or picture exports
     during this phase. This phase is NOT an all-frame pixel correctness claim.
     Empty Flush, decoder/queue/memory cleanup again, then request app exit.

Optional isolation using a USB-root file V7-HWDIAG-STREAM-4.txt containing ONLY:
  mode=shutdown     Short47-frame pixel test, Flush, full native cleanup and exit.
  mode=throughput   Only1440-frame metadata/count/order test, cleanup and exit.
  mode=validate     Default: both phases in separate decoder lifetimes.
Do not run optional modes yet unless the captured evidence calls for them.

Every setup/correctness/Flush/teardown native operation retains durable paired
breadcrumbs. The sustained phase instead syncs progress and batch boundaries
at24-frame intervals. An interrupted batch identifies a bounded input range,
not the exact last native call. API time aggregates and latency p95/max are
reported separately from wall time; measured throughput includes instrumentation
and excludes presentation/rendering/audio. This is not a real-time playback test.

Each phase has a120-second COOPERATIVE budget and10-second API-return overrun
check. Neither safely interrupts a blocked synchronous SDK/filesystem call.
No cancellation, kernel patch, new decoder thread, or freeing active GPU memory.
After all native cleanup: SHUTDOWN READY, RESULT PASS and durable exit request.
A non-returning exit call alone cannot prove normal process closure; user-observed
closure and absence of a PS4 error remain part of the shutdown validation.

USB: V7-HWDIAG-HWDG00008-runNNNNNN.log, recovery aliases and47-frame test pictures.
Expect both PHASE PASS records, two FLUSH DRAIN PASS, two CLEANUP PASS, RESULT PASS,
and app closure. Recovery-only and shutdown-only have different explicit results.
Return USB to PC. No1080p50/60 or V7 integration until sustained24/shutdown pass.
