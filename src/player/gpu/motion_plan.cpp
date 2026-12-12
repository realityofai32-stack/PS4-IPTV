#include "motion_plan.h"

#include <algorithm>
#include <cstring>

namespace gpu {
    namespace motionplan {

        namespace {
            size_t rounded(size_t n, size_t unit) { return (n + unit - 1) / unit * unit; }
        }

        const char *kernelName(Kernel k) {
            // i18n-exempt-begin: kernel names (motion.cl)
            static const char *const names[KERNELS] = {"pad", "halve", "wide", "nearbyFirst", "nearbyRows", "pan",
                                                       "quarterFirst", "quarterRows", "halfFirst", "halfRows",
                                                       "reverseRows", "lonely", "refine"};
            // i18n-exempt-end
            return k < KERNELS ? names[k] : "?";
        }

        const char *stageName(Stage s) {
            // i18n-exempt-begin: report names of the stages
            static const char *const names[STAGES] = {"pyramid", "1/16", "1/8", "1/4", "1/2", "second pass",
                                                      "full size"};
            // i18n-exempt-end
            return s < STAGES ? names[s] : "?";
        }

        enhance::Step stepOf(Stage s) {
            switch (s) {
                case PYRAMID:
                case WIDE_SEARCH: return enhance::STEP_WIDE;
                case NEARBY: return enhance::STEP_NEARBY;
                case QUARTER: return enhance::STEP_QUARTER;
                case HALF: return enhance::STEP_HALF;
                case SECOND_PASS: return enhance::STEP_REVERSE;
                default: return enhance::STEP_REFINE;
            }
        }

        bool sizesOf(int width, int height, int framePitch, Sizes &s) {
            // PairMotion::resize and Pyramid::resize take these
            if (width < 128 || height < 128 || width > enhance::MAX_WIDTH || height > enhance::MAX_HEIGHT
                || framePitch < width || framePitch % 4 != 0) {
                return false;
            }
            s = Sizes();
            s.width = width;
            s.height = height;
            s.framePitch = framePitch;
            int lw = width, lh = height;
            size_t at = 0;
            for (int i = 0; i < LEVELS; i++) {
                if (i > 0) {
                    lw /= 2;
                    lh /= 2;
                }
                const int pad = padOf(i);
                s.levelWidth[i] = lw;
                s.levelHeight[i] = lh;
                s.levelPitch[i] = (lw + 2 * pad + 63) & ~63;
                s.levelAt[i] = at;
                s.levelOrigin[i] = at + (size_t) pad * (size_t) s.levelPitch[i] + (size_t) pad;
                at = rounded(at + (size_t) s.levelPitch[i] * (size_t) s.paddedRows(i) + SLACK, 256);
            }
            s.pyramidBytes = at;
            for (int g = 0; g < 4; g++) {   // PairMotion::Grid::make: blocks of 16 << g full size pixels
                const int block = 16 << g;
                s.cols[g] = (width + block - 1) / block;
                s.rows[g] = (height + block - 1) / block;
            }
            return s.blocks(2) <= MAX_COARSE && s.rows[0] <= MAX_ROWS;
        }

        size_t handoffAt(const Sizes &s, int part) {
            size_t at = 0;
            for (int k = 0; k < part && k < MH_PARTS; k++) {
                at += (size_t) s.blocks(k == MH_NEARBY ? 2 : k == MH_QUARTER ? 1 : 0);
            }
            return at;
        }

        size_t handoffWords(const Sizes &s) { return handoffAt(s, MH_PARTS); }

        Layout layoutOf(const Sizes &s) {
            Layout l;
            size_t fast = 0, shared = 0;
            auto take = [](size_t &end, size_t bytes) {
                const size_t at = end;
                end = rounded(end + bytes, 256);
                return at;
            };
            l.context = take(fast, MC_WORDS * 4);
            for (int p = 0; p < 2; p++) {
                l.pyramid[p] = take(fast, s.pyramidBytes);
            }
            for (int d = 0; d < 2; d++) {
                for (int b = 0; b < MB_COUNT; b++) {
                    size_t words;
                    switch (b) {
                        case MB_WIDE_V: words = (size_t) s.blocks(3); break;
                        case MB_COARSE_PRE: words = 3 * (size_t) s.blocks(2); break;
                        case MB_COARSE_V:
                        case MB_COARSE_SMALL: words = (size_t) s.blocks(2); break;
                        case MB_PARAMS:
                        case MB_STATUS: words = 4; break;
                        case MB_MIDDLE_PRE: words = 3 * (size_t) s.blocks(1); break;
                        case MB_MIDDLE_V:
                        case MB_MIDDLE_SMALL: words = (size_t) s.blocks(1); break;
                        case MB_HALF_A:
                        case MB_HALF_C: words = 3 * (size_t) s.blocks(0); break;
                        case MB_HALF_L:
                        case MB_OUT: words = 2 * (size_t) s.blocks(0); break;
                        case MB_HANDOFF: words = handoffWords(s); break;
                        default: words = (size_t) s.blocks(0); break;
                    }
                    l.buffer[d][b] = sharedBuffer(b) ? take(shared, words * 4) : take(fast, words * 4);
                }
            }
            l.fastBytes = fast;
            l.sharedBytes = shared;
            return l;
        }

        void planOf(const Sizes &s, int directions, bool reverse, std::vector<Op> &before, std::vector<Op> &after) {
            before.clear();
            after.clear();
            const auto d = (uint32_t) directions;
            auto add = [&](Kernel k, Stage stage, uint32_t t, uint32_t x, uint32_t y) {
                const bool bulk = k == PAD || k == WIDE || k == NEARBY_FIRST || k == QUARTER_FIRST || k == HALF_FIRST
                                  || k == LONELY;
                const bool rows = k == NEARBY_ROWS || k == QUARTER_ROWS || k == HALF_ROWS || k == REVERSE_ROWS;
                before.push_back(Op{k, stage, t, x, y, rows, bulk});
            };
            auto wordGroups = [&](int level) { return (uint32_t) (s.levelPitch[level] / 4 + 63) / 64; };
            // the full size of both pictures into the graphics processor's memory, then the smaller levels: rows of
            // one picture, then of the other, each with its border
            add(PAD, PYRAMID, 0, wordGroups(0), 2 * (uint32_t) s.paddedRows(0));
            for (uint32_t level = 1; level < LEVELS; level++) {
                add(HALVE, PYRAMID, level, wordGroups((int) level), 2 * (uint32_t) s.paddedRows((int) level));
            }
            add(WIDE, WIDE_SEARCH, 0, (uint32_t) s.blocks(3), d);
            add(NEARBY_FIRST, NEARBY, 0, (uint32_t) s.blocks(2), d);
            add(NEARBY_ROWS, NEARBY, 0, (uint32_t) s.rows[2], d);
            add(PAN, NEARBY, 0, 1, d);
            add(QUARTER_FIRST, QUARTER, 0, (uint32_t) s.blocks(1), d);
            add(QUARTER_ROWS, QUARTER, 0, (uint32_t) s.rows[1], d);
            add(HALF_FIRST, HALF, 0, (uint32_t) s.blocks(0), d);
            add(HALF_ROWS, HALF, 0, (uint32_t) s.rows[0], d);
            if (reverse) {
                add(REVERSE_ROWS, SECOND_PASS, 0, (uint32_t) s.rows[0], d);
            }
            add(LONELY, SECOND_PASS, 0, (uint32_t) (s.blocks(0) + 63) / 64, d);
            after.push_back(Op{REFINE, FULL_SIZE, 0, (uint32_t) (s.blocks(0) + 63) / 64, d, false, true});
        }

        Op partOf(const Op &op, uint32_t part, uint32_t parts) {
            Op o = op;
            if (!op.bulk || parts <= 1) {
                return o;
            }
            parts = std::min(parts, op.groupsX);
            part = std::min(part, parts - 1);
            const auto first = (uint32_t) ((uint64_t) op.groupsX * part / parts);
            const auto end = (uint32_t) ((uint64_t) op.groupsX * (part + 1) / parts);
            o.t = op.t + first;
            o.groupsX = end - first;
            return o;
        }

        void fillContext(uint32_t *ctx, const Sizes &s, const Layout &l, int directions, const enhance::Effort &e,
                         const uint64_t frameY[2], uint64_t fast, uint64_t shared) {
            memset(ctx, 0, MC_WORDS * 4);
            ctx[MC_DIRECTIONS] = (uint32_t) directions;
            ctx[MC_STEPS] = (uint32_t) e.steps;
            ctx[MC_HALF_PIXEL] = e.halfPixel ? 1 : 0;
            ctx[MC_EPOCH] = 1;
            for (int g = 0; g < 4; g++) {
                ctx[MC_GRID + 2 * g] = (uint32_t) s.cols[g];
                ctx[MC_GRID + 2 * g + 1] = (uint32_t) s.rows[g];
            }
            auto address = [ctx](int word, uint64_t a) {
                ctx[word] = (uint32_t) a;
                ctx[word + 1] = (uint32_t) (a >> 32);
            };
            for (int p = 0; p < 2; p++) {
                for (int level = 0; level < LEVELS; level++) {
                    const int w = MC_PLANE(p, level);
                    address(w, fast + l.pyramid[p] + s.levelOrigin[level]);
                    ctx[w + 2] = (uint32_t) s.levelPitch[level];
                    ctx[w + 3] = (uint32_t) s.levelWidth[level];
                    ctx[w + 4] = (uint32_t) s.levelHeight[level];
                }
                address(MC_FRAME(p), frameY[p]);
                ctx[MC_FRAME(p) + 2] = (uint32_t) s.framePitch;
            }
            for (int d = 0; d < 2; d++) {
                for (int b = 0; b < MB_COUNT; b++) {
                    address(MC_BUFFER(d, b), (sharedBuffer(b) ? shared : fast) + l.buffer[d][b]);
                }
            }
        }

        void setEpoch(uint32_t *ctx, uint32_t epoch) {
            ctx[MC_EPOCH] = epoch >= 1 && epoch <= MC_EPOCHS ? epoch : 1;
        }

        void setChoice(uint32_t *ctx, int direction, const enhance::Vector &common, const enhance::Vector &main,
                       bool shorter) {
            uint32_t *c = ctx + MC_CHOICE_OF(direction & 1);
            c[0] = packed(common);
            c[1] = packed(main);
            c[2] = shorter ? 1 : 0;
            c[3] = 0;
        }
    }
}
