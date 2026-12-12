// SPDX-License-Identifier: GPL-3.0-or-later
// V7's motion search (PairMotion::search in enhance/motion.cpp) on the PS4's GPU (AMD GCN, gfx701), with exactly the
// processor's vectors and costs: tests/v7-ng9/check_motion.sh compiles this file as C++ and compares them.
//
// OpenCL C 1.2 without its standard headers, whole numbers only, compiled and checked by
// tests/gpu-lab/build_kernels.py (no FLAT or DS instructions, no local or scratch memory). Every kernel reads the
// context (motion_layout.h) and a number t: the level of `halve`, and for the others the first group (the sender may
// split the groups of a `bulk` program into several dispatches).
//
// Each block of a level uses what the blocks to its left and above found. So the work of a level is split: one
// dispatch searches everything that does not depend on those blocks, for all blocks at once ("First"); then one
// dispatch searches the rest ("Rows", NG10): one group per row of blocks, from left to right. A block needs the final
// vectors of the blocks above it, up to the one above and to the right, so a row follows the row above it at two
// blocks' distance. Each block hands its vector on in one word (MB_HANDOFF) together with the pair's epoch; the row
// below waits until the word carries this pair's epoch. The words are read past the first level cache (volatile:
// GLC), so no other order of memory operations is needed. Groups start in the order of their numbers, so a row only
// waits for rows that run already; if a word never comes (a limit of looks) the row gives up, marks the pair in
// MB_STATUS and goes on: the processor then searches that pair itself. NG9 sent one dispatch per diagonal instead
// (707 for a 1080p pair).
//
// One work group (64 items, one wavefront) searches one block: its items try 64 candidate vectors at once, and
// v_readlane takes the first of the best in the processor's order, so ties end the same. `lonely`, `refine`, `pad`
// and `halve` have one item per block (or 4 pixels) instead.
//
// Every level has a border that repeats its edge (motion_layout.h), so a block partly outside the picture reads the
// processor's clamped pixels directly. Rows of a block are read four at a time (all their words, then the sums): the
// GPU waits for memory once per four rows, not for every word.
//
// The PC build (V7_HOST_CL) runs only item 0 of a group for the searches: it tries the candidates one after another.

#ifndef V7_HOST_CL
typedef unsigned char uchar;
typedef unsigned int uint;

#define KERNEL __kernel __attribute__((reqd_work_group_size(64, 1, 1)))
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
// the value of x in item `lane` (the same lane for all items)
#define LANE_VALUE(x, lane) ((uint) __builtin_amdgcn_readlane((int) (x), (int) (lane)))
// a word another group writes while this one runs: read from the second level cache, never the first (GLC)
#define HANDOFF_LOAD(p) (*(volatile __global const uint *) (p))
#define HANDOFF_STORE(p, v) (*(volatile __global uint *) (p) = (v))
// between two looks at such a word: let the other wavefronts of the unit run (about 128 clocks)
#define PAUSE() __builtin_amdgcn_s_sleep(2)
#define HANDOFF_LOOKS 65536        // about 30 to 70 ms, far beyond a level's whole work
#else
// the PC: groups run one after another (a word is always there already), or on threads of their own (tests)
#define HANDOFF_LOAD(p) __atomic_load_n((const uint *) (p), __ATOMIC_ACQUIRE)
#define HANDOFF_STORE(p, v) __atomic_store_n((uint *) (p), (uint) (v), __ATOMIC_RELEASE)
#ifndef V7_HOST_PAUSE
#define V7_HOST_PAUSE() __builtin_ia32_pause()
#endif
#define PAUSE() V7_HOST_PAUSE()
#ifdef V7_HOST_LOOKS
#define HANDOFF_LOOKS V7_HOST_LOOKS
#else
#define HANDOFF_LOOKS (1 << 30)
#endif
#endif

#include "motion_layout.h"

// a loop the compiler keeps as one (the code of a kernel must stay small enough for short branches)
#ifdef V7_HOST_CL
#define ONE_AT_A_TIME
#else
#define ONE_AT_A_TIME _Pragma("unroll 1")
#endif

#define INT_BIG 0x7fffffff        // INT_MAX: the cost before the first candidate
#define FAR_AWAY 0x3fffffff       // INT_MAX / 2: a block further outside than half of it

INLINE int mini(int a, int b) { return a < b ? a : b; }

INLINE int maxi(int a, int b) { return a > b ? a : b; }

INLINE int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

INLINE int absi(int v) { return v < 0 ? -v : v; }

INLINE int vx(uint v) { return (int) (v << 16) >> 16; }

INLINE int vy(uint v) { return (int) v >> 16; }

INLINE uint pack(int x, int y) { return ((uint) x & 0xffffu) | ((uint) y << 16); }

INLINE uint scaled(uint v, int k) { return pack(vx(v) * k, vy(v) * k); }

INLINE int lengthOf(uint v) { return absi(vx(v)) + absi(vy(v)); }

INLINE int apart(uint a, uint b, int limit) { return absi(vx(a) - vx(b)) > limit || absi(vy(a) - vy(b)) > limit; }

// ---- the context ---------------------------------------------------------------------------------------------------

typedef struct {
    __global const uchar *p;       // its pixel (0, 0); the border lies before and after it
    uint pitch;
    int width, height;
} Plane;

INLINE __global uchar *addressAt(__global const uint *restrict ctx, uint word) {
    return (__global uchar *) (((unsigned long) ctx[word + 1] << 32) | (unsigned long) ctx[word]);
}

INLINE Plane planeOf(__global const uint *restrict ctx, uint picture, uint level) {
    const uint w = MC_PLANE(picture, level);
    Plane p;
    p.p = addressAt(ctx, w);
    p.pitch = ctx[w + 2];
    p.width = (int) ctx[w + 3];
    p.height = (int) ctx[w + 4];
    return p;
}

INLINE __global uint *bufferOf(__global const uint *restrict ctx, uint d, uint b) {
    return (__global uint *) addressAt(ctx, MC_BUFFER(d, b));
}

INLINE int colsOf(__global const uint *restrict ctx, uint grid) { return (int) ctx[MC_GRID + 2 * grid]; }

INLINE int rowsOf(__global const uint *restrict ctx, uint grid) { return (int) ctx[MC_GRID + 2 * grid + 1]; }

// PairMotion::search's at(): the block at (c, r), moved into the grid
INLINE uint cell(int c, int r, int cols, int rows) {
    return (uint) (clampi(r, 0, rows - 1) * cols + clampi(c, 0, cols - 1));
}

// the pixel (x, y) of a plane; inside its border also where x or y is negative
INLINE __global const uchar *pixelAt(const Plane *p, int x, int y) {
    return p->p + (y * (int) p->pitch + x);
}

// ---- differences ---------------------------------------------------------------------------------------------------

INLINE __global const uint *wordsAt(__global const uchar *q) {
    return (__global const uint *) ((unsigned long) q & ~(unsigned long) 3);
}

INLINE uint shiftOf(__global const uchar *q) { return (uint) ((unsigned long) q & 3u); }

// 4 pixels at any byte (the word after them is read too)
INLINE uint word4(__global const uchar *q) {
    __global const uint *w = wordsAt(q);
    return BYTES(w[1], w[0], shiftOf(q));
}

typedef struct {
    uint w0, w1, w2, w3, w4, w5;   // 6 aligned words: 20 bytes from any byte of the first
} Words;

INLINE Words load6(__global const uchar *q) {
    __global const uint *w = wordsAt(q);
    Words r;
    r.w0 = w[0];
    r.w1 = w[1];
    r.w2 = w[2];
    r.w3 = w[3];
    r.w4 = w[4];
    r.w5 = w[5];
    return r;
}

INLINE Words load5(__global const uchar *q) {
    __global const uint *w = wordsAt(q);
    Words r;
    r.w0 = w[0];
    r.w1 = w[1];
    r.w2 = w[2];
    r.w3 = w[3];
    r.w4 = w[4];
    r.w5 = 0;
    return r;
}

INLINE Words load3(__global const uchar *q) {
    __global const uint *w = wordsAt(q);
    Words r;
    r.w0 = w[0];
    r.w1 = w[1];
    r.w2 = w[2];
    r.w3 = r.w4 = r.w5 = 0;
    return r;
}

// the 4 bytes at byte o (0 .. 7) + 4 k of the words (k constant: no indexing of registers)
INLINE uint pick(const Words *w, int k, uint o) {
    const uint a = k == 0 ? w->w0 : k == 1 ? w->w1 : k == 2 ? w->w2 : k == 3 ? w->w3 : w->w4;
    const uint b = k == 0 ? w->w1 : k == 1 ? w->w2 : k == 2 ? w->w3 : k == 3 ? w->w4 : w->w5;
    const uint c = k == 0 ? w->w2 : k == 1 ? w->w3 : k == 2 ? w->w4 : w->w5;
    return o >= 4u ? BYTES(c, b, o - 4u) : BYTES(b, a, o);
}

// the sums of four rows of 16 (or 8) pixels: words loaded first, then used (named, never arrays: the compiler would
// put an array into local memory)
#define SAD_ROW16(A, B, oa, ob, sum) \
    sum = SAD4(pick(&A, 0, oa), pick(&B, 0, ob), sum); \
    sum = SAD4(pick(&A, 1, oa), pick(&B, 1, ob), sum); \
    sum = SAD4(pick(&A, 2, oa), pick(&B, 2, ob), sum); \
    sum = SAD4(pick(&A, 3, oa), pick(&B, 3, ob), sum)
#define SAD_ROW8(A, B, oa, ob, sum) \
    sum = SAD4(pick(&A, 0, oa), pick(&B, 0, ob), sum); \
    sum = SAD4(pick(&A, 1, oa), pick(&B, 1, ob), sum)

// n x n pixels (n: 8 or 16) of a at (ax, ay) and of b at (bx, by), both inside the planes or their borders. Four rows
// at a time: all their words first.
INLINE int sadBlock(const Plane *a, int ax, int ay, const Plane *b, int bx, int by, int n, int eight) {
    __global const uchar *pa = pixelAt(a, ax, ay), *pb = pixelAt(b, bx, by);
    const int sa = (int) a->pitch, sb = (int) b->pitch;
    const uint oa = shiftOf(pa), ob = shiftOf(pb);
    uint sum = 0;
    if (eight) {
        // the rows (one wavefront per row of blocks, so registers are plenty): eight rows at a time
        ONE_AT_A_TIME
        for (int j = 0; j < n; j += 8) {
            __global const uchar *ra = pa + j * sa, *rb = pb + j * sb;
            if (n == 8) {
                const Words a0 = load3(ra), a1 = load3(ra + sa), a2 = load3(ra + 2 * sa), a3 = load3(ra + 3 * sa);
                const Words a4 = load3(ra + 4 * sa), a5 = load3(ra + 5 * sa), a6 = load3(ra + 6 * sa);
                const Words a7 = load3(ra + 7 * sa);
                const Words b0 = load3(rb), b1 = load3(rb + sb), b2 = load3(rb + 2 * sb), b3 = load3(rb + 3 * sb);
                const Words b4 = load3(rb + 4 * sb), b5 = load3(rb + 5 * sb), b6 = load3(rb + 6 * sb);
                const Words b7 = load3(rb + 7 * sb);
                SAD_ROW8(a0, b0, oa, ob, sum);
                SAD_ROW8(a1, b1, oa, ob, sum);
                SAD_ROW8(a2, b2, oa, ob, sum);
                SAD_ROW8(a3, b3, oa, ob, sum);
                SAD_ROW8(a4, b4, oa, ob, sum);
                SAD_ROW8(a5, b5, oa, ob, sum);
                SAD_ROW8(a6, b6, oa, ob, sum);
                SAD_ROW8(a7, b7, oa, ob, sum);
            } else {
                const Words a0 = load5(ra), a1 = load5(ra + sa), a2 = load5(ra + 2 * sa), a3 = load5(ra + 3 * sa);
                const Words a4 = load5(ra + 4 * sa), a5 = load5(ra + 5 * sa), a6 = load5(ra + 6 * sa);
                const Words a7 = load5(ra + 7 * sa);
                const Words b0 = load5(rb), b1 = load5(rb + sb), b2 = load5(rb + 2 * sb), b3 = load5(rb + 3 * sb);
                const Words b4 = load5(rb + 4 * sb), b5 = load5(rb + 5 * sb), b6 = load5(rb + 6 * sb);
                const Words b7 = load5(rb + 7 * sb);
                SAD_ROW16(a0, b0, oa, ob, sum);
                SAD_ROW16(a1, b1, oa, ob, sum);
                SAD_ROW16(a2, b2, oa, ob, sum);
                SAD_ROW16(a3, b3, oa, ob, sum);
                SAD_ROW16(a4, b4, oa, ob, sum);
                SAD_ROW16(a5, b5, oa, ob, sum);
                SAD_ROW16(a6, b6, oa, ob, sum);
                SAD_ROW16(a7, b7, oa, ob, sum);
            }
        }
        return (int) sum;
    }
    if (n == 8) {
        ONE_AT_A_TIME
        for (int j = 0; j < 8; j += 4) {
            __global const uchar *ra = pa + j * sa, *rb = pb + j * sb;
            const Words a0 = load3(ra), a1 = load3(ra + sa), a2 = load3(ra + 2 * sa), a3 = load3(ra + 3 * sa);
            const Words b0 = load3(rb), b1 = load3(rb + sb), b2 = load3(rb + 2 * sb), b3 = load3(rb + 3 * sb);
            SAD_ROW8(a0, b0, oa, ob, sum);
            SAD_ROW8(a1, b1, oa, ob, sum);
            SAD_ROW8(a2, b2, oa, ob, sum);
            SAD_ROW8(a3, b3, oa, ob, sum);
        }
        return (int) sum;
    }
    ONE_AT_A_TIME
    for (int j = 0; j < 16; j += 4) {
        __global const uchar *ra = pa + j * sa, *rb = pb + j * sb;
        const Words a0 = load5(ra), a1 = load5(ra + sa), a2 = load5(ra + 2 * sa), a3 = load5(ra + 3 * sa);
        const Words b0 = load5(rb), b1 = load5(rb + sb), b2 = load5(rb + 2 * sb), b3 = load5(rb + 3 * sb);
        SAD_ROW16(a0, b0, oa, ob, sum);
        SAD_ROW16(a1, b1, oa, ob, sum);
        SAD_ROW16(a2, b2, oa, ob, sum);
        SAD_ROW16(a3, b3, oa, ob, sum);
    }
    return (int) sum;
}

// ---- the search of one block (Search<N> in motion.cpp) ------------------------------------------------------------

typedef struct {
    Plane a, b;
    int x, y, n, lambda, nearX, nearY;
    int eight;                     // read 8 rows at a time (the rows; the others 4: more wavefronts fit)
} Search;

typedef struct {
    uint cost;
    int sad;
    uint v;
} Best;

INLINE Best none(void) {
    Best b;
    b.cost = INT_BIG;
    b.sad = INT_BIG;
    b.v = 0;
    return b;
}

INLINE Search searchAt(Plane a, Plane b, int x, int y, int n, int lambda, uint near) {
    Search s;
    s.a = a;
    s.b = b;
    s.x = x;
    s.y = y;
    s.n = n;
    s.lambda = lambda;
    s.nearX = vx(near);
    s.nearY = vy(near);
    s.eight = 0;
    return s;
}

// Search::sadOf (whole: the limit only lets the processor stop early where it does not take the vector). Partly
// outside, the processor repeats the edge (kernel::area): the border holds those pixels.
INLINE int sadOf(const Search *s, uint v) {
    const int n = s->n, bx = s->x + vx(v), by = s->y + vy(v);
    if (bx < -n / 2 || by < -n / 2 || bx + n / 2 > s->b.width || by + n / 2 > s->b.height) {
        return FAR_AWAY;
    }
    return sadBlock(&s->a, s->x, s->y, &s->b, bx, by, n, s->eight);
}

INLINE uint penaltyOf(const Search *s, uint v) {
    return (uint) (s->lambda * (absi(vx(v) - s->nearX) + absi(vy(v) - s->nearY)));
}

// the candidates of one call, in the processor's order
#define GEN_LIST 0u      // c0 .. c7
#define GEN_RING 1u      // the 8 around c0: rows -1 .. 1, columns -1 .. 1
#define GEN_WIDE 2u      // (0, 0), then rows -5 .. 5, columns -8 .. 8 without (0, 0): 187
#define GEN_LITTLE 3u    // rows -2 .. 2, columns -2 .. 2: 25
#define GEN_NEAR 4u      // every second of rows -6 .. 6, columns -12 .. 12 without the little ones: 82

typedef struct {
    uint kind, n;
    uint c0, c1, c2, c3, c4, c5, c6, c7;
} Gen;

INLINE Gen generator(uint kind, uint n) {
    Gen g;
    g.kind = kind;
    g.n = n;
    g.c0 = g.c1 = g.c2 = g.c3 = g.c4 = g.c5 = g.c6 = g.c7 = 0;
    return g;
}

INLINE void push(Gen *g, uint v) {
    if (g->n == 0) g->c0 = v;
    else if (g->n == 1) g->c1 = v;
    else if (g->n == 2) g->c2 = v;
    else if (g->n == 3) g->c3 = v;
    else if (g->n == 4) g->c4 = v;
    else if (g->n == 5) g->c5 = v;
    else if (g->n == 6) g->c6 = v;
    else g->c7 = v;
    g->n++;
}

INLINE uint genAt(const Gen *g, uint i) {
    if (g->kind == GEN_LIST) {
        return i == 0 ? g->c0 : i == 1 ? g->c1 : i == 2 ? g->c2 : i == 3 ? g->c3 : i == 4 ? g->c4 : i == 5 ? g->c5
                : i == 6 ? g->c6 : g->c7;
    }
    if (g->kind == GEN_RING) {
        const uint k = i < 4 ? i : i + 1;
        return pack(vx(g->c0) + (int) (k % 3) - 1, vy(g->c0) + (int) (k / 3) - 1);
    }
    if (g->kind == GEN_WIDE) {
        if (i == 0) {
            return 0;
        }
        const uint r = i - 1 < 93 ? i - 1 : i;
        return pack((int) (r % 17) - 8, (int) (r / 17) - 5);
    }
    if (g->kind == GEN_LITTLE) {
        return pack((int) (i % 5) - 2, (int) (i / 5) - 2);
    }
    uint row, col;
    if (i < 26) {
        row = i / 13;
        col = i % 13;
    } else if (i < 56) {
        row = 2 + (i - 26) / 10;
        col = (i - 26) % 10;
        col = col < 5 ? col : col + 3;
    } else {
        row = 5 + (i - 56) / 13;
        col = (i - 56) % 13;
    }
    return pack(2 * (int) col - 12, 2 * (int) row - 6);
}

// Tries the candidates in order: a later one is taken only when it costs less (Search::fresh and Search::test; a
// repeated candidate never changes anything).
INLINE void tryAll(const Search *s, Best *b, const Gen *g) {
    for (uint first = 0; first < g->n; first += 64) {
        const uint n = g->n - first < 64 ? g->n - first : 64;
#ifdef V7_HOST_CL
        for (uint i = 0; i < n; i++) {
            const uint v = genAt(g, first + i);
            const int sad = sadOf(s, v);
            const uint cost = (uint) sad + penaltyOf(s, v);
            if (cost < b->cost) {
                b->cost = cost;
                b->sad = sad;
                b->v = v;
            }
        }
#else
        const uint lane = ITEM();
        uint v = 0, cost = 0xffffffffu;
        int sad = 0;
        if (lane < n) {
            v = genAt(g, first + lane);
            sad = sadOf(s, v);
            cost = (uint) sad + penaltyOf(s, v);
        }
        for (uint i = 0; i < n; i++) {
            const uint c = LANE_VALUE(cost, i);
            if (c < b->cost) {
                b->cost = c;
                b->sad = (int) LANE_VALUE(sad, i);
                b->v = LANE_VALUE(v, i);
            }
        }
#endif
    }
}

// Search::descend: single steps from the best vector while it is not (almost) perfect
INLINE void descend(const Search *s, Best *b, int steps) {
    for (int i = 0; i < steps && b->sad > s->n * s->n; i++) {
        const uint c = b->v;
        Gen g = generator(GEN_RING, 8);
        g.c0 = c;
        tryAll(s, b, &g);
        if (b->v == c) {
            return;
        }
    }
}

INLINE void storeBest(__global uint *at, Best b) {
    at[0] = b.cost;
    at[1] = (uint) b.sad;
    at[2] = b.v;
}

INLINE Best loadBest(__global const uint *at) {
    Best b;
    b.cost = at[0];
    b.sad = (int) at[1];
    b.v = at[2];
    return b;
}

// ---- rows that wait for the row before them (NG10) -----------------------------------------------------------------

// A handed on word: the epoch (bits 0..7), x (8..19) and y (20..31) of the vector. Larger vectors do not fit; no
// search makes them (they would lie far outside), and a row that meets one gives the pair up like a missing word.
INLINE int fits(uint v) { return vx(v) >= -2048 && vx(v) <= 2047 && vy(v) >= -2048 && vy(v) <= 2047; }

INLINE uint handed(uint epoch, uint v) { return epoch | ((uint) vx(v) & 0xfffu) << 8 | ((uint) vy(v) & 0xfffu) << 20; }

INLINE uint vectorOf(uint w) { return pack((int) (w << 12) >> 20, (int) w >> 20); }

typedef struct {
    __global uint *words;          // this run's part of MB_HANDOFF: one word per block of the grid
    uint epoch;
    int failed;                    // a word did not come in time, or a vector did not fit
} Handoff;

INLINE Handoff handoffOf(__global const uint *restrict ctx, uint d, int part) {
    Handoff h;
    int at = 0;
    if (part > MH_NEARBY) at += colsOf(ctx, 2) * rowsOf(ctx, 2);
    if (part > MH_QUARTER) at += colsOf(ctx, 1) * rowsOf(ctx, 1);
    if (part > MH_HALF) at += colsOf(ctx, 0) * rowsOf(ctx, 0);
    h.words = bufferOf(ctx, d, MB_HANDOFF) + at;
    h.epoch = ctx[MC_EPOCH];
    h.failed = 0;
    return h;
}

// the vector of block `index`, once its row has handed it on in this pair
INLINE uint waitFor(Handoff *h, int index) {
    if (h->failed) {
        return 0;
    }
    ONE_AT_A_TIME
    for (int look = 0; look < HANDOFF_LOOKS; look++) {
        const uint w = HANDOFF_LOAD(h->words + index);
        if ((w & 0xffu) == h->epoch) {
            return vectorOf(w);
        }
        PAUSE();
    }
    h->failed = 1;
    return 0;
}

INLINE void handOn(Handoff *h, int index, uint v) {
    if (!fits(v)) {
        h->failed = 1;
    }
    if (ITEM() == 0) {
        HANDOFF_STORE(h->words + index, handed(h->epoch, v));
    }
}

// at the end of a row: a pair given up is marked for the processor (it then searches the pair itself)
INLINE void finish(const Handoff *h, __global const uint *restrict ctx, uint d) {
    if (h->failed && ITEM() == 0) {
        HANDOFF_STORE(bufferOf(ctx, d, MB_STATUS), h->epoch);
    }
}

// The vectors of the row above a block, as PairMotion::search's neighbours() takes them: above left, above and
// above right (at the edges the grid's own blocks, as at() clamps). One new word per block.
typedef struct {
    uint left, centre, right;
} Above;

INLINE void aboveOf(Handoff *h, Above *a, int col, int row, int cols) {
    if (row == 0) {
        return;
    }
    const int base = (row - 1) * cols;
    if (col == 0) {
        a->centre = waitFor(h, base);
        a->right = cols > 1 ? waitFor(h, base + 1) : a->centre;
        a->left = a->centre;
    } else {
        a->left = a->centre;
        a->centre = a->right;
        a->right = col + 1 < cols ? waitFor(h, base + col + 1) : a->centre;
    }
}

// neighbours() in motion.cpp: left, above, above right, above left
INLINE Gen neighboursOf(uint left, const Above *a, int col, int row) {
    Gen g = generator(GEN_LIST, 0);
    if (col > 0) {
        push(&g, left);
    }
    if (row > 0) {
        push(&g, a->centre);
        push(&g, a->right);
        push(&g, a->left);
    }
    return g;
}

// ---- the pyramid ---------------------------------------------------------------------------------------------------

// 4 pixels of one row and the 4 below them: their two averages, in bits 0..7 and 16..23
INLINE uint average2x2(uint a, uint b) {
    const uint m = 0x00ff00ffu;
    const uint sum = (a & m) + ((a >> 8) & m) + (b & m) + ((b >> 8) & m) + 0x00020002u;
    return (sum >> 2) & m;
}

// the rows of `out` with its border, of both pictures: groups (rows) of picture 0, then those of picture 1
INLINE int paddedRow(const Plane *out0, int pad, uint *picture) {
    const int rows = out0->height + 2 * pad;
    *picture = GROUP_Y() >= (uint) rows ? 1u : 0u;
    return (int) GROUP_Y() - (*picture ? rows : 0) - pad;
}

// The full size brightness of both pictures from the shared frames into the graphics processor's memory, with its
// border (the edge repeated): every later read of it stays in that memory. One item makes 4 pixels.
KERNEL void pad(__global const uint *restrict ctx, uint t) {
    const Plane out0 = planeOf(ctx, 0, 0);
    uint picture;
    const int yb = paddedRow(&out0, MC_PAD_FULL, &picture);
    const Plane out = planeOf(ctx, picture, 0);
    const int x = (int) ((GROUP_X() + t) * 64 + ITEM()) * 4 - MC_PAD_FULL;
    if (x + MC_PAD_FULL >= (int) out.pitch) {
        return;
    }
    __global const uchar *row = addressAt(ctx, MC_FRAME(picture))
                                + (uint) clampi(yb, 0, out.height - 1) * ctx[MC_FRAME(picture) + 2];
    uint word;
    if (x >= 0 && x + 4 <= out.width) {
        word = *(__global const uint *) (row + x);
    } else {
        word = 0;
        for (int i = 0; i < 4; i++) {
            word |= (uint) row[clampi(x + i, 0, out.width - 1)] << (8 * i);
        }
    }
    *(__global uint *) pixelAt(&out, x, yb) = word;
}

// level t of both pictures from level t - 1 (kernel::half), with its border: one item makes 4 pixels.
KERNEL void halve(__global const uint *restrict ctx, uint t) {
    const Plane out0 = planeOf(ctx, 0, t);
    uint picture;
    const int yb = paddedRow(&out0, MC_PAD, &picture);
    const Plane in = planeOf(ctx, picture, t - 1), out = planeOf(ctx, picture, t);
    const int x0 = (int) (GROUP_X() * 64 + ITEM()) * 4 - MC_PAD;
    if (x0 + MC_PAD >= (int) out.pitch) {
        return;
    }
    const int y = clampi(yb, 0, out.height - 1);
    uint word;
    if (x0 >= 0 && x0 + 4 <= out.width) {
        __global const uint *row = (__global const uint *) pixelAt(&in, 2 * x0, 2 * y);
        __global const uint *below = (__global const uint *) ((__global const uchar *) row + in.pitch);
        const uint l = average2x2(row[0], below[0]), r = average2x2(row[1], below[1]);
        word = (l & 0xffu) | ((l >> 8) & 0xff00u) | ((r & 0xffu) << 16) | ((r & 0xff0000u) << 8);
    } else {
        // the border, and the last pixels of a row: each pixel of the edge it repeats
        word = 0;
        for (int i = 0; i < 4; i++) {
            const int x = clampi(x0 + i, 0, out.width - 1);
            __global const uchar *p = pixelAt(&in, 2 * x, 2 * y);
            const uint top = word4(p), bottom = word4(p + in.pitch);   // (whole words: no 16-bit reads)
            const uint sum = (top & 0xffu) + ((top >> 8) & 0xffu) + (bottom & 0xffu) + ((bottom >> 8) & 0xffu) + 2u;
            word |= (sum >> 2) << (8 * i);
        }
    }
    *(__global uint *) pixelAt(&out, x0, yb) = word;
}

// ---- 1/16 size: fast movement --------------------------------------------------------------------------------------

KERNEL void wide(__global const uint *restrict ctx, uint t) {
    const uint d = GROUP_Y();
    const int cols = colsOf(ctx, 3), rows = rowsOf(ctx, 3), i = (int) (GROUP_X() + t);
    if (i >= cols * rows) {
        return;
    }
    const Plane a = planeOf(ctx, d, 4), b = planeOf(ctx, 1 - d, 4);
    const int col = i % cols, row = i / cols;
    const Search s = searchAt(a, b, mini(col * 8, a.width - 8), mini(row * 8, a.height - 8), 8, 4, 0);
    Best best = none();
    const Gen g = generator(GEN_WIDE, 187);
    tryAll(&s, &best, &g);
    if (ITEM() == 0) {
        bufferOf(ctx, d, MB_WIDE_V)[i] = best.v;
    }
}

// ---- 1/8 size: everything nearby -----------------------------------------------------------------------------------

INLINE Search nearbySearch(__global const uint *restrict ctx, uint d, int col, int row) {
    const Plane a = planeOf(ctx, d, 3), b = planeOf(ctx, 1 - d, 3);
    return searchAt(a, b, mini(col * 8, a.width - 8), mini(row * 8, a.height - 8), 8, 4, 0);
}

KERNEL void nearbyFirst(__global const uint *restrict ctx, uint t) {
    const uint d = GROUP_Y();
    const int cols = colsOf(ctx, 2), rows = rowsOf(ctx, 2), i = (int) (GROUP_X() + t);
    if (i >= cols * rows) {
        return;
    }
    const int col = i % cols, row = i / cols;
    const Search s = nearbySearch(ctx, d, col, row);
    Best little = none();
    Gen g = generator(GEN_LITTLE, 25);
    tryAll(&s, &little, &g);
    Best best = little;
    g = generator(GEN_NEAR, 82);
    tryAll(&s, &best, &g);
    __global const uint *wideV = bufferOf(ctx, d, MB_WIDE_V);
    const int wc = colsOf(ctx, 3), wr = rowsOf(ctx, 3), pc = col / 2, pr = row / 2;
    g = generator(GEN_LIST, 0);
    push(&g, scaled(wideV[cell(pc, pr, wc, wr)], 2));
    push(&g, scaled(wideV[cell(pc + ((col & 1) ? 1 : -1), pr, wc, wr)], 2));
    push(&g, scaled(wideV[cell(pc, pr + ((row & 1) ? 1 : -1), wc, wr)], 2));
    tryAll(&s, &best, &g);
    if (ITEM() == 0) {
        storeBest(bufferOf(ctx, d, MB_COARSE_PRE) + 3 * i, best);
        bufferOf(ctx, d, MB_COARSE_SMALL)[i] = little.v;
    }
}

// one group per row of grid 2
KERNEL void nearbyRows(__global const uint *restrict ctx, uint t) {
    (void) t;
    const uint d = GROUP_Y();
    const int cols = colsOf(ctx, 2), rows = rowsOf(ctx, 2), row = (int) GROUP_X();
    if (row >= rows) {
        return;
    }
    Handoff h = handoffOf(ctx, d, MH_NEARBY);
    __global const uint *pre = bufferOf(ctx, d, MB_COARSE_PRE);
    __global uint *coarseV = bufferOf(ctx, d, MB_COARSE_V);
    Above above;
    above.left = above.centre = above.right = 0;
    uint left = 0;
    ONE_AT_A_TIME
    for (int col = 0; col < cols; col++) {
        // what does not depend on the row above first: read while waiting for it
        const int i = row * cols + col;
        Search s = nearbySearch(ctx, d, col, row);
        s.eight = 1;
        Best best = loadBest(pre + 3 * i);
        aboveOf(&h, &above, col, row, cols);
        const Gen g = neighboursOf(left, &above, col, row);
        tryAll(&s, &best, &g);
        descend(&s, &best, 2);
        left = best.v;
        handOn(&h, i, best.v);
        if (ITEM() == 0) {
            coarseV[i] = best.v;
        }
    }
    finish(&h, ctx, d);
}

// ---- the movement most blocks share (a camera pan) -----------------------------------------------------------------

#define PAN_VOTE(k) count##k += !apart(o, v##k, 1)

// the blocks lane, lane + 64, ... (at most 8): how many share each one's vector, and the first of the most shared
INLINE void panLane(__global const uint *v, uint n, uint lane, uint *bestCount, uint *bestAt) {
    const uint v0 = lane < n ? v[lane] : 0, v1 = lane + 64 < n ? v[lane + 64] : 0;
    const uint v2 = lane + 128 < n ? v[lane + 128] : 0, v3 = lane + 192 < n ? v[lane + 192] : 0;
    const uint v4 = lane + 256 < n ? v[lane + 256] : 0, v5 = lane + 320 < n ? v[lane + 320] : 0;
    const uint v6 = lane + 384 < n ? v[lane + 384] : 0, v7 = lane + 448 < n ? v[lane + 448] : 0;
    uint count0 = 0, count1 = 0, count2 = 0, count3 = 0, count4 = 0, count5 = 0, count6 = 0, count7 = 0;
#define PAN_VOTES(x) \
    { \
        const uint o = x; \
        PAN_VOTE(0); \
        PAN_VOTE(1); \
        PAN_VOTE(2); \
        PAN_VOTE(3); \
        PAN_VOTE(4); \
        PAN_VOTE(5); \
        PAN_VOTE(6); \
        PAN_VOTE(7); \
    }
    // (counts: the order does not matter) eight blocks read at a time, then counted
    uint j = 0;
    ONE_AT_A_TIME
    for (; j + 8 <= n; j += 8) {
        const uint o0 = v[j], o1 = v[j + 1], o2 = v[j + 2], o3 = v[j + 3], o4 = v[j + 4], o5 = v[j + 5];
        const uint o6 = v[j + 6], o7 = v[j + 7];
        PAN_VOTES(o0)
        PAN_VOTES(o1)
        PAN_VOTES(o2)
        PAN_VOTES(o3)
        PAN_VOTES(o4)
        PAN_VOTES(o5)
        PAN_VOTES(o6)
        PAN_VOTES(o7)
    }
    ONE_AT_A_TIME
    for (; j < n; j++) {
        PAN_VOTES(v[j])
    }
#undef PAN_VOTES
    uint most = 0, at = 0;
#define PAN_TAKE(k) \
    if (lane + 64 * k < n && count##k > most) { \
        most = count##k; \
        at = lane + 64 * k; \
    }
    PAN_TAKE(0)
    PAN_TAKE(1)
    PAN_TAKE(2)
    PAN_TAKE(3)
    PAN_TAKE(4)
    PAN_TAKE(5)
    PAN_TAKE(6)
    PAN_TAKE(7)
#undef PAN_TAKE
    *bestCount = most;
    *bestAt = at;
}

// one group per direction; grid 2 has at most 512 blocks
KERNEL void pan(__global const uint *restrict ctx, uint t) {
    (void) t;
    const uint d = GROUP_Y();
    const uint n = (uint) (colsOf(ctx, 2) * rowsOf(ctx, 2));
    __global const uint *v = bufferOf(ctx, d, MB_COARSE_V);
    uint most = 0, at = 0xffffffffu;
#ifdef V7_HOST_CL
    for (uint lane = 0; lane < 64; lane++) {
        uint c, a;
        panLane(v, n, lane, &c, &a);
        if (c > most || (c == most && c > 0 && a < at)) {
            most = c;
            at = a;
        }
    }
#else
    uint mine, mineAt;
    panLane(v, n, ITEM(), &mine, &mineAt);
    for (uint lane = 0; lane < 64; lane++) {
        const uint c = LANE_VALUE(mine, lane), a = LANE_VALUE(mineAt, lane);
        if (c > most || (c == most && c > 0 && a < at)) {
            most = c;
            at = a;
        }
    }
#endif
    if (ITEM() == 0) {
        bufferOf(ctx, d, MB_PARAMS)[0] = at < n ? v[at] : 0;
    }
}

// ---- 1/4 size: a 16x16 window around each 8x8 block ---------------------------------------------------------------

INLINE Search quarterSearch(__global const uint *restrict ctx, uint d, int col, int row, int lambda, uint near) {
    const Plane a = planeOf(ctx, d, 2), b = planeOf(ctx, 1 - d, 2);
    return searchAt(a, b, clampi(col * 8 - 4, 0, a.width - 16), clampi(row * 8 - 4, 0, a.height - 16), 16, lambda,
                    near);
}

KERNEL void quarterFirst(__global const uint *restrict ctx, uint t) {
    const uint d = GROUP_Y();
    const int cols = colsOf(ctx, 1), rows = rowsOf(ctx, 1), i = (int) (GROUP_X() + t);
    if (i >= cols * rows) {
        return;
    }
    const int col = i % cols, row = i / cols, pc = col / 2, pr = row / 2;
    const int cc = colsOf(ctx, 2), cr = rowsOf(ctx, 2);
    __global const uint *coarseV = bufferOf(ctx, d, MB_COARSE_V);
    const uint p = coarseV[cell(pc, pr, cc, cr)], pan = bufferOf(ctx, d, MB_PARAMS)[0];
    const Search s = quarterSearch(ctx, d, col, row, 4, scaled(p, 2));
    Gen g = generator(GEN_LIST, 0);
    push(&g, scaled(p, 2));
    push(&g, scaled(coarseV[cell(pc - 1, pr, cc, cr)], 2));
    push(&g, scaled(coarseV[cell(pc + 1, pr, cc, cr)], 2));
    push(&g, scaled(coarseV[cell(pc, pr - 1, cc, cr)], 2));
    push(&g, scaled(coarseV[cell(pc, pr + 1, cc, cr)], 2));
    push(&g, 0);
    push(&g, scaled(pan, 2));
    Best best = none();
    tryAll(&s, &best, &g);
    const uint q = bufferOf(ctx, d, MB_COARSE_SMALL)[cell(pc, pr, cc, cr)];
    const Search ls = quarterSearch(ctx, d, col, row, 2, scaled(q, 2));
    g = generator(GEN_LIST, 0);
    push(&g, scaled(q, 2));
    push(&g, 0);
    Best little = none();
    tryAll(&ls, &little, &g);
    descend(&ls, &little, (int) ctx[MC_STEPS] + 1);
    if (ITEM() == 0) {
        storeBest(bufferOf(ctx, d, MB_MIDDLE_PRE) + 3 * i, best);
        bufferOf(ctx, d, MB_MIDDLE_SMALL)[i] = little.v;
    }
}

// one group per row of grid 1
KERNEL void quarterRows(__global const uint *restrict ctx, uint t) {
    (void) t;
    const uint d = GROUP_Y();
    const int cols = colsOf(ctx, 1), rows = rowsOf(ctx, 1), row = (int) GROUP_X();
    if (row >= rows) {
        return;
    }
    const int cc = colsOf(ctx, 2), cr = rowsOf(ctx, 2), steps = (int) ctx[MC_STEPS];
    Handoff h = handoffOf(ctx, d, MH_QUARTER);
    __global const uint *pre = bufferOf(ctx, d, MB_MIDDLE_PRE), *coarseV = bufferOf(ctx, d, MB_COARSE_V);
    __global uint *middleV = bufferOf(ctx, d, MB_MIDDLE_V);
    Above above;
    above.left = above.centre = above.right = 0;
    uint left = 0;
    ONE_AT_A_TIME
    for (int col = 0; col < cols; col++) {
        const int i = row * cols + col;
        const uint p = coarseV[cell(col / 2, row / 2, cc, cr)];
        Search s = quarterSearch(ctx, d, col, row, 4, scaled(p, 2));
        s.eight = 1;
        Best best = loadBest(pre + 3 * i);
        aboveOf(&h, &above, col, row, cols);
        const Gen g = neighboursOf(left, &above, col, row);
        tryAll(&s, &best, &g);
        descend(&s, &best, steps);
        left = best.v;
        handOn(&h, i, best.v);
        if (ITEM() == 0) {
            middleV[i] = best.v;
        }
    }
    finish(&h, ctx, d);
}

// ---- 1/2 size: one vector per 16x16 block of the full picture -----------------------------------------------------

INLINE Search halfSearch(__global const uint *restrict ctx, uint d, int col, int row, int lambda, uint near) {
    const Plane a = planeOf(ctx, d, 1), b = planeOf(ctx, 1 - d, 1);
    return searchAt(a, b, mini(col * 8, a.width - 8), mini(row * 8, a.height - 8), 8, lambda, near);
}

KERNEL void halfFirst(__global const uint *restrict ctx, uint t) {
    const uint d = GROUP_Y();
    const int cols = colsOf(ctx, 0), rows = rowsOf(ctx, 0), i = (int) (GROUP_X() + t);
    if (i >= cols * rows) {
        return;
    }
    const int col = i % cols, row = i / cols, pc = col / 2, pr = row / 2;
    const int sx = (col & 1) ? 1 : -1, sy = (row & 1) ? 1 : -1;
    const int mc = colsOf(ctx, 1), mr = rowsOf(ctx, 1);
    __global const uint *middleV = bufferOf(ctx, d, MB_MIDDLE_V);
    const uint p = middleV[cell(pc, pr, mc, mr)], pan = bufferOf(ctx, d, MB_PARAMS)[0];
    const Search s = halfSearch(ctx, d, col, row, 2, scaled(p, 2));
    // the block above it, alone: it comes before the neighbours
    Gen g = generator(GEN_LIST, 0);
    push(&g, scaled(p, 2));
    Best first = none();
    tryAll(&s, &first, &g);
    // ... and what comes after them
    g = generator(GEN_LIST, 0);
    push(&g, scaled(middleV[cell(pc + sx, pr, mc, mr)], 2));
    push(&g, scaled(middleV[cell(pc, pr + sy, mc, mr)], 2));
    push(&g, scaled(middleV[cell(pc + sx, pr + sy, mc, mr)], 2));
    push(&g, 0);
    push(&g, scaled(pan, 4));
    Best after = none();
    tryAll(&s, &after, &g);
    const uint q = bufferOf(ctx, d, MB_MIDDLE_SMALL)[cell(pc, pr, mc, mr)];
    const Search ls = halfSearch(ctx, d, col, row, 2, scaled(q, 2));
    g = generator(GEN_LIST, 0);
    push(&g, scaled(q, 2));
    push(&g, 0);
    Best little = none();
    tryAll(&ls, &little, &g);
    descend(&ls, &little, 3);
    if (ITEM() == 0) {
        storeBest(bufferOf(ctx, d, MB_HALF_A) + 3 * i, first);
        storeBest(bufferOf(ctx, d, MB_HALF_C) + 3 * i, after);
        __global uint *l = bufferOf(ctx, d, MB_HALF_L) + 2 * i;
        l[0] = little.v;
        l[1] = (uint) little.sad;
    }
}

// one group per row of grid 0
KERNEL void halfRows(__global const uint *restrict ctx, uint t) {
    (void) t;
    const uint d = GROUP_Y();
    const int cols = colsOf(ctx, 0), rows = rowsOf(ctx, 0), row = (int) GROUP_X();
    if (row >= rows) {
        return;
    }
    const int mc = colsOf(ctx, 1), mr = rowsOf(ctx, 1), steps = (int) ctx[MC_STEPS];
    Handoff h = handoffOf(ctx, d, MH_HALF);
    __global const uint *middleV = bufferOf(ctx, d, MB_MIDDLE_V), *middleSmall = bufferOf(ctx, d, MB_MIDDLE_SMALL);
    __global const uint *halfA = bufferOf(ctx, d, MB_HALF_A), *halfC = bufferOf(ctx, d, MB_HALF_C);
    __global const uint *halfL = bufferOf(ctx, d, MB_HALF_L);
    __global uint *lastV = bufferOf(ctx, d, MB_LAST_V), *lastSmall = bufferOf(ctx, d, MB_LAST_SMALL);
    __global uint *sads = bufferOf(ctx, d, MB_SADS);
    Above above;
    above.left = above.centre = above.right = 0;
    uint left = 0;
    ONE_AT_A_TIME
    for (int col = 0; col < cols; col++) {
        const int i = row * cols + col, pc = col / 2, pr = row / 2;
        const uint p = middleV[cell(pc, pr, mc, mr)];
        Search s = halfSearch(ctx, d, col, row, 2, scaled(p, 2));
        s.eight = 1;
        Best best = loadBest(halfA + 3 * i);
        const Best after = loadBest(halfC + 3 * i);
        const uint q = middleSmall[cell(pc, pr, mc, mr)], lv = halfL[2 * i];
        const int ls = (int) halfL[2 * i + 1];
        aboveOf(&h, &above, col, row, cols);
        const Gen g = neighboursOf(left, &above, col, row);
        tryAll(&s, &best, &g);
        if (after.cost < best.cost) {
            best = after;
        }
        descend(&s, &best, steps);
        uint v = best.v, small = v;
        int sad = best.sad;
        // the small movement: the smaller sizes round it away
        if (absi(vx(v) - vx(q) * 2) + absi(vy(v) - vy(q) * 2) > 8) {
            small = lv;
            if (lengthOf(lv) < lengthOf(v) && ls <= sad + sad / 2 + 64) {
                v = lv;
                sad = ls;
            }
        }
        left = v;
        handOn(&h, i, v);
        if (ITEM() == 0) {
            lastV[i] = v;
            lastSmall[i] = small;
            sads[i] = (uint) sad;
        }
    }
    finish(&h, ctx, d);
}

// ---- the second pass: from the blocks to the right and below ------------------------------------------------------

// better() in motion.cpp
INLINE int betterThan(uint candidate, int candidateSad, uint own, int ownSad, int longer) {
    return lengthOf(candidate) > lengthOf(own) + longer ? candidateSad + candidateSad / 2 + 64 < ownSad
                                                        : candidateSad + 16 < ownSad;
}

// One group per row of grid 0, from the last row up, each from right to left: a block takes the vectors of the block
// to its right and of the three below it (as at() clamps them: in the last row those are the row's own blocks, the
// one to the left not yet passed).
KERNEL void reverseRows(__global const uint *restrict ctx, uint t) {
    (void) t;
    const uint d = GROUP_Y();
    const int cols = colsOf(ctx, 0), rows = rowsOf(ctx, 0), back = (int) GROUP_X();
    if (back >= rows) {
        return;
    }
    const int row = rows - 1 - back;
    Handoff h = handoffOf(ctx, d, MH_REVERSE);
    __global uint *lastV = bufferOf(ctx, d, MB_LAST_V);
    __global uint *sads = bufferOf(ctx, d, MB_SADS);
    // the row below, mirrored: `left` is the block to the right of this one in the picture
    Above below;
    below.left = below.centre = below.right = 0;
    uint right = 0;
    ONE_AT_A_TIME
    for (int across = 0; across < cols; across++) {
        const int col = cols - 1 - across, i = row * cols + col;
        uint own = lastV[i];
        int ownSad = (int) sads[i];
        const uint leftOwn = row + 1 < rows || col == 0 ? own : lastV[i - 1];
        uint c0, c1, c2, c3;   // at(col + 1, row), at(col, row + 1), at(col + 1, row + 1), at(col - 1, row + 1)
        if (row + 1 < rows) {
            // the row below hands on from right to left: its block `across` lies below this one
            const int base = (row + 1) * cols + cols - 1;
            if (across == 0) {
                below.centre = waitFor(&h, base);
                below.right = cols > 1 ? waitFor(&h, base - 1) : below.centre;
                below.left = below.centre;
            } else {
                below.left = below.centre;
                below.centre = below.right;
                below.right = across + 1 < cols ? waitFor(&h, base - (across + 1)) : below.centre;
            }
            c1 = below.centre;
            c2 = below.left;     // (col + 1): the one before in this order
            c3 = below.right;    // (col - 1): the one after
        } else {
            c1 = own;
            c2 = across > 0 ? right : own;
            c3 = leftOwn;
        }
        c0 = across > 0 ? right : own;
        if (ownSad > 64) {   // else (almost) perfect already
            Search s = halfSearch(ctx, d, col, row, 0, 0);
            s.eight = 1;
            Gen g = generator(GEN_LIST, 0);
            push(&g, c0);
            push(&g, c1);
            push(&g, c2);
            push(&g, c3);
            int d0, d1, d2, d3;
#ifdef V7_HOST_CL
            d0 = sadOf(&s, g.c0);
            d1 = sadOf(&s, g.c1);
            d2 = sadOf(&s, g.c2);
            d3 = sadOf(&s, g.c3);
#else
            const int mine = ITEM() < 4 ? sadOf(&s, genAt(&g, ITEM())) : 0;
            d0 = (int) LANE_VALUE(mine, 0);
            d1 = (int) LANE_VALUE(mine, 1);
            d2 = (int) LANE_VALUE(mine, 2);
            d3 = (int) LANE_VALUE(mine, 3);
#endif
            const uint before = own;
            if (c0 != own && betterThan(c0, d0, own, ownSad, 8)) {
                own = c0;
                ownSad = d0;
            }
            if (c1 != own && betterThan(c1, d1, own, ownSad, 8)) {
                own = c1;
                ownSad = d1;
            }
            if (c2 != own && betterThan(c2, d2, own, ownSad, 8)) {
                own = c2;
                ownSad = d2;
            }
            if (c3 != own && betterThan(c3, d3, own, ownSad, 8)) {
                own = c3;
                ownSad = d3;
            }
            if (ITEM() == 0 && own != before) {
                lastV[i] = own;
                sads[i] = (uint) ownSad;
            }
        }
        right = own;
        handOn(&h, i, own);
    }
    finish(&h, ctx, d);
}

// ---- lonely vectors: one item per block (PairMotion::removeLonely with near = 1) ---------------------------------

// the k-th smallest of the values x0..x7 (k < the number of real ones; the others are larger than all of them)
#define LESS(a, b) ((a) < (b) ? 1 : 0)
#define NOT_MORE(a, b) ((a) <= (b) ? 1 : 0)
#define RANK_CHECK(j) \
    { \
        const int below = LESS(x0, x##j) + LESS(x1, x##j) + LESS(x2, x##j) + LESS(x3, x##j) + LESS(x4, x##j) \
                          + LESS(x5, x##j) + LESS(x6, x##j) + LESS(x7, x##j); \
        const int upTo = NOT_MORE(x0, x##j) + NOT_MORE(x1, x##j) + NOT_MORE(x2, x##j) + NOT_MORE(x3, x##j) \
                         + NOT_MORE(x4, x##j) + NOT_MORE(x5, x##j) + NOT_MORE(x6, x##j) + NOT_MORE(x7, x##j); \
        if (below <= k && k < upTo) { \
            out = x##j; \
        } \
    }

INLINE int kthOf(int x0, int x1, int x2, int x3, int x4, int x5, int x6, int x7, int k) {
    int out = 0;
    RANK_CHECK(0)
    RANK_CHECK(1)
    RANK_CHECK(2)
    RANK_CHECK(3)
    RANK_CHECK(4)
    RANK_CHECK(5)
    RANK_CHECK(6)
    RANK_CHECK(7)
    return out;
}

#define NO_VALUE 40000            // larger than any half of a vector

KERNEL void lonely(__global const uint *restrict ctx, uint t) {
    const uint d = GROUP_Y();
    const int cols = colsOf(ctx, 0), rows = rowsOf(ctx, 0);
    const int i = (int) ((GROUP_X() + t) * 64 + ITEM());
    if (i >= cols * rows) {
        return;
    }
    const int col = i % cols, row = i / cols;
    __global const uint *v = bufferOf(ctx, d, MB_LAST_V);
    const uint own = v[i];
    int shared = 0, n = 0;
    int x0 = NO_VALUE, x1 = NO_VALUE, x2 = NO_VALUE, x3 = NO_VALUE, x4 = NO_VALUE, x5 = NO_VALUE, x6 = NO_VALUE,
        x7 = NO_VALUE;
    int y0 = NO_VALUE, y1 = NO_VALUE, y2 = NO_VALUE, y3 = NO_VALUE, y4 = NO_VALUE, y5 = NO_VALUE, y6 = NO_VALUE,
        y7 = NO_VALUE;
    for (int k = 0; k < 9; k++) {
        const int r = row + k / 3 - 1, c = col + k % 3 - 1;
        if (k == 4 || r < 0 || r >= rows || c < 0 || c >= cols) {
            continue;
        }
        const uint o = v[r * cols + c];
        shared += !apart(o, own, 1);
        const int ox = vx(o), oy = vy(o);
        if (n == 0) { x0 = ox; y0 = oy; }
        else if (n == 1) { x1 = ox; y1 = oy; }
        else if (n == 2) { x2 = ox; y2 = oy; }
        else if (n == 3) { x3 = ox; y3 = oy; }
        else if (n == 4) { x4 = ox; y4 = oy; }
        else if (n == 5) { x5 = ox; y5 = oy; }
        else if (n == 6) { x6 = ox; y6 = oy; }
        else { x7 = ox; y7 = oy; }
        n++;
    }
    uint result = own;
    if (shared < 2) {
        const int mx = kthOf(x0, x1, x2, x3, x4, x5, x6, x7, n / 2);
        const int my = kthOf(y0, y1, y2, y3, y4, y5, y6, y7, n / 2);
        result = pack(mx, my);
    }
    bufferOf(ctx, d, MB_FINAL_V)[i] = result;
}

// ---- full size, 16x16 blocks: whole pixels, then half ones (one item per block) -----------------------------------

// 4 pixels at a half pixel position from the words of this row (B) and the next one (C): l, r at the whole and the
// next position, l2, r2 the same in the next row (this row's again without hy); (a + b + c + d + 2) / 4 exactly, also
// for the 2 neighbours of a position only half across or down
INLINE uint halfPixels(const Words *B, const Words *C, int k, uint ob, uint ox, int hy) {
    const uint l = pick(B, k, ob), r = pick(B, k, ox);
    const uint l2 = hy ? pick(C, k, ob) : l, r2 = hy ? pick(C, k, ox) : r;
    const uint above = AVG4(l, r), below = AVG4(l2, r2);
    const uint fix = ((l ^ r) | (l2 ^ r2)) & (above ^ below) & 0x01010101u;
    return AVG4(above, below) - fix;
}

#define HALF_ROW(A, B, C, oa, ob, ox, hy, sum) \
    sum = SAD4(pick(&A, 0, oa), halfPixels(&B, &C, 0, ob, ox, hy), sum); \
    sum = SAD4(pick(&A, 1, oa), halfPixels(&B, &C, 1, ob, ox, hy), sum); \
    sum = SAD4(pick(&A, 2, oa), halfPixels(&B, &C, 2, ob, ox, hy), sum); \
    sum = SAD4(pick(&A, 3, oa), halfPixels(&B, &C, 3, ob, ox, hy), sum)

// The block of a at (x, y) (inside) against b at the half pixel position (x2, y2): kernel::sadAt<16>, whose pixels
// outside the picture repeat its edge. Beyond the border every pixel of the block is the edge's, the same as at the
// border, so the position is kept within it. Four rows at a time; a half pixel is the exact average of its 2 or 4
// neighbours (kernel::fetch), computed one way for all three kinds.
INLINE int sadAt16(const Plane *a, int x, int y, const Plane *b, int x2, int y2) {
    const int hx = x2 & 1, hy = y2 & 1;
    const int bx = clampi(x2 >> 1, -MC_PAD_FULL, b->width - 1), by = clampi(y2 >> 1, -MC_PAD_FULL, b->height - 1);
    __global const uchar *pa = pixelAt(a, x, y), *pb = pixelAt(b, bx, by);
    const int sa = (int) a->pitch, sb = (int) b->pitch;
    const uint oa = shiftOf(pa), ob = shiftOf(pb);
    uint sum = 0;
    if (!hx && !hy) {
        ONE_AT_A_TIME
        for (int j = 0; j < 16; j += 4) {
            __global const uchar *ra = pa + j * sa, *rb = pb + j * sb;
            const Words a0 = load5(ra), a1 = load5(ra + sa), a2 = load5(ra + 2 * sa), a3 = load5(ra + 3 * sa);
            const Words b0 = load5(rb), b1 = load5(rb + sb), b2 = load5(rb + 2 * sb), b3 = load5(rb + 3 * sb);
            SAD_ROW16(a0, b0, oa, ob, sum);
            SAD_ROW16(a1, b1, oa, ob, sum);
            SAD_ROW16(a2, b2, oa, ob, sum);
            SAD_ROW16(a3, b3, oa, ob, sum);
        }
        return (int) sum;
    }
    const uint ox = ob + (uint) hx;
    ONE_AT_A_TIME
    for (int j = 0; j < 16; j += 4) {
        __global const uchar *ra = pa + j * sa, *rb = pb + j * sb;
        const Words a0 = load5(ra), a1 = load5(ra + sa), a2 = load5(ra + 2 * sa), a3 = load5(ra + 3 * sa);
        const Words b0 = load6(rb), b1 = load6(rb + sb), b2 = load6(rb + 2 * sb), b3 = load6(rb + 3 * sb);
        const Words b4 = load6(rb + 4 * sb);
        HALF_ROW(a0, b0, b1, oa, ob, ox, hy, sum);
        HALF_ROW(a1, b1, b2, oa, ob, ox, hy, sum);
        HALF_ROW(a2, b2, b3, oa, ob, ox, hy, sum);
        HALF_ROW(a3, b3, b4, oa, ob, ox, hy, sum);
    }
    return (int) sum;
}

// refine in motion.cpp: from a vector of the half size, at most two whole pixel steps, then half pixels
INLINE void refineOne(const Plane *a, const Plane *b, int x, int y, uint from, int halfPixel, uint *bestOut,
                      int *sadOut) {
    int bx = vx(from) * 4, by = vy(from) * 4;
    int sad = sadAt16(a, x, y, b, 2 * x + bx, 2 * y + by);
    int l = 0, r = 0, u = 0, d = 0, known = 0;
    ONE_AT_A_TIME
    for (int step = 0; step < 3 && sad > 256; step++) {
        // whole pixels: left, right, up, down
        ONE_AT_A_TIME
        for (int k = 0; k < 4; k++) {
            const int ox = k == 0 ? -2 : k == 1 ? 2 : 0, oy = k == 2 ? -2 : k == 3 ? 2 : 0;
            const int s = sadAt16(a, x, y, b, 2 * x + bx + ox, 2 * y + by + oy);
            if (k == 0) {
                l = s;
            } else if (k == 1) {
                r = s;
            } else if (k == 2) {
                u = s;
            } else {
                d = s;
            }
        }
        const int least = mini(mini(l, r), mini(u, d));
        known = least + 24 >= sad;
        if (known || step == 2) {
            break;
        }
        if (least == l) {
            bx -= 2;
        } else if (least == r) {
            bx += 2;
        } else if (least == u) {
            by -= 2;
        } else {
            by += 2;
        }
        sad = least;
    }
    if (halfPixel && known) {
        // how far the best match lies towards the lower side: (higher - lower) / (higher - middle) half pixels
        const int topX = maxi(l, r) - sad, dX = l - r, topY = maxi(u, d) - sad, dY = u - d;
        const int ox = topX > 0 && 2 * absi(dX) >= topX ? (dX > 0 ? 1 : -1) : 0;
        const int oy = topY > 0 && 2 * absi(dY) >= topY ? (dY > 0 ? 1 : -1) : 0;
        const int cx = bx, cy = by;
        // the corner first, then its two sides
        const int n = ox != 0 && oy != 0 ? 3 : ox != 0 || oy != 0 ? 1 : 0;
        ONE_AT_A_TIME
        for (int k = 0; k < n; k++) {
            const int tx = cx + (k == 2 ? 0 : ox), ty = cy + (k == 1 ? 0 : oy);
            const int s = sadAt16(a, x, y, b, 2 * x + tx, 2 * y + ty);
            if (s + 12 < sad) {
                sad = s;
                bx = tx;
                by = ty;
            }
        }
    }
    *bestOut = pack(bx, by);
    *sadOut = sad;
}

typedef struct {
    uint found;
    int foundSad;
} Found;

// consider() in motion.cpp
INLINE void consider(const Plane *a, const Plane *b, int x, int y, uint from, int halfPixel, int shorter, uint best,
                     int limit, Found *f) {
    uint v;
    int s;
    refineOne(a, b, x, y, from, halfPixel, &v, &s);
    if ((!shorter || lengthOf(v) < lengthOf(best)) && s <= limit && s < f->foundSad) {
        f->found = v;
        f->foundSad = s;
    }
}

KERNEL void refine(__global const uint *restrict ctx, uint t) {
    const uint d = GROUP_Y();
    const int cols = colsOf(ctx, 0), rows = rowsOf(ctx, 0);
    const int i = (int) ((GROUP_X() + t) * 64 + ITEM());
    if (i >= cols * rows) {
        return;
    }
    const Plane a = planeOf(ctx, d, 0), b = planeOf(ctx, 1 - d, 0);
    const int col = i % cols, row = i / cols;
    const int x = mini(col * 16, a.width - 16), y = mini(row * 16, a.height - 16);
    const int halfPixel = ctx[MC_HALF_PIXEL] != 0;
    const uint common = ctx[MC_CHOICE_OF(d)], mainV = ctx[MC_CHOICE_OF(d) + 1];
    const int shorter = ctx[MC_CHOICE_OF(d) + 2] != 0;
    const uint small = bufferOf(ctx, d, MB_LAST_SMALL)[i];
    uint best;
    int sad;
    refineOne(&a, &b, x, y, bufferOf(ctx, d, MB_FINAL_V)[i], halfPixel, &best, &sad);
    // a pattern matches one repetition away as well: then the movement the picture follows, or the shorter one
    if (shorter ? lengthOf(small) * 4 + 16 < lengthOf(best) : apart(best, scaled(mainV, 4), 8)) {
        const int limit = sad + sad / 2 + 256;
        // its own small movement, also without its part across or down, and the shared one; or the main movement
        const int both = vx(small) != 0 && vy(small) != 0;
        const uint c0 = shorter ? small : mainV, c1 = both ? pack(vx(small), 0) : common;
        const uint c2 = pack(0, vy(small)), c3 = common;
        const int count = !shorter ? 1 : both ? 4 : 2;
        Found f;
        f.found = 0;
        f.foundSad = INT_BIG;
        ONE_AT_A_TIME
        for (int k = 0; k < count; k++) {
            consider(&a, &b, x, y, k == 0 ? c0 : k == 1 ? c1 : k == 2 ? c2 : c3, halfPixel, shorter, best, limit, &f);
        }
        if (f.foundSad != INT_BIG) {
            // the block's own detail: against itself, two pixels to the right and two pixels down
            int detail = 0;
            ONE_AT_A_TIME
            for (int k = 0; k < 2; k++) {
                detail = maxi(detail, sadAt16(&a, x, y, &a, 2 * x + (k == 0 ? 4 : 0), 2 * y + (k == 0 ? 0 : 4)));
            }
            if (f.foundSad * (shorter ? 2 : 1) <= detail) {
                best = f.found;
                sad = f.foundSad;
            }
        }
    }
    __global uint *out = bufferOf(ctx, d, MB_OUT) + 2 * i;
    out[0] = best;
    out[1] = (uint) mini(65535, sad / 16);
}
