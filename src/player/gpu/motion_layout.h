// SPDX-License-Identifier: GPL-3.0-or-later
// What the motion search on the graphics processor (motion.cl) and its sender (painter_motion.cpp) agree on: the words
// of the context, a table in memory that every kernel reads. Plain C: OpenCL C and C++ include it.
//
// Pictures: 0 = the earlier one, 1 = the later one. Direction d searches the blocks of picture d in picture 1 - d.
// Levels: 0 = full size, 1 .. 4 = 1/2 .. 1/16 size (enhance::Pyramid). Grids: 0 = blocks of 8 pixels at 1/2 size
// (16x16 of the full picture) .. 3 = blocks of 8 pixels at 1/16 size (PairMotion::grid[]).
// A vector is one word: x in the low half, y in the high half (both signed).
//
// NG10: every level lies in the graphics processor's own memory with a border around it that repeats its edge
// (MC_PAD_FULL pixels at full size, MC_PAD at the others), so a block partly outside the picture reads the same pixels
// as the processor's clamped copy without a slow path. A plane's address is that of its pixel (0, 0). The full size
// level is a copy of the shared frame (MC_FRAME), made by `pad`.

#ifndef PS4IPTV_PLAYER_GPU_MOTION_LAYOUT_H
#define PS4IPTV_PLAYER_GPU_MOTION_LAYOUT_H

#define MC_PAD_FULL 32             // border of the full size level: more than a 16x16 block and its half pixel
#define MC_PAD 16                  // border of levels 1 .. 4: more than half of a 16x16 block and a word

// the context
#define MC_DIRECTIONS 0            // 1 or 2
#define MC_STEPS 1                 // Effort::steps
#define MC_HALF_PIXEL 2            // Effort::halfPixel
#define MC_EPOCH 3                 // this pair's mark (1 .. MC_EPOCHS) in the words the rows hand on (MB_HANDOFF)
#define MC_GRID 4                  // 8 words: columns and rows of grids 0 .. 3
#define MC_PLANES 16               // 5 words a plane: address (low, high), pitch, width, height
#define MC_PLANE(picture, level) (MC_PLANES + ((picture) * 5 + (level)) * 5)
#define MC_FRAMES 66               // 3 words a picture: the shared frame's brightness (address low, high), pitch
#define MC_FRAME(picture) (MC_FRAMES + (picture) * 3)
#define MC_BUFFERS 72              // two words (an address) for each buffer of each direction
#define MC_BUFFER(d, b) (MC_BUFFERS + ((d) * MB_COUNT + (b)) * 2)
#define MC_CHOICE 148              // 4 words per direction, written by the processor before `refine`: common, main,
#define MC_CHOICE_OF(d) (MC_CHOICE + (d) * 4)   // shorter (0 / 1)
#define MC_WORDS 156

// the buffers of one direction (words)
#define MB_WIDE_V 0                // grid 3: vectors
#define MB_COARSE_PRE 1            // grid 2: cost, difference, vector of the search before the neighbours (3 words)
#define MB_COARSE_V 2              // grid 2: vectors
#define MB_COARSE_SMALL 3          // grid 2: the best small movements
#define MB_PARAMS 4                // 4 words: the movement most blocks share (pan)
#define MB_MIDDLE_PRE 5            // grid 1: as MB_COARSE_PRE
#define MB_MIDDLE_V 6
#define MB_MIDDLE_SMALL 7
#define MB_HALF_A 8                // grid 0: the vector of the block above it (3 words)
#define MB_HALF_C 9                // grid 0: the best of the blocks around that one, no movement and the pan (3 words)
#define MB_HALF_L 10               // grid 0: the search around the small movement: vector, difference (2 words)
#define MB_LAST_V 11               // grid 0: vectors (the first and the second pass)
#define MB_SADS 12                 // grid 0: their differences
#define MB_LAST_SMALL 13           // grid 0: the small movements (read by the processor)
#define MB_FINAL_V 14              // grid 0: the vectors without lonely ones (read by the processor)
#define MB_OUT 15                  // grid 0: the result: vector, cost (2 words)
#define MB_HANDOFF 16              // NG10: what each block of a row hands on to the row after it (MH_* parts)
#define MB_STATUS 17               // NG10: 4 words the processor reads: [0] the epoch of a pair whose rows gave up waiting
#define MB_COUNT 18

// MB_HANDOFF: one part for each run of rows, one word per block of its grid: the block's vector with the epoch
#define MH_NEARBY 0                // grid 2
#define MH_QUARTER 1               // grid 1
#define MH_HALF 2                  // grid 0
#define MH_REVERSE 3               // grid 0, the second pass
#define MH_PARTS 4
#define MC_EPOCHS 255              // epochs 1 .. 255; 0 never (the memory starts as zeros)

#endif // PS4IPTV_PLAYER_GPU_MOTION_LAYOUT_H
