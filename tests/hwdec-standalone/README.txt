V7 Compute Queue Diagnostic — STANDALONE-1
========================================
Purpose: determine whether AllocateComputeQueue works outside V7 Player.
This is a diagnostic, not a V7 fix. No physical result is claimed yet.

Build:
    bash scripts/build-hwdec-standalone.sh
    bash scripts/build-hwdec-standalone.sh piglet

Headless package: build/hwdec-standalone-headless/IV0001-HWDG00001_00-HWDG000010100000.pkg
Piglet control:   build/hwdec-standalone-piglet/IV0001-HWDG00002_00-HWDG000020100000.pkg
Title IDs HWDG00001 and HWDG00002 install alongside V7 (IPTV00002).
Both use /data/V7HWDIAG/. Neither reads or writes /data/PS4IPTV/.
Both have APP_VER 01.00. Neither links V7, libcross2d, mpv or FFmpeg.
The headless package also has no SDL, Piglet, GnmDriver or VideoOut link dependency.
The optional control links the installed SDL2 port to create a bare ES2 context.

First hardware test (default, no configuration file required):
  1. Copy the headless .pkg to a USB stick, verify SHA256SUMS.txt, safely eject it.
  2. Keep that USB stick in the PS4 while testing; install and start
     "V7 Compute Queue Diagnostic". Close V7 first.
  3. The app has no UI. A blank/loading screen is expected. On a normal return,
     it requests exit to the PS4 home screen. If it hangs, close it from the
     system menu; if it crashes, record the error code.
  4. Bring back the stick's V7-HWDIAG-*.log files. The file is synced before and
     after every direct native operation, including module loads and teardown.
     "BEFORE AllocateComputeQueue" with no matching AFTER localizes the failure.
     "QUEUE PASS" proves queue creation. "RESULT PASS" also proves queue release.
     Neither proves decoding or rendering.

Logs:
  /data/V7HWDIAG/V7-HWDIAG-<title>-run000001.log, run000002.log, ...
  Mirrored directly to USB using the same unique name, when a writable stick
  is visible through /usbN, /mnt/usbN or the sandbox-word view. Existing files
  are never replaced or rotated. Every launch also exports older internal logs
  to USB, so a run with no stick is recoverable. An internal logging failure
  stops further native experiments. A USB failure leaves the internal log active.
  If USB is absent, retrieve the internal directory with the console's file
  manager, or insert USB and launch again. A fresh log is created before the
  next queue attempt; older results remain safe even if that attempt crashes.

Optional controls (one case per fresh process, no automatic retry):
  Put V7-HWDIAG-case.txt in the USB root; with no USB the app reads that file
  under /data/V7HWDIAG/. It contains whitespace-separated tokens, for example:

      thread=pthread display=none modules=fix2 decoder=0

  Accepted tokens:
      thread=main       default: initialize on main
      thread=pthread    V7's imported pthread API, requested 8 MiB stack
      thread=native     explicit scePthread API, requested 8 MiB stack
      display=none      default: no display initialization
      display=videoout  independent XCloud4/OpenOrbis direct VideoOut control
      gnm=0             default: do not explicitly load GnmDriver
      gnm=1             explicitly load libSceGnmDriver before queue work
      modules=fix2      default: Core 0x80000015, wrap 0xD0, Videodec2 0xCF
      modules=xcloud    only Videodec2 0xCF, as XCloud4's local sample loader
      decoder=0         default: queue only, then release
      decoder=1         after QUEUE PASS, create/delete the smallest proven
                        decoder: 640x368 Baseline level 3.0, four references,
                        pipeline depth 1, affinity 0x3f, priority 700.

  Queue creation has no resolution/profile/DPB arguments. These enter only in
  the optional decoder stage; reducing resolution cannot change the queue's
  own configuration. No access unit is submitted and no pictures are allocated.

Suggested order:
  A. Headless, default case.
  B. If A passes: headless with thread=pthread; compare main and worker.
  C. If B fails: headless with thread=native; compare imported/native APIs.
  D. If A fails: headless with display=videoout; compare with a tested upstream
     display environment. Separately try gnm=1 with display=none to isolate
     explicit GnmDriver loading. Return to default tokens between controls.
  E. If A and B pass: start the separate Piglet control first on main, then
     thread=pthread. It creates a current context without V7/mpv/FFmpeg.
     display=videoout is refused in that package to avoid two display owners.
  F. Only after queue success, optionally use decoder=1 on the passing case.

Interpretation:
  - A failure in the headless queue proves the fault is reproducible without
    V7's engine, mpv or FFmpeg. It does not identify a firmware defect; module
    initialization, SDK/runtime, process credentials and native prerequisites
    still need investigation.
  - A pass makes V7's integration/larger runtime the next target, but does not
    by itself blame Piglet, its queue ID, or a worker thread.
  - A/B difference implicates thread-dependent initialization.
  - Headless pass/Piglet failure implicates module/context initialization;
    both passing leaves live rendering, mpv, ordering and other V7 state open.
  - Explicit-Gnm or VideoOut-only success suggests a missing environment
    prerequisite; it is evidence for a follow-up, not an automatic V7 patch.

The Piglet control does not draw or submit a render loop. It tests a current
context on main, including when native work runs on the worker. It cannot
rule out a conflict that requires concurrent rendering or an mpv context.
No alternative compute pipe/queue is guessed. No kernel modifications,
privilege changes, firmware patches, watchdog cancellation or native retries.
Failed native ownership is retained until process exit. No input streams,
accounts, provider settings or network credentials are packaged.

See NOTICE.txt for the GPL-compatible upstream declarations and sequence.
Native IO used to bootstrap/transport logs is intentionally not recursively
traced. SDL's internal operations are covered by the before/after SDL calls
in the optional control; every direct native call in the probe is traced.
