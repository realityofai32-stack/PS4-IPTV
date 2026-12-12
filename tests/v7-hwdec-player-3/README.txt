V7 PLAYER HW3 EXPERIMENTAL - CONSOLIDATED FULL PLAYER

Install V7-PLAYER-HW3-EXPERIMENTAL.pkg over V7 Player (IPTV00002, 00.50). Do not uninstall V7 and do not delete
/data/PS4IPTV: profiles, favorites, history, downloads and settings stay. Hardware decoding stays optional.

THE CLOSE ERROR (CE-34878-0) IS NOT FIXED IN THIS BUILD. Its cause is not known yet. In both HW2 traces the console
ended V7 without a signal V7 could record and without V7's own shutdown starting. Step 1 narrows down the cause.

ONE SESSION, ONE INSTALL. Keep the USB stick inserted until the end.

1. Close tests. Do them first and in this order. "Close" = PS button > Close Application. Write down for each one:
   closes normally, or CE-34878-0.
      First: Settings > Playback > Hardware decoding OFF, then leave V7 with its own Exit.
      a. Start V7, wait on Home about 10 seconds, Close.
      b. Start V7, play a video for about 10 seconds, Close while it plays.
      Then: start V7, hardware decoding ON, leave V7 with its own Exit.
      c. Start V7, wait on Home about 10 seconds, play nothing, Close.
      d. Start V7, check that hardware decoding is still ON, play a video for about 10 seconds, Close while it plays.
   After d, V7 turns hardware decoding OFF at its next start, even if the close was normal: its crash guard cannot
   tell the two apart. Turn it ON again for step 6.
   Optional, if a and b fail too: a module named game_patch.prx, which is not part of V7, is loaded into V7 on this
   console. If you know which plugin loads it, turn it off and repeat a. Nothing shows yet that it is the cause.
2. Start-up with an accent color other than blue: grey V7 logo first, then your color. No blue screen in between.
3. Home: a bright, a dark and a colorful poster. Sharp edges, a soft shadow, no haze or glow around the poster.
4. Discover: Up / Down between shelves, Left / Right along one, L2 / R2 to move by a page. Check the focused poster
   stays centred in its frame while you move, long Turkish titles, missing posters, and where you are after opening
   details and going back.
5. Season download (Xtream source): open a series, use the third button. Queue a short season, press it again for
   pause / resume / cancel. Play a video while it downloads (the download should pause), close and reopen V7 (it
   should continue). Download one episode on its own first: it must not be added twice. Play one finished episode.
6. Hardware decoding ON: one normal movie or episode with a seek, an audio track change and subtitles. Optional:
   Settings > Advanced > Test videos (24 / 30 / 50 / 60 fps and the one that must use software decoding).
7. Settings: everyday options are in their own sections, technical ones in Advanced. Your saved choices should be
   unchanged. Local Media: your drives are listed, OPTIONS opens a link.
8. Settings > Advanced > Copy log to USB, then leave V7 with its own Exit before removing the stick.

Bring back on the stick: V7-Player-HW3-lifecycle-run*.bin, V7-HWDIAG-V7PLAYER-HW3-*.log and V7-Player-log-*.txt. Each
lifecycle file now says whether hardware decoding was on, whether its modules were loaded and whether a video was
open, so each one can be matched to its test.

Not changed: the decoder (H.264, module order, Onion buffers, SSE copy, pipeline depth 4) and its software fallback.
HEVC, 4K, HDR, interlaced hardware decoding and direct GPU import stay off.
