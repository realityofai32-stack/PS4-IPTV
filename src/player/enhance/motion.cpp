#include "motion.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <unordered_map>

#include "../../platform/clock.h"
#include "kernels.h"

namespace enhance {

    using namespace kernel;

    namespace {

        constexpr int WIDE_X = 8, WIDE_Y = 5;        // the widest search, 1/16 size pixels
        constexpr int NEAR_X = 12, NEAR_Y = 6;       // the search of everything nearby, 1/8 size pixels
        constexpr int SMALL = 2;                     // the small movement kept besides the best one, 1/8 size pixels
        // Another scene. The average difference after the search (per pixel) finds only cuts between bright pictures
        // full of detail: dark and plain ones match anything well enough. So each block's difference is also compared
        // with its own detail, which no other scene matches (Unmatched). Limits from 1,442 pairs of one scene and 213
        // cuts (8 real ones): 70 % finds the same cuts as 65 % with half as many false alarms (2 - 3 pairs, all very
        // fast with much motion blur, where a picture between them would be poor anyway). Checked once on other
        // material afterwards: 39 of 39 cuts, 0 false alarms in 532 pairs; then on another film: all 29 cuts (8 were
        // missed without this), and of 2,985 other pairs only 7 to 11, all in a run of muzzle flashes. A false alarm
        // repeats one picture; a missed cut shows a mixture of two scenes. Details: docs/progress-ng3.md.
        constexpr int CUT_RESIDUAL = 20;
        constexpr int DETAILED = 3 * 256;            // deviation16() of a block that counts
        constexpr double ENOUGH_DETAIL = 0.05;       // of the blocks: fewer say nothing about the picture
        constexpr double OTHER_SCENE = 0.7;          // of those, not found in the other picture
        constexpr double OTHER_SCENE_ONE = 0.9;      // ... when only one of the pictures has detail
        // Share of the later picture that vectors of a one-way search reach. It finds what Unmatched cannot judge: a
        // cut from a picture without any detail (black), whose blocks match anything. Such a cut reached 0.28 in the
        // film, the lowest pair of one scene 0.53 (the clips of 01 Dec, few cuts).
        constexpr double MIN_COVERED = 0.42;
        constexpr double MAX_UNCERTAIN = 0.5;
        // NG17: what looks like a cut above is confirmed at 1/16 size, where only the layout of the picture is left.
        // Water, fire, rain and flickering lights change all fine detail from one picture to the next (whitewater:
        // 76-88 % of the detailed blocks "not found", even 30 times a second; coloured lights flickering in the dark:
        // up to 85 %), so every such pair counted as a cut and showed a repeated picture (the film stuttered). At
        // 1/16 size, compared by correlation (indifferent to brightness and contrast), 31-95 % of those pictures'
        // blocks are still found nearby (31-50 % for the whitewater once H.264 encoded); across 164 real cuts between
        // detailed pictures at most 15 % (NG17 footage, build/v7-ng17-work; at 30 % no more pair of Tears of Steel is
        // kept than at 40 %). Pictures with little detail (dark ones) keep the decision above.
        constexpr int COARSE_RANGE = 4;              // 1/16 size pixels: 64 pixels of the picture
        constexpr double COARSE_FOUND = 0.3;         // of the detailed 8x8 blocks, in either direction: one scene
        constexpr double COARSE_DETAILED = 0.25;     // of the blocks at 1/16 size, in both pictures
        constexpr double SCENE_DETAIL = 0.2;         // of the 16x16 blocks of both full size pictures
        constexpr int SCENE_RESIDUAL = 2 * CUT_RESIDUAL;
        // NG17-FIX2: ... unless the mean brightness of the two pictures differs by this much or more. The correlation
        // above is indifferent to brightness, so it also kept muzzle flashes that light the whole picture (Tears of
        // Steel, gunfire in the church: 9 pairs of a strobe of +-32 levels that NG9-NG16 showed as cuts became broken
        // made pictures) and a real cut from a dark close-up to a bright wide shot (Sintel, +24: two scenes mixed). The
        // pairs it rightly keeps change by at most 6 levels (whitewater 2.8, flickering lights 6.0; NG17-FIX2 footage,
        // build/v7-ng17fix2-work). Such a pair is shown as before NG17: the nearer source, the flash where it was.
        constexpr int KEEP_LIGHT = 12;
        // render(): parts of a picture's CPU drawing that idle threads may take. A pair's pictures are drawn one after
        // another by one worker; at Match screen they are two thirds of its time, and a slow pair holds up mpv.
        constexpr int SPLIT_BANDS = 4;
        constexpr int SAME = 12, DIFFERENT = 28;     // pixel differences: blended fully / only the nearer picture
        constexpr int TRUST_FULL = 8, TRUST_NONE = 20;   // mean block difference
        // NG17 render(): a pixel's difference counts at most this much in the robust difference (along8Exact). Of 16,
        // 24 and 32 on the NG17 footage: 24 removed most double pictures from a fast pan (7.4 -> 4.7 % of pixels) and
        // rain (16.8 -> 10.8 %) at no cost elsewhere (within 0.15 dB, splashing water -0.3 dB with fewer double
        // pictures); 16 trusted too much, 32 too little.
        constexpr int ROBUST_CLIP = 24;
        // ... and the brightness offset is removed only for blocks whose pixels lie this far from their mean on average
        // (0, 2, 4, 6 tried: 4 cut broken pixels on the dark pitch with flickering lights 2.8 -> 1.9 %, +0.3 dB, and
        // +0.5 dB on a fast animated fight; elsewhere within 0.05 dB)
        constexpr int OFFSET_DETAIL = 4;
        // NG17-FIX4 render(): thin lines over a plain background (pitch lines, a truss, ropes). The 16x16 choice takes
        // the vector with the least difference; where a line crosses a plain area, the background's vector matches
        // plain against plain and wins, so the line is drawn from the wrong place: broken. If the winner matched
        // plain areas (detail below DETAILED in either picture) and another candidate matches areas with detail
        // (DETAILED or more in both pictures, and more than LINE_RATIO times the winner's) about as well as that
        // detail allows (LINE_MATCH times its difference is below the detail), that candidate is taken. Real 59.94p
        // footage (Netflix TunnelFlag, a truss in a tunnel): 23.44 -> 25.13 dB, broken pixels 4.99 -> 3.46 %, the
        // truss drawn whole; 11 other clips (real sport, crowds, fire, film) within 0.04 dB; vectors step +7-14 % on
        // the PC (build/v7-ng17fix4-work, NG17-FIX4 README).
        constexpr int LINE_RATIO = 2, LINE_MATCH = 2;

        inline Vector vec(int x, int y) {
            Vector v;
            v.x = (int16_t) x;
            v.y = (int16_t) y;
            return v;
        }

        inline int length(const Vector &v) { return std::abs(v.x) + std::abs(v.y); }

        inline bool apart(const Vector &a, const Vector &b, int limit) {
            return std::abs(a.x - b.x) > limit || std::abs(a.y - b.y) > limit;
        }

        // the search of one N x N block of one level, in whole pixels of that level
        template<int N>
        class Search {
        public:
            Vector best;
            int cost = INT_MAX, sad = INT_MAX;

            Search(const Plane &a, const Plane &b, int x, int y, int lambda, Vector near)
                    : other(b), base(b.row(y) + x), x(x), y(y), spanX(b.width - N), spanY(b.height - N),
                      lambda(lambda), near(near) {
                block = area(a, x, y, N, N, tmp, stride);
            }

            // not tested before
            void fresh(int vx, int vy) {
                const int penalty = lambda * (std::abs(vx - near.x) + std::abs(vy - near.y));
                if (penalty >= cost) {
                    return;
                }
                const int s = sadOf(vx, vy, cost - penalty);
                if (s + penalty < cost) {
                    cost = s + penalty;
                    sad = s;
                    best = vec(vx, vy);
                }
            }

            void test(int vx, int vy) {
                const uint32_t key = (uint32_t) (uint16_t) vx << 16 | (uint16_t) vy;
                const __m128i keys = _mm_set1_epi32((int32_t) key);
                int i = 0;
                for (; i + 4 <= count; i += 4) {
                    const auto earlier = _mm_load_si128(reinterpret_cast<const __m128i *>(seen + i));
                    if (_mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(earlier, keys))) != 0) {
                        return;
                    }
                }
                for (; i < count; i++) {
                    if (seen[i] == key) {
                        return;
                    }
                }
                if (count < SEEN) {
                    seen[count++] = key;
                }
                fresh(vx, vy);
            }

            // single steps from the best vector. An (almost) perfect match (at most 1 per pixel, the noise of a good
            // picture) cannot get visibly better: most blocks of most pictures stop here.
            void descend(int steps) {
                for (int i = 0; i < steps && sad > N * N; i++) {
                    const Vector c = best;
                    for (int dy = -1; dy <= 1; dy++) {
                        for (int dx = -1; dx <= 1; dx++) {
                            if (dx != 0 || dy != 0) {
                                test(c.x + dx, c.y + dy);
                            }
                        }
                    }
                    if (best == c) {
                        return;
                    }
                }
            }

            int sadOf(int vx, int vy, int limit) const {
                if ((unsigned) (x + vx) <= (unsigned) spanX && (unsigned) (y + vy) <= (unsigned) spanY) {
                    return kernel::sad<N>(block, stride, base + (ptrdiff_t) vy * other.stride + vx, other.stride, limit);
                }
                return outside(vx, vy, limit);
            }

        private:
            static constexpr int SEEN = 32;
            const Plane &other;
            const uint8_t *block, *base;   // the block, and the same place in the other picture
            ptrdiff_t stride = 0;
            int x, y, spanX, spanY, lambda;
            Vector near;
            int count = 0;
            alignas(16) uint32_t seen[SEEN];  // only the first `count` are initialized and read
            alignas(16) uint8_t tmp[AREA_BYTES];

            // (partly) outside the picture: its edge is repeated, up to half of the block
            __attribute__((noinline)) int outside(int vx, int vy, int limit) const {
                if (x + vx < -N / 2 || y + vy < -N / 2 || x + vx + N / 2 > other.width
                    || y + vy + N / 2 > other.height) {
                    return INT_MAX / 2;
                }
                alignas(16) uint8_t t[AREA_BYTES];
                ptrdiff_t s;
                const uint8_t *p = area(other, x + vx, y + vy, N, N, t, s);
                return kernel::sad<N>(block, stride, p, s, limit);
            }
        };

        // Whether a block takes another vector. A clearly longer one must be clearly better, which another copy of a
        // repeated pattern is not.
        inline bool better(const Vector &candidate, int candidateSad, const Vector &own, int ownSad, int longer) {
            return length(candidate) > length(own) + longer ? candidateSad + candidateSad / 2 + 64 < ownSad
                                                            : candidateSad + 16 < ownSad;
        }

        // a list of vectors without repeats
        struct Candidates {
            Vector v[24];
            int n = 0;

            void add(const Vector &c) {
                for (int i = 0; i < n; i++) {
                    if (v[i] == c) {
                        return;
                    }
                }
                if (n < 24) {
                    v[n++] = c;
                }
            }
        };

        // NG17: the share of a's detailed 8x8 blocks (standard deviation 4 or more) that a position at most `range`
        // pixels away in b matches with a correlation of 0.8 or more; `detailed`: their share of all blocks
        double foundNearby(const Plane &a, const Plane &b, int range, double &detailed) {
            long blocks = 0, many = 0, found = 0;
            for (int y = 0; y + 8 <= a.height; y += 8) {
                for (int x = 0; x + 8 <= a.width; x += 8) {
                    blocks++;
                    int64_t sa = 0, saa = 0;
                    for (int j = 0; j < 8; j++) {
                        const uint8_t *p = a.row(y + j) + x;
                        for (int i = 0; i < 8; i++) {
                            sa += p[i];
                            saa += p[i] * p[i];
                        }
                    }
                    const int64_t va = 64 * saa - sa * sa;   // 64 x 64 x variance
                    if (va < 64 * 64 * 16) {
                        continue;
                    }
                    many++;
                    bool match = false;
                    for (int dy = -range; dy <= range && !match; dy++) {
                        for (int dx = -range; dx <= range && !match; dx++) {
                            const int bx = x + dx, by = y + dy;
                            if (bx < 0 || by < 0 || bx + 8 > b.width || by + 8 > b.height) {
                                continue;
                            }
                            int64_t sb = 0, sbb = 0, sab = 0;
                            for (int j = 0; j < 8; j++) {
                                const uint8_t *p = a.row(y + j) + x, *q = b.row(by + j) + bx;
                                for (int i = 0; i < 8; i++) {
                                    sb += q[i];
                                    sbb += q[i] * q[i];
                                    sab += p[i] * q[i];
                                }
                            }
                            const int64_t vb = 64 * sbb - sb * sb, cov = 64 * sab - sa * sb;
                            // correlation >= 0.8: cov^2 >= 0.64 va vb (each below 2^28, so the products fit)
                            match = vb >= 64 * 64 * 4 && cov > 0 && 25 * (cov / 64) * (cov / 64) >= 16 * (va / 64) * (vb / 64);
                        }
                    }
                    found += match;
                }
            }
            detailed = blocks > 0 ? (double) many / (double) blocks : 0;
            return many > 0 ? (double) found / (double) many : 0;
        }

        // full size, one 16x16 block of a0 at (x, y), from a vector of the half size: whole pixels, then half ones
        void refineBlock(const Plane &a0, const Plane &b0, bool halfPixel, int x, int y, const Vector &from,
                         Vector &best, int &sad) {
            const uint8_t *block = a0.row(y) + x;
            const Vector start = vec(from.x * 4, from.y * 4);
            best = start;
            sad = sadAt<16>(block, a0.stride, b0, 2 * x + start.x, 2 * y + start.y, INT_MAX);
            // whole pixels: the four neighbours, at most two steps. Their differences stay: they show where
            // between the pixels the best match lies.
            int l = 0, r = 0, u = 0, d = 0;
            bool known = false;
            auto difference = [&](int vx, int vy, int limit) {
                return sadAt<16>(block, a0.stride, b0, 2 * x + vx, 2 * y + vy, limit);
            };
            for (int step = 0; step < 3 && sad > 256; step++) {
                l = difference(best.x - 2, best.y, INT_MAX);
                r = difference(best.x + 2, best.y, INT_MAX);
                u = difference(best.x, best.y - 2, INT_MAX);
                d = difference(best.x, best.y + 2, INT_MAX);
                const int least = std::min(std::min(l, r), std::min(u, d));
                known = least + 24 >= sad;
                if (known || step == 2) {
                    break;
                }
                best = least == l ? vec(best.x - 2, best.y) : least == r ? vec(best.x + 2, best.y)
                                  : least == u ? vec(best.x, best.y - 2) : vec(best.x, best.y + 2);
                sad = least;
            }
            if (halfPixel && known) {
                // Differences grow evenly on both sides of the best match: how far it is towards the lower one,
                // in half pixels, is (higher - lower) / (higher - middle)
                auto offset = [sad](int lower, int higher) {
                    const int top = std::max(lower, higher) - sad, d = lower - higher;
                    return top > 0 && 2 * std::abs(d) >= top ? (d > 0 ? 1 : -1) : 0;
                };
                const int ox = offset(l, r), oy = offset(u, d);
                const Vector c = best;
                auto take = [&](int vx, int vy) {
                    const int s = difference(vx, vy, sad);
                    if (s + 12 < sad) {
                        sad = s;
                        best = vec(vx, vy);
                    }
                };
                if (ox != 0 || oy != 0) {
                    take(c.x + ox, c.y + oy);
                    if (ox != 0 && oy != 0) {
                        take(c.x + ox, c.y);
                        take(c.x, c.y + oy);
                    }
                }
            }
        }

        // how much of a displacement lies before the output moment (share of 256), rounded
        inline int part(int v, int share) { return (v * share + 128) >> 8; }

        // where vector v takes the output position (x, y) at that moment: half pixel positions in both pictures
        struct Place {
            int ax, ay, bx, by;

            Place(int x, int y, const Vector &v, int p256)
                    : ax(2 * x - part(v.x, p256)), ay(2 * y - part(v.y, p256)), bx(ax + v.x), by(ay + v.y) {}
        };

        // the difference of the two pictures along v, at the nearest whole pixels (to compare vectors)
        template<int N>
        inline int along(const Plane &a, const Plane &b, int x, int y, const Vector &v, int p256, int limit) {
            alignas(16) uint8_t ta[AREA_BYTES], tb[AREA_BYTES];
            const Place p(x, y, v, p256);
            ptrdiff_t sa, sb;
            const uint8_t *pa = area(a, (p.ax + 1) >> 1, (p.ay + 1) >> 1, N, N, ta, sa);
            const uint8_t *pb = area(b, (p.bx + 1) >> 1, (p.by + 1) >> 1, N, N, tb, sb);
            return kernel::sad<N>(pa, sa, pb, sb, limit);
        }


        // NG18-FIX4: light pairs. Share of a small picture's pixels (1/16 size) whose difference along d is large (10 or
        // more) but smooth (changes less than half as much towards its neighbours): light, not things that moved.
        constexpr double LIGHT_PAIR = 0.12;
        // a block's own vector at least this far from the camera's (half pixels: 32 pixels) is replaced by it unless its
        // structure matches clearly better: light pulls vectors that far (stage light, a flash: most of them 64 pixels
        // and more); things that really move apart from the camera mostly stay nearer (a film's smooth wing)
        // ... any other vector where one camera movement explains nearly the whole structure (matched >= SINGLE_CAMERA:
        // nothing else moves much; the film's wing scene 0.48 to 0.55)
        constexpr int LIGHT_FAR = 64;
        constexpr double SINGLE_CAMERA = 0.7;
        constexpr int LIGHT_DIFFERENCE = 10;
        inline double lightShareAlong(const Plane &a, const Plane &b, const Vector &d) {
            const int sx = (int) std::lround(d.x / 32.0), sy = (int) std::lround(d.y / 32.0);
            const int w = a.width, h = a.height;
            std::vector<int16_t> diff((size_t) w * h, 0);
            std::vector<uint8_t> ok((size_t) w * h, 0);
            for (int y = 0; y < h; y++) {
                const int by = y + sy;
                if (by < 0 || by >= b.height) continue;
                for (int x = 0; x < w; x++) {
                    const int bx = x + sx;
                    if (bx < 0 || bx >= b.width) continue;
                    diff[(size_t) y * w + x] = (int16_t) (b.row(by)[bx] - a.row(y)[x]);
                    ok[(size_t) y * w + x] = 1;
                }
            }
            long n = 0, smooth = 0;
            for (int y = 1; y + 1 < h; y++) {
                for (int x = 1; x + 1 < w; x++) {
                    const size_t i = (size_t) y * w + x;
                    if (!ok[i] || !ok[i - 1] || !ok[i + 1] || !ok[i - w] || !ok[i + w]) continue;
                    n++;
                    const int v = std::abs(diff[i]);
                    if (v >= LIGHT_DIFFERENCE) {
                        const int g = std::max(std::abs(diff[i + 1] - diff[i - 1]), std::abs(diff[i + w] - diff[i - w]));
                        smooth += 2 * g < v;
                    }
                }
            }
            return (double) smooth / (double) std::max(1L, n);
        }
        // NG18-FIX4: share of 16x16 blocks (every other one each way) whose difference along d (whole pixels) is mostly a
        // brightness offset: |offset| >= STRONG_OFFSET, the rest less than it. A muzzle flash 0.75 to 0.86; moving stage
        // light, film over smooth gradients, water at most 0.55.
        constexpr int STRONG_OFFSET = 12;
        constexpr double STRONG_LIGHT = 0.65;
        // ... and in such a pair a vector more than STRONG_FAR half pixels from the camera's (either way) is the flash
        // matched elsewhere, not an object: the console's 00.81 frames of ng17-flashes 13.64 s (150-220 px vectors on
        // the face and the gun, fully trusted once the offset is ignored) drew the face in blocks and the rope twice
        constexpr int STRONG_FAR = 128;
        // NG18-FIX5: live pairs (effort.broadcast) without a light change. On a pitch marking over plain grass a block
        // matched a parallel marking or mowing stripe 75 to 140 pixels away (football: vectors 150 to 280 half pixels
        // from the one most blocks agree on), so the made picture drew that piece of the line elsewhere: a line in
        // fragments. Moving players and the true movement of a line under perspective stayed within about 45 half
        // pixels. A block's vector more than FAR_CAMERA half pixels from the agreed one takes the best of its
        // candidates, its left and upper neighbours' vectors and the agreed one itself within NEAR_CAMERA of the agreed
        // one, unless its own matches the structure clearly better (as the light rule) or it is a small object (its own
        // lands on detail, the other on plain areas: SMALL_MAP).
        constexpr int FAR_CAMERA = 96;
        constexpr int NEAR_CAMERA = 32;
        inline double offsetShare(const Plane &a, const Plane &b, const Vector &d) {
            const int dx = (int) std::lround(d.x / 2.0), dy = (int) std::lround(d.y / 2.0);
            long n = 0, light = 0;
            for (int y = 0; y + 16 <= a.height; y += 32) {
                if (y + dy < 0 || y + dy + 16 > b.height) continue;
                for (int x = 0; x + 16 <= a.width; x += 32) {
                    if (x + dx < 0 || x + dx + 16 > b.width) continue;
                    int sa = 0, sb = 0;
                    for (int j = 0; j < 16; j++) {
                        const uint8_t *ra = a.row(y + j) + x, *rb = b.row(y + dy + j) + x + dx;
                        for (int i = 0; i < 16; i++) {
                            sa += ra[i];
                            sb += rb[i];
                        }
                    }
                    const int offset = (sb - sa) / 256;
                    int rest = 0;
                    for (int j = 0; j < 16; j++) {
                        const uint8_t *ra = a.row(y + j) + x, *rb = b.row(y + dy + j) + x + dx;
                        for (int i = 0; i < 16; i++) rest += std::abs(ra[i] + offset - rb[i]);
                    }
                    n++;
                    light += std::abs(offset) >= STRONG_OFFSET && rest < std::abs(offset) * 256;
                }
            }
            return (double) light / (double) std::max(1L, n);
        }
        // structure: each pixel minus the mean of its 5x5 surroundings (inside the picture), x4: light that changes
        // smoothly is gone. With a summed-area table.
        inline void structureOf(const Plane &p, std::vector<int16_t> &out) {
            const int w = p.width, h = p.height;
            std::vector<int32_t> sum((size_t) (w + 1) * (h + 1), 0);
            for (int y = 0; y < h; y++) {
                int32_t row = 0;
                for (int x = 0; x < w; x++) {
                    row += p.row(y)[x];
                    sum[(size_t) (y + 1) * (w + 1) + x + 1] = sum[(size_t) y * (w + 1) + x + 1] + row;
                }
            }
            out.assign((size_t) w * h, 0);
            for (int y = 0; y < h; y++) {
                const int y0 = std::max(0, y - 2), y1 = std::min(h, y + 3);
                for (int x = 0; x < w; x++) {
                    const int x0 = std::max(0, x - 2), x1 = std::min(w, x + 3);
                    const int n = (y1 - y0) * (x1 - x0);
                    const int32_t s = sum[(size_t) y1 * (w + 1) + x1] - sum[(size_t) y0 * (w + 1) + x1]
                                      - sum[(size_t) y1 * (w + 1) + x0] + sum[(size_t) y0 * (w + 1) + x0];
                    out[(size_t) y * w + x] = (int16_t) ((p.row(y)[x] * n - s) * 4 / n);
                }
            }
        }
        // mean difference (x1024) of two structures with b shifted by (dx, dy), every `step`th row and column
        inline long shiftCost(const std::vector<int16_t> &a, const std::vector<int16_t> &b, int w, int h, int dx, int dy,
                              int step) {
            constexpr int M = 2;
            long s = 0, n = 0;
            const int ya = std::max(M, M - dy), yb = std::min(h - M, h - M - dy);
            const int xa = std::max(M, M - dx), xb = std::min(w - M, w - M - dx);
            for (int y = ya; y < yb; y += step) {
                const int16_t *pa = a.data() + (size_t) y * w, *pb = b.data() + (size_t) (y + dy) * w + dx;
                for (int x = xa; x < xb; x += step) {
                    s += std::abs(pa[x] - pb[x]);
                    n++;
                }
            }
            // half the picture at least must overlap
            return n > 0 && (long) (yb - ya) * (xb - xa) * 2 >= (long) w * h / 2 ? s * 1024 / n : LONG_MAX;
        }
        // the whole picture's best translation of its structure: at 1/16 size, refined at 1/8 size (in 1/8 size pixels).
        // matched: the share of its textured pixels (structure 16 or more) that it explains (differ less than half).
        // One camera's movement explains most (moving stage light 0.48 to 0.99); scenes of several movements far less
        // (a film's fast pan over a smooth sky with things moving their own ways: 0.21 to 0.28).
        constexpr double CAMERA_MATCHED = 0.4;
        inline void cameraOf(const Pyramid &a, const Pyramid &b, int &cx, int &cy, double &matched) {
            std::vector<int16_t> sa, sb;
            const Plane &a4 = a.level(4), &b4 = b.level(4);
            structureOf(a4, sa);
            structureOf(b4, sb);
            long best = LONG_MAX;
            int bx = 0, by = 0;
            for (int dy = -8; dy <= 8; dy++) {
                for (int dx = -10; dx <= 10; dx++) {
                    const long c = shiftCost(sa, sb, a4.width, a4.height, dx, dy, 2);
                    if (c < best) { best = c; bx = dx; by = dy; }
                }
            }
            const Plane &a3 = a.level(3), &b3 = b.level(3);
            structureOf(a3, sa);
            structureOf(b3, sb);
            best = LONG_MAX;
            cx = 2 * bx;
            cy = 2 * by;
            for (int dy = 2 * by - 2; dy <= 2 * by + 2; dy++) {
                for (int dx = 2 * bx - 2; dx <= 2 * bx + 2; dx++) {
                    const long c = shiftCost(sa, sb, a3.width, a3.height, dx, dy, 2);
                    if (c < best) { best = c; cx = dx; cy = dy; }
                }
            }
            const int w = a3.width, h = a3.height;
            long textured = 0, explained = 0;
            for (int y = 2; y < h - 2; y++) {
                const int by = y + cy;
                if (by < 2 || by >= h - 2) continue;
                for (int x = 2; x < w - 2; x++) {
                    const int bx = x + cx;
                    if (bx < 2 || bx >= w - 2) continue;
                    const int va = sa[(size_t) y * w + x];
                    if (std::abs(va) < 16) continue;
                    textured++;
                    explained += std::abs(va - sb[(size_t) by * w + bx]) * 2 < std::abs(va);
                }
            }
            matched = (double) explained / (double) std::max(1L, textured);
        }
        // the movement most blocks agree on, in 1/16 size pixels (as half pixels of full size), within 16 of them
        inline Vector roughlyAgreed(const std::vector<Vector> &all) {
            constexpr int R = 16, SIDE = 2 * R + 1;
            uint16_t votes[SIDE * SIDE] = {};
            for (const Vector &v: all) {
                const int x = (int) std::lround(v.x / 32.0), y = (int) std::lround(v.y / 32.0);
                if (std::abs(x) <= R && std::abs(y) <= R) votes[(y + R) * SIDE + x + R]++;
            }
            int most = -1, best = R * SIDE + R;
            for (int i = 0; i < SIDE * SIDE; i++) {
                if (votes[i] > most) { most = votes[i]; best = i; }
            }
            return vec((best % SIDE - R) * 32, (best / SIDE - R) * 32);
        }
        // the searched vector most blocks agree on (with those within 2 half pixels), among those within `range` of
        // `near`
        inline Vector agreedVector(const std::vector<Vector> &all, const Vector &near, int range) {
            std::unordered_map<uint32_t, int> votes;
            auto key = [](int x, int y) { return ((uint32_t) (uint16_t) x << 16) | (uint16_t) y; };
            for (const Vector &v: all) {
                if (!apart(v, near, range)) votes[key(v.x, v.y)]++;
            }
            Vector best = near;
            int most = 0;
            for (const auto &e: votes) {
                const int x = (int16_t) (e.first >> 16), y = (int16_t) (e.first & 0xffff);
                int n = e.second;   // itself twice
                for (int dy = -2; dy <= 2; dy++) {
                    for (int dx = -2; dx <= 2; dx++) {
                        const auto f = votes.find(key(x + dx, y + dy));
                        if (f != votes.end()) n += f->second;
                    }
                }
                if (n > most || (n == most && (y < best.y || (y == best.y && x < best.x)))) {
                    most = n;
                    best = vec(x, y);
                }
            }
            return best;
        }
        // N x N at (x, y) along v, whole pixels: the difference once the blocks' brightness offset is removed
        template<int N>
        inline int alongShape(const Plane &a, const Plane &b, int x, int y, const Vector &v, int p256, int &offset) {
            alignas(16) uint8_t ta[AREA_BYTES], tb[AREA_BYTES];
            const Place p(x, y, v, p256);
            ptrdiff_t sa, sb;
            const uint8_t *pa = area(a, (p.ax + 1) >> 1, (p.ay + 1) >> 1, N, N, ta, sa);
            const uint8_t *pb = area(b, (p.bx + 1) >> 1, (p.by + 1) >> 1, N, N, tb, sb);
            int suma = 0, sumb = 0;
            for (int j = 0; j < N; j++) {
                for (int i = 0; i < N; i++) {
                    suma += pa[j * sa + i];
                    sumb += pb[j * sb + i];
                }
            }
            offset = (sumb - suma) / (N * N);
            int s = 0;
            for (int j = 0; j < N; j++) {
                for (int i = 0; i < N; i++) {
                    s += std::abs(pa[j * sa + i] + offset - pb[j * sb + i]);
                }
            }
            return s;
        }

        // NG18-FIX5: the 8x8 samples along v (whole pixels): the detail both pictures show where they agree (the sum of
        // the smaller of the two gradients over the pixels whose two samples are within SMALL_AGREE)
        constexpr int SMALL_AGREE = 24;
        constexpr int SMALL_MAP = 4 * DETAILED;   // the other vector's 16x16 areas (deviation16) in both pictures, at least
        constexpr int SMALL_MAP_RATIO = 2;        // ... and this many times the chosen vector's
        constexpr int SMALL_DETAIL = 384;         // matched detail of the other vector over the 8x8 block, at least
        constexpr int SMALL_RATIO = 4;            // ... and this many times the chosen vector's
        inline int matchedDetail8(const Plane &a, const Plane &b, int x, int y, const Vector &v, int p256) {
            alignas(16) uint8_t ta[AREA_BYTES], tb[AREA_BYTES];
            const Place p(x, y, v, p256);
            ptrdiff_t sa, sb;
            const uint8_t *pa = area(a, (p.ax + 1) >> 1, (p.ay + 1) >> 1, 9, 9, ta, sa);
            const uint8_t *pb = area(b, (p.bx + 1) >> 1, (p.by + 1) >> 1, 9, 9, tb, sb);
            int m = 0;
            for (int j = 0; j < 8; j++) {
                for (int i = 0; i < 8; i++) {
                    const int va = pa[j * sa + i], vb = pb[j * sb + i];
                    if (std::abs(va - vb) >= SMALL_AGREE) {
                        continue;
                    }
                    const int ga = std::abs(pa[j * sa + i + 1] - va) + std::abs(pa[(j + 1) * sa + i] - va);
                    const int gb = std::abs(pb[j * sb + i + 1] - vb) + std::abs(pb[(j + 1) * sb + i] - vb);
                    m += std::min(ga, gb);
                }
            }
            return m;
        }

        // NG18-FIX5: broadcast's still tiles (sameTile: the same in both pictures at the same place) and what passes
        // over them. Under a pan a pitch marking moves 20 to 45 pixels between two pictures; where the made picture
        // draws it, both pictures show plain grass, so those tiles counted as still graphics and were drawn without
        // the line: a line in dashes, the centre circle in pieces (00.83 on the console's pitch, 1080p25 at 42 pixels
        // a picture). Such a tile is drawn moving when, at this picture's phase,
        //   - its vector moves (more than a pixel) and carries detail in either picture (PASS_MAP: the 16x16 map; the
        //     smaller of the two misses a thin line that its area only touches),
        //   - that detail matches in both pictures (SMALL_DETAIL, SMALL_RATIO times the still tile's own: a score or
        //     a logo has its own detail and stays still),
        //   - and the moved samples look like the still tile around what passes (PASS_AGREE of its 64 pixels within
        //     PASS_LEVELS: grass beside a line; the plain box of a score over a moving pitch does not, and stays).
        constexpr int PASS_MAP = DETAILED;
        constexpr int PASS_AGREE = 8;
        constexpr int PASS_LEVELS = 32;
        inline int stillAgrees8(const Plane &a, int x, int y, const Vector &v, int p256) {
            alignas(16) uint8_t ta[AREA_BYTES], ts[AREA_BYTES];
            const Place p(x, y, v, p256);
            ptrdiff_t sa, ss;
            const uint8_t *pa = area(a, (p.ax + 1) >> 1, (p.ay + 1) >> 1, 8, 8, ta, sa);
            const uint8_t *ps = area(a, x, y, 8, 8, ts, ss);
            int n = 0;
            for (int j = 0; j < 8; j++) {
                for (int i = 0; i < 8; i++) {
                    n += std::abs(pa[j * sa + i] - ps[j * ss + i]) < PASS_LEVELS;
                }
            }
            return n;
        }

        // ... and exactly. NG17: `robust` gets the same difference without the brightness offset between the two
        // (a light switched on, a flash, fire) and with each pixel's difference clipped at ROBUST_CLIP (rain, sparks,
        // splashes: a few pixels no vector can follow), from the same pixels.
        inline int along8Exact(const Plane &a, const Plane &b, int x, int y, const Vector &v, int p256, int &robust,
                               bool anyOffset = false) {
            alignas(16) uint8_t ta[AREA_BYTES], tb[AREA_BYTES];
            const Place p(x, y, v, p256);
            ptrdiff_t sa, sb;
            const auto *pa = source<8>(a, p.ax, p.ay, 8, ta, sa);
            const auto *pb = source<8>(b, p.bx, p.by, 8, tb, sb);
            const __m128i zero = _mm_setzero_si128();
            __m128i rows[2][4], sumA = zero, sumB = zero, sum = zero;
            for (int j = 0; j < 4; j++) {
                rows[0][j] = pair8(pa + 2 * j * sa, pa + (2 * j + 1) * sa);
                rows[1][j] = pair8(pb + 2 * j * sb, pb + (2 * j + 1) * sb);
                sumA = _mm_add_epi64(sumA, _mm_sad_epu8(rows[0][j], zero));
                sumB = _mm_add_epi64(sumB, _mm_sad_epu8(rows[1][j], zero));
                sum = _mm_add_epi64(sum, _mm_sad_epu8(rows[0][j], rows[1][j]));
            }
            const int meanA = (total(sumA) + 32) / 64;
            __m128i spread = zero;
            for (int j = 0; j < 4; j++) {
                spread = _mm_add_epi64(spread, _mm_sad_epu8(rows[0][j], _mm_set1_epi8((char) meanA)));
            }
            // b is brighter by this much (rounded towards 0); a flat block matches anywhere once its brightness is
            // taken away, so only a block with some detail of its own gets the offset
            const int offset = anyOffset || total(spread) >= 64 * OFFSET_DETAIL ? (total(sumB) - total(sumA)) / 64 : 0;
            const __m128i up = _mm_set1_epi8((char) std::max(0, offset)), down = _mm_set1_epi8((char) std::max(0, -offset));
            const __m128i limit = _mm_set1_epi8((char) ROBUST_CLIP);
            __m128i clipped = zero;
            for (int j = 0; j < 4; j++) {
                const __m128i va = _mm_subs_epu8(_mm_adds_epu8(rows[0][j], up), down), vb = rows[1][j];
                const __m128i d = _mm_min_epu8(_mm_or_si128(_mm_subs_epu8(va, vb), _mm_subs_epu8(vb, va)), limit);
                clipped = _mm_add_epi64(clipped, _mm_sad_epu8(d, zero));
            }
            robust = total(clipped);
            return total(sum);
        }

        inline __m128i wide(__m128i bytes) { return _mm_unpacklo_epi8(bytes, _mm_setzero_si128()); }

        // 8 pixels (16 bits each): near + (far - near) * time weight (of 16), only as far as the two agree
        inline __m128i mixed(__m128i near, __m128i far, __m128i farWeight) {
            const __m128i d = _mm_sub_epi16(far, near);
            const __m128i magnitude = _mm_max_epi16(d, _mm_sub_epi16(_mm_setzero_si128(), d));
            const __m128i agree = _mm_min_epi16(_mm_subs_epu16(_mm_set1_epi16(DIFFERENT), magnitude),
                                                _mm_set1_epi16(DIFFERENT - SAME));   // 0 .. 16
            // |d| < 28 where agree > 0: 28 * 16 * 8 fits into 16 bits
            const __m128i add = _mm_mullo_epi16(_mm_mullo_epi16(d, agree), farWeight);
            return _mm_add_epi16(near, _mm_srai_epi16(_mm_add_epi16(add, _mm_set1_epi16(128)), 8));
        }

        // N trusted output pixels. Where all of them agree and both pictures count the same, the rule above
        // is exactly the rounded average of the two.
        template<int N>
        inline void blend(const uint8_t *near, const uint8_t *far, uint8_t *out, int farWeight) {
            const __m128i zero = _mm_setzero_si128();
            const __m128i n = loadPixels<N>(near), f = loadPixels<N>(far);
            auto store = [out](__m128i v) { storePixels<N>(out, v); };
            if (farWeight == 8) {
                const __m128i difference = _mm_or_si128(_mm_subs_epu8(n, f), _mm_subs_epu8(f, n));
                if (_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_subs_epu8(difference, _mm_set1_epi8(SAME)), zero)) == 0xffff) {
                    store(_mm_avg_epu8(n, f));
                    return;
                }
            }
            const __m128i weight = _mm_set1_epi16((short) farWeight);
            const __m128i low = mixed(wide(n), wide(f), weight);
            if constexpr (N <= 8) {
                store(_mm_packus_epi16(low, low));
            } else {
                store(_mm_packus_epi16(low, mixed(_mm_unpackhi_epi8(n, zero), _mm_unpackhi_epi8(f, zero), weight)));
            }
        }

        // Overlapped blocks with confidence (NG8). Every output pixel of the brightness takes the vectors of the four
        // 8x8 blocks whose centres surround it, each weighted by
        //   - the bilinear window: how near the pixel is to that block's centre (H.263 annex F and most motion
        //     compensated frame rate converters overlap blocks this way). No block edge stays hard;
        //   - its confidence at this pixel: how well the two pictures agree along that vector there (CONF_SHIFT).
        //     At the edge of a moving object the vector that fits the pixel wins instead of being averaged with the
        //     one that does not (no halo of the background around it, no smeared small object).
        // Each vector's own value is mixed() of its two samples (the nearer picture where they disagree: what is
        // covered or uncovered). The trust of the four blocks is interpolated with the same window, so an
        // uncertain area fades smoothly into the two still pictures instead of in 8x8 steps.
        // Whole numbers only, divided exactly: gpu/paint.cl computes the same pixels. (Effort::overlap false, only in
        // tests now: each pixel takes only its nearest block, the window collapses to it.) Colour: see colourBlock().
        constexpr int CONF_SHIFT = 1;    // confidence 16 - |a - b| / 2^CONF_SHIFT, at least 1 (0 and 2: within 0.05 dB)
        constexpr int MERGE = 1;         // half pixels: vectors this close draw as one
    }

    namespace {

        // Draws the output picture in tiles that lie between the centres of four blocks: a tile's pixels all have the
        // same four vectors. Where they are one vector and fully trusted (most of a picture) a tile is one fetch of
        // each picture, as before NG8.
        struct Painter {
            const Image &from, &to, &out;
            const Vector *fine;             // per 8x8 block, as the one below
            const uint8_t *smooth;
            const uint8_t *stationary;      // per 8x8 block, broadcast only: graphics that stay where they are
            int fc, fr, p256;
            const Effort &effort;
            bool nearIsFrom;
            int farWeight, toWeight;        // of 16

            // rows [y0, y1) of the luma (and the colour rows that belong to them)
            void rows(int y0, int y1) const {
                tiles<8>(0, y0, y1);
                if (effort.broadcast) {
                    anchored(y0, y1);
                }
                // colour: 2x2 blocks with the same vector and trust at once (the same bytes: each pixel depends only on
                // its own block's vector and trust)
                const int r1 = std::min(fr, (y1 + 7) / 8);
                for (int plane = 1; plane <= 2; plane++) {
                    for (int r = y0 / 8; r < r1; r += 2) {
                        for (int c = 0; c < fc; c += 2) {
                            const int k = r * fc + c;
                            if (r + 1 < r1 && c + 1 < fc && fine[k + 1] == fine[k] && fine[k + fc] == fine[k]
                                && fine[k + fc + 1] == fine[k] && smooth[k + 1] == smooth[k] && smooth[k + fc] == smooth[k]
                                && smooth[k + fc + 1] == smooth[k]) {
                                colourBlock<8>(plane, c, r);
                                continue;
                            }
                            for (int dr = 0; dr < 2 && r + dr < r1; dr++) {
                                for (int dc = 0; dc < 2 && c + dc < fc; dc++) {
                                    colourBlock<4>(plane, c + dc, r + dr);
                                }
                            }
                        }
                    }
                }
            }

            // Broadcast graphics (a score, a channel logo) stay exactly where they are: the brightness of a stationary
            // block takes only its own vector (none), as before NG8, so the vectors of the moving picture around it
            // do not reach into its edges. Its colour does so already (colourBlock). gpu/paint.cl: the same rule.
            void anchored(int y0, int y1) const {
                const Plane &o = out.p[0], &near = (nearIsFrom ? from : to).p[0], &far = (nearIsFrom ? to : from).p[0];
                for (int r = y0 / 8; r < std::min(fr, (y1 + 7) / 8); r++) {
                    const int first = std::max(y0, r * 8), last = std::min({y1, r * 8 + 8, o.height});
                    for (int c = 0; c < fc; c++) {
                        const int x = c * 8, pixels = std::min(8, o.width - x);
                        if (!stationary[r * fc + c] || pixels <= 0) continue;
                        for (int y = first; y < last; y++) {
                            alignas(16) uint8_t n[16] = {}, f[16] = {}, row[16];
                            memcpy(n, near.row(y) + x, (size_t) pixels);
                            memcpy(f, far.row(y) + x, (size_t) pixels);
                            blend<8>(n, f, row, farWeight);
                            memcpy(o.row(y) + x, row, (size_t) pixels);
                        }
                    }
                }
            }

            // Colour: each 4x4 block from its own vector, faded by its own trust (as before NG8). It carries little
            // detail; overlapping it measured 0.11 dB more colour PSNR on football for a third of the drawing time.
            // N = 4: block (c, r); N = 8: it and the three after it, which have its vector and trust
            template<int N>
            void colourBlock(int plane, int c, int r) const {
                const Plane &o = out.p[plane];
                const int x = c * 4, y = r * 4;
                if (x >= o.width || y >= o.height) return;
                const int lines = std::min(N, o.height - y), pixels = std::min(N, o.width - x);
                const int k = r * fc + c, t = smooth[k];
                alignas(16) uint8_t ta[AREA_BYTES], tb[AREA_BYTES], pa[AREA_BYTES], pb[AREA_BYTES], row4[16];
                ptrdiff_t sa = 0, sb = 0, spa = 0, spb = 0;
                const uint8_t *a = nullptr, *b = nullptr, *plainA = nullptr, *plainB = nullptr;
                if (t > 0) {
                    Place p(x, y, vec(fine[k].x / 2, fine[k].y / 2), p256);
                    if (!effort.halfPixel) {
                        p.ax = (p.ax + 1) & ~1;
                        p.ay = (p.ay + 1) & ~1;
                        p.bx = (p.bx + 1) & ~1;
                        p.by = (p.by + 1) & ~1;
                    }
                    a = source<N>(from.p[plane], p.ax, p.ay, N, ta, sa);
                    b = source<N>(to.p[plane], p.bx, p.by, N, tb, sb);
                }
                if (t < 16) {
                    plainA = area(from.p[plane], x, y, N, N, pa, spa);
                    plainB = area(to.p[plane], x, y, N, N, pb, spb);
                }
                const __m128i trust = _mm_set1_epi16((short) t), rest = _mm_set1_epi16((short) (16 - t));
                for (int j = 0; j < lines; j++) {
                    __m128i value = _mm_setzero_si128();
                    if (t < 16) {
                        const __m128i a0 = wide(loadPixels<N>(plainA + j * spa)), b0 = wide(loadPixels<N>(plainB + j * spb));
                        value = effort.broadcast ? (nearIsFrom ? a0 : b0)
                                : _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(a0, _mm_set1_epi16((short) (16 - toWeight))),
                                                                             _mm_mullo_epi16(b0, _mm_set1_epi16((short) toWeight))),
                                                               _mm_set1_epi16(8)), 4);
                    }
                    if (t > 0) {
                        const __m128i va = wide(loadPixels<N>(a + j * sa)), vb = wide(loadPixels<N>(b + j * sb));
                        const __m128i w = _mm_set1_epi16((short) farWeight);
                        const __m128i pred = nearIsFrom ? mixed(va, vb, w) : mixed(vb, va, w);
                        value = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(pred, trust), _mm_mullo_epi16(value, rest)),
                                                             _mm_set1_epi16(8)), 4);
                    }
                    const __m128i bytes = _mm_packus_epi16(value, value);
                    uint8_t *dst = o.row(y + j) + x;
                    if (pixels == N) {
                        storePixels<N>(dst, bytes);
                    } else {
                        storePixels<N>(row4, bytes);
                        memcpy(dst, row4, (size_t) pixels);
                    }
                }
            }

            template<int N>
            void tiles(int plane, int y0, int y1) const {
                const int height = out.p[plane].height, width = out.p[plane].width;
                y1 = std::min(y1, height);
                if (y0 >= y1) return;
                const int first = (y0 + N / 2) / N, last = (y1 - 1 + N / 2) / N;
                // 2x2 tiles at a time: one fetch where the nine blocks around them agree (most of a picture)
                for (int tr = first; tr <= last; tr += 2) {
                    const bool twoRows = tr + 1 <= last;
                    for (int tc = 0; tc * N - N / 2 < width; tc += 2) {
                        const bool twoCols = (tc + 1) * N - N / 2 < width;
                        if (twoRows && twoCols && whole<N>(plane, tc, tr, y0, y1)) continue;
                        tile<N>(plane, tc, tr, y0, y1);
                        if (twoRows) tile<N>(plane, tc, tr + 1, y0, y1);
                        if (twoCols) {
                            tile<N>(plane, tc + 1, tr, y0, y1);
                            if (twoRows) tile<N>(plane, tc + 1, tr + 1, y0, y1);
                        }
                    }
                }
            }

            // tiles (tc, tr) .. (tc + 1, tr + 1) with one fetch of 2N x 2N, if their nine blocks have one vector and
            // full trust: the same pixels as four tiles
            template<int N>
            bool whole(int plane, int tc, int tr, int y0, int y1) const {
                const Vector v = fine[clampi(tr - 1, 0, fr - 1) * fc + clampi(tc - 1, 0, fc - 1)];
                for (int r = tr - 1; r <= tr + 1; r++) {
                    for (int c = tc - 1; c <= tc + 1; c++) {
                        const int k = clampi(r, 0, fr - 1) * fc + clampi(c, 0, fc - 1);
                        if (!(fine[k] == v) || smooth[k] != 16) return false;
                    }
                }
                const Plane &o = out.p[plane];
                const int x = tc * N - N / 2, y = tr * N - N / 2;
                const int i0 = std::max(0, -x), i1 = std::min(2 * N, o.width - x);
                const int j0 = std::max(0, y0 - y), j1 = std::min(2 * N, y1 - y);
                if (i0 >= i1 || j0 >= j1) return true;
                const Vector q = plane == 0 ? v : vec(v.x / 2, v.y / 2);
                Place p(x, y, q, p256);
                if (!effort.halfPixel) {
                    p.ax = (p.ax + 1) & ~1;
                    p.ay = (p.ay + 1) & ~1;
                    p.bx = (p.bx + 1) & ~1;
                    p.by = (p.by + 1) & ~1;
                }
                alignas(16) uint8_t ta[AREA_BYTES], tb[AREA_BYTES], row16[16];
                ptrdiff_t sa, sb;
                const uint8_t *a = source<2 * N>(from.p[plane], p.ax, p.ay, 2 * N, ta, sa, plane == 0);
                const uint8_t *b = source<2 * N>(to.p[plane], p.bx, p.by, 2 * N, tb, sb, plane == 0);
                const uint8_t *near = nearIsFrom ? a : b, *far = nearIsFrom ? b : a;
                const ptrdiff_t sn = nearIsFrom ? sa : sb, sf = nearIsFrom ? sb : sa;
                for (int j = j0; j < j1; j++) {
                    uint8_t *dst = o.row(y + j) + x;
                    if (i0 == 0 && i1 == 2 * N) {
                        blend<2 * N>(near + j * sn, far + j * sf, dst, farWeight);
                    } else {
                        blend<2 * N>(near + j * sn, far + j * sf, row16, farWeight);
                        memcpy(dst + i0, row16 + i0, (size_t) (i1 - i0));
                    }
                }
                return true;
            }

            template<int N>
            void tile(int plane, int tc, int tr, int y0, int y1) const {
                const Plane &o = out.p[plane];
                const int x = tc * N - N / 2, y = tr * N - N / 2;
                const int i0 = std::max(0, -x), i1 = std::min(N, o.width - x);
                const int j0 = std::max(0, y0 - y), j1 = std::min(N, y1 - y);
                if (i0 >= i1 || j0 >= j1) return;
                const int cw = clampi(tc - 1, 0, fc - 1), ce = clampi(tc, 0, fc - 1);
                const int rn = clampi(tr - 1, 0, fr - 1), rs = clampi(tr, 0, fr - 1);
                const int at[4] = {rn * fc + cw, rn * fc + ce, rs * fc + cw, rs * fc + ce};   // NW NE SW SE
                Vector v[4];
                int t[4];
                for (int k = 0; k < 4; k++) {
                    v[k] = fine[at[k]];
                    t[k] = smooth[at[k]];
                }
                // Vectors at most half a pixel from the first one are that one: overlapping them changes nothing
                // visible and costs four fetches instead of one (measured: 0.03 dB of the overlap's gain, a quarter of
                // its cost). gpu/paint.cl: the same rule.
                bool spread = false;
                for (int k = 1; k < 4; k++) {
                    spread = spread || apart(v[0], v[k], MERGE);
                }
                if (!spread) {
                    v[1] = v[2] = v[3] = v[0];
                }
                const bool allTrusted = t[0] == 16 && t[1] == 16 && t[2] == 16 && t[3] == 16;
                const bool untrusted = (t[0] | t[1] | t[2] | t[3]) == 0;
                const bool single = v[1] == v[0] && v[2] == v[0] && v[3] == v[0];
                const bool overlap = effort.overlap;
                alignas(16) uint8_t ta[4][AREA_BYTES], tb[4][AREA_BYTES], pa[AREA_BYTES], pb[AREA_BYTES], row8[16];
                const uint8_t *sa[4], *sb[4];
                ptrdiff_t stA[4], stB[4];
                int unique[4], n = 0;   // which of the four is fetched for each
                if (!untrusted) {
                    for (int k = 0; k < 4; k++) {
                        int same = -1;
                        for (int u = 0; u < k && same < 0; u++) {
                            same = v[u] == v[k] ? unique[u] : -1;
                        }
                        if (same >= 0) {
                            unique[k] = same;
                            continue;
                        }
                        unique[k] = n;
                        const Vector q = plane == 0 ? v[k] : vec(v[k].x / 2, v[k].y / 2);
                        Place p(x, y, q, p256);
                        if (!effort.halfPixel) {
                            p.ax = (p.ax + 1) & ~1;
                            p.ay = (p.ay + 1) & ~1;
                            p.bx = (p.bx + 1) & ~1;
                            p.by = (p.by + 1) & ~1;
                        }
                        sa[n] = source<N>(from.p[plane], p.ax, p.ay, N, ta[n], stA[n], plane == 0);
                        sb[n] = source<N>(to.p[plane], p.bx, p.by, N, tb[n], stB[n], plane == 0);
                        n++;
                    }
                }
                // the common case: one vector, fully trusted
                if (single && allTrusted) {
                    const uint8_t *near = nearIsFrom ? sa[0] : sb[0], *far = nearIsFrom ? sb[0] : sa[0];
                    const ptrdiff_t sn = nearIsFrom ? stA[0] : stB[0], sf = nearIsFrom ? stB[0] : stA[0];
                    for (int j = j0; j < j1; j++) {
                        uint8_t *dst = o.row(y + j) + x;
                        if (i0 == 0 && i1 == N) {
                            blend<N>(near + j * sn, far + j * sf, dst, farWeight);
                        } else {
                            blend<N>(near + j * sn, far + j * sf, row8, farWeight);
                            memcpy(dst + i0, row8 + i0, (size_t) (i1 - i0));
                        }
                    }
                    return;
                }
                ptrdiff_t spa = 0, spb = 0;
                const uint8_t *plainA = allTrusted ? nullptr : area(from.p[plane], x, y, N, N, pa, spa);
                const uint8_t *plainB = allTrusted ? nullptr : area(to.p[plane], x, y, N, N, pb, spb);
                // 16 bits a pixel, N of the 8 lanes used. The window across: west = 2N - east.
                alignas(16) int16_t eastRow[8] = {}, westRow[8] = {};
                for (int i = 0; i < N; i++) {
                    eastRow[i] = (int16_t) (overlap ? 2 * i + 1 : (2 * i + 1 < N ? 0 : 2 * N));
                    westRow[i] = (int16_t) (2 * N - eastRow[i]);
                }
                const __m128i east = _mm_load_si128(reinterpret_cast<const __m128i *>(eastRow));
                const __m128i west = _mm_load_si128(reinterpret_cast<const __m128i *>(westRow));
                const __m128i zero = _mm_setzero_si128(), one = _mm_set1_epi16(1), sixteen = _mm_set1_epi16(16);
                const __m128i farW = _mm_set1_epi16((short) farWeight), toW = _mm_set1_epi16((short) toWeight);
                const __m128i half = _mm_set1_epi16(2 * N * N);
                constexpr int TRUST_BITS = N == 8 ? 8 : 6;   // log2(4 N N): the four windows add up to that
                for (int j = j0; j < j1; j++) {
                    const int south = overlap ? 2 * j + 1 : (2 * j + 1 < N ? 0 : 2 * N), north = 2 * N - south;
                    const __m128i win[4] = {_mm_mullo_epi16(west, _mm_set1_epi16((short) north)),
                                            _mm_mullo_epi16(east, _mm_set1_epi16((short) north)),
                                            _mm_mullo_epi16(west, _mm_set1_epi16((short) south)),
                                            _mm_mullo_epi16(east, _mm_set1_epi16((short) south))};
                    __m128i plain = zero, trusted = sixteen;   // (fully trusted: the still pictures are not needed)
                    if (!allTrusted) {
                        const __m128i a0 = wide(loadPixels<N>(plainA + j * spa)), b0 = wide(loadPixels<N>(plainB + j * spb));
                        plain = effort.broadcast ? (nearIsFrom ? a0 : b0)
                                : _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(a0, _mm_sub_epi16(sixteen, toW)),
                                                                             _mm_mullo_epi16(b0, toW)),
                                                               _mm_set1_epi16(8)), 4);
                        __m128i trustSum = zero;
                        for (int k = 0; k < 4; k++) {
                            trustSum = _mm_add_epi16(trustSum, _mm_mullo_epi16(win[k], _mm_set1_epi16((short) t[k])));
                        }
                        trusted = _mm_srli_epi16(_mm_add_epi16(trustSum, half), TRUST_BITS);
                    }
                    __m128i value = plain;
                    if (!untrusted && n == 1) {
                        // one vector for the whole tile: the weighted mean is its value exactly ((p w + w / 2) / w)
                        const __m128i a = wide(loadPixels<N>(sa[0] + j * stA[0]));
                        const __m128i b = wide(loadPixels<N>(sb[0] + j * stB[0]));
                        const __m128i moved = nearIsFrom ? mixed(a, b, farW) : mixed(b, a, farW);
                        value = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(moved, trusted),
                                                                           _mm_mullo_epi16(plain, _mm_sub_epi16(sixteen, trusted))),
                                                             _mm_set1_epi16(8)), 4);
                    } else if (!untrusted) {
                        __m128i numLow = zero, numHigh = zero, sum = zero;
                        for (int u = 0; u < n; u++) {
                            __m128i wu = zero;
                            for (int k = 0; k < 4; k++) {
                                if (unique[k] == u) wu = _mm_add_epi16(wu, win[k]);
                            }
                            const __m128i a = wide(loadPixels<N>(sa[u] + j * stA[u]));
                            const __m128i b = wide(loadPixels<N>(sb[u] + j * stB[u]));
                            const __m128i pred = nearIsFrom ? mixed(a, b, farW) : mixed(b, a, farW);
                            const __m128i d = _mm_max_epi16(_mm_sub_epi16(a, b), _mm_sub_epi16(b, a));
                            const __m128i conf = _mm_max_epi16(one, _mm_sub_epi16(sixteen, _mm_srli_epi16(d, CONF_SHIFT)));
                            const __m128i w = _mm_mullo_epi16(conf, wu);   // <= 4 N N x 16: 16 bits
                            const __m128i lo = _mm_mullo_epi16(w, pred), hi = _mm_mulhi_epu16(w, pred);
                            numLow = _mm_add_epi32(numLow, _mm_unpacklo_epi16(lo, hi));
                            numHigh = _mm_add_epi32(numHigh, _mm_unpackhi_epi16(lo, hi));
                            sum = _mm_add_epi16(sum, w);
                        }
                        sum = _mm_max_epi16(sum, one);   // (unused lanes of a 4-pixel row)
                        const __m128i halfSum = _mm_srli_epi16(sum, 1);
                        numLow = _mm_add_epi32(numLow, _mm_unpacklo_epi16(halfSum, zero));
                        numHigh = _mm_add_epi32(numHigh, _mm_unpackhi_epi16(halfSum, zero));
                        // Exact: both are whole numbers below 2^21, so the rounded quotient never crosses a whole
                        // number (its error is under 2^-16, the distance to the next one at least 1 / sum)
                        const __m128i qLow = _mm_cvttps_epi32(_mm_div_ps(_mm_cvtepi32_ps(numLow),
                                                                         _mm_cvtepi32_ps(_mm_unpacklo_epi16(sum, zero))));
                        const __m128i qHigh = _mm_cvttps_epi32(_mm_div_ps(_mm_cvtepi32_ps(numHigh),
                                                                          _mm_cvtepi32_ps(_mm_unpackhi_epi16(sum, zero))));
                        const __m128i moved = _mm_packs_epi32(qLow, qHigh);
                        value = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(moved, trusted),
                                                                           _mm_mullo_epi16(plain, _mm_sub_epi16(sixteen, trusted))),
                                                             _mm_set1_epi16(8)), 4);
                    }
                    const __m128i bytes = _mm_packus_epi16(value, value);
                    uint8_t *dst = o.row(y + j) + x;
                    if (i0 == 0 && i1 == N) {
                        storePixels<N>(dst, bytes);
                    } else {
                        storePixels<N>(row8, bytes);
                        memcpy(dst + i0, row8 + i0, (size_t) (i1 - i0));
                    }
                }
            }
        };
    }

    // The trust of each block's surroundings (5x5 blocks): only an area where most blocks have no match fades. A few
    // around a small object do not: mixing its moved and its unchanged picture would show a faint second copy.
    void PairMotion::smoothTrust() {
        const int fc = cols * 2, fr = rows * 2;
        for (int row = 0; row < fr; row++) {   // sums of 5 in a row
            const uint8_t *in = &trust[(size_t) (row * fc)];
            uint16_t *out = &rowSums[(size_t) (row * fc)];
            for (int col = 0; col < fc; col++) {
                if (col >= 2 && col + 2 < fc) {
                    out[col] = (uint16_t) (in[col - 2] + in[col - 1] + in[col] + in[col + 1] + in[col + 2]);
                } else {
                    int sum = 0;
                    for (int i = -2; i <= 2; i++) {
                        sum += in[clampi(col + i, 0, fc - 1)];
                    }
                    out[col] = (uint16_t) sum;
                }
            }
        }
        for (int row = 0; row < fr; row++) {
            const uint16_t *line[5];
            for (int i = 0; i < 5; i++) {
                line[i] = &rowSums[(size_t) (clampi(row + i - 2, 0, fr - 1) * fc)];
            }
            for (int col = 0; col < fc; col++) {
                const int sum = line[0][col] + line[1][col] + line[2][col] + line[3][col] + line[4][col];
                smooth[(size_t) (row * fc + col)] = (uint8_t) clampi((sum / 25 - 4) * 16 / 6, 0, 16);
            }
        }
    }

    namespace {
        std::atomic<bool> ng17On{true};
    }

    void setNg17Rules(bool on) { ng17On.store(on, std::memory_order_relaxed); }

    bool ng17Rules() { return ng17On.load(std::memory_order_relaxed); }

    namespace {
        std::atomic<bool> fix2On{true};

        double meanOf(const Plane &p) {
            uint64_t sum = 0;
            for (int y = 0; y < p.height; y++) {
                const uint8_t *r = p.row(y);
                for (int x = 0; x < p.width; x++) sum += r[x];
            }
            return p.width > 0 && p.height > 0 ? (double) sum / ((double) p.width * (double) p.height) : 0;
        }
    }

    void setFix2LightGuard(bool on) { fix2On.store(on, std::memory_order_relaxed); }

    bool fix2LightGuard() { return fix2On.load(std::memory_order_relaxed); }

    Effort effortOf(Quality q) {
        // Measured (12 clips, PC; PSNR against the real middle picture): the second pass costs (almost) nothing and
        // gains up to 3 dB, so every level has it. A second refinement step gains nothing. Medium needs 28 % and Low
        // 49 % less time than High, for at most 0.11 and 0.90 dB (on average 0.03 and 0.26). Measuring movement at
        // half size instead saved little and lost 4 to 5 dB at 720p: there is no such option.
        Effort e;
        e.backward = q == Quality::High;
        // NG8: every level overlaps its blocks (Low without it: grid structure +0.47 on film, 0.39 dB less on average)
        e.fine = q != Quality::Low;
        e.overlap = true;
        return e;
    }

    bool Pyramid::resize(int width, int height) {
        if (width < 128 || height < 128 || width > MAX_WIDTH || height > MAX_HEIGHT) {
            return false;   // the smallest level must hold an 8x8 block
        }
        size_t total = 0, offset[LEVELS];
        Plane p[LEVELS];
        int lw = width, lh = height;
        for (int i = 0; i < LEVELS; i++) {
            lw /= 2;
            lh /= 2;
            p[i] = {nullptr, (lw + 15) & ~15, lw, lh};
            offset[i] = total;
            total += (size_t) p[i].stride * (size_t) lh;
        }
        try {
            memory.assign(total, 0);
        } catch (const std::bad_alloc &) {
            return false;
        }
        for (int i = 0; i < LEVELS; i++) {
            p[i].data = memory.data() + offset[i];
            planes[i] = p[i];
        }
        return true;
    }

    void Pyramid::build(const Plane &luma) {
        Plane in = luma;
        for (const Plane &out: planes) {
            half(in, out, 0, out.height);
            in = out;
        }
    }

    Vector PairMotion::mostCommon(const Vector *all, size_t count) {
        constexpr int R = 70, SIDE = 2 * R + 1;   // at half size: more than any movement the search can find
        uint16_t votes[SIDE * SIDE] = {};
        for (size_t i = 0; i < count; i++) {
            const Vector &v = all[i];
            if (std::abs(v.x) <= R && std::abs(v.y) <= R) {
                votes[(v.y + R) * SIDE + v.x + R]++;
            }
        }
        Vector best;
        int most = 0;
        for (int y = 1; y < SIDE - 1; y++) {
            for (int x = 1; x < SIDE - 1; x++) {
                const uint16_t *v = votes + y * SIDE + x;
                if (v[0] == 0) {
                    continue;
                }
                // twice itself and once everything around it
                const int n = 2 * v[0] + v[-1] + v[1] + v[-SIDE - 1] + v[-SIDE] + v[-SIDE + 1] + v[SIDE - 1] + v[SIDE]
                              + v[SIDE + 1];
                if (n > most) {
                    most = n;
                    best = vec(x - R, y - R);
                }
            }
        }
        return best;
    }

    void PairMotion::choose(const Plane &a0, const Plane &b0, bool halfPixel, int w, int h, int cols, int rows,
                            const Vector *last, const Vector *small, Vector &common, Vector &main, bool &shorter) {
        const size_t blocks = (size_t) cols * (size_t) rows;
        auto refine = [&](int x, int y, const Vector &from, Vector &best, int &sad) {
            refineBlock(a0, b0, halfPixel, x, y, from, best, sad);
        };
        // Is there one small movement that the whole picture follows? In a pattern that repeats (stripes, a fence,
        // seats) blocks also match one repetition away, at a smaller size sometimes even better. Those that are wrong
        // differ from each other; the right ones agree.
        common = mostCommon(small, blocks);
        main = mostCommon(last, blocks);
        shorter = true;
        if (apart(common, main, 1)) {
            // Which of the two does the rest of the picture follow? Only blocks that clearly prefer one say something:
            // a pattern matches both. If most of them follow the longer movement, it is the right one, also where a
            // pattern (the stripes of a mown pitch) matches something shorter. At full size: a movement between two
            // pixels of the half size never matches well there.
            int forCommon = 0, forMain = 0;
            for (int row = 1; row < rows; row += 5) {
                for (int col = 1; col < cols; col += 5) {
                    Vector v;
                    int c, m;
                    refine(std::min(col * 16, w - 16), std::min(row * 16, h - 16), common, v, c);
                    refine(std::min(col * 16, w - 16), std::min(row * 16, h - 16), main, v, m);
                    forCommon += c * 2 + 256 < m;
                    forMain += m * 2 + 256 < c;
                }
            }
            shorter = forMain <= forCommon;
        }
    }

    void PairMotion::Grid::make(int width, int height, int block, bool withSmall) {
        cols = (width + block - 1) / block;
        rows = (height + block - 1) / block;
        v.assign((size_t) cols * (size_t) rows, Vector());
        small.assign(withSmall ? v.size() : 0, Vector());
    }

    bool PairMotion::resize(int width, int height) {
        scene = false;
        if (width == w && height == h) {
            return true;
        }
        w = h = 0;
        if (width < 128 || height < 128 || width > MAX_WIDTH || height > MAX_HEIGHT) {
            return false;
        }
        try {
            for (int i = 0; i < Pyramid::LEVELS; i++) {
                grid[i].make(width, height, 16 << i, i <= 2);
            }
            cols = grid[0].cols;
            rows = grid[0].rows;
            const size_t blocks = grid[0].v.size();
            sads.assign(blocks, 0);
            for (Field &f: field) {
                f.v.assign(blocks, Vector());
                f.cost.assign(blocks, 0);
            }

            scratch.assign(blocks, Vector());
            paths.assign(blocks * PATHS, Vector());
            pathCount.assign(blocks, 0);
            chosen.assign(blocks, Vector());
            fine.assign(blocks * 4, Vector());
            trust.assign(blocks * 4, 0);
            rowSums.assign(blocks * 4, 0);
            smooth.assign(blocks * 4, 0);
            stationary.assign(blocks * 4, 0);
        } catch (const std::bad_alloc &) {
            return false;
        }
        w = width;
        h = height;
        return true;
    }

    // Vectors that fewer than two of the 8 neighbours share (within `near`) become the neighbours' median.
    // changed(index) is called for each.
    template<typename F>
    void PairMotion::removeLonely(std::vector<Vector> &v, int near, F changed) {
        scratch = v;   // the same size: no allocation
        for (int row = 0; row < rows; row++) {
            const int r0 = std::max(0, row - 1), r1 = std::min(rows - 1, row + 1);
            for (int col = 0; col < cols; col++) {
                const size_t at = (size_t) (row * cols + col);
                const Vector own = scratch[at];
                const int c0 = std::max(0, col - 1), c1 = std::min(cols - 1, col + 1);
                int shared = -1;   // itself
                for (int r = r0; r <= r1 && shared < 2; r++) {
                    for (int c = c0; c <= c1; c++) {
                        shared += !apart(scratch[(size_t) (r * cols + c)], own, near);
                    }
                }
                if (shared >= 2) {
                    continue;
                }
                int16_t xs[8], ys[8];
                int n = 0;
                for (int r = r0; r <= r1; r++) {
                    for (int c = c0; c <= c1; c++) {
                        if (r != row || c != col) {
                            xs[n] = scratch[(size_t) (r * cols + c)].x;
                            ys[n++] = scratch[(size_t) (r * cols + c)].y;
                        }
                    }
                }
                std::nth_element(xs, xs + n / 2, xs + n);
                std::nth_element(ys, ys + n / 2, ys + n);
                v[at].x = xs[n / 2];
                v[at].y = ys[n / 2];
                changed(at);
            }
        }
    }

    void PairMotion::lap(Step done) {
        const double t = clockx::monotonic();
        spent[done] += t - lapStart;
        lapStart = t;
    }

    bool PairMotion::search(int direction, const Plane &a0, const Pyramid &aSmall, const Plane &b0,
                            const Pyramid &bSmall, const Stop *stop) {
        auto stopped = [stop] { return stop != nullptr && stop->load(std::memory_order_relaxed); };
        auto at = [](const std::vector<Vector> &v, int c, int r, const Grid &g) -> const Vector & {
            return v[(size_t) (clampi(r, 0, g.rows - 1) * g.cols + clampi(c, 0, g.cols - 1))];
        };
        // the blocks already done in this level: left, above, above right, above left
        auto neighbours = [&at](const Grid &g, int col, int row, auto add) {
            if (col > 0) {
                add(at(g.v, col - 1, row, g));
            }
            if (row > 0) {
                add(at(g.v, col, row - 1, g));
                add(at(g.v, col + 1, row - 1, g));
                add(at(g.v, col - 1, row - 1, g));
            }
        };

        // 1/16 size: fast movement
        Grid &wide = grid[3];
        const Plane a4 = aSmall.level(4), b4 = bSmall.level(4);
        for (int row = 0; row < wide.rows; row++) {
            for (int col = 0; col < wide.cols; col++) {
                Search<8> s(a4, b4, std::min(col * 8, a4.width - 8), std::min(row * 8, a4.height - 8), 4, Vector());
                s.fresh(0, 0);
                for (int dy = -WIDE_Y; dy <= WIDE_Y; dy++) {
                    for (int dx = -WIDE_X; dx <= WIDE_X; dx++) {
                        if (dx != 0 || dy != 0) {
                            s.fresh(dx, dy);
                        }
                    }
                }
                wide.v[(size_t) (row * wide.cols + col)] = s.best;
            }
        }

        lap(STEP_WIDE);

        // 1/8 size: everything nearby (every position close by, every second one further away, then the neighbours of
        // the best), the fast movement found above, and the best small movement
        Grid &coarse = grid[2];
        const Plane a3 = aSmall.level(3), b3 = bSmall.level(3);
        for (int row = 0; row < coarse.rows; row++) {
            for (int col = 0; col < coarse.cols; col++) {
                const int x = std::min(col * 8, a3.width - 8), y = std::min(row * 8, a3.height - 8);
                Search<8> s(a3, b3, x, y, 4, Vector()), little(a3, b3, x, y, 4, Vector());
                for (int dy = -SMALL; dy <= SMALL; dy++) {
                    for (int dx = -SMALL; dx <= SMALL; dx++) {
                        little.fresh(dx, dy);
                    }
                }
                s.best = little.best;
                s.cost = little.cost;
                s.sad = little.sad;
                for (int dy = -NEAR_Y; dy <= NEAR_Y; dy += 2) {
                    for (int dx = -NEAR_X; dx <= NEAR_X; dx += 2) {
                        if (std::abs(dx) > SMALL || std::abs(dy) > SMALL) {
                            s.fresh(dx, dy);
                        }
                    }
                }
                const int pc = col / 2, pr = row / 2;
                for (const Vector &p: {at(wide.v, pc, pr, wide), at(wide.v, pc + ((col & 1) ? 1 : -1), pr, wide),
                                       at(wide.v, pc, pr + ((row & 1) ? 1 : -1), wide)}) {
                    s.test(p.x * 2, p.y * 2);
                }
                neighbours(coarse, col, row, [&s](const Vector &v) { s.test(v.x, v.y); });
                s.descend(2);
                const size_t i = (size_t) (row * coarse.cols + col);
                coarse.v[i] = s.best;
                coarse.small[i] = little.best;
            }
        }
        if (stopped()) {
            return false;
        }
        // the movement most blocks share (a camera pan)
        Vector pan;
        int panCount = 0;
        for (size_t i = 0; i < coarse.v.size(); i++) {
            int n = 0;
            for (const Vector &o: coarse.v) {
                n += !apart(o, coarse.v[i], 1);
            }
            if (n > panCount) {
                panCount = n;
                pan = coarse.v[i];
            }
        }

        lap(STEP_NEARBY);

        // 1/4 size: a 16x16 window around each 8x8 block
        Grid &middle = grid[1];
        const Plane a2 = aSmall.level(2), b2 = bSmall.level(2);
        for (int row = 0; row < middle.rows; row++) {
            for (int col = 0; col < middle.cols; col++) {
                const int x = clampi(col * 8 - 4, 0, a2.width - 16), y = clampi(row * 8 - 4, 0, a2.height - 16);
                const int pc = col / 2, pr = row / 2;
                const size_t i = (size_t) (row * middle.cols + col);
                const Vector p = at(coarse.v, pc, pr, coarse);
                Search<16> s(a2, b2, x, y, 4, vec(p.x * 2, p.y * 2));
                s.test(p.x * 2, p.y * 2);
                for (const Vector &n: {at(coarse.v, pc - 1, pr, coarse), at(coarse.v, pc + 1, pr, coarse),
                                       at(coarse.v, pc, pr - 1, coarse), at(coarse.v, pc, pr + 1, coarse)}) {
                    s.test(n.x * 2, n.y * 2);
                }
                s.test(0, 0);
                s.test(pan.x * 2, pan.y * 2);
                neighbours(middle, col, row, [&s](const Vector &v) { s.test(v.x, v.y); });
                s.descend(effort.steps);
                middle.v[i] = s.best;
                const Vector q = at(coarse.small, pc, pr, coarse);
                Search<16> little(a2, b2, x, y, 2, vec(q.x * 2, q.y * 2));
                little.test(q.x * 2, q.y * 2);
                little.test(0, 0);
                little.descend(effort.steps + 1);
                middle.small[i] = little.best;
            }
            if (stopped()) {
                return false;
            }
        }

        lap(STEP_QUARTER);

        // 1/2 size: one vector per 16x16 block of the full picture
        Grid &last = grid[0];
        const Plane a1 = aSmall.level(1), b1 = bSmall.level(1);
        auto place = [&](int col, int row, int &x, int &y) {
            x = std::min(col * 8, a1.width - 8);
            y = std::min(row * 8, a1.height - 8);
        };
        for (int row = 0; row < rows; row++) {
            for (int col = 0; col < cols; col++) {
                int x, y;
                place(col, row, x, y);
                const int pc = col / 2, pr = row / 2, sx = (col & 1) ? 1 : -1, sy = (row & 1) ? 1 : -1;
                const Vector p = at(middle.v, pc, pr, middle);
                Search<8> s(a1, b1, x, y, 2, vec(p.x * 2, p.y * 2));
                s.test(p.x * 2, p.y * 2);
                neighbours(last, col, row, [&s](const Vector &v) { s.test(v.x, v.y); });
                for (const Vector &n: {at(middle.v, pc + sx, pr, middle), at(middle.v, pc, pr + sy, middle),
                                       at(middle.v, pc + sx, pr + sy, middle)}) {
                    s.test(n.x * 2, n.y * 2);
                }
                s.test(0, 0);
                s.test(pan.x * 4, pan.y * 4);
                s.descend(effort.steps);
                Vector v = s.best, small = v;
                int sad = s.sad;
                // The small movement: the smaller sizes round it away, so it is compared here, and once more at full
                // size
                const Vector q = at(middle.small, pc, pr, middle);
                if (std::abs(v.x - q.x * 2) + std::abs(v.y - q.y * 2) > 8) {
                    Search<8> little(a1, b1, x, y, 2, vec(q.x * 2, q.y * 2));
                    little.test(q.x * 2, q.y * 2);
                    little.test(0, 0);
                    little.descend(3);
                    small = little.best;
                    if (length(little.best) < length(v) && little.sad <= sad + sad / 2 + 64) {
                        v = little.best;
                        sad = little.sad;
                    }
                }
                const size_t i = (size_t) (row * cols + col);
                last.v[i] = v;
                last.small[i] = small;
                sads[i] = sad;
            }
            if (stopped()) {
                return false;
            }
        }
        lap(STEP_HALF);
        if (effort.reverse) {   // the other way round: from the blocks to the right and below
            for (int row = rows - 1; row >= 0; row--) {
                for (int col = cols - 1; col >= 0; col--) {
                    const size_t i = (size_t) (row * cols + col);
                    if (sads[i] <= 64) {
                        continue;   // (almost) perfect already
                    }
                    int x, y;
                    place(col, row, x, y);
                    Search<8> s(a1, b1, x, y, 0, Vector());
                    auto take = [&](int c, int r) {
                        const Vector v = at(last.v, c, r, last);
                        if (!(v == last.v[i])) {
                            const int d = s.sadOf(v.x, v.y, sads[i]);
                            if (better(v, d, last.v[i], sads[i], 8)) {
                                last.v[i] = v;
                                sads[i] = d;
                            }
                        }
                    };
                    take(col + 1, row);
                    take(col, row + 1);
                    take(col + 1, row + 1);
                    take(col - 1, row + 1);
                }
            }
            if (stopped()) {
                return false;
            }
        }
        removeLonely(last.v, 1, [](size_t) {});
        lap(STEP_REVERSE);

        Field &out = field[direction];
        // full size, one 16x16 block at (x, y), from a vector of the half size: whole pixels, then half ones
        Vector common, main;
        bool shorter = true;
        choose(a0, b0, effort.halfPixel, w, h, cols, rows, last.v.data(), last.small.data(), common, main, shorter);
        auto refine = [&](int x, int y, const Vector &from, Vector &best, int &sad) {
            refineBlock(a0, b0, effort.halfPixel, x, y, from, best, sad);
        };
        // full size, 16x16 blocks: whole pixels, then half ones
        for (int row = 0; row < rows; row++) {
            for (int col = 0; col < cols; col++) {
                const int x = std::min(col * 16, w - 16), y = std::min(row * 16, h - 16);
                const size_t i = (size_t) (row * cols + col);
                Vector best;
                int sad;
                refine(x, y, last.v[i], best, sad);
                // In a pattern the place one repetition away matches as well. At a smaller size it can even match
                // better: when only that movement is a whole number of pixels there. At full size both match. Then
                // the right one is the one the rest of the picture follows, or else the shorter one. But only where
                // its match means something: a plain area (grass, a wall, noise) matches almost anything.
                if (shorter ? length(last.small[i]) * 4 + 16 < length(best)
                            : apart(best, vec(main.x * 4, main.y * 4), 8)) {
                    const int limit = sad + sad / 2 + 256;
                    Vector found;
                    int foundSad = INT_MAX;
                    auto consider = [&](const Vector &from) {
                        Vector v;
                        int s;
                        refine(x, y, from, v, s);
                        if ((!shorter || length(v) < length(best)) && s <= limit && s < foundSad) {
                            found = v;
                            foundSad = s;
                        }
                    };
                    if (shorter) {
                        // its own small movement, also without its part across or down (stripes hide how far they
                        // moved along themselves: it can be wrong by many pixels there), and the shared one
                        const Vector own = last.small[i];
                        consider(own);
                        if (own.x != 0 && own.y != 0) {
                            consider(vec(own.x, 0));
                            consider(vec(0, own.y));
                        }
                        consider(common);
                    } else {
                        consider(main);
                    }
                    if (foundSad != INT_MAX) {
                        // the block's own detail: against itself, two pixels to the right and two pixels down
                        const uint8_t *own = a0.row(y) + x;
                        const int detail = std::max(sadAt<16>(own, a0.stride, a0, 2 * x + 4, 2 * y, INT_MAX),
                                                    sadAt<16>(own, a0.stride, a0, 2 * x, 2 * y + 4, INT_MAX));
                        // (what the whole picture shows needs less)
                        if (foundSad * (shorter ? 2 : 1) <= detail) {
                            best = found;
                            sad = foundSad;
                        }
                    }
                }
                out.v[i] = best;
                out.cost[i] = (uint16_t) std::min(65535, sad / 16);   // 256 pixels: x 16 per pixel
            }
            if (stopped()) {
                return false;
            }
        }
        lap(STEP_REFINE);
        return true;
    }

    // The backward vector of a block of the later picture: the reversed vector of the best matching block that moved
    // there. Where none did (something came into view), the median of those around it.
    void PairMotion::reverseForward() {
        const Field &forward = field[0];
        Field &back = field[1];
        constexpr uint16_t NOTHING = 65535;
        std::fill(back.cost.begin(), back.cost.end(), NOTHING);
        for (int row = 0; row < rows; row++) {
            for (int col = 0; col < cols; col++) {
                const size_t i = (size_t) (row * cols + col);
                const Vector v = forward.v[i];
                const int c = (col * 32 + 16 + v.x) >> 5, r = (row * 32 + 16 + v.y) >> 5;   // half pixels
                if (c < 0 || r < 0 || c >= cols || r >= rows) {
                    continue;
                }
                const size_t at = (size_t) (r * cols + c);
                if (back.cost[at] == NOTHING || forward.cost[i] < back.cost[at]) {
                    back.v[at] = vec(-v.x, -v.y);
                    back.cost[at] = std::min<uint16_t>(forward.cost[i], NOTHING - 1);
                }
            }
        }
        const size_t covered = back.cost.size()
                               - (size_t) std::count(back.cost.begin(), back.cost.end(), NOTHING);
        coveredShare = (double) covered / (double) back.cost.size();
        for (int row = 0; row < rows; row++) {
            for (int col = 0; col < cols; col++) {
                const size_t at = (size_t) (row * cols + col);
                if (back.cost[at] != NOTHING) {
                    continue;
                }
                int16_t xs[8], ys[8];
                int n = 0;
                for (int r = std::max(0, row - 1); r <= std::min(rows - 1, row + 1); r++) {
                    for (int c = std::max(0, col - 1); c <= std::min(cols - 1, col + 1); c++) {
                        const size_t o = (size_t) (r * cols + c);
                        if (o != at && back.cost[o] != NOTHING) {
                            xs[n] = back.v[o].x;
                            ys[n++] = back.v[o].y;
                        }
                    }
                }
                Vector v;
                if (n > 0) {
                    std::nth_element(xs, xs + n / 2, xs + n);
                    std::nth_element(ys, ys + n / 2, ys + n);
                    v = vec(xs[n / 2], ys[n / 2]);
                }
                back.v[at] = v;   // (its cost stays NOTHING: only real matches fill gaps)
            }
        }
    }

    namespace {
        // MotionMaker::Job::choose for analyse(): the planes of the two pictures and the sizes
        struct Choice {
            const Plane *luma[2];
            bool halfPixel;
            int w, h, cols, rows;
        };

        void chooseFor(const void *context, int direction, const Vector *last, const Vector *small, Vector &common,
                       Vector &main, bool &shorter) {
            const Choice &c = *static_cast<const Choice *>(context);
            PairMotion::choose(*c.luma[direction & 1], *c.luma[1 - (direction & 1)], c.halfPixel, c.w, c.h, c.cols,
                               c.rows, last, small, common, main, shorter);
        }
    }

    template<typename Here>
    int PairMotion::searchElsewhere(const Image &from, const Image &to, MotionMaker &maker, const Stop *stop,
                                    Here here) {
        const int directions = effort.backward ? 2 : 1;
        const size_t blocks = (size_t) cols * (size_t) rows;
        try {
            for (int d = 0; d < directions; d++) {
                other[d].v.resize(blocks);
                other[d].cost.resize(blocks);
            }
        } catch (const std::bad_alloc &) {
            return 0;
        }
        MotionMaker::Job job(from, to);
        job.effort = effort;
        job.cols = cols;
        job.rows = rows;
        for (int d = 0; d < directions; d++) {
            job.vectors[d] = other[d].v.data();
            job.costs[d] = other[d].cost.data();
        }
        const Choice choice{{&from.p[0], &to.p[0]}, effort.halfPixel, w, h, cols, rows};
        job.choose = chooseFor;
        job.context = &choice;
        int token = -1;
        const MotionMaker::Found found = maker.estimate(job, stop, token);
        waited += job.waited;
        if (found == MotionMaker::Found::No) {
            lapStart = clockx::monotonic();   // the time it tried is no step of the processor's own search
            return 0;
        }
        if (found == MotionMaker::Found::Yes) {
            for (int d = 0; d < directions; d++) {
                field[d].v.swap(other[d].v);
                field[d].cost.swap(other[d].cost);
            }
            for (int i = 0; i < STEPS; i++) {
                spent[i] += job.stepSeconds[i];
            }
            lapStart = clockx::monotonic();
            estimatedElsewhere = true;
            return 1;
        }
        // to be checked: the processor's own search, then every vector and cost of both
        lapStart = clockx::monotonic();
        const bool searched = here();
        std::string difference;
        for (int d = 0; searched && d < directions && difference.empty(); d++) {
            for (size_t i = 0; i < blocks; i++) {
                const Vector a = field[d].v[i], b = other[d].v[i];
                if (!(a == b) || field[d].cost[i] != other[d].cost[i]) {
                    char text[160];
                    snprintf(text, sizeof(text), "direction %d, block %d x %d: vector %d, %d cost %u, not %d, %d cost %u",
                             d, (int) (i % (size_t) cols), (int) (i / (size_t) cols), b.x, b.y,
                             (unsigned) other[d].cost[i], a.x, a.y, (unsigned) field[d].cost[i]);
                    difference = text;
                    break;
                }
            }
        }
        maker.checked(job, token, searched && difference.empty(), difference);
        return searched ? 1 : -1;
    }

    bool PairMotion::analyse(const Image &from, const Pyramid &fromSmall, const Image &to, const Pyramid &toSmall,
                             const Effort &e, const Stop *stop, MotionMaker *maker) {
        scene = false;
        stationaryKnown = false;
        uncertainShare = coveredShare = 1;
        if (w == 0 || !from.valid() || !to.valid() || from.width() != w || from.height() != h || to.width() != w
            || to.height() != h || fromSmall.level(1).width != w / 2 || fromSmall.level(1).height != h / 2
            || toSmall.level(1).width != w / 2 || toSmall.level(1).height != h / 2) {
            return false;
        }
        effort = e;
        std::fill(std::begin(spent), std::end(spent), 0.0);
        waited = 0;
        estimatedElsewhere = false;
        lapStart = clockx::monotonic();
        auto here = [&] {
            return search(0, from.p[0], fromSmall, to.p[0], toSmall, stop)
                   && (!effort.backward || search(1, to.p[0], toSmall, from.p[0], fromSmall, stop));
        };
        int elsewhere = maker != nullptr ? searchElsewhere(from, to, *maker, stop, here) : 0;
        if (elsewhere < 0 || (elsewhere == 0 && !here())) {
            return false;
        }
        if (!effort.backward) {
            reverseForward();
        }
        // Is it one scene? Only vectors that were searched for count: the reversed ones keep the best of several
        // matches, which would hide a cut.
        uint64_t sum = 0;
        size_t n = 0;
        for (int d = 0; d < (effort.backward ? 2 : 1); d++) {
            for (uint16_t c: field[d].cost) {
                sum += c;
                n++;
            }
        }
        meanResidual = (double) sum / 16.0 / (double) n;
        const Unmatched first = unmatched(from.p[0], field[0].cost, detail[0]);
        Unmatched second = first;
        bool other;
        if (!effort.backward) {
            detail[1].clear();
            other = first.detailed >= ENOUGH_DETAIL && first.share >= OTHER_SCENE;
        } else {
            second = unmatched(to.p[0], field[1].cost, detail[1]);
            if (first.detailed >= ENOUGH_DETAIL && second.detailed >= ENOUGH_DETAIL) {
                other = std::min(first.share, second.share) >= OTHER_SCENE;
            } else {   // only one of them can say something
                other = (first.detailed >= ENOUGH_DETAIL && first.share >= OTHER_SCENE_ONE)
                        || (second.detailed >= ENOUGH_DETAIL && second.share >= OTHER_SCENE_ONE);
            }
        }
        // NG18-FIX4: does the light of the whole picture change? First along the vector most blocks agree on (cheap,
        // nearly every pair stops here), then along the camera's movement found from structure alone.
        lightPair = strongLight = false;
        camera = vec(0, 0);
        lightShare = 0;
        {
            const Vector agreed = roughlyAgreed(field[0].v);
            agreedCamera = effort.broadcast ? agreedVector(field[0].v, agreed, 16) : vec(0, 0);   // NG18-FIX5
            const double first = lightShareAlong(fromSmall.level(4), toSmall.level(4), agreed);
            if (first >= LIGHT_PAIR / 2) {
                int cx = 0, cy = 0;
                double matched = 0;
                cameraOf(fromSmall, toSmall, cx, cy, matched);
                camera = agreedVector(field[0].v, vec(cx * 16, cy * 16), 16);   // exact, within 8 pixels of it
                lightShare = lightShareAlong(fromSmall.level(4), toSmall.level(4), camera);
                if (lightShare >= LIGHT_PAIR) {
                    // a flash changes the structure too (matched 0.10 to 0.55): strong light counts without it
                    strongLight = offsetShare(from.p[0], to.p[0], camera) >= STRONG_LIGHT;
                    lightPair = strongLight || matched >= CAMERA_MATCHED;
                    lightFar = matched >= SINGLE_CAMERA ? 2 : LIGHT_FAR;
                    strongLight = strongLight && lightPair;
                }
            }
        }
        scene = !other && meanResidual <= CUT_RESIDUAL && (effort.backward || coveredShare >= MIN_COVERED);
        keptScene = false;
        if (!scene && ng17Rules() && meanResidual <= SCENE_RESIDUAL && std::min(first.detailed, second.detailed) >= SCENE_DETAIL
            && (effort.backward || coveredShare >= MIN_COVERED)
            && !(stop != nullptr && stop->load(std::memory_order_relaxed))
            && !(fix2LightGuard()
                 && std::fabs(meanOf(fromSmall.level(4)) - meanOf(toSmall.level(4))) >= KEEP_LIGHT)) {
            double detailedFrom = 0, detailedTo = 0;
            const double found = std::max(foundNearby(fromSmall.level(4), toSmall.level(4), COARSE_RANGE, detailedFrom),
                                          foundNearby(toSmall.level(4), fromSmall.level(4), COARSE_RANGE, detailedTo));
            keptScene = scene = found >= COARSE_FOUND && std::min(detailedFrom, detailedTo) >= COARSE_DETAILED;
        }
        return scene;
    }

    PairMotion::Unmatched PairMotion::unmatched(const Plane &luma, const std::vector<uint16_t> &cost,
                                                std::vector<uint16_t> &details) const {
        size_t blocks = 0, detailed = 0, bad = 0;
        details.assign((size_t) (rows * cols), 0);   // a part block at the edge: plain
        for (int row = 0; row * 16 + 16 <= h; row++) {   // whole blocks only
            for (int col = 0; col * 16 + 16 <= w; col++) {
                blocks++;
                const int detail = deviation16(luma.row(row * 16) + col * 16, luma.stride);
                details[(size_t) (row * cols + col)] = (uint16_t) std::min(detail, 65535);
                if (detail < DETAILED) {
                    continue;
                }
                detailed++;
                // cost: 1/16 of the block's summed difference; unmatched = more than 0.7 of its detail
                bad += (int) cost[(size_t) (row * cols + col)] * 160 > detail * 7;
            }
        }
        Unmatched u;
        if (blocks > 0 && detailed > 0) {
            u.detailed = (double) detailed / (double) blocks;
            u.share = (double) bad / (double) detailed;
        }
        return u;
    }

    int PairMotion::detailAt(int d, int hx, int hy) const {
        const std::vector<uint16_t> &m = detail[d];
        if (m.empty()) {
            return 0;
        }
        // the block holding the centre of the area
        const int c = clampi(((hx + 1) / 2 + 8) / 16, 0, cols - 1), r = clampi(((hy + 1) / 2 + 8) / 16, 0, rows - 1);
        return m[(size_t) (r * cols + c)];
    }

    Vector PairMotion::vectorAt(int x, int y) const {
        return field[0].v[(size_t) (clampi(y / 16, 0, rows - 1) * cols + clampi(x / 16, 0, cols - 1))];
    }

    void PairMotion::findPaths(int p256) {
        std::fill(pathCount.begin(), pathCount.end(), (uint8_t) 0);
        for (int d = 0; d < 2; d++) {
            const int share = d == 0 ? p256 : 256 - p256;
            for (int row = 0; row < rows; row++) {
                for (int col = 0; col < cols; col++) {
                    Vector v = field[d].v[(size_t) (row * cols + col)];
                    // half pixels: 16x16 blocks are 32 wide
                    const int x = col * 32 + ((v.x * share) >> 8), y = row * 32 + ((v.y * share) >> 8);
                    if (d == 1) {
                        v = vec(-v.x, -v.y);
                    }
                    const int c1 = std::min(cols - 1, (x + 31) >> 5), r1 = std::min(rows - 1, (y + 31) >> 5);
                    for (int r = std::max(0, y >> 5); r <= r1; r++) {
                        for (int c = std::max(0, x >> 5); c <= c1; c++) {
                            const size_t at = (size_t) (r * cols + c);
                            Vector *list = &paths[at * PATHS];
                            const int n = pathCount[at];
                            int i = 0;
                            while (i < n && apart(list[i], v, 1)) {
                                i++;
                            }
                            if (i == n && n < PATHS) {
                                list[n] = v;
                                pathCount[at]++;
                            }
                        }
                    }
                }
            }
        }
    }

    // NG18-FIX5: a small object or a line of its own movement (a ball, a pitch marking) beside a plain moving
    // background. Along the background's vector the two samples land on plain grass on both sides of the ball and agree
    // about as well as along the ball's own vector, so a block took the background's and the ball was drawn in pieces
    // (half its blocks) or faded. Where another candidate lands on detail in both pictures (SMALL_MAP, SMALL_MAP_RATIO
    // times the chosen vector's 16x16 areas), matches that detail (SMALL_DETAIL, SMALL_RATIO times the chosen one's)
    // and differs at most half as much again, it is taken. The 16x16 maps rule out almost every block at once (about
    // 1 in 250 is looked at more closely).
    Vector PairMotion::smallObject(const Plane &a0, const Plane &b0, int x, int y, int p256, const Vector *candidates,
                                   int n, const Vector &chosen, int &difference) const {
        auto mapOf = [&](const Vector &cv) {
            const Place p(x, y, cv, p256);
            return std::min(detailAt(0, p.ax, p.ay), detailAt(1, p.bx, p.by));
        };
        Vector v = chosen;
        int vMap = -1, vDetail = -1, bestDetail = 0;
        const int chosenDifference = difference;
        for (int i = 0; i < n; i++) {
            const Vector &u = candidates[i];
            if (!apart(u, chosen, 4)) {
                continue;
            }
            const int map = mapOf(u);
            if (map < SMALL_MAP) {
                continue;
            }
            if (vMap < 0) {
                vMap = mapOf(chosen);
            }
            if (map < SMALL_MAP_RATIO * vMap) {
                continue;
            }
            const int sad = along<8>(a0, b0, x, y, u, p256, INT_MAX);
            if (2 * sad > 3 * chosenDifference + 256) {
                continue;
            }
            const int d = matchedDetail8(a0, b0, x, y, u, p256);
            if (vDetail < 0 && d >= SMALL_DETAIL) {
                vDetail = matchedDetail8(a0, b0, x, y, chosen, p256);
            }
            if (d >= SMALL_DETAIL && d >= SMALL_RATIO * vDetail + 1 && d > bestDetail) {
                bestDetail = d;
                v = u;
                difference = sad;
            }
        }
        return v;
    }

    bool PairMotion::render(const Image &from, const Image &to, double phase, const Image &out, const Stop *stop,
                            PictureMaker *maker) {
        uncertainShare = 1;
        elsewhere = false;
        if (!scene || !from.valid() || !to.valid() || !out.valid() || from.width() != w || from.height() != h
            || to.width() != w || to.height() != h || out.width() != w || out.height() != h
            || !(phase > 0.0 && phase < 1.0)) {
            return false;
        }
        auto stopped = [stop] { return stop != nullptr && stop->load(std::memory_order_relaxed); };
        const int p256 = clampi((int) std::lround(phase * 256), 1, 255);
        const Plane a0 = from.p[0], b0 = to.p[0];

        // one vector per 16x16 output block: the best of those whose path crosses it
        lapStart = clockx::monotonic();
        findPaths(p256);
        for (int row = 0; row < rows; row++) {
            for (int col = 0; col < cols; col++) {
                const size_t at = (size_t) (row * cols + col);
                Candidates c;
                for (int i = 0; i < pathCount[at]; i++) {
                    c.add(paths[at * PATHS + (size_t) i]);
                }
                if (c.n == 0) {   // nothing passes here (uncovered background): what is around
                    for (int dy = -1; dy <= 1; dy++) {
                        for (int dx = -1; dx <= 1; dx++) {
                            const size_t n = (size_t) (clampi(row + dy, 0, rows - 1) * cols
                                                       + clampi(col + dx, 0, cols - 1));
                            c.add(field[0].v[n]);
                            c.add(vec(-field[1].v[n].x, -field[1].v[n].y));
                        }
                    }
                }
                Vector v = c.v[0];
                if (c.n > 1) {
                    const int x = std::min(col * 16, w - 16), y = std::min(row * 16, h - 16);
                    int best = INT_MAX;
                    for (int i = 0; i < c.n; i++) {
                        const int s = along<16>(a0, b0, x, y, c.v[i], p256, best);
                        if (s < best) {
                            best = s;
                            v = c.v[i];
                        }
                    }
                    // a thin line over a plain background (LINE_RATIO)
                    auto detailOf = [&](const Vector &cv) {
                        const Place p(x, y, cv, p256);
                        return std::min(detailAt(0, p.ax, p.ay), detailAt(1, p.bx, p.by));
                    };
                    const int plainDetail = detailOf(v);
                    if (plainDetail < DETAILED) {
                        const Vector plain = v;
                        int bestLine = INT_MAX;
                        for (int i = 0; i < c.n; i++) {
                            const int d = c.v[i] == plain ? 0 : detailOf(c.v[i]);
                            if (d < DETAILED || d <= LINE_RATIO * plainDetail) {
                                continue;
                            }
                            // NG22: in a light pair the candidate's match is its shape's (its brightness offset removed),
                            // as the light rule below judges it: moving coloured light over an object (the console's
                            // capture-neon) left the object's own vector a large plain difference, and a vector from
                            // plain to plain far away drew the object away
                            int offset = 0;
                            const int s = lightPair ? alongShape<16>(a0, b0, x, y, c.v[i], p256, offset)
                                                    : along<16>(a0, b0, x, y, c.v[i], p256, std::min(bestLine, d / LINE_MATCH));
                            if (LINE_MATCH * s < d && s < bestLine) {
                                bestLine = s;
                                v = c.v[i];
                            }
                        }
                    }
                }
                if (lightPair && apart(v, camera, lightFar - 1)) {   // NG18-FIX4
                    const int x = std::min(col * 16, w - 16), y = std::min(row * 16, h - 16);
                    int offset;
                    const int camera16 = alongShape<16>(a0, b0, x, y, camera, p256, offset);
                    const int own16 = alongShape<16>(a0, b0, x, y, v, p256, offset);
                    if (4 * own16 >= 3 * camera16 - 256 || (strongLight && apart(v, camera, STRONG_FAR))) {
                        v = camera;
                    }
                }
                if (effort.broadcast && !lightPair && apart(v, agreedCamera, FAR_CAMERA)) {   // NG18-FIX5
                    const int x = std::min(col * 16, w - 16), y = std::min(row * 16, h - 16);
                    Candidates near = c;
                    if (col > 0) {
                        near.add(chosen[at - 1]);
                    }
                    if (row > 0) {
                        near.add(chosen[at - (size_t) cols]);
                        if (col > 0) {
                            near.add(chosen[at - (size_t) cols - 1]);
                        }
                        if (col + 1 < cols) {
                            near.add(chosen[at - (size_t) cols + 1]);
                        }
                    }
                    Vector nearest = agreedCamera;
                    int nearSad = along<16>(a0, b0, x, y, agreedCamera, p256, INT_MAX);
                    for (int i = 0; i < near.n; i++) {
                        if (apart(near.v[i], agreedCamera, NEAR_CAMERA)) {
                            continue;
                        }
                        const int s = along<16>(a0, b0, x, y, near.v[i], p256, nearSad);
                        if (s < nearSad) {
                            nearSad = s;
                            nearest = near.v[i];
                        }
                    }
                    int offset;
                    const int near16 = alongShape<16>(a0, b0, x, y, nearest, p256, offset);
                    const int own16 = alongShape<16>(a0, b0, x, y, v, p256, offset);
                    auto mapOf = [&](const Vector &cv) {
                        const Place p(x, y, cv, p256);
                        return std::min(detailAt(0, p.ax, p.ay), detailAt(1, p.bx, p.by));
                    };
                    const bool object = mapOf(v) >= std::max(SMALL_MAP, SMALL_MAP_RATIO * mapOf(nearest));
                    if (!object && 4 * own16 >= 3 * near16 - 256) {
                        v = nearest;
                    }
                }
                chosen[at] = v;
            }
            if (stopped()) {
                return false;
            }
        }
        removeLonely(chosen, 4, [](size_t) {});

        lap(STEP_VECTORS);

        // 8x8 blocks: which vector, and how well the pictures agree along it
        const int fc = cols * 2, fr = rows * 2;
        drawnStill.assign(stationary.size(), 0);
        const bool robustTrust = ng17Rules();
        long bad = 0;
        for (int row = 0; row < fr; row++) {
            for (int col = 0; col < fc; col++) {
                const int x = col * 8, y = row * 8, bc = col / 2, br = row / 2;
                const size_t at = (size_t) (row * fc + col);
                auto around = [&](int c, int r) -> const Vector & {
                    return chosen[(size_t) (clampi(r, 0, rows - 1) * cols + clampi(c, 0, cols - 1))];
                };
                Vector v = around(bc, br);
                if (effort.broadcast) {
                    if (!stationaryKnown) {
                        stationary[at] = sameTile<8>(a0, b0, x, y, 6)
                                         && sameTile<4>(from.p[1], to.p[1], x / 2, y / 2, 8)
                                         && sameTile<4>(from.p[2], to.p[2], x / 2, y / 2, 8);
                    }
                    bool still = stationary[at] != 0;
                    if (still && apart(v, vec(0, 0), 2)) {   // NG18-FIX5: does a line or a ball pass over it?
                        const Place p(x, y, v, p256);
                        if (std::max(detailAt(0, p.ax, p.ay), detailAt(1, p.bx, p.by)) >= PASS_MAP) {
                            const int moving = matchedDetail8(a0, b0, x, y, v, p256);
                            still = !(moving >= SMALL_DETAIL
                                      && moving >= SMALL_RATIO * matchedDetail8(a0, b0, x, y, vec(0, 0), p256) + 1
                                      && stillAgrees8(a0, x, y, v, p256) >= PASS_AGREE);
                        }
                    }
                    drawnStill[at] = still;
                    if (still) {
                        fine[at] = {};
                        trust[at] = 16;
                        continue;
                    }
                }
                int difference = INT_MAX;
                if (effort.fine) {
                    const int sx = (col & 1) ? 1 : -1, sy = (row & 1) ? 1 : -1;
                    Candidates c;
                    c.add(v);
                    c.add(around(bc + sx, br));
                    c.add(around(bc, br + sy));
                    c.add(around(bc + sx, br + sy));
                    if (c.n > 1) {
                        int best = INT_MAX;
                        for (int i = 0; i < c.n; i++) {
                            const int penalty = i == 0 ? 0 : 64;
                            const int sad = along<8>(a0, b0, x, y, c.v[i], p256, best - penalty);
                            if (sad + penalty < best) {
                                // SAD only stops early for a losing candidate.
                                best = sad + penalty;
                                difference = sad;
                                v = c.v[i];
                            }
                        }
                        bool distinct = false;
                        for (int i = 0; i < c.n; i++) {
                            distinct = distinct || apart(c.v[i], v, 4);
                        }
                        if (distinct) {
                            v = smallObject(a0, b0, x, y, p256, c.v, c.n, v, difference);   // NG18-FIX5
                        }
                    }
                }
                fine[at] = v;
                if (difference == INT_MAX) {
                    difference = along<8>(a0, b0, x, y, v, p256, INT_MAX);
                }
                int mean = difference / 64;
                // The exact match can only lower this residual. At or below
                // TRUST_FULL, the resulting weight is already saturated.
                // NG17: a block that moves right but changes brightness, or carries a few pixels no vector follows
                // (rain, splashes, sparks), is trusted by its robust difference. It is drawn moved; its odd pixels
                // come from the nearer picture (mixed()), where it used to fade in place (a double picture) or, with
                // half of the picture so, the whole picture was a repeat.
                if (effort.halfPixel && mean > TRUST_FULL) {
                    int robust = 0;
                    mean = std::min(mean, along8Exact(a0, b0, x, y, v, p256, robust, strongLight) / 64);
                    mean = robustTrust ? std::min(mean, robust / 64) : mean;
                }
                trust[at] = (uint8_t) clampi((TRUST_NONE - mean) * 16 / (TRUST_NONE - TRUST_FULL), 0, 16);
                bad += trust[at] < 8;
            }
            if ((row & 7) == 7 && stopped()) {
                return false;
            }
        }
        stationaryKnown = effort.broadcast;
        uncertainShare = (double) bad / (double) (fc * fr);
        if (uncertainShare > MAX_UNCERTAIN) {
            return false;
        }

        lap(STEP_BLOCKS);

        smoothTrust();
        if (effort.broadcast) {
            for (size_t i = 0; i < drawnStill.size(); ++i) {
                if (drawnStill[i]) smooth[i] = 16;
            }
        }

        // the picture itself
        Painter paint{from, to, out, fine.data(), smooth.data(), drawnStill.data(), fc, fr, p256, effort, phase <= 0.5,
                      clampi((int) std::lround((phase <= 0.5 ? phase : 1 - phase) * 16), 0, 8),
                      clampi((int) std::lround(phase * 16), 0, 16)};
        const PaintJob job{from, to, out, fine.data(), smooth.data(), drawnStill.data(), fc, fr, p256, paint.farWeight,
                           paint.toWeight, paint.nearIsFrom, effort.overlap, effort.broadcast, effort.halfPixel,
                           &waited};
        int token = -1;
        const PictureMaker::Made made = maker ? maker->paint(job, stop, token) : PictureMaker::Made::No;
        bool complete = made == PictureMaker::Made::Yes;
        elsewhere = complete;
        if (!complete && !stopped()) {
            // bands of 16-pixel rows: every tile writes only the band's pixels and reads only the sources and vectors
            auto band = [&](int first, int end) {
                for (int row = first; row < end; row += 4) {
                    paint.rows(row * 16, std::min(end, row + 4) * 16);
                    if (stopped()) {
                        return;
                    }
                }
            };
            const int parts = split && rows >= 2 * SPLIT_BANDS ? SPLIT_BANDS : 1;
            if (parts > 1) {
                split(parts, [&](int i) { band(rows * i / parts, rows * (i + 1) / parts); });
            } else {
                band(0, rows);
            }
            complete = !stopped();
        }
        if (made == PictureMaker::Made::Check) {
            maker->checked(job, token, complete);
        }
        lap(STEP_PICTURE);
        return complete;
    }
}
