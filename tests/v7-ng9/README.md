# V7 Player NG9-63fe971f125d

This checkpoint builds on sealed NG8-cd7e1088e08a for the base PS4 (firmware 13.02). It contains the Player package
00.59 only; it installs over 00.58 and keeps favorites, history, downloads and settings. Nothing in it has run on a
PS4 yet.

NG9 moves the motion search of the motion smoothing to the PS4's graphics processor: NG8's console report showed
that at Match screen the processor gives up quality, and that the search is most of the processor's work once NG8
draws the pictures on the GPU. The search runs as chained compute dispatches in the app's own graphics queue (the
path NG6 to NG8 draw with), its vectors stay in GPU memory, it is timed by the GPU's own clock, and the processor
checks it and takes over whenever anything differs or fails.

Start with [CONSOLE.md](CONSOLE.md) (in the sealed folder: PHYSICAL-TEST.md): one Validation Quick run, about 8
minutes. Bring back one file: `V7-NG9-63fe971f125d-Validation-Report.zip`.

- [What NG8's console report showed, and the design](FINDINGS.md)
- [What changed](IMPLEMENTATION.md): the GPU programs, the engine, the timing, the Validation steps, the tests
- [Results, package, limits](RESULTS.md): what the PC proves, what only the console can tell
- [Files and cleanup](CLEANUP.md)

To build a new, uniquely identified package from the same checkout, in a new folder:

```sh
bash scripts/build-v7-ng3-recovery.sh build/ng9-new-build build/v7-ng8-work/ffmpeg-hw/prefix NG9
```

The FFmpeg prefix is NG8's, unchanged (`scripts/build-ffmpeg-tls.sh --hwdec --work-dir=<new folder>`).
