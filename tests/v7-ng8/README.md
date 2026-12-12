# V7 Player NG8-cd7e1088e08a

This checkpoint builds on sealed NG7-0e508b3ba9b3 for the base PS4 (firmware 13.02). It contains the Player package
00.58 only; it installs over 00.57 and keeps favorites, history, downloads and settings. Nothing in it has run on a
PS4 yet.

Start with [CONSOLE.md](CONSOLE.md) (in the sealed folder: PHYSICAL-TEST.md): one Validation Full run and three
things to look at. Bring back one file: `V7-NG8-cd7e1088e08a-Validation-Report.zip`.

- [What the NG7 evidence and the PC measurements showed](FINDINGS.md):
  - why fragmented-MP4 HLS never resumed: an FFmpeg 5.0 seek defect;
  - why Match screen dropped pictures: processor load;
  - what causes the pixelation, tearing-like breaks, flicker and ghosting of the motion pictures;
  - which techniques were compared.
- [What changed](IMPLEMENTATION.md):
  - the FFmpeg seek fixes;
  - overlapped, confidence-weighted motion pictures on the processor and the GPU;
  - the `motion-quality` Validation step.
- [Results, package, limits](RESULTS.md): NG7 vs NG8 on 11 withheld clips, the cost, the final regression.
- [Files and cleanup](CLEANUP.md)

To build a new, uniquely identified package from the same checkout, in a new folder:

```sh
bash scripts/build-v7-ng3-recovery.sh build/ng8-new-build build/v7-ng8-work/ffmpeg-hw/prefix NG8
```

The FFmpeg prefix comes from
`scripts/build-ffmpeg-tls.sh --hwdec --work-dir=<new folder>`, which applies `scripts/ffmpeg-patches/hls-fmp4-seek.sh`.
