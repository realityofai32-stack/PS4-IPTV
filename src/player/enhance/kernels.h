// The inner loops of the motion search and of the pictures it makes. SSE2 only (every x86-64 processor has it): the
// PC tests run exactly this code. The PS4 build lets the compiler use the AVX form of the same 128-bit instructions
// (fewer copies between registers; its processor starts two instructions a cycle).
//
// Positions with a "2" in their name are in half pixels.

#ifndef PS4IPTV_PLAYER_ENHANCE_KERNELS_H
#define PS4IPTV_PLAYER_ENHANCE_KERNELS_H

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <emmintrin.h>

#include "image.h"

namespace enhance {
    namespace kernel {

        inline int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

        inline __m128i load16(const uint8_t *p) { return _mm_loadu_si128(reinterpret_cast<const __m128i *>(p)); }

        inline __m128i load8(const uint8_t *p) { return _mm_loadl_epi64(reinterpret_cast<const __m128i *>(p)); }

        template<int N>
        inline __m128i loadPixels(const uint8_t *p) {
            static_assert(N == 4 || N == 8 || N == 16);
            if constexpr (N == 4) {
                int32_t word;
                memcpy(&word, p, sizeof(word));
                return _mm_cvtsi32_si128(word);
            } else if constexpr (N == 8) {
                return load8(p);
            } else {
                return load16(p);
            }
        }

        template<int N>
        inline void storePixels(uint8_t *p, __m128i v) {
            static_assert(N == 4 || N == 8 || N == 16);
            if constexpr (N == 4) {
                const int32_t word = _mm_cvtsi128_si32(v);
                memcpy(p, &word, sizeof(word));
            } else if constexpr (N == 8) {
                _mm_storel_epi64(reinterpret_cast<__m128i *>(p), v);
            } else {
                _mm_storeu_si128(reinterpret_cast<__m128i *>(p), v);
            }
        }

        // 8 pixels of a, then 8 of b
        inline __m128i pair8(const uint8_t *a, const uint8_t *b) {
            return _mm_castpd_si128(_mm_loadh_pd(_mm_castsi128_pd(load8(a)), reinterpret_cast<const double *>(b)));
        }

        inline int total(__m128i sad) { return _mm_cvtsi128_si32(_mm_add_epi64(sad, _mm_srli_si128(sad, 8))); }

        // Every pixel agrees within the tolerance. A few large changes in a tile
        // can be a ball or a changing digit even when the mean difference is low.
        template<int N>
        inline bool sameTile(const Plane &a, const Plane &b, int x, int y, int tolerance) {
            if (x + N > a.width || y + N > a.height) return false;
            __m128i difference = _mm_setzero_si128();
            for (int row = 0; row < N; ++row) {
                const __m128i from = loadPixels<N>(a.row(y + row) + x), to = loadPixels<N>(b.row(y + row) + x);
                difference = _mm_max_epu8(difference, _mm_or_si128(_mm_subs_epu8(from, to), _mm_subs_epu8(to, from)));
            }
            return _mm_movemask_epi8(_mm_cmpeq_epi8(_mm_subs_epu8(difference, _mm_set1_epi8((char)tolerance)),
                                                   _mm_setzero_si128())) == 0xffff;
        }

        // How much detail 16x16 pixels have: the sum of their differences from their own average
        inline int deviation16(const uint8_t *p, ptrdiff_t stride) {
            const __m128i zero = _mm_setzero_si128();
            __m128i sum = zero, off = zero;
            for (int i = 0; i < 16; i++) {
                sum = _mm_add_epi64(sum, _mm_sad_epu8(load16(p + i * stride), zero));
            }
            const __m128i average = _mm_set1_epi8((char) ((total(sum) + 128) / 256));
            for (int i = 0; i < 16; i++) {
                off = _mm_add_epi64(off, _mm_sad_epu8(load16(p + i * stride), average));
            }
            return total(off);
        }

        // Sums of absolute differences. They may stop early with a part of the sum once it reaches `limit`
        // (the caller rejects it then).
        inline int sad8(const uint8_t *a, ptrdiff_t sa, const uint8_t *b, ptrdiff_t sb, int limit) {
            __m128i s = _mm_add_epi64(_mm_sad_epu8(pair8(a, a + sa), pair8(b, b + sb)),
                                      _mm_sad_epu8(pair8(a + 2 * sa, a + 3 * sa), pair8(b + 2 * sb, b + 3 * sb)));
            int sum = total(s);
            if (sum >= limit) {
                return sum;
            }
            a += 4 * sa;
            b += 4 * sb;
            s = _mm_add_epi64(_mm_sad_epu8(pair8(a, a + sa), pair8(b, b + sb)),
                              _mm_sad_epu8(pair8(a + 2 * sa, a + 3 * sa), pair8(b + 2 * sb, b + 3 * sb)));
            return sum + total(s);
        }

        inline int sad16(const uint8_t *a, ptrdiff_t sa, const uint8_t *b, ptrdiff_t sb, int limit) {
            int sum = 0;
            for (int part = 0; part < 2; part++) {
                __m128i s = _mm_sad_epu8(load16(a), load16(b));
                for (int i = 1; i < 8; i++) {
                    s = _mm_add_epi64(s, _mm_sad_epu8(load16(a + i * sa), load16(b + i * sb)));
                }
                sum += total(s);
                if (sum >= limit) {
                    return sum;
                }
                a += 8 * sa;
                b += 8 * sb;
            }
            return sum;
        }

        template<int N>
        inline int sad(const uint8_t *a, ptrdiff_t sa, const uint8_t *b, ptrdiff_t sb, int limit) {
            return N == 8 ? sad8(a, sa, b, sb, limit) : sad16(a, sa, b, sb, limit);
        }

        // w x h pixels at (x, y); pixels outside the plane repeat its edge (copied to tmp only then, 32 bytes a row)
        inline const uint8_t *area(const Plane &p, int x, int y, int w, int h, uint8_t *tmp, ptrdiff_t &stride) {
            if (x >= 0 && y >= 0 && x + w <= p.width && y + h <= p.height) {
                stride = p.stride;
                return p.row(y) + x;
            }
            for (int j = 0; j < h; j++) {
                const uint8_t *row = p.row(clampi(y + j, 0, p.height - 1));
                for (int i = 0; i < w; i++) {
                    tmp[j * 32 + i] = row[clampi(x + i, 0, p.width - 1)];
                }
            }
            stride = 32;
            return tmp;
        }

        constexpr int AREA_BYTES = 32 * 20;   // for area(): up to 20 rows

        // N pixels (4, 8 or 16) of `rows` rows at the half pixel position (x2, y2), 16 bytes a row. Whole positions are
        // copied, the others are the rounded average of their 2 or 4 neighbours.
        template<int N>
        inline void fetch(const Plane &p, int x2, int y2, int rows, uint8_t *dst) {
            alignas(16) uint8_t tmp[AREA_BYTES];
            const int hx = x2 & 1, hy = y2 & 1;
            ptrdiff_t ss;
            const uint8_t *s = area(p, x2 >> 1, y2 >> 1, N + hx, rows + hy, tmp, ss);
            constexpr auto load = loadPixels<N>;
            constexpr auto store = storePixels<N>;
            if (!hx && !hy) {
                for (int j = 0; j < rows; j++) {
                    store(dst + 16 * j, load(s + j * ss));
                }
            } else if (!hy) {
                for (int j = 0; j < rows; j++) {
                    store(dst + 16 * j, _mm_avg_epu8(load(s + j * ss), load(s + j * ss + 1)));
                }
            } else if (!hx) {
                __m128i above = load(s);
                for (int j = 0; j < rows; j++) {
                    __m128i below = load(s + (j + 1) * ss);
                    store(dst + 16 * j, _mm_avg_epu8(above, below));
                    above = below;
                }
            } else {
                // (a + b + c + d + 2) / 4, exactly: the average of two averages is 1 too high for some sums
                const __m128i one = _mm_set1_epi8(1);
                __m128i l = load(s), r = load(s + 1);
                __m128i above = _mm_avg_epu8(l, r), aboveOdd = _mm_xor_si128(l, r);
                for (int j = 0; j < rows; j++) {
                    l = load(s + (j + 1) * ss);
                    r = load(s + (j + 1) * ss + 1);
                    __m128i below = _mm_avg_epu8(l, r), belowOdd = _mm_xor_si128(l, r);
                    __m128i fix = _mm_and_si128(_mm_and_si128(_mm_or_si128(aboveOdd, belowOdd), _mm_xor_si128(above, below)), one);
                    store(dst + 16 * j, _mm_sub_epi8(_mm_avg_epu8(above, below), fix));
                    above = below;
                    aboveOdd = belowOdd;
                }
            }
        }

        // Between the pixels b and c (a, b, c, d in a row): (9 (b + c) - (a + d)) / 16, rounded the same way for both
        // sides: x + (x - y) / 8 with the averages x of b and c and y of a and d. Averaging b and c alone keeps only
        // about three quarters of the fine detail of real pictures; this keeps much more.
        inline __m128i between(__m128i a, __m128i b, __m128i c, __m128i d) {
            const __m128i zero = _mm_setzero_si128(), four = _mm_set1_epi16(4);
            const __m128i x = _mm_avg_epu8(b, c), y = _mm_avg_epu8(a, d);
            auto half = [&](__m128i x16, __m128i y16) {
                return _mm_add_epi16(x16, _mm_srai_epi16(_mm_add_epi16(_mm_sub_epi16(x16, y16), four), 3));
            };
            return _mm_packus_epi16(half(_mm_unpacklo_epi8(x, zero), _mm_unpacklo_epi8(y, zero)),
                                    half(_mm_unpackhi_epi8(x, zero), _mm_unpackhi_epi8(y, zero)));
        }

        // fetch() with between() instead of plain averages, for the pictures that are shown
        template<int N>
        inline void fetchSharp(const Plane &p, int x2, int y2, int rows, uint8_t *dst) {
            const int hx = x2 & 1, hy = y2 & 1;
            if (!hx && !hy) {
                fetch<N>(p, x2, y2, rows, dst);
                return;
            }
            alignas(16) uint8_t tmp[AREA_BYTES];
            ptrdiff_t ss;
            const uint8_t *s = area(p, (x2 >> 1) - hx, (y2 >> 1) - hy, N + 3 * hx, rows + 3 * hy, tmp, ss);
            constexpr auto load = loadPixels<N>;
            constexpr auto store = storePixels<N>;
            auto horizontal = [&](const uint8_t *row) {
                return between(load(row), load(row + 1), load(row + 2), load(row + 3));
            };
            if (!hy) {
                for (int j = 0; j < rows; ++j) {
                    store(dst + 16 * j, horizontal(s + j * ss));
                }
                return;
            }
            // Fuse the two passes when both coordinates are fractional. The
            // rounded intermediate samples stay in registers and are reused for
            // the next three output rows.
            auto vertical = [&](auto row) {
                __m128i a = row(s), b = row(s + ss), c = row(s + 2 * ss);
                for (int j = 0; j < rows; j++) {
                    const __m128i d = row(s + (j + 3) * ss);
                    store(dst + 16 * j, between(a, b, c, d));
                    a = b;
                    b = c;
                    c = d;
                }
            };
            if (hx) vertical(horizontal);
            else vertical(load);
        }

        // like fetch(), but whole positions are used where they are, without a copy. tmp: AREA_BYTES
        template<int N>
        inline const uint8_t *source(const Plane &p, int x2, int y2, int rows, uint8_t *tmp, ptrdiff_t &stride,
                                     bool sharp = false) {
            if (((x2 | y2) & 1) == 0) {
                return area(p, x2 >> 1, y2 >> 1, N, rows, tmp, stride);
            }
            if (sharp) {
                fetchSharp<N>(p, x2, y2, rows, tmp);
            } else {
                fetch<N>(p, x2, y2, rows, tmp);
            }
            stride = 16;
            return tmp;
        }

        // the difference between the block at whole position `a` and the one at the half pixel position (x2, y2) of p
        template<int N>
        inline int sadAt(const uint8_t *a, ptrdiff_t sa, const Plane &p, int x2, int y2, int limit) {
            if (((x2 | y2) & 1) == 0) {
                alignas(16) uint8_t tmp[AREA_BYTES];
                ptrdiff_t ss;
                const uint8_t *s = area(p, x2 >> 1, y2 >> 1, N, N, tmp, ss);
                return sad<N>(a, sa, s, ss, limit);
            }
            alignas(16) uint8_t block[16 * 16];
            fetch<N>(p, x2, y2, N, block);
            return sad<N>(a, sa, block, 16, limit);
        }

        // out = 2x2 averages of in, rows [y0, y1) of out
        inline void half(const Plane &in, const Plane &out, int y0, int y1) {
            const __m128i low = _mm_set1_epi16(0xff), two = _mm_set1_epi16(2);
            for (int y = y0; y < y1; y++) {
                const uint8_t *a = in.row(2 * y), *b = in.row(2 * y + 1);
                uint8_t *o = out.row(y);
                int x = 0;
                for (; x + 8 <= out.width; x += 8) {
                    __m128i r0 = load16(a + 2 * x), r1 = load16(b + 2 * x);
                    __m128i sum = _mm_add_epi16(_mm_add_epi16(_mm_and_si128(r0, low), _mm_srli_epi16(r0, 8)),
                                                _mm_add_epi16(_mm_and_si128(r1, low), _mm_srli_epi16(r1, 8)));
                    sum = _mm_srli_epi16(_mm_add_epi16(sum, two), 2);
                    _mm_storel_epi64(reinterpret_cast<__m128i *>(o + x), _mm_packus_epi16(sum, sum));
                }
                for (; x < out.width; x++) {
                    o[x] = (uint8_t) ((a[2 * x] + a[2 * x + 1] + b[2 * x] + b[2 * x + 1] + 2) >> 2);
                }
            }
        }
    }
}

#endif // PS4IPTV_PLAYER_ENHANCE_KERNELS_H
