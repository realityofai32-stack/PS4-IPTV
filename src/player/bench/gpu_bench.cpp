#include "gpu_bench.h"

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <vector>

#include "../../platform/clock.h"
#include "../enhance/task_pool.h"

namespace bench {

    using namespace enhance;

    namespace {

        struct Work {
            PairMotion motion;
            Buffer picture, other;

            bool make(int w, int h) {
                return motion.resize(w, h) && picture.resize(w, h) && other.resize(w, h);
            }
        };

        bool same(const Image &a, const Image &b) {
            for (int i = 0; i < 3; i++) {
                for (int y = 0; y < a.p[i].height; y++) {
                    if (memcmp(a.p[i].row(y), b.p[i].row(y), (size_t) a.p[i].width) != 0) {
                        return false;
                    }
                }
            }
            return true;
        }

        bool usable(gpu::PainterState s) { return s == gpu::PainterState::Checking || s == gpu::PainterState::Working; }

        struct Rate {
            double pairs = 0;          // a second, all threads
            double workMs = 0;         // the processors' work per pair: its whole time without the waiting for the GPU
            double elsewhere = 0;      // the share of pairs the GPU searched
        };

        // pairs with all threads, each searched (by `search` where it can) and one picture drawn (by `maker` where it can)
        Rate speed(const std::vector<Image> &images, const std::vector<Pyramid> &small,
                   std::vector<std::unique_ptr<Work>> &work, PictureMaker *maker, MotionMaker *search, double seconds,
                   const std::atomic<bool> &cancel) {
            Rate out;
            TaskPool pool((int) work.size());
            if (pool.threads() != (int) work.size()) {
                return out;
            }
            std::atomic<int> next{0};
            std::mutex mutex;
            std::condition_variable finished;
            int running = (int) work.size(), done = 0, elsewhere = 0;
            double workSeconds = 0;
            const double start = clockx::monotonic();
            for (auto &w: work) {
                Work &mine = *w;
                pool.post(1, [&] {
                    int myDone = 0, myElsewhere = 0;
                    double myWork = 0;
                    while (!cancel && clockx::monotonic() - start < seconds) {
                        const size_t n = (size_t) next++ % (images.size() - 1);
                        const double began = clockx::monotonic();
                        if (mine.motion.analyse(images[n], small[n], images[n + 1], small[n + 1],
                                                effortOf(Quality::High), &cancel, search)
                            && mine.motion.render(images[n], images[n + 1], 0.5, mine.picture.image(), &cancel, maker)) {
                            myDone++;
                            myElsewhere += mine.motion.searchedElsewhere();
                            myWork += std::max(0.0, clockx::monotonic() - began - mine.motion.waitedSeconds());
                        }
                    }
                    std::lock_guard<std::mutex> l(mutex);
                    done += myDone;
                    elsewhere += myElsewhere;
                    workSeconds += myWork;
                    running--;
                    finished.notify_all();
                });
            }
            std::unique_lock<std::mutex> l(mutex);
            finished.wait(l, [&running] { return running == 0; });
            const double took = clockx::monotonic() - start;
            if (!cancel && took > 0 && done > 0) {
                out.pairs = done / took;
                out.workMs = workSeconds / done * 1000;
                out.elsewhere = (double) elsewhere / done;
            }
            return out;
        }

        // pictures with their small copies; keys of their own
        struct Scene {
            std::vector<Image> images;
            std::vector<Pyramid> small;

            bool make(const Pictures &p, uint64_t &key) {
                small.resize(p.size());
                for (size_t i = 0; i < p.size(); i++) {
                    images.push_back(p[i]->image());
                    images.back().key = ++key;
                    if (!small[i].resize(images[i].width(), images[i].height())) {
                        return false;
                    }
                    small[i].build(images[i].p[0]);
                }
                return true;
            }
        };

        // "" = the same vectors and costs in every direction searched
        std::string difference(const PairMotion &a, const PairMotion &b, int directions) {
            const size_t blocks = (size_t) a.blockColumns() * (size_t) a.blockRows();
            if (a.blockColumns() != b.blockColumns() || a.blockRows() != b.blockRows()) {
                return "another grid";
            }
            for (int d = 0; d < directions; d++) {
                for (size_t i = 0; i < blocks; i++) {
                    const Vector x = a.vectors(d)[i], y = b.vectors(d)[i];
                    if (!(x == y) || a.costs(d)[i] != b.costs(d)[i]) {
                        char text[160];
                        snprintf(text, sizeof(text), "direction %d, block %d: %d, %d cost %u, not %d, %d cost %u", d,
                                 (int) i, y.x, y.y, (unsigned) b.costs(d)[i], x.x, x.y, (unsigned) a.costs(d)[i]);
                        return text;
                    }
                }
            }
            return "";
        }
    }

    GpuSpeed measureGpu(const Pictures &p, gpu::Painter &painter, int pictures, int threads, double seconds,
                        const std::atomic<bool> &cancel) {
        GpuSpeed out;
        if (p.size() < 2 || threads < 1) {
            out.problem = "no pictures";
            return out;
        }
        const int w = p[0]->image().width(), h = p[0]->image().height();
        std::vector<Image> images;
        std::vector<Pyramid> small(p.size());
        for (size_t i = 0; i < p.size(); i++) {
            images.push_back(p[i]->image());
            images.back().key = i + 1;
            if (!small[i].resize(w, h)) {
                out.problem = "no memory";
                return out;
            }
            small[i].build(images[i].p[0]);
        }
        std::vector<std::unique_ptr<Work>> work;
        for (int i = 0; i < threads; i++) {
            work.emplace_back(new Work());
            if (!work.back()->make(w, h)) {
                out.problem = "no memory";
                return out;
            }
        }

        // every quality, both ways to treat moving detail, and the phases of 24, 25 and 30 fps on a 60 Hz screen
        Work &one = *work[0];
        int refusedInARow = 0;
        for (int n = 0; out.compared < pictures && !cancel && out.problem.empty(); n++) {
            const size_t at = (size_t) n % (images.size() - 1);
            Effort effort = effortOf((Quality) (n / 2 % QUALITIES));
            effort.broadcast = n % 2 != 0;
            if (!one.motion.analyse(images[at], small[at], images[at + 1], small[at + 1], effort, &cancel)) {
                if (++refusedInARow > 2 * (int) images.size()) {
                    out.problem = "no pair of these pictures can be used";
                }
                continue;
            }
            refusedInARow = 0;
            for (double phase: {0.5, 0.2, 0.4, 0.6, 0.8}) {
                const double before = one.motion.stepSeconds()[STEP_PICTURE];
                if (cancel || !one.motion.render(images[at], images[at + 1], phase, one.picture.image(), &cancel)) {
                    continue;
                }
                const double between = one.motion.stepSeconds()[STEP_PICTURE];
                if (!one.motion.render(images[at], images[at + 1], phase, one.other.image(), &cancel, &painter)) {
                    continue;
                }
                const double after = one.motion.stepSeconds()[STEP_PICTURE];
                out.processor.add((between - before) * 1000);
                if (one.motion.madeElsewhere()) {
                    out.graphics.add((after - between) * 1000);
                }
                if (!same(one.picture.image(), one.other.image())) {
                    out.problem = "a wrong picture was shown";
                    break;
                }
                out.stats = painter.stats();
                if (!usable(out.stats.state)) {
                    out.problem = out.stats.reason.empty() ? "it is off" : out.stats.reason;
                    break;
                }
                out.compared++;
            }
        }
        if (out.problem.empty() && !cancel) {
            out.processorPairs = speed(images, small, work, nullptr, nullptr, seconds, cancel).pairs;
            out.graphicsPairs = speed(images, small, work, &painter, nullptr, seconds, cancel).pairs;
        }
        out.stats = painter.stats();
        if (out.problem.empty() && !cancel) {
            if (!usable(out.stats.state)) {
                out.problem = out.stats.reason;
            } else if (out.graphics.count() == 0) {
                out.problem = "it drew nothing that was shown";
            }
        }
        return out;
    }

    InPlaceSpeed measureInPlace(const Pictures &p, gpu::Painter &painter, int pictures, const std::atomic<bool> &cancel) {
        InPlaceSpeed out;
        gpu::FramePool *pool = painter.framePool();
        if (pool == nullptr || !pool->counts().enabled) {
            out.problem = "no frame pool";
            return out;
        }
        if (p.size() < 2) {
            out.problem = "no pictures";
            return out;
        }
        const int w = p[0]->image().width(), h = p[0]->image().height();
        // two sources and one picture in slots of the pool, laid out as the decoder's and the processing's frames
        int slots[3] = {-1, -1, -1};
        Image frame[3];
        const gpu::FrameLayout l = gpu::FrameLayout::of(w, h);
        for (int k = 0; k < 3; k++) {
            uint8_t *base = nullptr;
            slots[k] = pool->take(k < 2 ? gpu::FramePool::SOURCE : gpu::FramePool::OUTPUT, w, h, &base);
            if (slots[k] < 0) {
                out.problem = "no slot in the frame pool";
                break;
            }
            for (int i = 0; i < 3; i++) {
                frame[k].p[i] = {base + l.at[i], (int) l.pitch[i], i ? w / 2 : w, i ? h / 2 : h};
            }
            if (k < 2) {
                copyPlane(p[k]->image().p[0], frame[k].p[0], 0, h);
                copyPlane(p[k]->image().p[1], frame[k].p[1], 0, h / 2);
                copyPlane(p[k]->image().p[2], frame[k].p[2], 0, h / 2);
                frame[k].key = 1000000 + (uint64_t) k;   // not the keys of measureGpu's pictures
            }
        }
        Pyramid small[2];
        Work one;
        if (out.problem.empty() && (!small[0].resize(w, h) || !small[1].resize(w, h) || !one.make(w, h))) {
            out.problem = "no memory";
        }
        if (out.problem.empty()) {
            small[0].build(frame[0].p[0]);
            small[1].build(frame[1].p[0]);
            const gpu::PainterStats before = painter.stats();
            for (int n = 0; out.pictures < pictures && !cancel && out.problem.empty() && n < 4 * pictures; n++) {
                Effort effort = effortOf((Quality) (n / 2 % QUALITIES));
                effort.broadcast = n % 2 != 0;
                if (!one.motion.analyse(frame[0], small[0], frame[1], small[1], effort, &cancel)) {
                    out.problem = "this pair cannot be used";
                    break;
                }
                for (double phase: {0.5, 0.2, 0.4, 0.6, 0.8}) {
                    if (cancel || !one.motion.render(frame[0], frame[1], phase, one.picture.image(), &cancel)) {
                        continue;
                    }
                    const double before = one.motion.stepSeconds()[STEP_PICTURE];
                    if (!one.motion.render(frame[0], frame[1], phase, frame[2], &cancel, &painter)) {
                        continue;
                    }
                    const double after = one.motion.stepSeconds()[STEP_PICTURE];
                    if (!same(one.picture.image(), frame[2])) {
                        out.problem = "a wrong picture was drawn in place";
                        break;
                    }
                    if (one.motion.madeElsewhere()) {
                        out.graphics.add((after - before) * 1000);
                        out.pictures++;
                    }
                }
            }
            const gpu::PainterStats after = painter.stats();
            out.direct = after.direct - before.direct;
            out.inPlace = after.inPlace - before.inPlace;
            if (out.problem.empty() && !usable(after.state)) {
                out.problem = after.reason.empty() ? "it is off" : after.reason;
            } else if (out.problem.empty() && !cancel && out.direct == 0) {
                out.problem = "no picture was drawn in place";
            }
        }
        for (int k = 0; k < 3; k++) {
            if (slots[k] >= 0) {
                pool->give(slots[k]);
            }
        }
        return out;
    }

    GpuMotionSpeed measureGpuMotion(const std::vector<const Pictures *> &sets, gpu::Painter &painter, int threads,
                                    double seconds, const std::atomic<bool> &cancel) {
        GpuMotionSpeed out;
        MotionMaker *search = painter.motion();
        if (search == nullptr || threads < 1) {
            out.problem = "the motion search is off";
            return out;
        }
        std::vector<Scene> scenes;
        uint64_t key = 0;
        int w = 0, h = 0;
        for (const Pictures *p: sets) {
            if (p == nullptr || p->size() < 2) {
                continue;
            }
            if (w == 0) {
                w = (*p)[0]->image().width();
                h = (*p)[0]->image().height();
            }
            scenes.emplace_back();
            if ((*p)[0]->image().width() != w || (*p)[0]->image().height() != h || !scenes.back().make(*p, key)) {
                out.problem = "pictures of another size, or no memory";
                return out;
            }
        }
        if (scenes.empty()) {
            out.problem = "no pictures";
            return out;
        }
        std::vector<std::unique_ptr<Work>> work;
        for (int i = 0; i < std::max(2, threads); i++) {
            work.emplace_back(new Work());
            if (!work.back()->make(w, h)) {
                out.problem = "no memory";
                return out;
            }
        }
        Work &byCpu = *work[0], &byGpu = *work[1];
        auto broken = [&]() {
            const gpu::MotionStats st = painter.motionStats();
            if (st.state != gpu::MotionState::Checking && st.state != gpu::MotionState::Working) {
                out.problem = std::string("motion search ") + gpu::motionStateName(st.state)
                              + (st.reason.empty() ? "" : ": " + st.reason);
                return true;
            }
            return false;
        };

        // 1. every quality, both ways to treat moving detail: the same scene, vectors and costs as the processor's
        // search, and the same pictures (drawn by the GPU from its vectors, by the processor from its own)
        constexpr int FROM_GPU = 16, PASSES = 4;
        for (int pass = 0; pass < PASSES && (pass == 0 || out.fromGpu < FROM_GPU) && out.problem.empty() && !cancel;
             pass++) {
            for (size_t s = 0; s < scenes.size() && out.problem.empty() && !cancel; s++) {
                const Scene &sc = scenes[s];
                for (size_t n = 0; n + 1 < sc.images.size() && out.problem.empty() && !cancel; n++) {
                    for (int q = 0; q < QUALITIES && out.problem.empty() && !cancel; q++) {
                        Effort effort = effortOf((Quality) q);
                        effort.broadcast = (n + (size_t) q + (size_t) pass) % 2 != 0;
                        const bool a = byCpu.motion.analyse(sc.images[n], sc.small[n], sc.images[n + 1], sc.small[n + 1],
                                                          effort, &cancel);
                        const bool b = byGpu.motion.analyse(sc.images[n], sc.small[n], sc.images[n + 1], sc.small[n + 1],
                                                          effort, &cancel, search);
                        if (cancel || broken()) {
                            break;
                        }
                        if (a != b) {
                            out.problem = "a change of scene that one search saw, the other not";
                            break;
                        }
                        const std::string d = difference(byCpu.motion, byGpu.motion, effort.backward ? 2 : 1);
                        if (!d.empty()) {
                            out.problem = "a wrong vector: " + d;
                            break;
                        }
                        out.pairs++;
                        const bool fromGpu = byGpu.motion.searchedElsewhere();
                        out.fromGpu += fromGpu;
                        for (double phase: {0.5, 0.25}) {
                            if (!a || cancel || !byCpu.motion.render(sc.images[n], sc.images[n + 1], phase,
                                                                   byCpu.picture.image(), &cancel)) {
                                continue;
                            }
                            if (!byGpu.motion.render(sc.images[n], sc.images[n + 1], phase, byGpu.picture.image(), &cancel,
                                                   &painter)) {
                                continue;
                            }
                            if (!same(byCpu.picture.image(), byGpu.picture.image())) {
                                out.problem = "a wrong picture from the GPU's vectors";
                                break;
                            }
                            out.pictures += fromGpu;
                        }
                    }
                }
            }
        }

        // 2. one pair's search on one thread, nothing beside it: the processor's, then the graphics processor's
        for (int way = 0; way < 2 && out.problem.empty() && !cancel; way++) {
            const double start = clockx::monotonic();
            for (size_t n = 0; !cancel && clockx::monotonic() - start < seconds / 2; n++) {
                const Scene &sc = scenes[n % scenes.size()];
                const size_t at = n / scenes.size() % (sc.images.size() - 1);
                const double began = clockx::monotonic();
                const bool made = byGpu.motion.analyse(sc.images[at], sc.small[at], sc.images[at + 1], sc.small[at + 1],
                                                     effortOf(Quality::High), &cancel, way ? search : nullptr);
                const double took = clockx::monotonic() - began;
                if (!made || cancel) {
                    continue;
                }
                if (way == 0) {
                    out.processorSearch.add(took * 1000);
                } else if (byGpu.motion.searchedElsewhere()) {
                    out.graphicsSearch.add(took * 1000);
                    out.graphicsWork.add(std::max(0.0, took - byGpu.motion.waitedSeconds()) * 1000);
                }
            }
            if (way == 1 && broken()) {
                break;
            }
        }

        // 3. with all threads, both drawing on the GPU: the processor's search, then the graphics processor's
        if (out.problem.empty() && !cancel) {
            std::vector<std::unique_ptr<Work>> all;
            for (int i = 0; i < threads; i++) {
                all.push_back(std::move(work[(size_t) i]));
            }
            const Scene &sc = scenes[0];
            const Rate a = speed(sc.images, sc.small, all, &painter, nullptr, seconds, cancel);
            const Rate b = speed(sc.images, sc.small, all, &painter, search, seconds, cancel);
            out.processorPairs = a.pairs;
            out.processorPairWork = a.workMs;
            out.graphicsPairs = b.pairs;
            out.graphicsPairWork = b.workMs;
            out.graphicsShare = b.elsewhere;
            broken();
        }
        out.stats = painter.motionStats();
        if (out.problem.empty() && !cancel) {
            if (out.fromGpu == 0) {
                out.problem = "the GPU's vectors were never used";
            } else if (out.graphicsSearch.count() == 0) {
                out.problem = "the GPU searched nothing alone";
            }
        }
        return out;
    }

    GpuRestoreSpeed measureGpuRestore(const Pictures &p, gpu::Painter &painter, int timed,
                                      const std::atomic<bool> &cancel) {
        GpuRestoreSpeed r;
        if (p.empty()) {
            r.problem = "no pictures";
            return r;
        }
        const int w = p[0]->image().width(), h = p[0]->image().height();
        enhance::Buffer out, twin;
        if (!out.resize(w, h) || !twin.resize(w, h)) {
            r.problem = "no memory";
            return r;
        }
        // The painter keeps copies of sources by key ("the same key = the same pixels"): every set of pictures gets
        // keys of its own. NG18-FIX1: the console's gpu-restore gave the clean film the dark film's keys, and the
        // painter restored the dark film's copy it still kept ("clean film: plane 0, 0 x 0: 63, not 16").
        static std::atomic<uint64_t> sets{0};
        const uint64_t keys = 0x18000000u + (sets.fetch_add(1, std::memory_order_relaxed) + 1) * 0x10000u;
        auto source = [&p, keys](size_t i) {
            enhance::Image image = p[i % p.size()]->image();
            image.key = keys + i % p.size();
            return image;
        };
        for (size_t i = 0; i < std::min<size_t>(4, p.size()); i++) {
            const enhance::Image &y = p[i]->image();
            const double start = clockx::monotonic();
            const restoration::Defects d = restoration::measure(y.p[0].data, y.p[0].stride, w, h);
            r.measure.add((clockx::monotonic() - start) * 1000);
            if (i == 0) {
                r.defects = d;
                r.measured = restoration::strengthOf(restoration::wanted(d, restoration::Levels()), w, h);
            }
        }
        restoration::Levels strongestLevels;
        strongestLevels.smooth = 3;
        strongestLevels.block = 2;
        const restoration::Strength weakest = restoration::strengthOf(restoration::Levels(), w, h),
                strongest = restoration::strengthOf(strongestLevels, w, h);
        const restoration::Strength *const strengths[3] = {&weakest, &strongest, &r.measured};
        enhance::Timings *const timings[3] = {&r.weakest, &r.strongest, &r.chosen};
        // NG18-FIX1: footage measured clean is shown as it is: no work for the graphics processor to measure
        const int kinds = r.measured.any() ? 3 : 2;
        enhance::TaskPool &pool = enhance::TaskPool::shared();
        std::vector<uint32_t> cells, colours, corr;
        // whole pictures against the processor's twin (rows shared by the pool's threads), NG18-FIX1: the coarse
        // colour stage too, each stage after the one before (restoration::restorePicture, in parts)
        for (int k = 0; k < kinds && r.problem.empty() && !cancel; k++) {
            for (size_t i = 0; i < std::min<size_t>(2, p.size()) && r.problem.empty() && !cancel; i++) {
                enhance::RestoreJob job;
                job.from = source(i);
                job.out = out.image();
                job.strength = *strengths[k];
                if (!painter.restore(job, &cancel)) {
                    r.problem = cancel ? "" : "the graphics processor did not restore a picture: "
                                              + painter.restoreStats().reason;
                    break;
                }
                const enhance::Image &f = job.from, &t = twin.image();
                constexpr int SLICES = 24;
                pool.parallel(3 * SLICES, [&](int n) {
                    const int c = n / SLICES;
                    int a, b;
                    enhance::sliceRows(t.p[c].height, SLICES, n % SLICES, 1, a, b);
                    if (c == 0) {
                        restoration::lumaRows(f.p[0].data, f.p[0].stride, w, h, t.p[0].data, t.p[0].stride,
                                              job.strength, a, b);
                    } else {
                        restoration::chromaRows(f.p[c].data, f.p[c].stride, w / 2, h / 2, f.p[0].data, f.p[0].stride,
                                                t.p[c].data, t.p[c].stride, job.strength, a, b);
                    }
                });
                if (job.strength.coarseOn()) {
                    const int CW = restoration::cellsX(w), CH = restoration::cellsY(h);
                    cells.resize((size_t) CW * CH);
                    colours.resize(cells.size());
                    corr.resize(cells.size());
                    const restoration::Plane planes[3] = {{t.p[0].data, t.p[0].stride}, {t.p[1].data, t.p[1].stride},
                                                          {t.p[2].data, t.p[2].stride}};
                    pool.parallel(SLICES, [&](int n) {
                        int a, b;
                        enhance::sliceRows(CH, SLICES, n, 1, a, b);
                        restoration::cellRows(planes, w, h, cells.data(), colours.data(), a, b);
                    });
                    pool.parallel(SLICES, [&](int n) {
                        int a, b;
                        enhance::sliceRows(CH, SLICES, n, 1, a, b);
                        restoration::coarseRows(cells.data(), colours.data(), w, h, job.strength, corr.data(), a, b);
                    });
                    pool.parallel(2 * SLICES, [&](int n) {
                        int a, b;
                        enhance::sliceRows(h / 2, SLICES, n % SLICES, 1, a, b);
                        restoration::applyRows(planes[1 + n / SLICES], 1 + n / SLICES, w, h, cells.data(),
                                               colours.data(), corr.data(), job.strength, a, b);
                    });
                }
                for (int c = 0; c < 3 && r.problem.empty(); c++) {
                    const enhance::Plane &a = out.image().p[c], &b = t.p[c];
                    for (int y = 0; y < a.height && r.problem.empty(); y++) {
                        if (memcmp(a.row(y), b.row(y), (size_t) a.width) != 0) {
                            int x = 0;
                            while (a.row(y)[x] == b.row(y)[x]) x++;
                            r.problem = "plane " + std::to_string(c) + ", " + std::to_string(x) + " x "
                                        + std::to_string(y) + ": " + std::to_string(a.row(y)[x]) + ", not "
                                        + std::to_string(b.row(y)[x]);
                        }
                    }
                }
                r.compared += r.problem.empty();
            }
        }
        // its cost
        for (int k = 0; k < kinds && r.problem.empty() && !cancel; k++) {
            for (int i = 0; i < timed && !cancel; i++) {
                enhance::RestoreJob job;
                job.from = source((size_t) i);
                job.out = out.image();
                job.strength = *strengths[k];
                double work = 0;
                job.work = &work;
                const double start = clockx::monotonic();
                if (!painter.restore(job, &cancel)) {
                    if (!cancel) r.problem = "a picture was not restored: " + painter.restoreStats().reason;
                    break;
                }
                timings[k]->add(work * 1000);
                if (k == 1) r.whole.add((clockx::monotonic() - start) * 1000);
            }
        }
        r.stats = painter.restoreStats();
        return r;
    }
}
