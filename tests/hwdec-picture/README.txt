V7 H264 Picture Diagnostic 1 / HWDG00003

Install the separate diagnostic package; launch with USB inserted.
Keep V7-HWDIAG-case.txt unchanged: this app intentionally ignores the legacy
queue-control config and always runs main + Piglet + GnmDriver + FIX2 modules.
In particular decoder=0 in that old file does NOT disable this picture test.
A blank window and automatic normal exit are expected. Do not launch V7.

Exactly one 2199-byte Annex-B access unit, 640x368 Constrained Baseline level
3.0, DPB 4, pipeline 1, affinity 0x3f, priority 700, queue 0/0, check false.
CPU/shared/input/compute onion; GPU/output garlic; minimum 16 KiB mapping.
Query -> queue -> decoder memory -> buffers -> CreateDecoder -> Decode ->
bounded Flush only when needed -> GetPictureInfo -> NV12/I420 comparison ->
DeleteDecoder -> release queue -> unmap/release blocks -> SystemService exit.
The installed SDL/Piglet context remains current throughout, as in the passing
control. No draw loop, media stack, software decoder or playback integration.

Persistent internal logs: /data/V7HWDIAG/V7-HWDIAG-HWDG00003-runNNNNNN.log
USB mirror: same filename at USB root. Exclusive files; history not replaced.
The visible decoded I420 picture is saved beside the log with suffix
.picture-640x368.yuv, including when its bytes differ from the reference.
Expected size 353280; FNV-1a bdf811bc371be341; SHA-256
283a8698778a9b1f64d156d35ca5626101f8ef45b7dadf17c127777b43c3ff9d.

PASS requires valid metadata/timestamps, exact pixels, saved internal picture,
and successful decoder/queue/memory cleanup. Normal exit ends with BEFORE
sceSystemServiceLoadExec(exit), which cannot write AFTER when it succeeds.
If it crashes/hangs, stop the app through the system menu and preserve USB;
last durable BEFORE identifies the in-progress operation, not a fault PC.
Do not repeatedly retry native crashes. Bring USB back to the PC for analysis.

Physical PS4 decoding is NOT yet verified. Do not test 1080p or integrate into
V7 until this package's physical logs AND saved reference picture pass.
