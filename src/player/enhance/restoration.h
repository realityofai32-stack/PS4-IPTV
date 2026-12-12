// NG18 Picture Restoration: how strongly a stream is restored, from what its pictures show (never from its bitrate).
//
//   measure()   a few rows of one picture's brightness: blocking (the step across the 8-pixel grid of coding blocks
//               beyond the step inside blocks, between smooth sides), quantized flatness (the share of low-detail pixels
//               whose 3x3 neighbourhood is exactly flat: what an encoder leaves of a gradient; camera noise and film
//               grain are never exactly flat), and the grain (the median 3x3 variation of low-detail pixels).
//   Adaptive    averages the measurements over about two seconds and turns them into a Strength with hysteresis: one
//               step at a time, at most once a second, so the picture never pulses. The first picture sets it at once.
//   Strength    the arguments of restore.cl (restoreLuma / restoreChroma; NG18-FIX1 also its coarse colour stage).
//               All zero: the picture stays as it is.
//
// NG18-FIX1 (tests/v7-ng18fix1/RESTORATION-FIX1.md): clean footage (no blocking, almost no quantized flatness, as camera
// masters and good encodes measure) is left exactly as it is, with no work for the graphics processor. Restored footage
// keeps faint real texture (the texture gates), and visibly degraded footage also gets its large colour blotches
// flattened (the coarse colour stage).

#ifndef PS4IPTV_PLAYER_ENHANCE_RESTORATION_H
#define PS4IPTV_PLAYER_ENHANCE_RESTORATION_H

#include <cstdint>
#include <string>

namespace restoration {

    struct Defects {
        double blocking = 0;   // levels
        double flat = 0;       // 0..1
        double grain = 0;      // levels
        bool valid = false;
    };

    struct Strength {
        int threshold = 0, gate = 0, radius = 0;   // smooth areas (brightness)
        int texture = 255;                         // NG18-FIX1: the largest 3x3 difference sum of a smooth pixel
        int block = 0, side = 0;                   // coding-block boundaries elsewhere
        int colourThreshold = 0, guide = 0;        // colour
        int colourTexture = 255;                   // NG18-FIX1: the same as texture, on the colour planes
        // NG18-FIX1 coarse colour stage (restore.cl): colour threshold and brightness guide in 1/64 of a level (0 =
        // none), the largest ranges of a cell without an edge (levels), the farthest cell, the largest correction (1/64)
        int coarseColour = 0, coarseGuide = 0, activity = 0, colourActivity = 0, far = 0, limit = 0;

        bool any() const { return threshold > 0 || block > 0 || colourThreshold > 0 || coarseOn(); }

        bool coarseOn() const { return coarseColour > 0 && far > 0 && limit > 0; }

        int colourRadius() const { return radius / 2 > 1 ? radius / 2 : 1; }

        bool operator==(const Strength &o) const {
            return threshold == o.threshold && gate == o.gate && radius == o.radius && block == o.block
                   && side == o.side && colourThreshold == o.colourThreshold && guide == o.guide
                   && coarseColour == o.coarseColour && coarseGuide == o.coarseGuide && activity == o.activity
                   && colourActivity == o.colourActivity && far == o.far && limit == o.limit && texture == o.texture
                   && colourTexture == o.colourTexture;
        }

        bool operator!=(const Strength &o) const { return !(*this == o); }
    };

    // every 8th row (and every 2nd pixel) of a w x h brightness plane
    Defects measure(const uint8_t *y, int pitch, int w, int h);

    // the levels a measurement asks for, given the levels in use (hysteresis): smooth 0..3, block 0..2
    struct Levels {
        int smooth = 0, block = 0;
        bool clean = false;   // NG18-FIX1: nothing at all to correct (no blocking, almost no quantized flatness)

        bool operator==(const Levels &o) const { return smooth == o.smooth && block == o.block && clean == o.clean; }
    };

    Levels wanted(const Defects &d, const Levels &current);

    Strength strengthOf(const Levels &l, int width, int height);

    class Adaptive {
    public:
        static constexpr int STEP_PICTURES = 25;   // at most one step this often

        // the next picture's measurement (d.valid false: none this time) -> its strength
        Strength next(const Defects &d, int width, int height);

        void reset() { *this = Adaptive(); }

        const Defects &last() const { return average; }

        const Levels &levels() const { return current; }

    private:
        Defects average;
        Levels current;
        bool started = false;
        int sinceStep = 0;
    };

    // one line for the log
    std::string describe(const Defects &d, const Strength &s);

    // NG18-FIX1: every field, comma-separated (the capture's index): threshold,gate,radius,block,side,colour threshold,
    // guide,texture,colour texture,colour blotches,their guide,activity,colour activity,far,limit. parse() also reads
    // NG18's seven (no texture gates, no coarse stage).
    std::string fields(const Strength &s);

    bool parse(const std::string &text, Strength &s);

    // The processor's twin of restore.cl (the same file compiled as C++, the same bytes): rows [y0, y1) of the restored
    // brightness plane, or of a colour plane (half size, guided by the full-size brightness). Far too slow for whole
    // pictures in playback (about half a second for 1080p on a PC thread): the player only checks the graphics
    // processor's rows with it.
    void lumaRows(const uint8_t *src, int pitch, int w, int h, uint8_t *dst, int dstPitch, const Strength &s, int y0,
                  int y1);

    void chromaRows(const uint8_t *src, int pitch, int w, int h, const uint8_t *luma, int lumaPitch, uint8_t *dst,
                    int dstPitch, const Strength &s, int y0, int y1);

    // NG18-FIX1: the coarse colour stage after the fine one (restore.cl), on the fine stage's whole result. Grids of
    // cellsX(w) x cellsY(h) words: brightness cells, colour cells, colour corrections. Each in row ranges, so the work
    // can be shared out; every stage needs the whole of the one before.
    constexpr int CELL = 8;

    inline int cellsX(int w) { return (w + CELL - 1) / CELL; }

    inline int cellsY(int h) { return (h + CELL - 1) / CELL; }

    struct Plane {
        uint8_t *data;
        int pitch;
    };

    // cell rows [cy0, cy1) of both grids, from the fine stage's planes (y, u, v)
    void cellRows(const Plane p[3], int w, int h, uint32_t *cells, uint32_t *colours, int cy0, int cy1);

    void coarseRows(const uint32_t *cells, const uint32_t *colours, int w, int h, const Strength &s, uint32_t *corr,
                    int cy0, int cy1);

    // rows [y0, y1) of colour plane c (1 U, 2 V: half size), in place
    void applyRows(const Plane &plane, int c, int w, int h, const uint32_t *cells, const uint32_t *colours,
                   const uint32_t *corr, const Strength &s, int y0, int y1);

    // the whole restoration of one picture (fine, then coarse), as the graphics processor makes it. Far too slow for
    // playback on the console's processor: tests, the console test's comparisons and the PC tools.
    void restorePicture(const Plane in[3], const Plane out[3], int w, int h, const Strength &s);
}

#endif // PS4IPTV_PLAYER_ENHANCE_RESTORATION_H
