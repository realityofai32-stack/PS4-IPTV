# V7 Player NG7-0e508b3ba9b3

Checkpoint based on sealed NG6-86977bf88ab7 for the base PS4 (firmware 13.02). Player package 00.57 only; it
installs over 00.56 and keeps favorites, history, downloads and settings. Nothing in it has run on a PS4 yet.

Start with [CONSOLE.md](CONSOLE.md) (in the sealed folder: PHYSICAL-TEST.md): Validation Quick, then Full, then three
things to look at yourself. Bring back one file: `V7-NG7-0e508b3ba9b3-Validation-Report.zip`.

- [What the NG6 evidence and the PC measurements showed](FINDINGS.md): why film at Match screen stepped down (a
  263 ms hole in the test clip's sound, then bursts), why "late at render start" is not judder, what the
  interpolation artifacts are, and why the picture modes looked the same.
- [What changed, with evidence labels](IMPLEMENTATION.md): the ladder's quick retry, step and wait logs, banded
  drawing, the Validation engine with one report file, the NG7 media corpus, visible bounded sharpening, the Video
  settings category.
- [Validation, package verification, limits](RESULTS.md)
- [Cleanup of the USB stick and of build/](CLEANUP.md)

Tools added for the PC: `artifact_eval.cpp` (interpolation against ground truth), `picture_eval.cpp` (what each
picture mode changes), `pair_times.cpp`, `sim_match.py`, `test_split.cpp`, `test_report.cpp`, `make_media.py`,
`usb_cleanup.py`, `build_cleanup.py` (both dry runs by default).

To build a new, uniquely identified package from the same checkout, in a new folder:

```sh
bash scripts/build-v7-ng3-recovery.sh build/ng7-new-build build/v7-ng3-recovery-work/ffmpeg-hw/prefix NG7
```
