#include "speed_bench.h"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <mutex>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}

#include "../../platform/clock.h"
#include "../enhance/task_pool.h"
#include "decode_bench.h"

namespace bench {

    using namespace enhance;

    namespace {
        double now() { return clockx::monotonic(); }

        bool usable(const Pictures &p) {
            for (const auto &b: p) {
                if (b->image().width() != p[0]->image().width() || b->image().height() != p[0]->image().height()) {
                    return false;
                }
            }
            return p.size() >= 2;
        }
    }

    Pictures loadPictures(const std::string &path, double startSeconds, int count, const std::atomic<bool> &cancel,
                          std::string &error) {
        Pictures out;
        std::string problem;
        DecodeRequest r;
        r.path = path;
        r.threads = 4;
        r.startSeconds = startSeconds;
        r.maxPictures = count;
        r.picture = [&out, &problem](const AVFrame *f) {
            if (f->format != AV_PIX_FMT_YUV420P) {
                problem = "not 8-bit 4:2:0";
                return;
            }
            std::unique_ptr<Buffer> b(new Buffer());
            if (!b->resize(f->width, f->height)) {
                problem = "size not supported, or no memory";
                return;
            }
            Image from;
            for (int i = 0; i < 3; i++) {
                from.p[i] = {f->data[i], f->linesize[i], b->image().p[i].width, b->image().p[i].height};
            }
            b->copyFrom(from);
            out.push_back(std::move(b));
        };
        DecodeResult d = decode(r, cancel);
        error = !problem.empty() ? problem : d.error;
        return out;
    }

    PairSpeed measurePairs(const Pictures &p, Quality q, double seconds, const std::atomic<bool> &cancel) {
        PairSpeed out;
        if (!usable(p)) {
            return out;
        }
        const int w = p[0]->image().width(), h = p[0]->image().height();
        PairMotion motion;
        Pyramid small[2];
        Buffer picture;
        if (!motion.resize(w, h) || !small[0].resize(w, h) || !small[1].resize(w, h) || !picture.resize(w, h)) {
            return out;
        }
        const Effort effort = effortOf(q);
        const double start = now();
        uint64_t n = 0;
        while (!cancel && (n + 1 < p.size() || now() - start < seconds)) {
            const Image &a = p[n % (p.size() - 1)]->image(), &b = p[n % (p.size() - 1) + 1]->image();
            small[0].build(a.p[0]);   // the earlier picture has them already in playback
            const double t = now();
            small[1].build(b.p[0]);
            const double built = now();
            const bool made = motion.analyse(a, small[0], b, small[1], effort, &cancel)
                              && motion.render(a, b, 0.5, picture.image(), &cancel);
            if (cancel) {
                break;
            }
            out.pair.add((now() - t) * 1000);
            n++;
            (made ? out.made : out.refused)++;
            out.small += ((built - t) * 1000 - out.small) / (double) n;
            for (int i = 0; i < STEPS; i++) {
                out.steps[i] += (motion.stepSeconds()[i] * 1000 - out.steps[i]) / (double) n;
            }
        }
        return out;
    }

    namespace {
        // mean step across the 8-pixel grid / mean step elsewhere, both directions averaged
        double gridSteps(const Plane &p) {
            double on = 0, off = 0;
            long nOn = 0, nOff = 0;
            for (int y = 1; y < p.height; y++) {
                const uint8_t *row = p.row(y), *above = p.row(y - 1);
                for (int x = 1; x < p.width; x++) {
                    const int across = std::abs(row[x] - row[x - 1]), down = std::abs(row[x] - above[x]);
                    (x % 8 == 0 ? on : off) += across;
                    (x % 8 == 0 ? nOn : nOff)++;
                    (y % 8 == 0 ? on : off) += down;
                    (y % 8 == 0 ? nOn : nOff)++;
                }
            }
            return nOn == 0 || nOff == 0 ? 0 : (on / (double) nOn) / std::max(0.5, off / (double) nOff);
        }

        double squared(const Plane &a, const Plane &b) {
            double sum = 0;
            for (int y = 0; y < a.height; y++) {
                for (int x = 0; x < a.width; x++) {
                    const int d = a.row(y)[x] - b.row(y)[x];
                    sum += d * d;
                }
            }
            return sum;
        }

        double decibels(double sse, double samples) {
            return sse <= 0 ? 99 : 10 * std::log10(255.0 * 255.0 * samples / sse);
        }

        // the sum of the brightness steps to the right and down: the picture's detail
        double detail(const Plane &p) {
            double sum = 0;
            for (int y = 1; y < p.height; y++) {
                const uint8_t *row = p.row(y), *above = p.row(y - 1);
                for (int x = 1; x < p.width; x++) {
                    sum += std::abs(row[x] - row[x - 1]) + std::abs(row[x] - above[x]);
                }
            }
            return sum;
        }

        // the mean difference of every whole 16x16 block, rounded to a level, counted
        void blockErrors(const Plane &a, const Plane &b, std::vector<uint64_t> &histogram) {
            for (int by = 0; by + 16 <= a.height; by += 16) {
                for (int bx = 0; bx + 16 <= a.width; bx += 16) {
                    int sum = 0;
                    for (int y = by; y < by + 16; y++) {
                        const uint8_t *ra = a.row(y), *rb = b.row(y);
                        for (int x = bx; x < bx + 16; x++) sum += std::abs(ra[x] - rb[x]);
                    }
                    histogram[(size_t) std::min(255, (sum + 128) / 256)]++;
                }
            }
        }

        double squaredRows(const Plane &a, const Plane &b, int from, int to) {
            Plane x = a, y = b;
            from = std::max(0, from);
            to = std::min(a.height, to);
            if (to <= from) return 0;
            x.data = a.row(from);
            y.data = b.row(from);
            x.height = y.height = to - from;
            return squared(x, y);
        }
    }

    PairQuality measureQuality(const Pictures &p, Quality q, const std::atomic<bool> &cancel, int stillFrom,
                               int stillTo) {
        PairQuality out;
        if (p.size() < 3) {
            return out;
        }
        const int w = p[0]->image().width(), h = p[0]->image().height();
        PairMotion motion;
        Pyramid small[2];
        Buffer picture, blend;
        if (!motion.resize(w, h) || !small[0].resize(w, h) || !small[1].resize(w, h) || !picture.resize(w, h)
            || !blend.resize(w, h)) {
            return out;
        }
        const Effort effort = effortOf(q);
        double sse = 0, blendSse = 0, grid = 0, repeatSse = 0, stillSse = 0, madeDetail = 0, realDetail = 0, shownSse = 0;
        int shown = 0;
        std::vector<uint64_t> blocks(256, 0);
        uint64_t hash = 14695981039346656037ull;
        for (size_t i = 0; i + 2 < p.size() && !cancel; i += 2) {
            const Image &a = p[i]->image(), &b = p[i + 2]->image(), &truth = p[i + 1]->image();
            small[0].build(a.p[0]);
            small[1].build(b.p[0]);
            if (!motion.analyse(a, small[0], b, small[1], effort, &cancel)
                || !motion.render(a, b, 0.5, picture.image(), &cancel)) {
                out.refused += cancel ? 0 : 1;
                if (!cancel) {
                    shownSse += squared(a.p[0], truth.p[0]);
                    shown++;
                }
                continue;
            }
            const Image &o = picture.image();
            const Image &m = blend.image();
            for (int k = 0; k < 3; k++) {
                for (int y = 0; y < o.p[k].height; y++) {
                    const uint8_t *row = o.p[k].row(y), *ra = a.p[k].row(y), *rb = b.p[k].row(y);
                    uint8_t *mix = m.p[k].row(y);
                    for (int x = 0; x < o.p[k].width; x++) {
                        hash = (hash ^ row[x]) * 1099511628211ull;
                        mix[x] = (uint8_t) ((ra[x] + rb[x] + 1) >> 1);
                    }
                }
            }
            sse += squared(o.p[0], truth.p[0]);
            shownSse += squared(o.p[0], truth.p[0]);
            shown++;
            blendSse += squared(m.p[0], truth.p[0]);
            grid += gridSteps(o.p[0]) - gridSteps(truth.p[0]);
            repeatSse += squared(a.p[0], truth.p[0]);   // at phase 0.5 both are as near: the earlier one, as mpv shows
            stillSse += squaredRows(o.p[0], truth.p[0], stillFrom, stillTo);
            madeDetail += detail(o.p[0]);
            realDetail += detail(truth.p[0]);
            blockErrors(o.p[0], truth.p[0], blocks);
            out.made++;
        }
        out.shownPsnr = shown > 0 ? decibels(shownSse, (double) w * h * shown) : 0;
        if (out.made > 0) {
            const double samples = (double) w * h * out.made;
            out.psnr = decibels(sse, samples);
            out.blendPsnr = decibels(blendSse, samples);
            out.grid = grid / out.made;
            out.hash = hash;
            out.repeatPsnr = decibels(repeatSse, samples);
            const int band = std::max(0, std::min(h, stillTo) - std::max(0, stillFrom));
            out.stillPsnr = band > 0 ? decibels(stillSse, (double) w * band * out.made) : 0;
            out.sharpness = realDetail > 0 ? madeDetail / realDetail : 0;
            uint64_t all = 0, broken = 0;
            for (int i = 0; i < 256; i++) {
                all += blocks[(size_t) i];
                broken += i > 20 ? blocks[(size_t) i] : 0;
            }
            out.brokenShare = all ? (double) broken / (double) all : 0;
            for (uint64_t seen = 0, i = 0; i < 256 && all; i++) {
                seen += blocks[i];
                if (seen * 100 >= all * 99) {
                    out.worstBlock = (double) i;
                    break;
                }
            }
        }
        return out;
    }

    double measurePairThreads(const Pictures &p, Quality q, int threads, double seconds,
                              const std::atomic<bool> &cancel) {
        if (!usable(p) || threads < 1) {
            return 0;
        }
        struct Work {
            PairMotion motion;
            Pyramid small[2];
            Buffer picture;
        };
        const int w = p[0]->image().width(), h = p[0]->image().height();
        std::vector<std::unique_ptr<Work>> work;
        for (int i = 0; i < threads; i++) {
            std::unique_ptr<Work> one(new Work());
            if (!one->motion.resize(w, h) || !one->small[0].resize(w, h) || !one->small[1].resize(w, h)
                || !one->picture.resize(w, h)) {
                return 0;
            }
            work.push_back(std::move(one));
        }
        TaskPool pool(threads);
        if (pool.threads() != threads) {
            return 0;   // the system has no more: nothing to compare
        }
        const Effort effort = effortOf(q);
        std::atomic<int> next{0}, done{0};
        std::mutex mutex;
        std::condition_variable finished;
        int running = threads;
        const double start = now();
        for (int i = 0; i < threads; i++) {
            pool.post(1, [&, i] {
                Work &mine = *work[(size_t) i];
                while (!cancel && now() - start < seconds) {
                    const size_t n = (size_t) next++ % (p.size() - 1);
                    const Image &a = p[n]->image(), &b = p[n + 1]->image();
                    mine.small[0].build(a.p[0]);
                    mine.small[1].build(b.p[0]);
                    if (mine.motion.analyse(a, mine.small[0], b, mine.small[1], effort, &cancel)) {
                        mine.motion.render(a, b, 0.5, mine.picture.image(), &cancel);
                    }
                    done++;
                }
                std::lock_guard<std::mutex> l(mutex);
                running--;
                finished.notify_all();
            });
        }
        std::unique_lock<std::mutex> l(mutex);
        finished.wait(l, [&running] { return running == 0; });
        const double took = now() - start;
        return cancel || took <= 0 ? 0 : done / took;
    }
}
