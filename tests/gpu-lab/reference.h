// SPDX-License-Identifier: GPL-3.0-only
// What every kernel in kernels.cl must give, written independently of it: one pixel at a time, no packed words. The
// console compares the GPU's results with these, byte for byte; the PC tests compare these with the kernels (compiled
// as C++) and with V7's own motion code.

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace reference {

    // The kernels may read this many bytes behind the last row of a picture (never write): every one has them.
    constexpr int PICTURE_PAD = 64;

    struct Vector {               // (plain memory, shared with the GPU: no default values)
        int16_t x, y;             // one word in the kernels: x in the low half
        uint32_t cost;
    };

    static_assert(sizeof(Vector) == 8, "two words");

    inline int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

    inline void fill(uint32_t *out, uint32_t n, uint32_t seed) {
        for (uint32_t i = 0; i < n; i++) {
            out[i] = (uint32_t) ((uint64_t) i * 2654435761u) ^ seed;
        }
    }

    inline uint32_t spin(uint32_t i, uint32_t rounds) {
        uint32_t a = i, b = i ^ 0x9e3779b9u;
        for (uint32_t k = 0; k < rounds; k++) {
            uint32_t sum = a + k, mixed = 0;
            for (int j = 0; j < 32; j += 8) {
                sum += (uint32_t) std::abs((int) ((a >> j) & 255) - (int) ((b >> j) & 255));
            }
            for (int j = 0; j < 32; j += 8) {
                mixed |= ((((b ^ sum) >> j & 255) + (sum >> j & 255) + 1) >> 1) << j;
            }
            a = sum;
            b = mixed;
        }
        return a ^ b;
    }

    inline void halve(const uint8_t *in, int inPitch, uint8_t *out, int outPitch, int width, int height) {
        for (int y = 0; y < height; y++) {
            for (int x = 0; x < width; x++) {
                const uint8_t *p = in + (ptrdiff_t) 2 * y * inPitch + 2 * x;
                out[(ptrdiff_t) y * outPitch + x] = (uint8_t) ((p[0] + p[1] + p[inPitch] + p[inPitch + 1] + 2) / 4);
            }
        }
    }

    inline uint32_t difference16(const uint8_t *a, const uint8_t *b, int pitch) {
        uint32_t sum = 0;
        for (int y = 0; y < 16; y++) {
            for (int x = 0; x < 16; x++) {
                sum += (uint32_t) std::abs((int) a[x] - (int) b[x]);
            }
            a += pitch;
            b += pitch;
        }
        return sum;
    }

    // pitch in bytes; the other values as in the kernel
    inline void search(const uint8_t *cur, const uint8_t *ref, const Vector *pred, Vector *out, int pitch, int width,
                       int height, int blocksX, int blocksY, int predPitch, int predRows, int predShift, int range,
                       uint32_t lambda) {
        for (int by = 0; by < blocksY; by++) {
            for (int bx = 0; bx < blocksX; bx++) {
                const Vector &p = pred[std::min(by >> predShift, predRows - 1) * predPitch
                                       + std::min(bx >> predShift, predPitch - 1)];
                const int px = p.x * (1 << predShift), py = p.y * (1 << predShift), x = 16 * bx, y = 16 * by;
                Vector best = {0, 0, UINT32_MAX};
                for (int dy = -range; dy <= range; dy++) {
                    for (int dx = -range; dx <= range; dx++) {
                        const int toX = clamp(x + px + dx, 0, width - 16), toY = clamp(y + py + dy, 0, height - 16);
                        const uint32_t cost = difference16(cur + (ptrdiff_t) y * pitch + x,
                                                           ref + (ptrdiff_t) toY * pitch + toX, pitch)
                                              + lambda * (uint32_t) (std::abs(toX - x - px) + std::abs(toY - y - py));
                        if (cost < best.cost) {
                            best.x = (int16_t) (toX - x);
                            best.y = (int16_t) (toY - y);
                            best.cost = cost;
                        }
                    }
                }
                out[by * blocksX + bx] = best;
            }
        }
    }

    // a position in half pixels; outside the picture its edge is repeated
    inline int at(const uint8_t *p, int pitch, int width, int height, int x2, int y2) {
        int sum = 0, count = 0;
        for (int j = y2 >> 1; j <= (y2 + 1) >> 1; j++) {
            for (int i = x2 >> 1; i <= (x2 + 1) >> 1; i++) {
                sum += p[(ptrdiff_t) clamp(j, 0, height - 1) * pitch + clamp(i, 0, width - 1)];
                count++;
            }
        }
        return (sum + count / 2) / count;
    }

    inline void between(const uint8_t *first, const uint8_t *second, const Vector *vectors, uint8_t *out, int pitch,
                        int width, int height, int blocksX, int blocksY, int shift) {
        const int size = 16 >> shift;
        for (int y = 0; y < height; y++) {
            for (int x = 0; x < width; x++) {
                const Vector &v = vectors[std::min(y / size, blocksY - 1) * blocksX + std::min(x / size, blocksX - 1)];
                // (an arithmetic shift, like the kernel's: rounds down, also below zero)
                const int mx = v.x >> shift, my = v.y >> shift;
                const int a = at(first, pitch, width, height, 2 * x - mx, 2 * y - my);
                const int b = at(second, pitch, width, height, 2 * x + mx, 2 * y + my);
                out[(ptrdiff_t) y * pitch + x] = (uint8_t) ((a + b + 1) / 2);
            }
        }
    }

    // ---- test pictures: a texture without repetition, and the same one after known movements ------------------------

    inline int noise(int x, int y) {
        uint32_t h = (uint32_t) x * 0x27d4eb2du ^ (uint32_t) y * 0x165667b1u;
        h = (h ^ h >> 15) * 0x9e3779b1u;
        return (int) (h >> 24);
    }

    inline int floorDiv(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

    inline uint8_t texture(int x, int y) {
        const int gx = floorDiv(x, 16), gy = floorDiv(y, 16), fx = x - 16 * gx, fy = y - 16 * gy;
        const int top = noise(gx, gy) * (16 - fx) + noise(gx + 1, gy) * fx;
        const int bottom = noise(gx, gy + 1) * (16 - fx) + noise(gx + 1, gy + 1) * fx;
        const int smooth = (top * (16 - fy) + bottom * fy) / 256;
        return (uint8_t) clamp(smooth * 3 / 4 + noise(floorDiv(x, 3) + 1000, floorDiv(y, 3)) / 4, 0, 255);
    }

    // the movement of the region that (x, y) belongs to: 4 x 3 regions, whole pixels
    inline Vector movement(int x, int y, int width, int height) {
        static const int8_t ALL[12][2] = {{0, 0}, {6, -2}, {-8, 4}, {12, 0}, {0, 10}, {-4, -6}, {2, 2}, {-12, 8},
                                          {10, 6}, {5, -3}, {-7, 1}, {3, 9}};
        const int region = clamp(y * 3 / height, 0, 2) * 4 + clamp(x * 4 / width, 0, 3);
        return {ALL[region][0], ALL[region][1], 0};
    }

    // part: 0 = the first picture, 2 = the second, 1 = the true picture between them (even movements only)
    inline void draw(uint8_t *out, int pitch, int width, int height, int part) {
        for (int y = 0; y < height; y++) {
            for (int x = 0; x < width; x++) {
                const Vector v = movement(x, y, width, height);
                out[(ptrdiff_t) y * pitch + x] = texture(x - v.x * part / 2, y - v.y * part / 2);
            }
        }
    }
}
