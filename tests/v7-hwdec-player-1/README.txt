V7 PLAYER HW1 EXPERIMENTAL — ONE FULL PLAYER PACKAGE

This installs over V7 Player (IPTV00002, APP_VER00.50), preserving /data/PS4IPTV
profiles/settings/history/downloads. Keep the previous stable package for rollback.
Do not delete the application or its data. Default build still has hardware OFF;
the experimental build uses the existing opt-in hardware setting and crash guard.
Only the tested base PS4 firmware13.02 is admitted; other environments use software.

One console session (~5–10minutes; no extra standalone install):
1. Install V7-PLAYER-HW1-EXPERIMENTAL.pkg. Leave USB inserted. Launch V7; confirm
   your profiles are intact. If a previous hardware setting was saved ON, turn
   it OFF first. Play a familiar file/channel briefly in software as the baseline.
2. Settings > Playback > Hardware decoding: turn ON. Local files >
   HW1 playback validation contains bundled media (no USB media copying needed).
3. Play01 Movie1080p24 AAC. Check picture/color, audio, subtitles (select the
   adjacent SRT through normal subtitle controls if not selected), seek forward
   and backward. Then reopen and let the full30s finish without seeking.
4. Play02 High bitrate1080p30 AAC (10s),03 Sports stress1080p50 AAC (30s),04 Sports
   stress1080p60 AAC (30s), allowing EOF. Sports is synthetic testsrc2 with a quiet
   procedural audio tone. Observe smoothness; recorded CPU cadence is not scanout.
5. Play05 Software fallback refs8 with hardware still ON: it must play in software.
   Then reopen01 to check software->hardware stream switching/repeated sessions.
6. Try one normal IPTV/HLS/HTTP/Stremio source available in your existing profile;
   check seek where available, subtitles, and audio. Optional: toggle hardware
   OFF during playback and compare. Unsupported formats continue in software.
7. Stop playback. Settings > Diagnostics > Copy log to USB. Exit V7 through its
   normal in-app exit, not PS-menu forced Close. Relaunch once, confirm no crash
   warning, then exit normally. Keep USB connected until returned to the menu.

Bring the USB back. Preserve all root V7-HWDIAG-V7PLAYER-HW1-*.log files and the
normal V7 log exported by Diagnostics. Native logs mirror automatically and also
remain in /data/PS4IPTV/hwdec; regular logs remain in /data/PS4IPTV. An active native
marker left after abnormal termination disables hardware on next launch. Do not
keep retrying a crash with the hardware setting forced ON.

This build is experimental: HWDG13 proved exact WB output and resolved66ms copies,
not zero-drop real-time playback. HEVC/4K/HDR/interlace/GPU import remain disabled.
Native sync calls cannot be safely cancelled; a frozen main SDK call still needs
system Close/restart. Client wait/stop bounds do not promise SDK interruption.
Automatic returned-error fallback uses existing mpv logic; recovery may wait for
an IDR and is not guaranteed to preserve every frame across an arbitrary fault.

Host: tests/v7-hwdec-player-1/check_host.sh (ASan+UBSan). The host-only HAL software
oracle is excluded from PS4. Default software-build changed units are compiled
separately. Exact packet manifests, package validation, extracted-file equality,
profile comparison, credential guard and preservation hashes accompany delivery.
Sources/attribution: HWDG13/CORE, XCloud4 GPL3, shadPS4 GPL2+ layout combined GPL3,
pPlay/mpv GPL, SDL zlib, FFmpeg GPL build; LICENSE/NOTICE included. Sintel CC BY3.0
Blender Foundation; sports/audio/captions generated. No unlicensed ps4-cast or
restricted stremio source, OpenGNM imports, kernel patch, or native GPU import.
