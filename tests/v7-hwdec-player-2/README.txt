V7 PLAYER HW2 EXPERIMENTAL — CONSOLIDATED FULL PLAYER

Install V7-PLAYER-HW2-EXPERIMENTAL.pkg over V7 Player (IPTV00002,00.50).
Do not uninstall V7 or delete /data/PS4IPTV. Existing profiles, history, downloads
and settings stay. Hardware remains optional; the verified HW1 pipeline4/WB Onion
Session, FFmpeg wrapper and prebuilt playback libraries are retained.

One console session, one installation (~10 minutes). Keep USB inserted throughout.

1. Check normal Home artwork and Discover. Discover: L1/R1 changes All/Movies/
   Series; Up/Down changes collection, Left/Right selects a title; L2/R2 pages;
   Cross opens normal details; Triangle opens the complete Movies/Series catalog.
   Check long Turkish titles, missing artwork, return from details and focus.
2. Local Media: open the bundled Playback validation folder and the USB drive.
   Confirm the five MP4s appear. OPTIONS > Playback tools also provides a direct
   Playback validation picker, independent of enumeration, using the SAME player.
   OPTIONS > Open a stream address preserves HTTP(S)/HLS link playback; .strm files
   still work. The overlapping permanent Stream link row is removed.
3. Enable hardware in Settings > Playback. Through the direct validation picker,
   play24fps to EOF (30s),30fps to EOF (10s),50fps to EOF (30s),60fps to EOF (30s).
   The sports clips are synthetic testsrc2 stress, with a quiet AAC test tone.
   Their video packets are unchanged from HW1's package. Use the24fps clip to
   check seeking and the adjacent SRT subtitle via normal subtitle controls.
   Play the8-reference software control, then24fps again to check stream switching.
4. Check one normal IPTV movie/series, audio/Turkish track switching, subtitles
   and seek. No need to repeat the already successful codec matrix.
5. Test these FOUR shutdown conditions in the SAME console session (relaunch
   between cases, no package reinstall or USB transfer):
      a. Hardware ON, video actively playing -> PS menu > Close Application.
      b. Hardware ON, stop/back to V7 Home -> PS menu > Close Application.
      c. Hardware OFF, video actively playing -> PS menu > Close Application.
      d. Hardware OFF, V7 Home -> PS menu > Close Application.
   Record whether each returns normally or displays CE-34878-0. Do not repeatedly
   force hardware ON after a crash: the existing crash guard may disable it.
6. Relaunch; Settings > Diagnostics > Copy log to USB. Also test V7's own normal
   Exit once. Return to the PS4 menu before removing the USB stick.

Logs: new native V7-HWDIAG-V7PLAYER-HW2-*.log mirrors automatically; normal V7 logs
use the existing Diagnostics export. V7-Player-HW2-lifecycle-run*.bin is an extra
signal/thread/shutdown trace, also backed up in /data/PS4IPTV/logs; previous traces
are exported on relaunch. Bring all of these back. The older hwdec-crash.txt from
an early queue experiment is historical, not proof of a new HW1/HW2 decoder crash.

HW1 verified real1080p movie/series playback, not this shutdown correction or
1080p50/60 integration. HW1's logs cannot name the exact CE fault instruction.
HW2 fixes a concrete screen/App lifetime defect, implements deferred close
requests and complete owner-thread teardown, and adds breadcrumbs that distinguish
remaining failures. Fatal faults are recorded then re-raised, not hidden. SIGKILL
cannot be intercepted; a blocked synchronous SDK call cannot be safely cancelled.
HEVC/4K/HDR/interlaced hardware and undocumented GPU imports remain disabled.

Published0.5.0 hero artwork policy/layout is retained; a gradient blending defect
is corrected. Discover uses provider titles, real dates, existing favorites and
provider collections; ratings are labeled as source ratings. Distinct playback
variants are preserved. No fabricated recommendations, ratings or metadata.

All previous checkpoints/data/history are retained. No commits/push/publishing.
