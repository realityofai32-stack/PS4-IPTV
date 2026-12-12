# V7 Player 1.0.0: launch demos made with V7 Player's own code

These tools are not part of the app. They show what V7 Player Premium does, using the app's own processing on
openly licensed films. Everything here runs on a PC.

- **Motion Smoothing** runs through `src/player/enhance` exactly as the app's FFmpeg filter (`vf_v7video`) drives it
  on the PS4: one `VideoSession`, the app's fixed configuration (`PLAYBACK_QUALITY`), a 60000/1001 Hz screen.
  - On the PS4 the graphics processor draws the generated frames. It produces the same bytes as the processor code
    used here; the console checks this every session.
- **Picture Restoration** uses the processor twin of the graphics program, the same one the host tests use.
- **Dialogue Enhancement and Night Mode** use the filter graphs that `audiofx::plan()` builds
  (`src/player/audio_fx.cpp`), run with FFmpeg.
  - The PC's FFmpeg 8 names one `aresample` option `ochl`; the console's FFmpeg 5.0 calls the same option `ocl`.
    Nothing else changes.
- Nothing is a recording of a PS4, and every picture and video says so.

## Footage

All from the Blender Foundation, licensed Creative Commons Attribution 3.0. Credit the films wherever they are shown.

| Film | File | Source |
|---|---|---|
| Big Buck Bunny (2008) | `big_buck_bunny_1080p_h264.mov`, 24 fps | download.blender.org/peach/bigbuckbunny_movies/ |
| Tears of Steel (2012) | `ToS-4k-1920.mov`, 24 fps | download.blender.org/demo/movies/ToS/ |
| Sintel (2010) | `Sintel.2010.1080p.mkv` (5.1 AC-3), MD5 checked; its trailer, 1080p | download.blender.org/demo/movies/ |

- Use only the picture from Tears of Steel: its soundtrack files are a separate CC BY-ND licence.
- The work folder is `build/marketing-motion/` (git-ignored), with the downloads in `dl-blender/`.

## Steps

1. Build the renderer with `build.sh`. It writes `build/marketing-motion/v7_motion_render`.
2. Run `render_shots.sh build/marketing-motion` to render every shot in `shots.txt` with Motion Smoothing at 60 FPS.
   - Each shot starts one second early, as playback does after a seek, and that second is cut afterwards.
   - It writes `on.y4m` (V7 Player's output) and `off.y4m`: the same refreshes with the processing off, meaning the
     film frame a 59.94 Hz screen shows.
3. Run `compose_motion_video.py build/marketing-motion <out>`.
   - Both panels are composited 1:1 in YUV, and the lossless intermediate segments are bit-identical to the engine
     output.
   - It writes a 2160p60 master for YouTube and a 1080p60 copy.
4. Run `verify_motion_video.sh build/marketing-motion <video> <1|2>` to check:
   - frame timing (every frame 1001/60000 s apart);
   - per-panel cadence (the 24 FPS side repeats about 60% of refreshes, the 60 FPS side none);
   - per-panel PSNR against the engine output.
5. For Picture Restoration, encode a clip like a crowded IPTV channel (x264 veryfast, constant 2.5 Mbit/s, as
   `tests/v7-ng18/make_encodes.sh`), then run `v7_motion_render <clip.y4m> <dir> off 1`.
   - `v7_measure` gives V7 Player's own measurement: blocking, flat share and grain.
6. For audio, run the clip's 5.1 track through `plan(6, …)`'s graph with each setting, and measure EBU R128
   loudness with `ebur128`.
7. Run `compose_feature_video.py build/marketing-motion <out>` for the Picture & Sound video.
   - The sound is left exactly as the chain makes it.
8. Run `../make_premium_graphics.py build/marketing-motion/art <out>` for the still pictures.

## Known limits seen in these renders (say so, never hide them)

- Small, fast-flapping wings, such as the bird in the Sintel trailer at 0:26, tear in generated frames. That shot is
  not used.
- Thin edges passing behind nearer objects can show small notches for a frame, for example the bunny's chin behind
  the flowers.
- Picture Restoration is deliberately gentle. On these encodes it changes 10–25% of pixels, mostly by one or two
  levels, so the difference shows in gradients and dark areas, not across the whole frame.
