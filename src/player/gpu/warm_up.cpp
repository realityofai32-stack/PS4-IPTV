#include "warm_up.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <vector>
#include <algorithm>

#include "../../platform/clock.h"
#include "../../platform/log.h"
#include "../enhance/image.h"
#include "../enhance/motion.h"
#include "../enhance/task_pool.h"
#include "painter.h"

namespace gpu::warmup {

    namespace {
        using enhance::Buffer;
        using enhance::Image;
        using enhance::PairMotion;
        using enhance::Plane;
        using enhance::Pyramid;
        using enhance::TaskPool;

        constexpr int PICTURES = 3;
        constexpr int CHAINS = 4;          // pairs at a time: two search places, four drawing places
        constexpr int MAX_PAIRS = 24;      // at most (MOTION_CHECKS 8 pairs and CHECKS 24 pictures take 8)
        constexpr double PHASES[] = {0.25, 0.5, 0.75};
        // after every pair of a video (their order is the pair's number)
        constexpr uint64_t ORDER = std::numeric_limits<uint64_t>::max();
        // the same pixels at every start; a video's keys count from 1
        constexpr uint64_t KEY = uint64_t(1) << 63;
        constexpr int PAIRS[6][2] = {{0, 1}, {1, 2}, {0, 2}, {1, 0}, {2, 1}, {2, 0}};

        std::atomic<bool> on{true};
        std::atomic<int> donePairs{0};

        struct State {
            Painter *painter = nullptr;
            int width = 0, height = 0;
            Buffer pictures[PICTURES];
            Pyramid small[PICTURES];
            enhance::Stop stop{false};
            double started = 0;
            std::mutex mutex;
            std::condition_variable changed;
            int chains = 0;      // posted or running
            int running = 0;     // inside a pair (uses the painter)
            int next = 0;        // pairs begun
            int scenes = 0;      // pairs found to be one scene (pictures drawn)
            bool stopping = false;
            bool logged = false;
        };

        std::mutex current;
        std::shared_ptr<State> active;
        std::string reported;   // with `current`

        // value noise of three sizes: a texture with edges at every scale and no repeat a search could lock onto
        uint8_t lattice(int i, int j) {
            uint32_t v = (uint32_t) i * 0x9E3779B1u ^ (uint32_t) j * 0x85EBCA77u;
            v ^= v >> 15;
            v *= 0x2C1B3C6Du;
            v ^= v >> 12;
            return (uint8_t) (v >> 24);
        }

        int noise(int x, int y, int shift) {
            const int cell = 1 << shift, i = x >> shift, j = y >> shift, fx = x & (cell - 1), fy = y & (cell - 1);
            const int top = lattice(i, j) * (cell - fx) + lattice(i + 1, j) * fx;
            const int bottom = lattice(i, j + 1) * (cell - fx) + lattice(i + 1, j + 1) * fx;
            return (top * (cell - fy) + bottom * fy) >> (2 * shift);
        }

        // A scene in motion, cut from one texture: the whole picture pans 5, 2 pixels a picture, a rectangle of
        // another part of it moves -7, 4 over it, a box (a channel's logo) stays where it is.
        void make(State &st) {
            const int w = st.width, h = st.height, bw = w + 64, bh = h + 64;
            std::vector<uint8_t> base((size_t) bw * (size_t) bh);
            for (int y = 0; y < bh; y++) {
                for (int x = 0; x < bw; x++) {
                    const int v = (noise(x, y, 6) * 5 + noise(x, y, 4) * 3 + noise(x, y, 2) * 2) / 10;
                    base[(size_t) y * (size_t) bw + (size_t) x] = (uint8_t) (16 + v * 219 / 255);
                }
            }
            const int ox0 = w * 5 / 16, ox1 = w / 2, oy0 = h * 5 / 18, oy1 = h * 5 / 9;
            const int lx0 = w / 24, lx1 = w * 5 / 24, ly0 = h / 18, ly1 = h * 7 / 54;
            for (int k = 0; k < PICTURES; k++) {
                const Image &img = st.pictures[k].image();
                const Plane &luma = img.p[0];
                for (int row = 0; row < h; row++) {
                    uint8_t *out = luma.row(row);
                    for (int x = 0; x < w; x++) {
                        int bx = x + 22 + 5 * k, by = row + 22 + 2 * k;
                        if (x >= ox0 && x < ox1 && row >= oy0 && row < oy1) {
                            bx = x - ox0 + w / 2 + 20 - 7 * k;
                            by = row - oy0 + h / 2 + 4 * k;
                        } else if (x >= lx0 && x < lx1 && row >= ly0 && row < ly1) {
                            bx = x;
                            by = row;
                        }
                        out[x] = base[(size_t) by * (size_t) bw + (size_t) bx];
                    }
                }
                for (int row = 0; row < img.p[1].height; row++) {
                    const uint8_t *y = luma.row(std::min(2 * row, h - 1));
                    uint8_t *u = img.p[1].row(row), *v = img.p[2].row(row);
                    for (int x = 0; x < img.p[1].width; x++) {
                        const int l = y[std::min(2 * x, w - 1)] - 128;
                        u[x] = (uint8_t) (128 + l / 4);
                        v[x] = (uint8_t) (128 - l / 5);
                    }
                }
                const_cast<Image &>(img).key = KEY + (uint64_t) k;
                st.small[k].build(luma);
            }
        }

        const char *drawingName(PainterState s) {
            switch (s) {
                case PainterState::Checking: return "checking";
                case PainterState::Working: return "working";
                case PainterState::Slow: return "slow";
                case PainterState::Broken: return "broken";
                default: return "closed";
            }
        }

        // after the last chain: one line with what it did
        void report(State &st) {
            const PainterStats d = st.painter->stats();
            const MotionStats m = st.painter->motionStats();
            std::string line;
            {
                std::lock_guard<std::mutex> l(st.mutex);
                line = diag::format("NG17-FIX2 warm-up%s: %d made-up %dx%d pairs (%d drawn) in %.0f ms; drawing %s "
                                    "(%llu compared), motion search %s (%llu compared)",
                                    st.stopping ? " stopped" : "", st.next, st.width, st.height, st.scenes,
                                    (clockx::monotonic() - st.started) * 1000, drawingName(d.state),
                                    (unsigned long long) d.compared, motionStateName(m.state),
                                    (unsigned long long) m.compared);
            }
            LOG_I("gpu", "%s", line.c_str());
            std::lock_guard<std::mutex> g(current);
            if (active.get() == &st) {
                reported = line;
            }
        }

        void endChain(const std::shared_ptr<State> &st) {
            bool last;
            {
                std::lock_guard<std::mutex> l(st->mutex);
                last = --st->chains == 0 && !st->logged;
                st->logged = st->logged || last;
                st->changed.notify_all();
            }
            if (last) {
                report(*st);
            }
        }

        void post(const std::shared_ptr<State> &st, void (*job)(const std::shared_ptr<State> &)) {
            try {
                TaskPool::shared().post(ORDER, [st, job] { job(st); });
            } catch (const std::bad_alloc &) {
                endChain(st);
            }
        }

        void pair(const std::shared_ptr<State> &st) {
            int n;
            {
                std::lock_guard<std::mutex> l(st->mutex);
                if (st->stopping || st->next >= MAX_PAIRS || !st->painter->checking()) {
                    n = -1;
                } else {
                    n = st->next++;
                    st->running++;
                }
            }
            if (n < 0) {
                endChain(st);
                return;
            }
            bool scene = false;
            try {
                std::unique_ptr<PairMotion> motion(new PairMotion());
                Buffer out;
                if (motion->resize(st->width, st->height) && out.resize(st->width, st->height)) {
                    TaskPool *helpers = &TaskPool::shared();
                    motion->setSplit([helpers](int parts, const std::function<void(int)> &f) { helpers->parallel(parts, f); });
                    const int a = PAIRS[n % 6][0], b = PAIRS[n % 6][1];
                    enhance::Effort effort = enhance::effortOf(enhance::Quality::High);   // playback's fixed quality
                    effort.broadcast = (n & 1) != 0;   // live and sports pictures as well
                    Painter &p = *st->painter;
                    scene = motion->analyse(st->pictures[a].image(), st->small[a], st->pictures[b].image(), st->small[b],
                                            effort, &st->stop, p.motion());
                    for (double phase: PHASES) {
                        if (!scene || st->stop.load(std::memory_order_relaxed)) {
                            break;
                        }
                        motion->render(st->pictures[a].image(), st->pictures[b].image(), phase, out.image(), &st->stop, &p);
                    }
                }
            } catch (const std::bad_alloc &) {
            }
            donePairs.fetch_add(1, std::memory_order_relaxed);
            {
                std::lock_guard<std::mutex> l(st->mutex);
                st->running--;
                st->scenes += scene;
                st->changed.notify_all();
            }
            post(st, pair);   // again, behind every pair of a video that came meanwhile
        }

        void prepare(const std::shared_ptr<State> &st) {
            bool ok = !st->stop.load();
            try {
                for (int k = 0; ok && k < PICTURES; k++) {
                    ok = st->pictures[k].resize(st->width, st->height) && st->small[k].resize(st->width, st->height);
                }
            } catch (const std::bad_alloc &) {
                ok = false;
            }
            if (!ok) {
                LOG_W("gpu", "NG17-FIX2 warm-up not done: %s", st->stop.load() ? "stopped" : "no memory");
                std::lock_guard<std::mutex> l(st->mutex);
                st->logged = true;
                st->chains--;
                st->changed.notify_all();
                return;
            }
            make(*st);
            {
                std::lock_guard<std::mutex> l(st->mutex);
                st->chains += CHAINS - 1;   // this one becomes the first
            }
            for (int i = 1; i < CHAINS; i++) {
                post(st, pair);
            }
            pair(st);
        }
    }

    void start(Painter &painter, int width, int height) {
        if (!on.load() || !painter.checking() || TaskPool::shared().threads() < 2) {
            return;   // with no threads, post() would do it all here
        }
        std::lock_guard<std::mutex> g(current);
        if (active != nullptr) {
            std::lock_guard<std::mutex> l(active->mutex);
            if (active->chains > 0) {
                return;
            }
        }
        std::shared_ptr<State> st;
        try {
            st = std::make_shared<State>();
        } catch (const std::bad_alloc &) {
            return;
        }
        st->painter = &painter;
        st->width = width;
        st->height = height;
        st->chains = 1;
        st->started = clockx::monotonic();
        donePairs.store(0);
        active = st;
        reported.clear();
        post(st, prepare);
    }

    void stop() {
        std::shared_ptr<State> st;
        {
            std::lock_guard<std::mutex> g(current);
            st.swap(active);
            reported.clear();
        }
        if (st == nullptr) {
            return;
        }
        st->stop.store(true);
        std::unique_lock<std::mutex> l(st->mutex);
        st->stopping = true;
        // jobs still queued see `stopping` and touch nothing; the running ones end soon (they check `stop`)
        st->changed.wait(l, [&] { return st->running == 0; });
    }

    std::string lastReport() {
        std::lock_guard<std::mutex> g(current);
        return reported;
    }

    void setEnabled(bool enabled) {
        on.store(enabled);
    }

    bool enabled() {
        return on.load();
    }

    int pairsDone() {
        return donePairs.load(std::memory_order_relaxed);
    }
}
