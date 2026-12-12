// SPDX-License-Identifier: GPL-3.0-or-later
// NG18 Picture Restoration on the PS4's GPU (AMD GCN, gfx701): one decoded picture in, its restored picture out, before
// the motion search and the drawing see it. The processor runs the same file compiled as C++ (restoration.cpp) and
// gets the same bytes: the player compares them before it uses the GPU's, as it does for the drawing.
//
// OpenCL C 1.2 without its standard headers, whole numbers only, no tables (no constant memory), compiled and checked
// by tests/gpu-lab/build_kernels.py. One item writes one word: four pixels of a row; groups of 64 items of a row.
//
// NG18-FIX1 (tests/v7-ng18fix1/RESTORATION-FIX1.md): texture gates in both fine programs, and a coarse colour stage
// after them (restoreCells, restoreCoarse, restoreApply, at the end of this file). NG18-FIX2: restoreApply does both
// colour planes in one dispatch (the same bytes).
//
// What it does to a pixel (tests/v7-ng18/RESTORATION.md has the evaluation):
//   - Smooth areas only: a pixel whose 3x3 neighbourhood varies by more than `gate` levels (texture, grain, edges,
//     lines, text) is returned exactly as it is.
//   - There, symmetric pairs of pixels at three distances and four directions (rotated per pixel) that both lie within
//     `threshold` levels of it are averaged with it; a pair outside (the other side of an edge) counts as the pixel
//     itself. Banding steps and the flat-area steps of blocking become ramps; first-order gradients are kept exactly
//     (the pairs are symmetric); no pixel moves by more than `threshold`.
//   - The average keeps 1/64 of a level and goes back to 8 bits through a fixed 8x8 ordered dither: no noise is added
//     where nothing changes, the pattern does not move from picture to picture, and black stays black.
//   - Elsewhere (texture), near the 8-pixel grid of the coding blocks: a small step across a block boundary between
//     smooth sides is spread over the six pixels around it (boundary()). Real edges are larger, or not smooth beside.
//   - Colour (restoreChroma): the same on the half-size colour planes, where a pair must also match in brightness
//     (`guideThreshold`, from the full-size brightness plane): colour blotches and blocky colour in flat areas go,
//     colour never bleeds across a brightness edge.

#ifndef V7_HOST_CL
typedef unsigned char uchar;
typedef unsigned int uint;

#define KERNEL __kernel __attribute__((reqd_work_group_size(64, 1, 1)))
#define INLINE static inline __attribute__((always_inline))
#define GROUP_X() __builtin_amdgcn_workgroup_id_x()
#define GROUP_Y() __builtin_amdgcn_workgroup_id_y()
#define ITEM() __builtin_amdgcn_workitem_id_x()
#define ROLLED _Pragma("unroll 1")   // a loop kept as a loop (program size)
#else
#define ROLLED
#endif

INLINE int rlimit(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

INLINE int rabs(int v) { return v < 0 ? -v : v; }

INLINE int at(__global const uchar *restrict p, uint pitch, int width, int height, int x, int y) {
    return p[(uint) rlimit(y, 0, height - 1) * pitch + (uint) rlimit(x, 0, width - 1)];
}

// the 8x8 ordered (Bayer) dither threshold of a position, 0..63
INLINE int bayer(int x, int y) {
    const int a = x ^ y, b = y;
    return ((a & 1) << 5) | ((b & 1) << 4) | ((a & 2) << 2) | ((b & 2) << 1) | ((a & 4) >> 1) | ((b & 4) >> 2);
}

// one pair at +-(dx, dy): its two pixels, or twice the centre when either is not within the threshold
INLINE int pairOf(__global const uchar *restrict p, uint pitch, int W, int H, int x, int y, int dx, int dy, int c,
                  int threshold) {
    const int a = at(p, pitch, W, H, x + dx, y + dy), b = at(p, pitch, W, H, x - dx, y - dy);
    return rabs(a - c) <= threshold && rabs(b - c) <= threshold ? a + b : 2 * c;
}

// the four directions of one distance r: 0/45/90/135 degrees, or (odd turn) 22.5/67.5/112.5/157.5 degrees
INLINE int ring(__global const uchar *restrict p, uint pitch, int W, int H, int x, int y, int r, int turn, int c,
                int threshold) {
    // 22.5 degrees: (cos, sin) = (0.924, 0.383); 45: 0.707
    const int s = (r * 181 + 128) >> 8, a = (r * 237 + 128) >> 8, b = (r * 98 + 128) >> 8;
    if (turn & 1) {
        return pairOf(p, pitch, W, H, x, y, a, b, c, threshold) + pairOf(p, pitch, W, H, x, y, b, a, c, threshold)
               + pairOf(p, pitch, W, H, x, y, -b, a, c, threshold) + pairOf(p, pitch, W, H, x, y, -a, b, c, threshold);
    }
    return pairOf(p, pitch, W, H, x, y, r, 0, c, threshold) + pairOf(p, pitch, W, H, x, y, s, s, c, threshold)
           + pairOf(p, pitch, W, H, x, y, 0, r, c, threshold) + pairOf(p, pitch, W, H, x, y, -s, s, c, threshold);
}

// the largest difference between a pixel and its eight neighbours, and (NG18-FIX1) their sum << 8
INLINE int spread(__global const uchar *restrict p, uint pitch, int W, int H, int x, int y, int c) {
    int d = 0, sum = 0;
    for (int dy = -1; dy <= 1; dy++) {
        for (int dx = -1; dx <= 1; dx++) {
            const int e = rabs(at(p, pitch, W, H, x + dx, y + dy) - c);
            d = rlimit(e, d, 255);
            sum += e;
        }
    }
    return d | sum << 8;
}

// the correction of a coding-block boundary (every 8 pixels across, at distance k = 0..2 from it) for the pixel x on
// a row (dx = 1) or column (dx = 0): a step across the boundary of at most `limit` levels whose sides are smooth
// (each within `side` levels) is spread over the six pixels nearest to it, 3/8, 2/8 and 1/8 on each side. Larger
// steps are edges of the picture and stay.
INLINE int boundary(__global const uchar *restrict p, uint pitch, int W, int H, int x, int y, int horizontal,
                    int limit, int side) {
    const int pos = horizontal ? x : y, b = pos & 7;
    if (b == 3 || b == 4) {
        return 0;
    }
    const int edge = b <= 2 ? pos - b : pos - b + 8;          // first pixel after the boundary
    if (edge <= 0 || edge >= (horizontal ? W : H)) {
        return 0;
    }
    const int k = b <= 2 ? b : 7 - b, sign = b <= 2 ? -1 : 1;  // q side moves down by the step, p side up
    const int sx = horizontal ? 1 : 0, sy = horizontal ? 0 : 1;
    const int ex = horizontal ? edge : x, ey = horizontal ? y : edge;
    const int p0 = at(p, pitch, W, H, ex - sx, ey - sy), p1 = at(p, pitch, W, H, ex - 2 * sx, ey - 2 * sy),
              p2 = at(p, pitch, W, H, ex - 3 * sx, ey - 3 * sy);
    const int q0 = at(p, pitch, W, H, ex, ey), q1 = at(p, pitch, W, H, ex + sx, ey + sy),
              q2 = at(p, pitch, W, H, ex + 2 * sx, ey + 2 * sy);
    const int step = q0 - p0, size = rabs(step);
    if (size == 0 || size > limit || rabs(p1 - p0) > side || rabs(q1 - q0) > side || rabs(p2 - p1) > side
        || rabs(q2 - q1) > side || size <= rabs(p1 - p0) || size <= rabs(q1 - q0)) {
        return 0;
    }
    return sign * step * (3 - k);   // in 1/8 of a level
}

// one restored brightness pixel. radius: the largest distance (the others are 1/2 and 1/5 of it). block / side:
// boundary()'s limits outside the smooth areas (0: no block correction). texture (NG18-FIX1): the largest sum of the
// differences to the eight neighbours of a smooth pixel. Banding is mostly exactly flat with steps of one level (a
// pixel beside a step differs from at most three neighbours); faint real texture (stains, fabric, skin in the dark)
// differs from most of them and is kept as it is.
INLINE int lumaPixel(__global const uchar *restrict p, uint pitch, int W, int H, int x, int y, int threshold,
                     int gate, int radius, int block, int side, int texture) {
    const int c = at(p, pitch, W, H, x, y);
    const int around = threshold > 0 ? spread(p, pitch, W, H, x, y, c) : 0;
    if (threshold > 0 && (around & 255) <= gate && around >> 8 <= texture) {
        const int turn = (x >> 1) ^ (y >> 1);
        const int r1 = rlimit((radius + 2) / 5, 1, 255), r2 = rlimit(radius >> 1, 1, 255);
        const int sum = ring(p, pitch, W, H, x, y, r1, turn, c, threshold)
                        + ring(p, pitch, W, H, x, y, r2, turn + 1, c, threshold)
                        + ring(p, pitch, W, H, x, y, radius, turn, c, threshold);
        // 24 samples: in 1/64 of a level, then the dither
        const int v64 = (sum * 8 + 1) / 3;
        return rlimit((v64 + bayer(x, y)) >> 6, 0, 255);
    }
    if (block <= 0) {
        return c;
    }
    const int eighths = boundary(p, pitch, W, H, x, y, 1, block, side) + boundary(p, pitch, W, H, x, y, 0, block, side);
    return eighths == 0 ? c : rlimit((c * 64 + eighths * 8 + bayer(x, y)) >> 6, 0, 255);
}

KERNEL void restoreLuma(__global const uchar *restrict src, __global uint *restrict out, uint pitch, uint width,
                        uint height, uint outWords, uint firstRow, int threshold, int gate, int radius, int block,
                        int side, int texture) {
    const uint w = GROUP_X() * 64 + ITEM(), y = firstRow + GROUP_Y();
    if (w >= outWords || y >= height) {
        return;
    }
    const int W = (int) width, H = (int) height;
    uint word = 0;
    for (int i = 0; i < 4; i++) {
        word |= (uint) lumaPixel(src, pitch, W, H, (int) w * 4 + i, (int) y, threshold, gate, radius, block, side,
                                 texture) << (8 * i);
    }
    out[y * (pitch >> 2) + w] = word;
}

// one colour pair: both within `threshold` in colour and within `guide` in brightness (at the full-size position)
INLINE int colourPair(__global const uchar *restrict p, uint pitch, int W, int H, __global const uchar *restrict g,
                      uint gpitch, int GW, int GH, int x, int y, int dx, int dy, int c, int gc, int threshold,
                      int guide) {
    const int a = at(p, pitch, W, H, x + dx, y + dy), b = at(p, pitch, W, H, x - dx, y - dy);
    const int ga = at(g, gpitch, GW, GH, 2 * (x + dx), 2 * (y + dy)), gb = at(g, gpitch, GW, GH, 2 * (x - dx), 2 * (y - dy));
    return rabs(a - c) <= threshold && rabs(b - c) <= threshold && rabs(ga - gc) <= guide && rabs(gb - gc) <= guide
           ? a + b : 2 * c;
}

// texture (NG18-FIX1): the largest sum of the differences to the eight neighbours, as lumaPixel's: faint real colour
// texture (stains, fabric, skin) is kept, flat colour blotches with their steps are smoothed
INLINE int chromaPixel(__global const uchar *restrict p, uint pitch, int W, int H, __global const uchar *restrict g,
                       uint gpitch, int x, int y, int threshold, int guide, int radius, int texture) {
    const int c = at(p, pitch, W, H, x, y);
    if (threshold <= 0 || (texture < 255 && spread(p, pitch, W, H, x, y, c) >> 8 > texture)) {
        return c;
    }
    const int GW = 2 * W, GH = 2 * H, gc = at(g, gpitch, GW, GH, 2 * x, 2 * y);
    const int r1 = rlimit(radius >> 2, 1, 255), r2 = rlimit(radius >> 1, 1, 255), s1 = (r1 * 181 + 128) >> 8,
              s2 = (r2 * 181 + 128) >> 8, s3 = (radius * 181 + 128) >> 8;
    int sum = 0;
    sum += colourPair(p, pitch, W, H, g, gpitch, GW, GH, x, y, r1, 0, c, gc, threshold, guide);
    sum += colourPair(p, pitch, W, H, g, gpitch, GW, GH, x, y, 0, r1, c, gc, threshold, guide);
    sum += colourPair(p, pitch, W, H, g, gpitch, GW, GH, x, y, s1, s1, c, gc, threshold, guide);
    sum += colourPair(p, pitch, W, H, g, gpitch, GW, GH, x, y, -s1, s1, c, gc, threshold, guide);
    sum += colourPair(p, pitch, W, H, g, gpitch, GW, GH, x, y, r2, 0, c, gc, threshold, guide);
    sum += colourPair(p, pitch, W, H, g, gpitch, GW, GH, x, y, 0, r2, c, gc, threshold, guide);
    sum += colourPair(p, pitch, W, H, g, gpitch, GW, GH, x, y, s2, s2, c, gc, threshold, guide);
    sum += colourPair(p, pitch, W, H, g, gpitch, GW, GH, x, y, -s2, s2, c, gc, threshold, guide);
    sum += colourPair(p, pitch, W, H, g, gpitch, GW, GH, x, y, radius, 0, c, gc, threshold, guide);
    sum += colourPair(p, pitch, W, H, g, gpitch, GW, GH, x, y, 0, radius, c, gc, threshold, guide);
    sum += colourPair(p, pitch, W, H, g, gpitch, GW, GH, x, y, s3, s3, c, gc, threshold, guide);
    sum += colourPair(p, pitch, W, H, g, gpitch, GW, GH, x, y, -s3, s3, c, gc, threshold, guide);
    // 24 samples
    const int v64 = (sum * 8 + 1) / 3;
    return rlimit((v64 + bayer(x + 3, y + 5)) >> 6, 0, 255);
}

KERNEL void restoreChroma(__global const uchar *restrict src, __global const uchar *restrict guide,
                          __global uint *restrict out, uint pitch, uint guidePitch, uint width, uint height,
                          uint outWords, uint firstRow, int threshold, int guideThreshold, int radius, int texture) {
    const uint w = GROUP_X() * 64 + ITEM(), y = firstRow + GROUP_Y();
    if (w >= outWords || y >= height) {
        return;
    }
    const int W = (int) width, H = (int) height;
    uint word = 0;
    for (int i = 0; i < 4; i++) {
        word |= (uint) chromaPixel(src, pitch, W, H, guide, guidePitch, (int) w * 4 + i, (int) y, threshold,
                                   guideThreshold, radius, texture) << (8 * i);
    }
    out[y * (pitch >> 2) + w] = word;
}

// ---- NG18-FIX1: the coarse colour stage (large colour blotches) ------------------------------------------------------
// After the fine stage above, over its result. The picture is seen as cells of 8 x 8 brightness pixels (4 x 4 colour),
// each with its brightness mean and range and its colour means (U, V, in 1/64 of a level) and range. A cell without
// an edge (brightness range at most `activity`, colour range at most `colourActivity`) gets the mean colour of pairs
// of cells around it (as ring(): three distances up to `far` cells, about 56 pixels at 1080p, four directions each)
// whose colour is within `threshold` of its own and whose brightness is within `guide` of its own (colour never bleeds
// across shading or an edge), each pair both or neither. The difference to its own colour (at most `limit`) is its
// correction. Each colour pixel of a cell without an edge then gets the corrections of the four nearest cells,
// bilinearly, put back to 8 bits with an ordered dither: a smooth offset, so the colour of texture and edges stays
// as it is while colour blotches tens of pixels wide level out. Linear colour gradients are kept (the pairs are
// symmetric); a cell with an edge is never changed and the correction fades out within one cell of it (no halos).
// Brightness is left to the fine stage: a brightness surface smoothed this way flickered more from picture to picture
// on the dark test footage (tests/v7-ng18fix1/RESTORATION-FIX1.md).
#define CELL 8

// a cell's brightness word: mean (1/64 level) | range << 16
INLINE uint cellLuma(__global const uchar *restrict p, uint pitch, int W, int H, int cx, int cy) {
    int sum = 0, lo = 255, hi = 0;
    for (int dy = 0; dy < CELL; dy++) {
        for (int dx = 0; dx < CELL; dx++) {
            const int v = at(p, pitch, W, H, cx * CELL + dx, cy * CELL + dy);
            sum += v;
            lo = v < lo ? v : lo;
            hi = v > hi ? v : hi;
        }
    }
    return (uint) sum | (uint) (hi - lo) << 16;   // 64 pixels: the sum is the mean in 1/64
}

// a cell's colour word: U mean | V mean << 14 (1/64 level) | the larger range (at most 15) << 28
INLINE uint cellColour(__global const uchar *restrict u, __global const uchar *restrict v, uint pitch, int W, int H,
                       int cx, int cy) {
    int su = 0, sv = 0, lo = 255, hi = 0, lo2 = 255, hi2 = 0;
    for (int dy = 0; dy < CELL / 2; dy++) {
        for (int dx = 0; dx < CELL / 2; dx++) {
            const int a = at(u, pitch, W, H, cx * (CELL / 2) + dx, cy * (CELL / 2) + dy),
                      b = at(v, pitch, W, H, cx * (CELL / 2) + dx, cy * (CELL / 2) + dy);
            su += a;
            sv += b;
            lo = a < lo ? a : lo;
            hi = a > hi ? a : hi;
            lo2 = b < lo2 ? b : lo2;
            hi2 = b > hi2 ? b : hi2;
        }
    }
    const int range = rlimit((hi - lo) > (hi2 - lo2) ? hi - lo : hi2 - lo2, 0, 15);
    return (uint) (su * 4) | (uint) (sv * 4) << 14 | (uint) range << 28;   // 16 pixels: 4 x the sum
}

INLINE uint cellAt(__global const uint *restrict cells, int CW, int CH, int cx, int cy) {
    return cells[rlimit(cy, 0, CH - 1) * CW + rlimit(cx, 0, CW - 1)];
}

// a cell without an edge
INLINE int calm(uint luma, uint colour, int activity, int colourActivity) {
    return (int) (luma >> 16 & 255) <= activity && (int) (colour >> 28) <= colourActivity;
}

// one pair of cells at +-(dx, dy): adds both U and V means, or twice the centre's when the pair does not belong to its
// surface (or leaves the picture: a pair cut by the border would no longer keep gradients)
INLINE void colourPairs(__global const uint *restrict cells, __global const uint *restrict colours, int CW, int CH,
                        int cx, int cy, int dx, int dy, int m, int mu, int mv, int threshold, int guide, int activity,
                        int colourActivity, int *su, int *sv) {
    const int inside = cx + dx >= 0 && cx + dx < CW && cx - dx >= 0 && cx - dx < CW && cy + dy >= 0 && cy + dy < CH
                       && cy - dy >= 0 && cy - dy < CH;
    const uint a = cellAt(cells, CW, CH, cx + dx, cy + dy), b = cellAt(cells, CW, CH, cx - dx, cy - dy);
    const uint ca = cellAt(colours, CW, CH, cx + dx, cy + dy), cb = cellAt(colours, CW, CH, cx - dx, cy - dy);
    const int ua = (int) (ca & 0x3fff), va = (int) (ca >> 14 & 0x3fff), ub = (int) (cb & 0x3fff),
              vb = (int) (cb >> 14 & 0x3fff);
    const int ok = inside && calm(a, ca, activity, colourActivity) && calm(b, cb, activity, colourActivity)
                   && rabs((int) (a & 0xffff) - m) <= guide && rabs((int) (b & 0xffff) - m) <= guide
                   && rabs(ua - mu) <= threshold && rabs(va - mv) <= threshold && rabs(ub - mu) <= threshold
                   && rabs(vb - mv) <= threshold;
    *su += ok ? ua + ub : 2 * mu;
    *sv += ok ? va + vb : 2 * mv;
}

// the colour corrections of one cell, in 1/64 of a level, each at most `limit`: U | V << 16 (+32768 each)
INLINE uint coarseCell(__global const uint *restrict cells, __global const uint *restrict colours, int CW, int CH,
                       int cx, int cy, int threshold, int guide, int activity, int colourActivity, int far, int limit) {
    const uint c = cellAt(cells, CW, CH, cx, cy), cc = cellAt(colours, CW, CH, cx, cy);
    const int m = (int) (c & 0xffff), mu = (int) (cc & 0x3fff), mv = (int) (cc >> 14 & 0x3fff);
    int u = 0, v = 0;
    if (threshold > 0 && calm(c, cc, activity, colourActivity)) {
        int su = 0, sv = 0;
        ROLLED
        for (int n = 0; n < 12; n++) {
            const int k = n >> 2, j = n & 3;
            const int r = k == 0 ? rlimit((far + 2) / 4, 1, 255) : k == 1 ? rlimit(far >> 1, 1, 255) : far;
            const int s = (r * 181 + 128) >> 8, a = (r * 237 + 128) >> 8, b = (r * 98 + 128) >> 8;
            // two sets of four directions, alternating from cell to cell and distance to distance
            int dx, dy;
            if ((cx ^ cy ^ k) & 1) {
                dx = j == 0 ? a : j == 1 ? b : j == 2 ? -b : -a;
                dy = j == 0 || j == 3 ? b : a;
            } else {
                dx = j == 0 ? r : j == 1 ? s : j == 2 ? 0 : -s;
                dy = j == 0 ? 0 : j == 2 ? r : s;
            }
            colourPairs(cells, colours, CW, CH, cx, cy, dx, dy, m, mu, mv, threshold, guide, activity, colourActivity,
                        &su, &sv);
        }
        // 24 samples
        u = rlimit((su + 12) / 24 - mu, -limit, limit);
        v = rlimit((sv + 12) / 24 - mv, -limit, limit);
    }
    return (uint) (u + 32768) | (uint) (v + 32768) << 16;
}

// the bilinear correction (1/64 of a level) of channel `shift` (0 U, 16 V) at a colour pixel (cells CELL / 2 wide)
INLINE int correctionAt(__global const uint *restrict corr, int CW, int CH, int x, int y, int shift) {
    const int size = CELL / 2, ux = 2 * x - (size - 1), uy = 2 * y - (size - 1), span = 2 * size;
    const int ix = ux >= 0 ? ux / span : -1, iy = uy >= 0 ? uy / span : -1;
    const int fx = ux - ix * span, fy = uy - iy * span;
    const int c00 = (int) (cellAt(corr, CW, CH, ix, iy) >> shift & 0xffff) - 32768,
              c10 = (int) (cellAt(corr, CW, CH, ix + 1, iy) >> shift & 0xffff) - 32768,
              c01 = (int) (cellAt(corr, CW, CH, ix, iy + 1) >> shift & 0xffff) - 32768,
              c11 = (int) (cellAt(corr, CW, CH, ix + 1, iy + 1) >> shift & 0xffff) - 32768;
    const int sum = (c00 * (span - fx) + c10 * fx) * (span - fy) + (c01 * (span - fx) + c11 * fx) * fy;
    const int whole = span * span;
    return sum >= 0 ? (sum + whole / 2) / whole : -((-sum + whole / 2) / whole);
}

// one colour pixel of the result: the fine stage's value v, and the correction where its own cell has no edge
INLINE int coarsePixel(int v, __global const uint *restrict cells, __global const uint *restrict colours,
                       __global const uint *restrict corr, int CW, int CH, int x, int y, int channel, int activity,
                       int colourActivity) {
    const int cx = x / (CELL / 2), cy = y / (CELL / 2);
    if (!calm(cellAt(cells, CW, CH, cx, cy), cellAt(colours, CW, CH, cx, cy), activity, colourActivity)) {
        return v;
    }
    const int c = correctionAt(corr, CW, CH, x, y, channel ? 16 : 0);
    return c == 0 ? v : rlimit((v * 64 + c + bayer(x + 5 + 2 * channel, y + 3)) >> 6, 0, 255);
}

// one item per cell (groups of 64 along a row of cells)
KERNEL void restoreCells(__global const uchar *restrict y, __global const uchar *restrict u,
                         __global const uchar *restrict v, __global uint *restrict cells, __global uint *restrict colours,
                         uint pitch, uint colourPitch, uint width, uint height, uint cellsX, uint cellsY) {
    const uint cx = GROUP_X() * 64 + ITEM(), cy = GROUP_Y();
    if (cx >= cellsX || cy >= cellsY) {
        return;
    }
    cells[cy * cellsX + cx] = cellLuma(y, pitch, (int) width, (int) height, (int) cx, (int) cy);
    colours[cy * cellsX + cx] = cellColour(u, v, colourPitch, (int) width / 2, (int) height / 2, (int) cx, (int) cy);
}

KERNEL void restoreCoarse(__global const uint *restrict cells, __global const uint *restrict colours,
                          __global uint *restrict corr, uint cellsX, uint cellsY, int threshold, int guide,
                          int activity, int colourActivity, int far, int limit) {
    const uint cx = GROUP_X() * 64 + ITEM(), cy = GROUP_Y();
    if (cx >= cellsX || cy >= cellsY) {
        return;
    }
    corr[cy * cellsX + cx] = coarseCell(cells, colours, (int) cellsX, (int) cellsY, (int) cx, (int) cy, threshold,
                                        guide, activity, colourActivity, far, limit);
}

// both colour planes, in place: each item reads and writes its own word of each (NG18-FIX2: one dispatch for both:
// a word of U and the same word of V share their cell and its corrections; NG18-FIX1 had one dispatch a plane)
INLINE uint coarseWord(uint in, __global const uint *restrict cells, __global const uint *restrict colours,
                       __global const uint *restrict corr, int CW, int CH, int w, int y, int channel, int activity,
                       int colourActivity) {
    uint word = 0;
    for (int i = 0; i < 4; i++) {
        word |= (uint) coarsePixel((int) (in >> (8 * i) & 255), cells, colours, corr, CW, CH, w * 4 + i, y, channel,
                                   activity, colourActivity) << (8 * i);
    }
    return word;
}

KERNEL void restoreApply(__global uint *restrict u, __global uint *restrict v, __global const uint *restrict cells,
                         __global const uint *restrict colours, __global const uint *restrict corr, uint pitch,
                         uint height, uint outWords, uint cellsX, uint cellsY, int activity, int colourActivity) {
    const uint w = GROUP_X() * 64 + ITEM(), y = GROUP_Y();
    if (w >= outWords || y >= height) {
        return;
    }
    // the word's four pixels share one cell (CELL / 2 = 4 colour pixels): nothing to do where it has an edge, or where
    // the corrections its pixels blend (cells w - 1 .. w + 1 of two cell rows, as correctionAt() reads them) are all
    // zero: most of a picture. Then that plane's word is neither read nor written (in place: it stays as it is).
    const int CW = (int) cellsX, CH = (int) cellsY;
    if (!calm(cellAt(cells, CW, CH, (int) w, (int) y / (CELL / 2)), cellAt(colours, CW, CH, (int) w, (int) y / (CELL / 2)),
              activity, colourActivity)) {
        return;
    }
    const int uy = 2 * (int) y - (CELL / 2 - 1), iy = uy >= 0 ? uy / CELL : -1;
    uint anyU = 0, anyV = 0;
    for (int dy = 0; dy < 2; dy++) {
        for (int dx = -1; dx < 2; dx++) {
            const uint c = cellAt(corr, CW, CH, (int) w + dx, iy + dy);
            anyU |= (c & 0xffff) ^ 32768;
            anyV |= (c >> 16 & 0xffff) ^ 32768;
        }
    }
    const uint index = y * (pitch >> 2) + w;
    if (anyU != 0) {
        u[index] = coarseWord(u[index], cells, colours, corr, CW, CH, (int) w, (int) y, 0, activity, colourActivity);
    }
    if (anyV != 0) {
        v[index] = coarseWord(v[index], cells, colours, corr, CW, CH, (int) w, (int) y, 1, activity, colourActivity);
    }
}
