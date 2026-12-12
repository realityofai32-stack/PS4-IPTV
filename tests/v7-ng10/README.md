# V7 Player NG10-48bd4051ab80

Builds on sealed NG9-63fe971f125d (restored exactly, see CLEANUP.md) for the base PS4 (firmware 13.02): Player
00.62 only. NG9's console run proved the GPU motion search exact but too slow (116.89 ms a pair vs the processor's
49.57 ms; the speed guard switched it off in film and live). NG10 rebuilds the search's GPU side for speed and keeps
its vectors bit-exact: 16 dispatches a pair instead of 707 (each level's dependent blocks in one dispatch of rows that
hand their vectors on), every level in the GPU's own memory with a border (no slow edge path, no shared-memory reads
in refine), batched loads. GPU drawing, the processor's search, the speed guard and every fallback are unchanged.
Nothing in it has run on a PS4 yet.

Start with [CONSOLE.md](CONSOLE.md) (in the sealed folder: PHYSICAL-TEST.md): one Validation Quick run.

- [What NG9's console run showed, and the design](FINDINGS.md)
- [What changed](IMPLEMENTATION.md)
- [Results, package, limits](RESULTS.md)
- [Files and cleanup](CLEANUP.md)

To build a new, uniquely identified package from the same checkout, in a new folder:

```sh
bash scripts/build-v7-ng3-recovery.sh build/ng10-new-build build/v7-ng8-work/ffmpeg-hw/prefix NG10
```
