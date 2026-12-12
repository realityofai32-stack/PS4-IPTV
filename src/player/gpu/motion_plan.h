// The work of one pair for the motion search on the graphics processor (motion.cl): the sizes of its levels and grids,
// where everything lies in memory, the dispatches in their order, and the context table every kernel reads.
// Plain C++ without any system: the PC tests run the same plan with the kernels compiled as C++.
//
// NG10: a level's blocks that depend on their neighbours are searched by ONE dispatch ("Rows": one group per row of
// blocks, each waiting for the words the row above hands on) instead of one dispatch per diagonal (NG9: 707 dispatches
// for a 1080p pair, now 16).

#ifndef PS4IPTV_PLAYER_GPU_MOTION_PLAN_H
#define PS4IPTV_PLAYER_GPU_MOTION_PLAN_H

#include <cstddef>
#include <cstdint>
#include <vector>

#include "../enhance/motion.h"
#include "motion_layout.h"

namespace gpu {
    namespace motionplan {

        enum Kernel : uint8_t {
            PAD, HALVE, WIDE, NEARBY_FIRST, NEARBY_ROWS, PAN, QUARTER_FIRST, QUARTER_ROWS, HALF_FIRST, HALF_ROWS,
            REVERSE_ROWS, LONELY, REFINE, KERNELS
        };

        const char *kernelName(Kernel k);

        // the parts that the graphics processor's clock times
        enum Stage : uint8_t { PYRAMID, WIDE_SEARCH, NEARBY, QUARTER, HALF, SECOND_PASS, FULL_SIZE, STAGES };

        const char *stageName(Stage s);

        enhance::Step stepOf(Stage s);   // the processor's step it replaces (the pyramid: STEP_WIDE)

        struct Op {
            Kernel kernel;
            Stage stage;
            uint32_t t, groupsX, groupsY;   // t: see motion.cl (for `bulk` ones the first group)
            bool rows;                  // one group per row of blocks; they wait for each other: never split
            bool bulk;                  // its groups do not depend on each other: it may be split (partOf())
        };

        // part `part` of `parts` of a bulk op (groups as even as possible)
        Op partOf(const Op &op, uint32_t part, uint32_t parts);

        constexpr int LEVELS = 5;       // full size, then the four of enhance::Pyramid
        constexpr size_t SLACK = 256;   // after every plane: whole words are read across its end
        constexpr int MAX_COARSE = 512; // blocks of grid 2 (pan in motion.cl)
        constexpr int MAX_ROWS = 4096;  // rows of blocks of a grid (motion.cl's limits are far larger)

        inline int padOf(int level) { return level == 0 ? MC_PAD_FULL : MC_PAD; }

        struct Sizes {
            int width = 0, height = 0, framePitch = 0;   // the shared frame's rows
            // each level with its border (padOf): width and height without it, pitch with it
            int levelWidth[LEVELS] = {}, levelHeight[LEVELS] = {}, levelPitch[LEVELS] = {};
            size_t levelAt[LEVELS] = {};     // in one picture's area: where the level's rows start (its border)
            size_t levelOrigin[LEVELS] = {}; // ... and its pixel (0, 0)
            size_t pyramidBytes = 0;         // one picture
            int cols[4] = {}, rows[4] = {};  // grids 0 .. 3

            int blocks(int grid) const { return cols[grid] * rows[grid]; }

            int paddedRows(int level) const { return levelHeight[level] + 2 * padOf(level); }
        };

        // false: a size the processor's search does not take either, or too many blocks for motion.cl
        bool sizesOf(int width, int height, int framePitch, Sizes &s);

        // MB_HANDOFF: where the part of a run of rows starts (words), and all of it
        size_t handoffAt(const Sizes &s, int part);

        size_t handoffWords(const Sizes &s);

        // the memory of one job: `fast` is the graphics processor's own, `shared` the one both read quickly
        struct Layout {
            size_t pyramid[2] = {};                // in fast: each picture's levels 0 .. 4
            size_t context = 0;                    // in fast: MC_WORDS words
            size_t buffer[2][MB_COUNT] = {};       // per direction, in fast or (sharedBuffer()) in shared
            size_t fastBytes = 0, sharedBytes = 0;
        };

        // read by the processor: in the shared memory
        inline bool sharedBuffer(int b) {
            return b == MB_LAST_SMALL || b == MB_FINAL_V || b == MB_OUT || b == MB_STATUS;
        }

        Layout layoutOf(const Sizes &s);         // always room for two directions

        // The dispatches of a pair: those before the processor's part (PairMotion::choose), and those after it.
        void planOf(const Sizes &s, int directions, bool reverse, std::vector<Op> &before, std::vector<Op> &after);

        // The context. frameY: the address of each picture's full size brightness in the shared memory (pitch:
        // sizes.framePitch); fast, shared: the addresses of the job's memory.
        void fillContext(uint32_t *ctx, const Sizes &s, const Layout &l, int directions, const enhance::Effort &e,
                         const uint64_t frameY[2], uint64_t fast, uint64_t shared);

        // the mark of this pair's handed on words: 1 .. MC_EPOCHS, never the last pair's
        void setEpoch(uint32_t *ctx, uint32_t epoch);

        inline uint32_t nextEpoch(uint32_t epoch) { return epoch >= MC_EPOCHS ? 1 : epoch + 1; }

        // the processor's part for one direction, written before the dispatches after it
        void setChoice(uint32_t *ctx, int direction, const enhance::Vector &common, const enhance::Vector &main,
                       bool shorter);

        inline uint32_t packed(const enhance::Vector &v) { return (uint32_t) (uint16_t) v.x | (uint32_t) (uint16_t) v.y << 16; }

        inline enhance::Vector unpacked(uint32_t w) {
            enhance::Vector v;
            v.x = (int16_t) (w & 0xffffu);
            v.y = (int16_t) (w >> 16);
            return v;
        }
    }
}

#endif // PS4IPTV_PLAYER_GPU_MOTION_PLAN_H
