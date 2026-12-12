// SPDX-License-Identifier: GPL-3.0-only
// V7 GPU lab: the programs that run on the PS4's GPU (AMD GCN, gfx701). OpenCL C 1.2 without its standard headers:
// only what is defined here exists. build_kernels.py compiles them, checks every instruction and refuses a kernel that
// needs anything the lab does not set up (FLAT instructions, local memory, scratch memory, other registers).
//
// Everything is whole-number arithmetic, so a result is either identical to the CPU's (reference.h) or wrong. Each
// work item writes only its own words. Pictures are planes of 8-bit pixels, read and written four at a time; pitches
// are in words (4 pixels). Work groups have 64 items in a row; a kernel with rows gets one row of groups per row.
//
// The PC tests compile this same file as C++ (host_cl.h).

#ifndef V7_HOST_CL
typedef unsigned char uchar;
typedef unsigned int uint;
typedef uint uint4 __attribute__((ext_vector_type(4)));

#define KERNEL __kernel __attribute__((reqd_work_group_size(64, 1, 1)))
// a real call would need a stack, which the lab does not set up (build_kernels.py refuses it)
#define INLINE static inline __attribute__((always_inline))
#define GROUP_X() __builtin_amdgcn_workgroup_id_x()
#define GROUP_Y() __builtin_amdgcn_workgroup_id_y()
#define ITEM() __builtin_amdgcn_workitem_id_x()
// sum + the absolute differences of the four bytes
#define SAD4(a, b, sum) __builtin_amdgcn_sad_u8(a, b, sum)
// (a + b + 1) / 2 for each of the four bytes
#define AVG4(a, b) __builtin_amdgcn_lerp(a, b, 0x01010101u)
// the four bytes that start at byte `n` (0..3) of the eight bytes lo, hi
#define BYTES(hi, lo, n) __builtin_amdgcn_alignbyte(hi, lo, n)
#endif

INLINE int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

INLINE int absi(int v) { return v < 0 ? -v : v; }

// A vector is one word: x in the low half, y in the high half (both signed).
INLINE int vx(uint v) { return (int) (v << 16) >> 16; }

INLINE int vy(uint v) { return (int) v >> 16; }

INLINE uint pack(int x, int y) { return ((uint) x & 0xffffu) | ((uint) y << 16); }

// ---- the first proof: known numbers -------------------------------------------------------------------------------

KERNEL void fill(__global uint *restrict out, uint n, uint seed) {
    uint i = GROUP_X() * 64 + ITEM();
    if (i < n) {
        out[i] = (i * 2654435761u) ^ seed;
    }
}

// ---- memory speed: 16 bytes per item ------------------------------------------------------------------------------

KERNEL void copy16(__global const uint4 *restrict in, __global uint4 *restrict out, uint n) {
    uint i = GROUP_X() * 64 + ITEM();
    if (i < n) {
        out[i] = in[i];
    }
}

// ---- the picture pyramid: out = the rounded averages of 2x2 pixels of in ------------------------------------------

// 4 pixels of one row and the 4 below them: their two averages, in bits 0..7 and 16..23
INLINE uint average2x2(uint a, uint b) {
    const uint m = 0x00ff00ffu;
    uint sum = (a & m) + ((a >> 8) & m) + (b & m) + ((b >> 8) & m) + 0x00020002u;
    return (sum >> 2) & m;
}

// width: of out, in words
KERNEL void halve(__global const uint *restrict in, __global uint *restrict out, uint inPitch, uint outPitch,
                  uint width) {
    uint x = GROUP_X() * 64 + ITEM(), y = GROUP_Y();
    if (x >= width) {
        return;
    }
    __global const uint *row = in + 2 * y * inPitch + 2 * x;
    uint l = average2x2(row[0], row[inPitch]), r = average2x2(row[1], row[inPitch + 1]);
    out[y * outPitch + x] = (l & 0xffu) | ((l >> 8) & 0xff00u) | ((r & 0xffu) << 16) | ((r & 0xff0000u) << 8);
}

// ---- the motion search: one item per block of 16x16 pixels --------------------------------------------------------
//
// Tries every vector at most `range` pixels from the predicted one (in both directions) and keeps the one with the
// smallest cost: the sum of absolute differences + lambda for every pixel it is away from the prediction. The first
// one wins a tie (top to bottom, then left to right). Vectors are limited so that the block in `ref` lies inside the
// picture. The prediction is the vector of the block that covers this one `predShift` levels up, scaled to this size.
// A smaller picture has fewer whole blocks than half of this one's (1080 rows: 67 here, 33 above): the last one is
// used for all that lie beyond it. predPitch, predRows: the blocks up there.
//
// out: two words per block: the vector, its cost
KERNEL void search(__global const uint *restrict cur, __global const uint *restrict ref,
                   __global const uint *restrict pred, __global uint *restrict out, uint pitch, uint width,
                   uint height, uint blocksX, uint predPitch, uint predRows, uint predShift, int range,
                   uint lambda) {
    uint bx = GROUP_X() * 64 + ITEM(), by = GROUP_Y();
    if (bx >= blocksX) {
        return;
    }
    const int x = (int) bx * 16, y = (int) by * 16;
    uint upX = bx >> predShift, upY = by >> predShift;
    upX = upX < predPitch ? upX : predPitch - 1;
    upY = upY < predRows ? upY : predRows - 1;
    const uint p = pred[2 * (upY * predPitch + upX)];
    const int px = vx(p) * (1 << predShift), py = vy(p) * (1 << predShift);
    const int minX = -x, maxX = (int) width - 16 - x, minY = -y, maxY = (int) height - 16 - y;
    uint bestCost = 0xffffffffu, best = 0;
    for (int dy = -range; dy <= range; dy++) {
        for (int dx = -range; dx <= range; dx++) {
            const int mx = clampi(px + dx, minX, maxX), my = clampi(py + dy, minY, maxY);
            const uint sx = (uint) (x + mx), sy = (uint) (y + my), shift = sx & 3;
            __global const uint *c = cur + (uint) y * pitch + ((uint) x >> 2);
            __global const uint *r = ref + sy * pitch + (sx >> 2);
            uint cost = lambda * (uint) (absi(mx - px) + absi(my - py));
            for (int row = 0; row < 16; row++) {
                uint a = r[0], b = r[1], d = r[2], e = r[3], f = r[4];
                cost = SAD4(c[0], BYTES(b, a, shift), cost);
                cost = SAD4(c[1], BYTES(d, b, shift), cost);
                cost = SAD4(c[2], BYTES(e, d, shift), cost);
                cost = SAD4(c[3], BYTES(f, e, shift), cost);
                c += pitch;
                r += pitch;
            }
            if (cost < bestCost) {
                bestCost = cost;
                best = pack(mx, my);
            }
        }
    }
    out[2 * (by * blocksX + bx)] = best;
    out[2 * (by * blocksX + bx) + 1] = bestCost;
}

// ---- the picture between two others -------------------------------------------------------------------------------

INLINE uint pixel(__global const uchar *restrict p, uint pitch, int width, int height, int x, int y) {
    return p[(uint) clampi(y, 0, height - 1) * pitch + (uint) clampi(x, 0, width - 1)];
}

// The pixel at a position in half pixels: the pixel there, or the rounded average of its 2 or 4 neighbours.
// Positions outside the picture repeat its edge. (The CPU's fetch() in player/enhance/kernels.h.)
INLINE uint sample(__global const uchar *restrict p, uint pitch, int width, int height, int x2, int y2) {
    const int x = x2 >> 1, y = y2 >> 1, hx = x2 & 1, hy = y2 & 1;
    const uint a = pixel(p, pitch, width, height, x, y);
    if (hx == 0 && hy == 0) {
        return a;
    }
    const uint b = pixel(p, pitch, width, height, x + hx, y + hy);
    if (hx == 0 || hy == 0) {
        return (a + b + 1) >> 1;
    }
    return (a + b + pixel(p, pitch, width, height, x + 1, y) + pixel(p, pitch, width, height, x, y + 1) + 2) >> 2;
}

// Every 16x16 block (of the full size picture) takes half its vector back into the first picture and half of it on
// into the second, and shows the rounded average of both. Vectors are whole pixels, so half of one is a whole number
// of half pixels. shift: 0 = the full size plane, 1 = a colour plane (half the size in both directions).
// pitch: in bytes; outWords: the words in a row of out
KERNEL void between(__global const uchar *restrict first, __global const uchar *restrict second,
                    __global const uint *restrict vectors, __global uint *restrict out, uint pitch, uint width,
                    uint height, uint outWords, uint blocksX, uint blocksY, uint shift) {
    const uint w = GROUP_X() * 64 + ITEM(), y = GROUP_Y();
    if (w >= outWords) {
        return;
    }
    const uint size = 4 - shift;   // log2 of a block's size here
    uint by = y >> size;
    by = by < blocksY ? by : blocksY - 1;   // the rows below the last whole block use its vectors
    uint word = 0;
    for (uint i = 0; i < 4; i++) {
        const uint x = 4 * w + i;
        uint bx = x >> size;
        bx = bx < blocksX ? bx : blocksX - 1;
        const uint v = vectors[2 * (by * blocksX + bx)];
        const int mx = vx(v) >> shift, my = vy(v) >> shift;
        const uint a = sample(first, pitch, (int) width, (int) height, 2 * (int) x - mx, 2 * (int) y - my);
        const uint b = sample(second, pitch, (int) width, (int) height, 2 * (int) x + mx, 2 * (int) y + my);
        word |= ((a + b + 1) >> 1) << (8 * i);
    }
    out[y * (pitch >> 2) + w] = word;
}

// ---- a chain for timing: a fixed amount of arithmetic per item, no reads --------------------------------------------

KERNEL void spin(__global uint *restrict out, uint n, uint rounds) {
    uint i = GROUP_X() * 64 + ITEM();
    uint a = i, b = i ^ 0x9e3779b9u;
    for (uint k = 0; k < rounds; k++) {
        a = SAD4(a, b, a + k);
        b = AVG4(b ^ a, a);
    }
    if (i < n) {
        out[i] = a ^ b;
    }
}
