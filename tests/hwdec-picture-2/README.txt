V7 H264 Picture Diagnostic 2 / HWDG00004

This corrects the picture-1 bounds check using the physical 13.02 result.
The old run created a decoder and returned a valid picture, then RESULT FAIL
rc=-111 before comparing/saving pixels. No picture file existed in that run.
This is still the 640x368 gate, not a 1080p or V7 integration checkpoint.

Install the separate HWDG00004 package and launch with USB inserted.
Leave V7-HWDIAG-case.txt unchanged: this app ignores the old queue-control
configuration, including decoder=0. It fixes main/Piglet/GnmDriver/FIX2/small.
A blank window and automatic normal exit are expected; correctness is in logs.

One 2199-byte Annex-B IDR AU, 640x368 Constrained Baseline level3.0,
DPB4/pipeline1/affinity0x3f/priority700, queue0/0, optimize=true/check=false.
Same input, reference, ABI, native initialization, queried allocations, decoder
arguments and ownership/cleanup as picture-1. No software decoder is linked.

Native output may report the full offered capacity. Validate pointer ownership,
pixel extent <= returned span <= offered capacity <= mapped allocation. Keep
OutputInfo unchanged for GetPictureInfo; do not guess a native metadata offset.
For this bounded test, retain a mapped-tail guard for the metadata extent too.
Copy pitched NV12 to visible I420, compare EVERY byte including Y/U/V color
planes, log per-plane hashes/strides, and save pixels before native metadata
retrieval. Full PASS additionally requires valid metadata/timestamps and cleanup.

Logs: /data/V7HWDIAG/V7-HWDIAG-HWDG00004-runNNNNNN.log plus USB root mirror.
Picture: <log filename>.picture-640x368.yuv beside that log, raw I420/Y+U+V.
Expected bytes 353280; Y stride640, U/V stride320. FNV-1a bdf811bc371be341.
Expected SHA-256:
283a8698778a9b1f64d156d35ca5626101f8ef45b7dadf17c127777b43c3ff9d

Inspect PIXELS PASS, saved picture, AFTER GetPictureInfo rc=0, valid AVC
metadata, PICTURE PASS, CLEANUP PASS, RESULT PASS and observed normal exit.
Normal exit ends with BEFORE sceSystemServiceLoadExec(exit), without AFTER.
Saved mismatches and native-metadata failures remain diagnostic evidence;
PIXELS PASS alone does not mean the entire test passed. Existing files are
never overwritten. If crash/hang occurs, preserve USB and close via system menu.

Return USB to PC. Pixel/metadata correctness is NOT yet physically verified.
Only after this small-frame gate passes should 1080p24 movie tests exercise
High-profile CABAC/B-frame reordering, reference counts and sustained decoding;
subsequently progress to 1080p50/60 sports. No V7 integration is authorized by
one decoded frame alone. All prior checkpoints and software playback stay intact.
