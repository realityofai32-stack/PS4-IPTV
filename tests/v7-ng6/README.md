# V7 Player NG6-86977bf88ab7

Checkpoint based on sealed NG5-b60d5d0489f5 for the base PS4 (firmware 13.02). Player package 00.56 only; it installs
over 00.55 and keeps favorites, history, downloads and settings. No GPU LAB package: the player's Console test has the
GPU stages.

Start with [PHYSICAL-TEST.txt](PHYSICAL-TEST.txt): three fresh starts with Cinema + Double on the provider episode,
then the Console test's playback focus set from a fresh start.

- [What changed and why, with evidence labels](IMPLEMENTATION.md): the startup crash (an SDK thread-number defect,
  likely the cause, not proven on the console), GPU drawing in the real player, the quality ladder, live, the decoder
  queue and the Console test.
- [Validation, package verification, CPU/GPU comparison, blockers](RESULTS.md)
- [Package SHA-256](PKG-SHA256SUMS.txt), [full checkpoint manifest](SHA256SUMS.txt)

`provenance/` holds the build inputs fingerprint, the unstripped ELF (needed by `tests/v7-ng6/read_crash.py` for
crash records of this package), the OELF, eboot, SFO, GP4 and the verification reports. `validation/` holds the final
PC logs and the Console test page in the PC preview. `evidence-index/` holds the hashes of the NG5 USB export and its
two Console reports. The raw provider logs stay in the private work folder (`build/v7-ng6-work/evidence/usb-ng5`).
`source-snapshot.tar.gz` holds the sources that were built plus the NG6 tests.

New GPU drawing is off unless turned on in Settings > Playback or run by the Console test's GPU stages. Nothing in
this checkpoint has run on a PS4 yet.

To build a new, uniquely identified package from the same checkout, in a new folder:

```sh
bash scripts/build-v7-ng3-recovery.sh build/ng6-new-build build/v7-ng3-recovery-work/ffmpeg-hw/prefix NG6
```
