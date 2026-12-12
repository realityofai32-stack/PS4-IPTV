# NG26 interpolation study: the PC tools (docs/ng26/INTERPOLATION.md)

Ground truth on real footage: native 50/60 fps clips, every 3rd picture kept, the two pictures between them made by
the V7 motion engine (src/player/enhance/motion.cpp, unchanged since NG20-FIX2) and compared with the real ones.

1. `tests/v7-ng26/fetch_footage.sh` - the 17 clips, decoded to `build/v7-ng26-work/footage/<clip>.yuv` + `sizes.txt`
   (local evaluation only: some clips are CC BY-NC-ND, never redistributed).
2. `eval/build.sh <engine dir>` - `ng26eval` against that tree's motion.cpp / image.cpp (the repository root = the
   shipped engine). For the experiments: copy the tree, `patch -p1 < eval/experiments.patch` (oracle hooks and the
   R_RAW / R_ROBUST / R_PEN / R_CONS / R_MODEL / R_SUPPORT switches, environment variables; NOT product code), build
   with `-DORACLE` (side oracle) or `-DVORACLE` (vector-choice oracle, VO4 / VO6 / VO9 in the environment).
3. `eval/gt_run.sh <ng26eval> <out dir> 3 <clip>...` - per clip: PSNR, aligned MAE (+-2 px per 32x32 tile), worst
   tile, edge band, motion edges; 4 clips at a time. `NG26_FOOTAGE=<dir>` for another footage folder.
4. `eval/view.sh` / `eval/sheet.py` / `eval/framediff.py` - 1:1 crops and contact sheets of made vs real pictures.

The results and what was rejected: docs/ng26/INTERPOLATION.md.
