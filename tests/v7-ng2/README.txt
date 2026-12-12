V7 PLAYER NG2 EXPERIMENTAL - ONE CONSOLE SESSION (about 45 minutes)

Install V7-PLAYER-NG2-EXPERIMENTAL.pkg over V7 (IPTV00002, 00.50). Do not uninstall V7 and do not delete
/data/PS4IPTV. Copy the validation-media-ng2 folder to the USB stick (keep NG1's validation-media there too). Keep the
stick in until step 9 is done. Write down anything wrong, with the time. Technical info: OPTIONS > Technical info.

If V7 closes by itself, start it again and go on with the next step. Do not turn the feature back on that was in use.
V7 turns it off itself at the next start (it can also do this after you close V7 from the PS menu during playback).

1. LOOK (5 min). Home with a pale, a dark and a colourful poster: the light must stay close to the poster's edge, take
   its colours and show no haze, bands or white cloud. Press Up to the header, go to Settings: its name must stand left
   of the icons, not on the poster. Open a film page and a series page. Please take a screenshot of Home.
2. UNCHANGED DECODER (3 min). Settings > Playback: hardware decoding ON, "extended" OFF, Picture Original, Motion
   smoothing Off. Play NG1's file 1 for a minute and seek twice. Expected: "Hardware (PS4)", no errors.
   Then play NG2's file 1: it must say Software, "5 reference frames need the extended mode" (no 10-bit text).
3. EXTENDED DECODER (8 min). Turn "Hardware decoding: extended" ON. NG2 file 1 to its end, then again with five seeks
   (forward and back). NG2 file 2 the same way. Expected: "Hardware (PS4) ... extended mode". Write down decode / copy
   ms, dropped frames, wrong colours, blocks or jumps. Then NG1's file 6 (Sintel, internet), about 2 minutes.
   Then turn "extended" OFF again.
4. PICTURE (6 min). NG2 file 6, OPTIONS > Video enhancement > Picture: TV clean-up, Cinema, Crisp, about 20 s each, with
   "Show original" on and off. Then Cinema on NG1's file 1. Write down "Picture processing" (ms per frame, and
   whether it says "reduced: too slow"). Look for halos, smeared faces or trails.
5. MOTION SMOOTHING (12 min). Picture Original. For each: one minute, then write down the whole "Motion smoothing" line
   and the dropped frames:
     a. NG2 file 4 (720p25), Double          b. NG2 file 4, Match screen
     c. NG2 file 3 (1080p25), Double         d. NG1's file 1 (1080p24), Double
   "Created" frames are real. "Off - reduced: too slow" is a useful result: V7 gave up because the PS4 was too slow.
   Compare c with NG2 file 5, the same scene in real 50 fps. Watch the ball, the players' edges, the crowd and the
   lines, and check that the sound stays in sync. KNOWN: a small ball next to a player can be partly cut off. Seek and
   pause once with smoothing on.
6. YOUR IPTV (6 min). A football channel for 5 minutes with Picture TV clean-up, smoothing Off. If it is below 31 fps
   and progressive, try Double for a minute. Interlaced or 50 fps channels say why smoothing does nothing. If the
   decoder changes to Software during a channel, write down the time and the reason, then open a film: hardware
   decoding should work again. Open a radio channel right after a TV channel: it must start.
7. SOUND (1 min). NG1's file 1: Technical info must show the source (5.1) and the real output ("Stereo PCM ... mixed
   down from 5.1"). V7 has no surround output and no passthrough.
8. CLOSE TEST. Picture Original, smoothing Off, extended OFF, hardware ON. Close V7 from the PS menu on Home, then again
   10 s into NG1's file 1. Write down whether CE-34878-0 appears each time. V7 may turn hardware decoding OFF at the
   next start. That is its safety check, and it can happen after a normal close too.
9. Start V7. Settings > Advanced > Copy log to USB. Leave with V7's own Exit. Wait for the PS4 menu. Remove the stick
   only then (last time the stick was not cleanly unmounted).

Bring back: V7-Player-log-*.txt, V7-HWDIAG-*.log, V7-Player-HW3-lifecycle-*.bin, the screenshot and your notes. Log
names still say HW3: use the dates and the newest run numbers. Logs can contain your provider's address: do not share
them publicly.

Only PC tests have run on NG2's changes. Nothing new in NG2 has been on a console. Extended decoding, picture filters
and motion smoothing are experimental and off by default.
