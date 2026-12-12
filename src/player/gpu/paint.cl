// SPDX-License-Identifier: GPL-3.0-or-later
// The last step of V7's motion smoothing on the PS4's GPU (AMD GCN, gfx701): draws the picture between two others from
// the block vectors that the processor found. The result is the same, byte for byte, as that of the processor's code
// (Painter in enhance/motion.cpp): tests/v7-ng6/check_paint.sh compiles this file as C++ and compares them.
//
// OpenCL C 1.2 without its standard headers, whole numbers only, compiled and checked by
// tests/gpu-lab/build_kernels.py (no FLAT or DS instructions, no local or scratch memory). One item writes one word:
// four pixels of a row. Work groups: 64 items of a row. NG8: brightness overlaps the four nearest 8x8 blocks with
// confidence; colour takes its own 4x4 block.

#ifndef V7_HOST_CL
typedef unsigned char uchar;
typedef unsigned int uint;

#define KERNEL __kernel __attribute__((reqd_work_group_size(64, 1, 1)))
#define INLINE static inline __attribute__((always_inline))
#define GROUP_X() __builtin_amdgcn_workgroup_id_x()
#define GROUP_Y() __builtin_amdgcn_workgroup_id_y()
#define ITEM() __builtin_amdgcn_workitem_id_x()
#endif

#define NEAR_IS_FROM 1u
#define OVERLAP 2u
#define BROADCAST 4u
#define MERGE 1
#define CONF_SHIFT 1
#define SAME 12
#define DIFFERENT 28

INLINE int limit(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

INLINE int magnitude(int v) { return v < 0 ? -v : v; }

// a vector is one word: x in the low half, y in the high half (both signed), in half pixels of the full size picture
INLINE int vx(uint v) { return (int) (v << 16) >> 16; }

INLINE int vy(uint v) { return (int) v >> 16; }

INLINE int apart(uint a, uint b) {
    return magnitude(vx(a) - vx(b)) > MERGE || magnitude(vy(a) - vy(b)) > MERGE;
}

// how much of a displacement lies before the output moment
INLINE int part(int v, int share) { return (v * share + 128) >> 8; }

INLINE int texel(__global const uchar *restrict p, uint pitch, int width, int height, int x, int y) {
    return p[(uint) limit(y, 0, height - 1) * pitch + (uint) limit(x, 0, width - 1)];
}

// kernel::between() for one pixel
INLINE int between(int a, int b, int c, int d) {
    const int x = (b + c + 1) >> 1, y = (a + d + 1) >> 1;
    return limit(x + ((x - y + 4) >> 3), 0, 255);
}

INLINE int across(__global const uchar *restrict p, uint pitch, int width, int height, int x, int y, int odd) {
    if (!odd) {
        return texel(p, pitch, width, height, x, y);
    }
    return between(texel(p, pitch, width, height, x - 1, y), texel(p, pitch, width, height, x, y),
                   texel(p, pitch, width, height, x + 1, y), texel(p, pitch, width, height, x + 2, y));
}

// the pixel at a position in half pixels: kernel::fetchSharp() (brightness) or kernel::fetch() (colour)
INLINE int sample(__global const uchar *restrict p, uint pitch, int width, int height, int x2, int y2, uint sharp) {
    const int x = x2 >> 1, y = y2 >> 1, hx = x2 & 1, hy = y2 & 1;
    if (sharp) {
        if (!hy) {
            return across(p, pitch, width, height, x, y, hx);
        }
        return between(across(p, pitch, width, height, x, y - 1, hx), across(p, pitch, width, height, x, y, hx),
                       across(p, pitch, width, height, x, y + 1, hx), across(p, pitch, width, height, x, y + 2, hx));
    }
    const int a = texel(p, pitch, width, height, x, y);
    if (!hx && !hy) {
        return a;
    }
    const int b = texel(p, pitch, width, height, x + hx, y + hy);
    if (!hx || !hy) {
        return (a + b + 1) >> 1;
    }
    return (a + b + texel(p, pitch, width, height, x + 1, y) + texel(p, pitch, width, height, x, y + 1) + 2) >> 2;
}

// near + (far - near) * weight, only as far as the two agree
INLINE int mixed(int near, int far, int farWeight) {
    const int d = far - near;
    const int room = DIFFERENT - magnitude(d);
    const int agree = limit(room, 0, DIFFERENT - SAME);
    return near + ((d * agree * farWeight + 128) >> 8);
}

// a vector's confidence at a pixel from the difference of its two samples
INLINE int weightOf(int difference) {
    const int confidence = 16 - (difference >> CONF_SHIFT);
    return confidence < 1 ? 1 : confidence;
}

// The pixel drawn along one vector: its two samples, and mixed() of them
INLINE int along(__global const uchar *restrict from, __global const uchar *restrict to, uint pitch, int W, int H,
                 int px, int py, uint q, uint shift, int phase, int farWeight, int nearIsFrom, int *difference) {
    // colour moves by half the vector, rounded towards 0 like the processor's division
    const int qx = shift ? vx(q) / 2 : vx(q), qy = shift ? vy(q) / 2 : vy(q);
    const int ax = 2 * px - part(qx, phase), ay = 2 * py - part(qy, phase);
    const int sa = sample(from, pitch, W, H, ax, ay, shift == 0);
    const int sb = sample(to, pitch, W, H, ax + qx, ay + qy, shift == 0);
    *difference = magnitude(sa - sb);
    return nearIsFrom ? mixed(sa, sb, farWeight) : mixed(sb, sa, farWeight);
}

// blocks: two words for each 8x8 block (rows of blocksX): its vector; its trust (0..16) (+ 256 if it stands still:
// broadcast graphics, drawn from it alone). shift: 0 = brightness, 1 = a colour plane. pitch: bytes in a row of every plane; outWords: the words
// to write in one. phase: 1..255 of 256. farWeight, toWeight: of 16. flags: above. firstRow: where the rows of this
// piece of work start.
//
// Brightness (enhance/motion.cpp Painter::tile): the four blocks whose centres surround the pixel, weighted by the
// bilinear window (16 per axis) and by each one's confidence at the pixel, divided exactly; their trust interpolated by
// the window. Vectors within MERGE of the first corner's are that one. Colour (Painter::colourBlock): the pixel's own
// 4x4 block and its trust.
KERNEL void paint(__global const uchar *restrict from, __global const uchar *restrict to,
                  __global const uint *restrict blocks, __global uint *restrict out, uint pitch, uint width,
                  uint height, uint outWords, uint blocksX, uint blocksY, uint shift, int phase, int farWeight,
                  int toWeight, uint flags, uint firstRow) {
    const uint w = GROUP_X() * 64 + ITEM(), y = firstRow + GROUP_Y();
    if (w >= outWords || y >= height) {
        return;
    }
    const int lastCol = (int) blocksX - 1, lastRow = (int) blocksY - 1;
    const int W = (int) width, H = (int) height, py = (int) y;
    const int nearIsFrom = (flags & NEAR_IS_FROM) != 0;
    const int overlap = (flags & OVERLAP) != 0;
    // brightness: the block rows above / below the pixel's centre line, and how far it lies between them (1..15)
    const int ty = 2 * py + 1 - 8, ry = ty & 15;
    const int north = limit(ty >> 4, 0, lastRow), south = limit((ty >> 4) + 1, 0, lastRow);
    const int sw = overlap ? ry : (ry < 8 ? 0 : 16), nw = 16 - sw;
    uint word = 0;
    for (uint i = 0; i < 4; i++) {
        const int px = (int) (4 * w + i);
        const int plainA = texel(from, pitch, W, H, px, py), plainB = texel(to, pitch, W, H, px, py);
        const int plain = (flags & BROADCAST) != 0 ? (nearIsFrom ? plainA : plainB)
                                                   : (plainA * (16 - toWeight) + plainB * toWeight + 8) >> 4;
        int value = plain;
        if (shift != 0) {
            int difference;
            const uint at = 2 * (uint) ((py >> 2) * (int) blocksX + (px >> 2));
            const int trust = (int) (blocks[at + 1] & 255u);
            if (trust != 0) {
                const int pred = along(from, to, pitch, W, H, px, py, blocks[at], shift, phase, farWeight, nearIsFrom,
                                       &difference);
                value = (pred * trust + plain * (16 - trust) + 8) >> 4;
            }
        } else if ((flags & BROADCAST) != 0
                   && (blocks[2 * (uint) (limit(py >> 3, 0, lastRow) * (int) blocksX + limit(px >> 3, 0, lastCol)) + 1]
                       & 256u) != 0) {
            // a stationary block of broadcast graphics: only its own vector, none (Painter::anchored)
            int difference;
            value = along(from, to, pitch, W, H, px, py, 0u, 0, phase, farWeight, nearIsFrom, &difference);
        } else {
            const int tx = 2 * px + 1 - 8, rx = tx & 15;
            const int west = limit(tx >> 4, 0, lastCol), east = limit((tx >> 4) + 1, 0, lastCol);
            const int ew = overlap ? rx : (rx < 8 ? 0 : 16), ww = 16 - ew;
            const uint at[4] = {2 * (uint) (north * (int) blocksX + west), 2 * (uint) (north * (int) blocksX + east),
                                2 * (uint) (south * (int) blocksX + west), 2 * (uint) (south * (int) blocksX + east)};
            const int win[4] = {nw * ww, nw * ew, sw * ww, sw * ew};
            uint v[4];
            int trustSum = 0, spread = 0;
            for (int k = 0; k < 4; k++) {
                v[k] = blocks[at[k]];
                trustSum += win[k] * (int) (blocks[at[k] + 1] & 255u);
                spread |= apart(v[0], v[k]);
            }
            const int trust = (trustSum + 128) >> 8;
            if (trust != 0) {
                // each distinct vector once (merged ones: one; then the division gives its value exactly)
                int d0, d1, d2, d3;
                const int p0 = along(from, to, pitch, W, H, px, py, v[0], 0, phase, farWeight, nearIsFrom, &d0);
                int p1 = p0, p2 = p0, p3 = p0;
                d1 = d2 = d3 = d0;
                if (spread) {
                    if (v[1] != v[0]) {
                        p1 = along(from, to, pitch, W, H, px, py, v[1], 0, phase, farWeight, nearIsFrom, &d1);
                    }
                    if (v[2] == v[1]) {
                        p2 = p1;
                        d2 = d1;
                    } else if (v[2] != v[0]) {
                        p2 = along(from, to, pitch, W, H, px, py, v[2], 0, phase, farWeight, nearIsFrom, &d2);
                    }
                    if (v[3] == v[2]) {
                        p3 = p2;
                        d3 = d2;
                    } else if (v[3] == v[1]) {
                        p3 = p1;
                        d3 = d1;
                    } else if (v[3] != v[0]) {
                        p3 = along(from, to, pitch, W, H, px, py, v[3], 0, phase, farWeight, nearIsFrom, &d3);
                    }
                }
                const int w0 = win[0] * weightOf(d0), w1 = win[1] * weightOf(d1), w2 = win[2] * weightOf(d2),
                          w3 = win[3] * weightOf(d3);
                const int num = w0 * p0 + w1 * p1 + w2 * p2 + w3 * p3, sum = w0 + w1 + w2 + w3;
                value = (int) ((uint) (num + sum / 2) / (uint) sum);
                if (trust < 16) {
                    value = (value * trust + plain * (16 - trust) + 8) >> 4;
                }
            }
        }
        word |= (uint) limit(value, 0, 255) << (8 * i);
    }
    out[y * (pitch >> 2) + w] = word;
}
