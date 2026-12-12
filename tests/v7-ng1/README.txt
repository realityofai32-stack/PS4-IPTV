V7 PLAYER NG1 EXPERIMENTAL - ONE CONSOLE SESSION

Install V7-PLAYER-NG1-EXPERIMENTAL.pkg over V7 (IPTV00002, 00.50). Do not uninstall V7 and do not delete
/data/PS4IPTV. Copy the validation-media folder to the USB stick. Keep the stick in until step 8 is done.
Write down anything wrong and when it happened.

1. Look (5 min). Home with a bright, a dark and a colorful poster: a very faint light, no haze or bands. Move down to
   the cards and back. Then Discover, Movies, Series, Live TV, Search, Favorites, Settings. Exactly one thing must look
   focused, and nothing may be cut off. Open a series and press Right twice: Download season must light up.
2. Hardware decoding ON (Settings > Playback). USB files 1 to 5, about a minute each or to the end; press Triangle for
   the decoder, bitrate and dropped frames. Seek twice in each. Expected decoder: OKU-README.txt.
   File 1 is the important new one. File 4 is expected to use SOFTWARE and may drop frames.
   File 5: Turkish audio if Turkish is your audio language; then change audio and subtitles.
3. File 6 (internet, no PC): must start and seek. Software decoding is expected (five reference frames).
4. Your IPTV: a movie and an episode, with a seek, audio and subtitles. Note the measured bitrate.
5. Add Source > Stremio > Internet Archive, if not added. Open a film > Sources: check the list, play one, then switch
   the source with OPTIONS > Source: the position should stay.
6. Downloads (Xtream). Queue a season, open Downloads: Triangle, pick some with X, OPTIONS > Cancel. Only those go. Let
   one finish: it must survive a cancel of everything else. Start another, play a video (it must wait), then play the
   finished one. Leave V7 with its own Exit, start it again: the list is the same and waiting downloads continue.
7. Close test. First start V7, wait on Home for 10 seconds, close it from the PS button menu. Then start V7, play
   file 1 with hardware decoding ON for 10 seconds and close it the same way. This was NOT recorded before: write down
   whether CE-34878-0 appears. After the second close V7 may turn hardware decoding OFF at the next start: that is its
   safety check, and it can happen after a normal close too. Turn it ON again if you need it.
8. Start V7. Settings > Advanced > Copy log to USB. Leave with V7's own Exit. Wait for the PS4 menu, then remove the
   stick.

Bring back: V7-Player-log-*.txt, V7-HWDIAG-*.log, V7-Player-HW3-lifecycle-*.bin and your notes. Decoder and shutdown
files are unchanged from HW3, so their logs still say HW3: use the dates and the newest run numbers. They can contain
your provider's address: do not share them publicly.

In NG1 only the PC tests have run. Nothing in NG1 has been on a console yet.
