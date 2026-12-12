// Motion-compensated pictures between two source pictures (classical block matching; no neural network, nothing from
// the decoder). One pair is the work of ONE thread: several pairs run side by side (pipeline.h), without waiting for
// each other's steps, and every block can use what the blocks above and to the left of it found.
//
//   Pyramid       1/2, 1/4, 1/8 and 1/16 size luma of a picture: built once, read by the two pairs it belongs to
//   analyse()     block vectors in both directions. A wide search at 1/16 size (up to 128 pixels sideways, 80 up and
//                 down), a search of everything nearby at 1/8 size, then refinement at 1/4, 1/2 and full size down to
//                 half a pixel (2 pixels, as before NG3, misplaces every detail of a textured picture). A second pass in
//                 the opposite order passes good vectors on to blocks the first one could not reach.
//                 A long vector must be clearly better than a short one: repeated patterns (fences, seats) match at
//                 many distances. A vector that (almost) no neighbouring block shares is replaced.
//   render()      the picture at a moment between them. An output block may only use vectors whose path crosses it at
//                 that moment, so an object is never erased by its own vector where it used to be. Each 8x8 block chooses
//                 among its surroundings' vectors (the edges of objects). Where neighbouring
//                 blocks move differently their pictures overlap, so no block edge shows. Where the two pictures do
//                 not agree the nearer one is used, and an area without any match fades between them.
//
// Vectors are in half pixels of the full size picture unless a comment says otherwise.

#ifndef PS4IPTV_PLAYER_ENHANCE_MOTION_H
#define PS4IPTV_PLAYER_ENHANCE_MOTION_H

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "image.h"

namespace enhance {

    struct Vector {
        int16_t x = 0, y = 0;

        bool operator==(const Vector &o) const { return x == o.x && y == o.y; }
    };

    class Pyramid {
    public:
        static constexpr int LEVELS = 4;

        // false: smaller than 128x128 or larger than 1920x1088, or no memory
        bool resize(int width, int height);

        void build(const Plane &luma);   // the size given to resize()

        const Plane &level(int i) const { return planes[i - 1]; }   // 1 (half size) .. LEVELS

    private:
        std::vector<uint8_t> memory;
        Plane planes[LEVELS];
    };

    // What a pair may cost. The pipeline takes a cheaper one before it gives smoothing up (pipeline.h).
    enum class Quality {
        Low,      // a search in one direction, one vector per 16x16 block
        Medium,   // + 8x8 blocks and overlapping ones
        High      // + a search in both directions (what comes into view and what disappears)
    };

    constexpr int QUALITIES = 3;

    struct Effort {
        bool halfPixel = true;    // the last refinement and the pictures themselves
        bool reverse = true;      // the second pass
        bool fine = true;         // 8x8 blocks choose among the vectors around them
        bool overlap = true;      // overlapping blocks where vectors differ
        bool backward = true;     // a search in both directions (else the backward vectors are the forward ones reversed)
        bool broadcast = false;   // keep matching stationary detail and avoid fading unmatched moving detail
        int steps = 1;            // refinement steps at 1/4 and 1/2 size
    };

    Effort effortOf(Quality q);

    // NG17's two rules: a cut is confirmed at 1/16 size (analyse) and a block's trust is robust to a brightness change
    // and to a few pixels no vector follows (render). On in playback; off only for Validation's before/after
    // comparison with the NG16 rules on the same pictures (no setting). Read once per analyse() / render().
    void setNg17Rules(bool on);

    bool ng17Rules();

    // NG17-FIX2: the 1/16 confirmation keeps no pair whose brightness changes this much (a light, not a scene). On in
    // playback; off only for Validation's before/after comparison with NG17-FIX1 on the same pictures (no setting).
    void setFix2LightGuard(bool on);

    bool fix2LightGuard();

    using Stop = std::atomic<bool>;   // true: give up soon (a seek, the end)

    // where the time of a pair goes (the last analyse() and what render() did since)
    enum Step {
        STEP_WIDE,      // search at 1/16 size
        STEP_NEARBY,    // ... at 1/8 size
        STEP_QUARTER,   // ... at 1/4 size
        STEP_HALF,      // ... at 1/2 size
        STEP_REVERSE,   // the second pass, and lonely vectors
        STEP_REFINE,    // full size, down to half pixels
        STEP_VECTORS,   // render(): the vector of every output block
        STEP_BLOCKS,    // ... of every 8x8 block, and how far to trust it
        STEP_PICTURE,   // ... the pixels
        STEPS
    };

    // Everything the last step of render() needs: what to draw, not how. The memory belongs to the caller and stays as
    // it is until paint() returns.
    struct PaintJob {
        const Image &from, &to, &out;
        const Vector *vectors;       // one per 8x8 block of the output, rows of `cols`
        const uint8_t *trust;        // ... 0..16
        const uint8_t *stationary;   // ... != 0: stands still (used with `broadcast` only)
        int cols, rows;
        int phase;                   // 1..255 of 256
        int farWeight, toWeight;     // of 16
        bool nearIsFrom, overlap, broadcast, halfPixel;
        // paint() adds the seconds this thread only waited (for the other processor) here, if not null
        double *waited = nullptr;
    };

    // Another way to find the vectors of PairMotion::analyse(), such as a graphics processor: exactly the processor's
    // vectors and costs, or nothing. Independent of any system. Several threads call it at the same time.
    class MotionMaker {
    public:
        enum class Found {
            No,      // nothing was found (not available, busy, failed, stopped): the caller searches itself
            Yes,     // the job's vectors and costs are complete
            Check    // complete, but not to be used yet: the caller searches as well and calls checked()
        };

        struct Job {
            const Image &from, &to;
            Effort effort;
            int cols = 0, rows = 0;                // 16x16 blocks of the full size picture
            Vector *vectors[2] = {};               // out: forward, backward (only with effort.backward)
            uint16_t *costs[2] = {};
            // The processor's part in the middle of the search, for one direction (PairMotion::choose): from the half
            // size vectors after the second pass and the small movements, the movements the picture follows.
            void (*choose)(const void *context, int direction, const Vector *last, const Vector *small,
                           Vector &common, Vector &main, bool &shorter) = nullptr;
            const void *context = nullptr;
            double waited = 0;                     // out: seconds this thread only waited for the other processor
            double stepSeconds[STEPS] = {};        // out: the whole time, shared out among the steps of the search

            Job(const Image &from, const Image &to) : from(from), to(to) {}
        };

        virtual ~MotionMaker() = default;

        virtual Found estimate(Job &job, const Stop *stop, int &token) = 0;

        // After Found::Check, always called once. same: the processor found exactly these vectors and costs (false:
        // `difference` says where not; empty when the processor's search was stopped).
        virtual void checked(const Job &job, int token, bool same, const std::string &difference) = 0;
    };

    // Another way to draw the picture, such as a graphics processor: exactly the same pixels as the processor's code.
    // Independent of any system. Several threads call it at the same time.
    class PictureMaker {
    public:
        enum class Made {
            No,      // nothing was drawn (not available, busy, failed): the caller draws it
            Yes,     // out is complete
            Check    // drawn, but not into out: the caller draws it as well and calls checked()
        };

        virtual ~PictureMaker() = default;

        // token: for checked()
        virtual Made paint(const PaintJob &job, const Stop *stop, int &token) = 0;

        // After Made::Check, always called once. complete: job.out holds the processor's picture (false: stopped).
        virtual void checked(const PaintJob &, int /*token*/, bool /*complete*/) {}

        // the same processor's motion search, if it has one
        virtual MotionMaker *motion() { return nullptr; }

        // NG15: it draws (or checks) pictures now; false once its own guards stopped it (too slow, broken)
        virtual bool drawing() const { return true; }
    };

    class PairMotion {
    public:
        bool resize(int width, int height);

        // The movement between two pictures. false: another scene, or stopped - nothing can be made between them.
        // maker: searches if it can (the same vectors), else this thread does
        bool analyse(const Image &from, const Pyramid &fromSmall, const Image &to, const Pyramid &toSmall,
                     const Effort &effort, const Stop *stop = nullptr, MotionMaker *maker = nullptr);

        bool sameScene() const { return scene; }

        // NG17: the last analyse() kept a pair as one scene that the finer test took for a cut (water, fire, lights)
        bool keptAsScene() const { return keptScene; }

        // the picture at `phase` (0..1) between the analysed pictures, as a whole. false: too much of it has no match,
        // bad input, or stopped (out may be partly written then). maker: draws it if it can, else this thread does.
        bool render(const Image &from, const Image &to, double phase, const Image &out, const Stop *stop = nullptr,
                    PictureMaker *maker = nullptr);

        // How render() may share the CPU drawing of a picture: split(n, f) calls f(0) .. f(n - 1), on other threads
        // where some are idle, and returns when all have returned (TaskPool::parallel). Empty: all on this thread.
        // Each part draws its own rows; the pixels are the same either way.
        using Split = std::function<void(int, const std::function<void(int)> &)>;

        void setSplit(Split s) { split = std::move(s); }

        bool madeElsewhere() const { return elsewhere; }   // the last render() used its `maker`

        // of the last render(): blocks without a good match, 0..1
        double uncertain() const { return uncertainShare; }

        double residual() const { return meanResidual; }   // of the last analyse(), per pixel

        double covered() const { return coveredShare; }    // of the later picture, by forward vectors (one direction)

        Vector vectorAt(int x, int y) const;   // forward (tests, diagnostics)

        // of the last analyse(): direction 0 forward, 1 backward; one per 16x16 block (tests, diagnostics)
        const Vector *vectors(int direction) const { return field[direction & 1].v.data(); }

        const uint16_t *costs(int direction) const { return field[direction & 1].cost.data(); }

        int blockColumns() const { return cols; }

        int blockRows() const { return rows; }

        bool searchedElsewhere() const { return estimatedElsewhere; }   // the last analyse() used its `maker`

        // The part of the search between the second pass at half size and the full size: the most common small
        // movement, the most common movement, and whether blocks follow the shorter one where a pattern repeats.
        // last, small: cols x rows half size vectors (after the second pass) and small movements.
        static void choose(const Plane &a0, const Plane &b0, bool halfPixel, int w, int h, int cols, int rows,
                           const Vector *last, const Vector *small, Vector &common, Vector &main, bool &shorter);

        const double *stepSeconds() const { return spent; }   // [STEPS]

        // seconds of the render() calls since analyse() in which this thread only waited for its `maker`: part of
        // STEP_PICTURE, but no work of this processor
        double waitedSeconds() const { return waited; }

    private:
        struct Grid {
            int cols = 0, rows = 0;
            std::vector<Vector> v, small;    // in pixels of its level: the best movement, and the best small one

            void make(int width, int height, int block, bool withSmall);
        };

        struct Field {
            std::vector<Vector> v;           // half pixels, 16x16 blocks
            std::vector<uint16_t> cost;      // mean difference per pixel x 16
        };

        int w = 0, h = 0, cols = 0, rows = 0;   // 16x16 blocks
        bool scene = false, keptScene = false, stationaryKnown = false, elsewhere = false, estimatedElsewhere = false;
        Split split;
        // NG18-FIX4: the light of the whole picture changes (a muzzle flash, moving coloured stage light) under one
        // camera movement: a block whose own vector is far from the camera's (found from structure alone) takes the
        // camera's unless its own matches the structure clearly better. strongLight (a flash: most blocks differ by a
        // brightness offset only): trust also ignores that offset, else the flash's blocks would all be uncertain and
        // the pair shown as a repeated picture; and a vector far from the camera's (STRONG_FAR) always takes it.
        bool lightPair = false, strongLight = false;
        int lightFar = 0;              // ... half pixels from the camera's from which a vector is replaced
        Vector camera;
        // NG18-FIX5: live pairs (effort.broadcast): the searched vector most blocks agree on, for render's far-vector rule
        Vector agreedCamera;
        double lightShare = 0;
        double waited = 0;
        double meanResidual = 0, uncertainShare = 1, coveredShare = 1;
        Effort effort;
        double spent[STEPS] = {}, lapStart = 0;
        Grid grid[Pyramid::LEVELS];          // [0] = 1/2 size .. [3] = 1/16 size (scratch of search())
        std::vector<int> sads;               // of grid[0]
        Field field[2];                      // forward, backward
        Field other[2];                      // what a MotionMaker found
        std::vector<Vector> scratch;
        // render()
        static constexpr int PATHS = 6;
        std::vector<Vector> paths;           // PATHS vectors per output block that cross it
        std::vector<uint8_t> pathCount;
        std::vector<Vector> chosen;          // 16x16 output blocks
        std::vector<Vector> fine;            // 8x8 output blocks
        std::vector<uint8_t> trust;          // ... 0..16
        std::vector<uint16_t> rowSums;       // smoothTrust()
        std::vector<uint8_t> smooth;         // ... 0..16: the trust of the block's surroundings
        std::vector<uint8_t> stationary;     // matching tiles kept at their original positions
        // NG18-FIX5: ... as this picture draws them (render): a still tile a line or ball passes over at its phase is
        // drawn moving (PASS_MAP); the Painter and the GPU's drawing take this one
        std::vector<uint8_t> drawnStill;

        bool search(int direction, const Plane &a, const Pyramid &aSmall, const Plane &b, const Pyramid &bSmall,
                    const Stop *stop);

        void reverseForward();

        struct Unmatched {
            double detailed = 0;   // share of the blocks that have enough detail to say anything
            double share = 0;      // ... and of those, the share that was not found in the other picture
        };

        // luma: the picture the blocks of `cost` are in; detail: gets deviation16() of each whole 16x16 block
        Unmatched unmatched(const Plane &luma, const std::vector<uint16_t> &cost, std::vector<uint16_t> &detail) const;
        // NG17-FIX4: deviation16() of every whole 16x16 block of the two pictures (analyse); the second only with
        // effort.backward, else empty (render's thin-line rule is then off)
        std::vector<uint16_t> detail[2];
        int detailAt(int d, int hx, int hy) const;   // ... of the 16x16 area whose corner is at half pixel (hx, hy)
        // NG18-FIX5: render's small-object rule for the 8x8 block at (x, y): returns `chosen` or one of the n candidates
        // (and its difference); only called when a candidate is more than 2 pixels from `chosen`
        Vector smallObject(const Plane &a0, const Plane &b0, int x, int y, int p256, const Vector *candidates, int n,
                           const Vector &chosen, int &difference) const;

        void findPaths(int p256);

        void smoothTrust();

        void lap(Step done);   // the time since the last one was spent on this step

        template<typename F>
        void removeLonely(std::vector<Vector> &v, int near, F changed);

        // the most common vector (a few pixels' difference counts partly)
        static Vector mostCommon(const Vector *all, size_t count);

        // analyse() with a maker: 1 = the vectors are there, 0 = not found there (the processor searches), -1 = stopped.
        // here(): the processor's own search (both directions), for a check
        template<typename Here>
        int searchElsewhere(const Image &from, const Image &to, MotionMaker &maker, const Stop *stop, Here here);
    };
}

#endif // PS4IPTV_PLAYER_ENHANCE_MOTION_H
