V7 PLAYER NG3 EXPERIMENTAL - ONE CONSOLE SESSION (about 50 minutes; 15 to 20 of them run by themselves)

PREPARE (on the PC)
  Copy to the top of the USB stick: the folder validation-media-ng3 (504 MB). Keep the older folders. Eject the stick
  properly (last time it was not cleanly unmounted).
  Install V7-PLAYER-NG3-EXPERIMENTAL.pkg over V7 (IPTV00002, 00.50). Do not uninstall V7, do not delete
  /data/PS4IPTV. Install V7-GPU-LAB.pkg too (VGPU00001, a program of its own: it never touches V7's data).
  Leave the stick in until step 7 is done and the PS4 menu is back. Write down anything wrong, with the time.

1. QUICK LOOK (3 min). Start V7. Home, a film page, Settings: do they look as before? Settings > Playback > Motion
   smoothing must name your screen's rate (59.94 Hz) after a moment, and say that Double is even for 30 fps only.

2. CONSOLE TEST (15 to 20 min, no input needed). Settings > Advanced > Console test > X (Start / continue).
   It measures the processing and the decoders, compares the hardware decoder's pictures with a software decoder's, tries
   the extended decoder at depth 1 to 4, checks the sound formats (silently) and then plays 14 short videos.
   - If V7 closes by itself: start it, go to the same page, press X again. The step that closed it is not repeated.
   - If nothing moves for 5 minutes: close V7 with the PS button, then do the same.
   - Please WATCH the videos. The line at the top says which one it is. The test cannot see a picture: note for each
     video whether it was smooth, and whether anything broke (torn edges, double objects, wrong colours, no picture).
   - "failed" and "skipped" are useful results too. Yellow rows are the ones to look at.
   At the end the page says "Finished". Take a photo of it. The results are on the stick: V7-NG3-results.txt.

3. YOUR EYES (10 min). Motion smoothing is what changed most. Play the football channel or the film in which you saw
   torn or distorted pictures with NG2:
     a. smoothing Off       b. Double       c. Match screen       (OPTIONS > Video enhancement)
   For each: one minute, then write down the "Motion smoothing" and "Smoothing load" lines (OPTIONS > Technical info)
   and whether you still see what you saw before. Look at two things above all:
     - the moment a scene or the camera changes, also between dark scenes: the two pictures must never be mixed, not
       even for an instant (smoothing leaves such moments out).
     - patterns that repeat: seats, fences, nets, striped shirts, mown grass, advertising boards.
   Small see-through patches at fast hands, legs and feet are a known limit. Then 2 minutes with Picture: TV clean-up,
   once with "Show original" on and off.

4. EXTENDED DECODER (5 min). Settings > Playback: hardware decoding ON, then "Hardware decoding: extended" ON. Play a
   widescreen film that was too slow with NG2 and write down the "Decoder" line (depth, share of a frame's time) and
   the dropped frames. If depths were proven in step 2, it should use the highest one. If it is still too slow, V7
   changes to software by itself after some seconds and says so. Then turn "extended" OFF again, and hardware
   decoding back to what it was.

5. LIVE TV AND STREAMS (7 min). Everything off. A channel for 5 minutes, then change channels quickly a few times. V7
   now keeps playing from its buffer when a single request fails. Write down interruptions with their time.
   Only if one of your film sources has streams with several languages: start such a film with Turkish set in
   Settings > Audio & subtitles > Preferred audio language. It must begin at its beginning. Change its sound once
   (OPTIONS > Audio; the picture may pause briefly), leave it and continue it from Home: it must go on where you left
   it, not end or jump.

6. LOGS, then CLOSE TEST. Settings > Advanced > Copy log to USB. Leave V7 with its own Exit and wait for the PS4 menu.
   Start V7 once more and close it from the PS menu on Home: write down whether CE-34878-0 appears.

7. GPU LAB (about 3 min). Start "V7 GPU Lab". The screen stays black at first, then coloured squares appear; it
   closes by itself. This is the only part that could freeze the console, so it comes last.
   - If it closes early: start it again (the step that closed it is not repeated), until it says "finished".
   - If it asks for a restart of the console: restart it, then start the lab again.
   - If nothing happens for 3 minutes: close it with the PS button. If the console does not react at all, hold its
     power button until it is off, switch it on again and start the lab again.
   Results: V7-GPULAB-results.txt on the stick. If the lab does not start at all: tell me; a file
   /data/V7GPULAB/started.txt says whether it got that far.

BRING BACK (all on the stick): V7-NG3-results.txt, V7-GPULAB-results.txt, V7-Player-log-*.txt, V7-HWDIAG-*.log,
V7-Player-HW3-lifecycle-*.bin, the photo of step 2 and your notes. Remove the stick only after the PS4 menu is back.
Logs can contain your provider's address: do not share them publicly.

WHAT WAS NEVER ON A CONSOLE: everything that is new in NG3 (the new smoothing engine and its background processing,
the new detection of scene changes, extended decoding deeper than depth 1 in playback, the console test, the new
handling of failed requests and of streams with several languages, and the GPU lab). It was tested on a PC. PC
speeds say nothing about the PS4's: that is what this session is for.
Smoothing, picture filters and extended decoding are experimental and off by default. While the test runs it switches
them on and puts your settings back.
