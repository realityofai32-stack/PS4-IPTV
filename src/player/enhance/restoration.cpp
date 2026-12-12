#include "restoration.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

// restore.cl as C++ (the kernels themselves are not used here, only the pixel functions they call)
namespace restorecl {
    typedef unsigned char uchar;
    typedef unsigned int uint;
#define V7_HOST_CL
#define KERNEL [[maybe_unused]] static inline
#define INLINE static inline
#define __global
#define restrict __restrict
#define GROUP_X() 0u
#define GROUP_Y() 0u
#define ITEM() 0u
#include "../gpu/restore.cl"
#undef KERNEL
#undef INLINE
#undef __global
#undef restrict
#undef GROUP_X
#undef GROUP_Y
#undef ITEM
#undef V7_HOST_CL
}

namespace restoration {

    void lumaRows(const uint8_t *src, int pitch, int w, int h, uint8_t *dst, int dstPitch, const Strength &s, int y0,
                  int y1) {
        for (int y = y0; y < y1; y++) {
            for (int x = 0; x < w; x++) {
                dst[(size_t) y * dstPitch + x] = (uint8_t) restorecl::lumaPixel(
                        src, (unsigned) pitch, w, h, x, y, s.threshold, s.gate, s.radius, s.block, s.side, s.texture);
            }
        }
    }

    void chromaRows(const uint8_t *src, int pitch, int w, int h, const uint8_t *luma, int lumaPitch, uint8_t *dst,
                    int dstPitch, const Strength &s, int y0, int y1) {
        for (int y = y0; y < y1; y++) {
            for (int x = 0; x < w; x++) {
                dst[(size_t) y * dstPitch + x] = (uint8_t) restorecl::chromaPixel(
                        src, (unsigned) pitch, w, h, luma, (unsigned) lumaPitch, x, y, s.colourThreshold, s.guide,
                        s.colourRadius(), s.colourTexture);
            }
        }
    }

    void cellRows(const Plane p[3], int w, int h, uint32_t *cells, uint32_t *colours, int cy0, int cy1) {
        const int CW = cellsX(w);
        for (int cy = cy0; cy < cy1; cy++) {
            for (int cx = 0; cx < CW; cx++) {
                cells[(size_t) cy * CW + cx] = restorecl::cellLuma(p[0].data, (unsigned) p[0].pitch, w, h, cx, cy);
                colours[(size_t) cy * CW + cx] = restorecl::cellColour(p[1].data, p[2].data, (unsigned) p[1].pitch,
                                                                       w / 2, h / 2, cx, cy);
            }
        }
    }

    void coarseRows(const uint32_t *cells, const uint32_t *colours, int w, int h, const Strength &s, uint32_t *corr,
                    int cy0, int cy1) {
        const int CW = cellsX(w), CH = cellsY(h);
        for (int cy = cy0; cy < cy1; cy++) {
            for (int cx = 0; cx < CW; cx++) {
                corr[(size_t) cy * CW + cx] = restorecl::coarseCell(cells, colours, CW, CH, cx, cy, s.coarseColour,
                                                                    s.coarseGuide, s.activity, s.colourActivity, s.far,
                                                                    s.limit);
            }
        }
    }

    void applyRows(const Plane &plane, int c, int w, int h, const uint32_t *cells, const uint32_t *colours,
                   const uint32_t *corr, const Strength &s, int y0, int y1) {
        const int CW = cellsX(w), CH = cellsY(h);
        for (int y = y0; y < y1; y++) {
            uint8_t *row = plane.data + (size_t) y * plane.pitch;
            for (int x = 0; x < w / 2; x++) {
                row[x] = (uint8_t) restorecl::coarsePixel(row[x], cells, colours, corr, CW, CH, x, y, c - 1,
                                                          s.activity, s.colourActivity);
            }
        }
    }

    void restorePicture(const Plane in[3], const Plane out[3], int w, int h, const Strength &s) {
        lumaRows(in[0].data, in[0].pitch, w, h, out[0].data, out[0].pitch, s, 0, h);
        for (int c = 1; c < 3; c++) {
            chromaRows(in[c].data, in[c].pitch, w / 2, h / 2, in[0].data, in[0].pitch, out[c].data, out[c].pitch, s, 0,
                       h / 2);
        }
        if (!s.coarseOn()) {
            return;
        }
        const size_t n = (size_t) cellsX(w) * cellsY(h);
        std::vector<uint32_t> cells(n), colours(n), corr(n);
        cellRows(out, w, h, cells.data(), colours.data(), 0, cellsY(h));
        coarseRows(cells.data(), colours.data(), w, h, s, corr.data(), 0, cellsY(h));
        for (int c = 1; c < 3; c++) {
            applyRows(out[c], c, w, h, cells.data(), colours.data(), corr.data(), s, 0, h / 2);
        }
    }

    namespace {
        inline int px(const uint8_t *y, int pitch, int x, int row) { return y[(size_t) row * pitch + x]; }

        // the blocking thresholds (levels of excess step) and the flatness thresholds, each with its way back
        constexpr double BLOCK_UP[2] = {0.06, 0.14}, BLOCK_DOWN[2] = {0.04, 0.10};
        constexpr double FLAT_UP[3] = {0.20, 0.40, 0.60}, FLAT_DOWN[3] = {0.15, 0.33, 0.52};
        constexpr double GRAINY = 2.5;   // median variation of low-detail pixels: grain or noise worth keeping
        constexpr double AVERAGE = 1.0 / 12;   // of a new measurement (one in every few pictures)
        // NG18-FIX1: clean footage, left exactly as it is (and no work for the graphics processor): camera masters
        // measured blocking 0.000-0.005 and flat 0.00-0.08; 4-6 Mbit/s encodes 0.02-0.05 and 0.08-0.19. Clean is left
        // at a little more than it is entered at (no flipping on footage near the line): [0] to enter, [1] to stay.
        constexpr double CLEAN_BLOCK[2] = {0.02, 0.025}, CLEAN_FLAT[2] = {0.10, 0.12};
    }

    Defects measure(const uint8_t *y, int pitch, int w, int h) {
        Defects d;
        if (y == nullptr || w < 64 || h < 64) {
            return d;
        }
        double grid = 0, inside = 0;
        long gridN = 0, insideN = 0, low = 0, exact = 0;
        int hist[10] = {};
        for (int row = 4; row + 4 < h; row += 8) {
            // NG18-FIX1: a row of one value from edge to edge (with the rows beside it) is a letterbox bar or a black
            // picture, not quantized flatness: such rows are not measured (the console's HQ film measured flat 0.99)
            {
                int lo = 255, hi = 0;
                for (int dy = -1; dy <= 1; dy++) {
                    for (int x = 0; x < w; x += 4) {
                        lo = std::min(lo, px(y, pitch, x, row + dy));
                        hi = std::max(hi, px(y, pitch, x, row + dy));
                    }
                }
                if (hi - lo <= 1) {
                    continue;
                }
            }
            for (int x = 2; x + 3 < w; x += 2) {
                // 3x3 variation at (x, row)
                const int c = px(y, pitch, x, row);
                int range = 0;
                for (int dy = -1; dy <= 1; dy++) {
                    for (int dx = -1; dx <= 1; dx++) {
                        range = std::max(range, std::abs(px(y, pitch, x + dx, row + dy) - c));
                    }
                }
                if (range <= 8) {
                    hist[std::min(range, 9)]++;
                    if (range <= 3) {
                        low++;
                        exact += range == 0;
                    }
                }
            }
            // horizontal steps between smooth sides: across the grid (x % 8 == 0) and in the middle of blocks
            for (int x = 3; x + 2 < w; x++) {
                const int b = x & 7;
                if (b != 0 && b != 4) {
                    continue;
                }
                const int p1 = px(y, pitch, x - 2, row), p0 = px(y, pitch, x - 1, row), q0 = px(y, pitch, x, row),
                          q1 = px(y, pitch, x + 1, row);
                const int step = std::abs(q0 - p0);
                if (std::abs(p1 - p0) > 2 || std::abs(q1 - q0) > 2 || step > 12) {
                    continue;
                }
                if (b == 0) {
                    grid += step;
                    gridN++;
                } else {
                    inside += step;
                    insideN++;
                }
            }
        }
        if (gridN < 64 || insideN < 64) {
            d.valid = low > 0;
        } else {
            d.blocking = std::max(0.0, grid / gridN - inside / insideN);
            d.valid = true;
        }
        d.flat = low > 0 ? (double) exact / low : 0;
        long total = 0;
        for (int v: hist) total += v;
        long seen = 0;
        for (int i = 0; i < 10; i++) {
            seen += hist[i];
            if (total > 0 && seen * 2 >= total) {
                d.grain = i;
                break;
            }
        }
        return d;
    }

    Levels wanted(const Defects &d, const Levels &current) {
        Levels l = current;
        // smooth areas: how much quantized flatness, unless the picture carries grain everywhere
        int s = 0;
        for (int i = 0; i < 3; i++) {
            const bool on = current.smooth > i ? d.flat >= FLAT_DOWN[i] : d.flat >= FLAT_UP[i];
            if (on) s = i + 1;
        }
        if (d.grain >= GRAINY) {
            s = std::min(s, 1);
        }
        // coding blocks
        int b = 0;
        for (int i = 0; i < 2; i++) {
            const bool on = current.block > i ? d.blocking >= BLOCK_DOWN[i] : d.blocking >= BLOCK_UP[i];
            if (on) b = i + 1;
        }
        // visible blocking in flat areas is also a reason to smooth them
        if (b > 0) {
            s = std::max(s, std::min(3, b + 1));
        }
        l.smooth = s;
        l.block = b;
        const int k = current.clean ? 1 : 0;
        l.clean = s == 0 && b == 0 && d.blocking < CLEAN_BLOCK[k] && d.flat < CLEAN_FLAT[k];
        return l;
    }

    Strength strengthOf(const Levels &l, int width, int height) {
        Strength s;
        (void) height;
        // NG18-FIX1: nothing measured to correct (no blocking, no quantized flatness: clean or grainy footage): nothing
        // is done, and the graphics processor does no work for it
        if (l.clean) {
            return s;
        }
        const int radius = std::clamp((width * 20 + 960) / 1920, 6, 20);
        // Brightness stays at a threshold of 3 or less: 4 removed hardly more blocking but more of a film's own faint
        // texture in its dark gradients (tests/v7-ng18/RESTORATION.md)
        static const int THRESHOLD[4] = {1, 2, 2, 3}, GATE[4] = {1, 1, 2, 2}, COLOUR[4] = {1, 2, 3, 4};
        s.threshold = THRESHOLD[l.smooth];
        s.gate = GATE[l.smooth];
        s.radius = radius;
        s.colourThreshold = COLOUR[l.smooth];
        s.guide = l.smooth == 0 ? 2 : 4;
        static const int BLOCK[3] = {0, 6, 10}, SIDE[3] = {0, 2, 3};
        s.block = BLOCK[l.block];
        s.side = SIDE[l.block];
        // NG18-FIX1: faint real texture is no banding (the NG18 console run's dark scenes looked waxy on the PC's
        // night footage: stains, fabric). Sums of 3 / 4 kept the most texture with the banding and blocks still gone.
        s.texture = 3;
        s.colourTexture = 4;
        // NG18-FIX1: visibly degraded footage also gets the coarse colour stage: colour blotches tens of pixels wide
        // (3 levels of colour, 2 of brightness, cells without edges, up to 7 cells away at 1080p)
        if (l.smooth >= 2 || l.block >= 1) {
            s.coarseColour = 3 * 64;
            s.coarseGuide = 2 * 64;
            s.activity = 8;
            s.colourActivity = 4;
            s.far = std::clamp((width * 7 + 960) / 1920, 3, 7);
            s.limit = 3 * 64;
        }
        return s;
    }

    Strength Adaptive::next(const Defects &d, int width, int height) {
        if (d.valid) {
            if (!started) {
                average = d;
                current = wanted(d, Levels());
                started = true;
                sinceStep = 0;
            } else {
                average.blocking += (d.blocking - average.blocking) * AVERAGE;
                average.flat += (d.flat - average.flat) * AVERAGE;
                average.grain += (d.grain - average.grain) * AVERAGE;
                average.valid = true;
            }
        }
        sinceStep++;
        if (started && sinceStep >= STEP_PICTURES) {
            const Levels w = wanted(average, current);
            Levels n = current;
            n.smooth += w.smooth > current.smooth ? 1 : w.smooth < current.smooth ? -1 : 0;
            n.block += w.block > current.block ? 1 : w.block < current.block ? -1 : 0;
            n.clean = n.smooth == 0 && n.block == 0 && w.clean;
            if (!(n == current)) {
                current = n;
                sinceStep = 0;
            }
        }
        return strengthOf(current, width, height);
    }

    std::string describe(const Defects &d, const Strength &s) {
        char text[300];
        if (!s.any()) {
            snprintf(text, sizeof text, "blocking %.3f, flat %.2f, grain %.1f -> nothing to restore", d.blocking, d.flat,
                     d.grain);
            return text;
        }
        snprintf(text, sizeof text, "blocking %.3f, flat %.2f, grain %.1f -> threshold %d gate %d radius %d, block %d/%d, "
                 "colour %d/%d, texture %d/%d, colour blotches %d/%d far %d", d.blocking, d.flat, d.grain, s.threshold,
                 s.gate, s.radius, s.block, s.side, s.colourThreshold, s.guide, s.texture, s.colourTexture,
                 s.coarseColour / 64, s.coarseGuide / 64, s.far);
        return text;
    }

    std::string fields(const Strength &s) {
        char text[160];
        snprintf(text, sizeof text, "%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d", s.threshold, s.gate, s.radius, s.block,
                 s.side, s.colourThreshold, s.guide, s.texture, s.colourTexture, s.coarseColour, s.coarseGuide,
                 s.activity, s.colourActivity, s.far, s.limit);
        return text;
    }

    bool parse(const std::string &text, Strength &s) {
        Strength r;
        int end = 0;
        const int n = sscanf(text.c_str(), "%d,%d,%d,%d,%d,%d,%d%n,%d,%d,%d,%d,%d,%d,%d,%d%n", &r.threshold, &r.gate,
                             &r.radius, &r.block, &r.side, &r.colourThreshold, &r.guide, &end, &r.texture,
                             &r.colourTexture, &r.coarseColour, &r.coarseGuide, &r.activity, &r.colourActivity, &r.far,
                             &r.limit, &end);
        if ((n != 7 && n != 15) || (size_t) end != text.size()) {
            return false;
        }
        s = r;
        return true;
    }
}
