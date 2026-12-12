#include "session.h"
#include "capture.h"

#include <algorithm>
#include <chrono>
#include <atomic>
#include <cmath>
#include <cstring>
#include <exception>
#include <functional>
#include <limits>
#include <new>
#include <utility>

#if defined(V7_ENHANCE_AVX)
#include <cpuid.h>
#endif

#include "../../platform/clock.h"
#include "../../platform/log.h"
#include "../../platform/termination.h"
#include "../../platform/thread_tuning.h"

namespace enhance {

    namespace {

        constexpr size_t STACK_BYTES = 512 * 1024;
        constexpr int FILTER_ROOM = 3;   // pictures on their way when only restoration runs
        constexpr int MEASURE_EVERY = 4;   // NG18: one picture in so many has its defects measured
        constexpr auto LIVE_WAIT = std::chrono::milliseconds(5);
        // NG18: a live source picture being restored is waited for longer (the graphics processor's few ms, in turn
        // with the drawing): shown without it, it would stand out from the pictures around it
        constexpr auto RESTORE_LIVE_WAIT = std::chrono::milliseconds(40);
        constexpr double NONE = std::numeric_limits<double>::quiet_NaN();

        double now() {
            return clockx::monotonic();   // std::chrono::steady_clock counts processor time on the PS4
        }

        // NG15: two pictures' brightness the same to the byte (a still scene, a cartoon drawn on twos). Stops at the
        // first difference: for moving pictures it costs a few rows.
        bool samePixels(const Plane &a, const Plane &b) {
            if (a.width != b.width || a.height != b.height || a.data == nullptr || b.data == nullptr) {
                return false;
            }
            for (int y = 0; y < a.height; y++) {
                if (memcmp(a.row(y), b.row(y), (size_t) a.width) != 0) {
                    return false;
                }
            }
            return true;
        }

        Image imageOf(const V7VideoPicture &v) {
            Image img;
            for (int i = 0; i < 3; i++) {
                img.p[i] = {v.data[i], v.stride[i], i ? (v.width + 1) / 2 : v.width, i ? (v.height + 1) / 2 : v.height};
            }
            return img;
        }

        // Work memory that is used again (also after a seek): a few objects of one size.
        template<typename T>
        class Spare {
        public:
            std::unique_ptr<T> take(int width, int height) {
                {
                    std::lock_guard<std::mutex> l(mutex);
                    if (width == w && height == h && !items.empty()) {
                        std::unique_ptr<T> t = std::move(items.back());
                        items.pop_back();
                        return t;
                    }
                }
                std::unique_ptr<T> t(new(std::nothrow) T());
                return t != nullptr && t->resize(width, height) ? std::move(t) : nullptr;
            }

            void give(std::unique_ptr<T> t, int width, int height) {
                if (t == nullptr) {
                    return;
                }
                std::lock_guard<std::mutex> l(mutex);
                if (width != w || height != h) {
                    items.clear();
                    w = width;
                    h = height;
                }
                if (items.size() < 12) {
                    try {
                        items.push_back(std::move(t));
                    } catch (const std::bad_alloc &) {
                        // Spare storage is optional.
                    }
                }
            }

        private:
            std::mutex mutex;
            std::vector<std::unique_ptr<T>> items;
            int w = 0, h = 0;
        };

        Spare<PairMotion> &spareMotion() {
            static auto *s = new Spare<PairMotion>();   // never destroyed: threads may still use it while the app closes
            return *s;
        }

        Spare<Pyramid> &spareSmall() {
            static auto *s = new Spare<Pyramid>();
            return *s;
        }
    }

    struct VideoSession::Picture {
        const V7VideoFrames *frames;
        void *source, *filtered = nullptr;
        double time = NONE;
        int w, h;
        bool restore = false;              // NG18: restored into `filtered` by the Restorer
        bool clean = false;                // NG18-FIX1: ... or nothing to correct: shown as decoded (no GPU work)
        restoration::Strength strength;    // ... with this (feeder, before `ready`)
        bool live = false;
        bool wantsSmall = false;
        Image from, image;                 // its own pixels, and what is shown (and read by pairs)
        std::unique_ptr<Pyramid> small;
        double work = 0;                   // seconds, for this picture
        std::shared_ptr<Pair> pair;        // given to the pool once this picture (its second one) is ready
        bool ready = false, filterReady = false;

        Picture(const V7VideoFrames *frames, void *source, int w, int h) : frames(frames), source(source), w(w), h(h) {}

        Picture(const Picture &) = delete;

        ~Picture() {
            spareSmall().give(std::move(small), w, h);
            if (filtered != nullptr) {
                frames->release(filtered);
            }
            frames->release(source);
        }

        void *shown() const { return filterReady ? filtered : source; }
    };

    struct VideoSession::Pair {
        struct Output {
            void *frame = nullptr;
            Image image;
            double phase = 0;
            bool made = false, ready = false, elsewhere = false;   // elsewhere: drawn by the PictureMaker
        };

        const V7VideoFrames *frames;
        std::shared_ptr<Picture> first, second;
        Quality quality = Quality::High;
        uint64_t number = 0;
        std::vector<Output> outputs;
        bool cut = false, failed = false;  // another scene; no memory
        bool live = false, sports = false, late = false;
        Stop cancelled{false};
        double seconds = 0, firstPhaseSeconds = 0, steps[STEPS] = {};
        double waited = 0;   // of seconds: this worker only waited for the PictureMaker
        double posted = 0, began = 0;      // now(): handed to the pool, a worker started it
        bool done = false;

        explicit Pair(const V7VideoFrames *frames) : frames(frames) {}

        Pair(const Pair &) = delete;

        ~Pair() {
            for (Output &o: outputs) {
                if (o.frame != nullptr) {
                    frames->release(o.frame);
                }
            }
        }
    };

    static std::atomic<bool> prepared{false};

    bool processingPrepared() { return prepared; }

    bool prepareProcessing() {
        prepared = true;
        try {
            spareMotion();
            spareSmall();
            return TaskPool::shared().threads() > 0;
        } catch (const std::bad_alloc &) {
            return false;   // tried again when the filter starts
        }
    }

    bool VideoSession::supported() {
#if defined(V7_ENHANCE_AVX)
        // The pixel code (CMakeLists.txt) is built for AVX: the processor must have it, and the system must keep its
        // registers. This file is not built for it, so nothing can run before the question is answered.
        unsigned a, b, c, d;
        if (!__get_cpuid(1, &a, &b, &c, &d) || (c & bit_AVX) == 0 || (c & bit_OSXSAVE) == 0) {
            return false;
        }
        unsigned low, high;
        __asm__ volatile("xgetbv" : "=a"(low), "=d"(high) : "c"(0));
        (void) high;
        return (low & 6) == 6;
#else
        return true;
#endif
    }

    VideoSession::VideoSession(const V7VideoFrames &f, int width, int height, bool format, TaskPool &tasks)
            : frames(f), w(width), h(height), processor(supported()),
              usable(format && processor && width >= MIN_WIDTH && height >= MIN_HEIGHT && width <= MAX_WIDTH
                     && height <= MAX_HEIGHT),
              pool(tasks), grid(NONE) {
        // NG28: a picture larger than 1080p reaches the filter only when the graphics processor could not halve it
        const Idle idle = usable ? Idle::None : !processor ? Idle::Unavailable
                        : width > MAX_WIDTH || height > MAX_HEIGHT ? Idle::Large : Idle::Format;
        sessionId = Control::get().beginSession(idle, std::max(1, pool.threads()));
        LOG_I("motion", "filter session %llu configured: %dx%d, usable=%d, workers=%d",
              (unsigned long long) sessionId, w, h, usable, pool.threads());
        exitflow::step(exitflow::Step::SessionReady);
    }

    VideoSession::~VideoSession() {
        stop = true;
        for (const auto &pair: pairs) pair->cancelled = true;
        {
            std::lock_guard<std::mutex> l(mutex);
            quitting = true;
        }
        changed.notify_all();
        if (feeding) {
            pthread_join(feeder, nullptr);
        }
        {
            std::unique_lock<std::mutex> l(mutex);
            changed.wait(l, [this] { return jobs == 0; });
        }
        // nobody else is left: every frame is released here
        items.clear();
        held.reset();
        waiting.clear();
        for (auto &p: pictures) {
            p->pair.reset();
        }
        pairs.clear();
        pictures.clear();
        Control::get().endSession(sessionId);
    }

    bool VideoSession::wantsInput() const {
        return groups + (held ? 1 : 0) < room;
    }

    bool VideoSession::ready(const Item &item) const {
        if (item.last && item.reportPair && !item.reportPair->done && !item.reportPair->late) return false;
        return item.pair ? item.pair->late || item.pair->done
                           || (!item.last && item.pair->outputs[item.output].ready) : item.source->ready;
    }

    int VideoSession::ahead() const {
        std::lock_guard<std::mutex> l(mutex);
        int n = 0;
        for (const Item &i: items) {
            if (!ready(i)) {
                break;
            }
            n += i.last;
        }
        return n;
    }

    // Releases the frames nobody else uses any more. A reference only this list holds cannot be copied by another
    // thread any more.
    void VideoSession::collect() {
        auto unused = [](const auto &p) { return p.use_count() == 1; };
        pairs.erase(std::remove_if(pairs.begin(), pairs.end(), unused), pairs.end());   // they use pictures: first
        pictures.erase(std::remove_if(pictures.begin(), pictures.end(), unused), pictures.end());
    }

    void VideoSession::push(void *raw) {
        std::shared_ptr<Picture> p;
        try {
            pictures.reserve(pictures.size() + 1);
            p = std::make_shared<Picture>(&frames, raw, w, h);
        } catch (const std::bad_alloc &) {
            frames.release(raw);   // lost: there is no memory to keep it
            return;
        }
        pictures.push_back(p);

        // Either the whole picture is taken, or (no memory) nothing of it: an item whose pair never runs would hold up
        // mpv for ever. Frames of what is dropped are released by collect(), on this thread.
        const size_t count = items.size();
        const int before = groups;
        const std::shared_ptr<Picture> previousHeld = held;
        const std::shared_ptr<Pair> previousFirst = firstPair;
        try {
            accept(p, raw);
        } catch (const std::bad_alloc &) {
            items.resize(count);
            groups = before;
            held = previousHeld;
            firstPair = previousFirst;
            p->pair.reset();
            grid = NONE;
            LOG_W("motion", "no memory for a video picture: it is left out");
        }
    }

    void *VideoSession::makeFrame(void *like, int kind) {
        if (const Control::FrameFactory factory = Control::get().factory()) {
            if (void *f = factory(like, w, h, kind)) {
                return f;
            }
        }
        return frames.create(frames.context, like);
    }

    void VideoSession::accept(const std::shared_ptr<Picture> &p, void *raw) {
        bool bypass;
        double hz;
        Rung rung = Control::get().active(bypass, hz);
        p->live = rung.settings.live;
        bool feederFull = false;
        if (p->live) {
            std::lock_guard<std::mutex> l(mutex);
            feederFull = waiting.size() >= LIVE_LOOKAHEAD;
        }
        V7VideoPicture view{};
        const bool pixels = usable && frames.view(frames.context, raw, &view) != 0;
        if (bypass || !pixels) {
            rung = Rung();
        }
        Settings a = rung.settings;
        p->time = frames.time(raw);
        const double priorFps = p->live ? cadence.fps() : 0;
        const double maxGap = priorFps > 0 ? std::clamp(1.8 / priorFps, 0.05, MAX_GAP) : MAX_GAP;
        const bool continuous = cadence.add(p->time, maxGap);
        const double fps = cadence.fps();
        if (!continuous) {
            grid = NONE;
        }

        Idle idle = Idle::None;
        const bool want = a.smooth != Smooth::Off && std::isfinite(p->time);
        const bool progressive = want && !frames.interlaced(raw);
        if (newInput) {
            exitflow::step(exitflow::Step::FirstInput);
            LOG_I("motion", "filter session %llu first input: pts=%.6f live=%d cadence=%d refresh=%.3f restoration=%d",
                  (unsigned long long) sessionId, p->time, p->live, static_cast<int>(a.smooth), hz, a.restore);
            priming = !p->live && pixels && progressive && w >= 128 && h >= 128;
            newInput = false;
        }
        priming = priming && progressive && continuous && pixels && fps <= MAX_SMOOTH_FPS;
        if (!priming) firstPair.reset();
        if (!processor) {
            idle = Idle::Unavailable;
        } else if (bypass) {
            idle = Idle::Paused;
        } else if (!pixels) {
            idle = Idle::Format;
        } else if (want && !progressive) {
            idle = Idle::Interlaced;
        } else if (want && fps > MAX_SMOOTH_FPS) {
            idle = Idle::AlreadySmooth;
        } else if (want && (memoryFailed || w < 128 || h < 128)) {
            idle = memoryFailed ? Idle::Memory : Idle::Format;
        } else if (want && (long) w * h > MAX_PROCESSOR_PIXELS && !Control::get().makerDraws()) {
            idle = Idle::NeedsGpu;   // NG15: the processor alone cannot keep this up: the source's own cadence
        }
        // until the pace is known nothing is made between (a 50 fps stream would be interpolated for a moment)
        const bool smoothing = want && fps > 0 && idle == Idle::None;

        if (pixels) {
            p->from = p->image = imageOf(view);
        }
        // NG18: every picture of a stream is restored (also live ones while the feeder is full: unlike NG17's
        // processor filters this is the graphics processor's work), or, when nothing can restore them, none is
        if (a.restore && pixels) {
            Restorer *const restorer = Control::get().restorer();
            const bool can = restorer != nullptr && restorer->usable() && w >= 64 && h >= 64 && w % 8 == 0;
            if (can != restoreLogged) {
                LOG_I("motion", "filter session %llu: picture restoration %s", (unsigned long long) sessionId,
                      can ? "on the graphics processor" : "not possible (it needs the graphics processor): pictures "
                      "are shown as they are");
                restoreLogged = can;
            }
            V7VideoPicture target{};
            if (can) {
                p->filtered = makeFrame(raw, FRAME_OUTPUT);
                if (p->filtered != nullptr && frames.view(frames.context, p->filtered, &target) != 0) {
                    p->restore = true;
                    p->image = imageOf(target);
                } else if (p->filtered != nullptr) {
                    frames.release(p->filtered);
                    p->filtered = nullptr;
                }
            }
            if (!p->restore) {
                Control::get().updateForSession(sessionId, [](Stats &st) { st.unrestored++; });
            }
        }
        p->wantsSmall = smoothing && !feederFull;

        // what is shown until this picture's time
        std::vector<Item> added;
        auto show = [&added](const std::shared_ptr<Picture> &picture, double time, bool substitute = false) {
            Item i;
            i.source = picture;
            i.time = time;
            i.substitute = substitute;
            added.push_back(i);
        };
        std::shared_ptr<Pair> pair;
        const bool backlog = feederFull || (p->live && (pairs.size() >= LIVE_LOOKAHEAD || (held && !held->wantsSmall)));
        if (held) {
            if (smoothing && continuous) {
                const std::vector<Instant> plan = instants(held->time, p->time, a.smooth, hz, grid, fps);
                if (!backlog) {
                    try {
                        pair = std::make_shared<Pair>(&frames);
                        pair->outputs.reserve(plan.size());
                        pairs.push_back(pair);
                    } catch (const std::bad_alloc &) {
                        pair.reset();
                    }
                }
                for (const Instant &at: plan) {
                    if (at.phase <= 0) {
                        show(held, at.time);
                        continue;
                    }
                    Pair::Output o;
                    V7VideoPicture target{};
                    if (pair && at.phase < 1) {
                        o.phase = at.phase;
                        o.frame = makeFrame(held->source, FRAME_OUTPUT);
                        if (o.frame != nullptr && frames.view(frames.context, o.frame, &target) == 0) {
                            frames.release(o.frame);
                            o.frame = nullptr;
                        }
                    }
                    if (o.frame == nullptr) {   // nothing can be made here: the nearer source picture
                        show(at.phase <= 0.5 ? held : p, at.time, true);
                        continue;
                    }
                    o.image = imageOf(target);
                    pair->outputs.push_back(o);
                    Item i;
                    i.pair = pair;
                    i.output = pair->outputs.size() - 1;
                    i.time = at.time;
                    added.push_back(i);
                }
                if (pair && !pair->outputs.empty()) {
                    pair->first = held;
                    pair->second = p;
                    pair->quality = rung.quality;
                    pair->live = p->live;
                    pair->sports = a.sports;
                    pair->number = ++pairNumber;
                    p->pair = pair;
                    if (priming && !firstPair) firstPair = pair;
                }
            } else {
                grid = NONE;
                show(held, held->time);
            }
            held.reset();
        }
        if (smoothing) {
            held = p;
        } else {
            show(p, p->time);
        }
        if (!added.empty()) {
            Item &last = added.back();
            last.last = true;
            last.backlog = backlog && !pair && smoothing && continuous;
            last.interval = fps > 0 ? 1 / fps : 0;
            last.worked = p;
            last.reportPair = p->pair;
            groups++;
            items.insert(items.end(), added.begin(), added.end());
        }
        room = priming ? std::max(5, pool.threads() + 2) : smoothing ? (p->live ? LIVE_LOOKAHEAD : pool.threads() + 2)
                      : p->restore ? FILTER_ROOM : 1;

        const int queued = groups + (held ? 1 : 0);
        const double behind = smoothing && fps > 0 ? (double) std::max(0, queued - 1) / fps * 1000 : 0;
        Control::get().updateForSession(sessionId, [=](Stats &st) {
            st.input++;
            st.idle = idle;
            st.sourceFps = fps;
            st.delayMs = std::max(st.delayMs * 0.98, behind);
            st.maxBuffered = std::max(st.maxBuffered, queued);
        });

        if (!p->restore && !p->wantsSmall && !p->pair) {
            std::lock_guard<std::mutex> l(mutex);
            p->ready = true;
            return;
        }
        if (!feeding) {
            exitflow::step(exitflow::Step::FeederCreate);
            pthread_attr_t attr;
            if (pthread_attr_init(&attr) == 0) {
                pthread_attr_setstacksize(&attr, STACK_BYTES);
                feeding = pthread_create(&feeder, &attr, &VideoSession::feed, this) == 0;
                pthread_attr_destroy(&attr);
            }
        }
        if (!feeding) {   // no thread: slower, never wrong
            prepare(*p);
            finishPicture(p);
            return;
        }
        {
            std::lock_guard<std::mutex> l(mutex);
            waiting.push_back(p);
        }
        changed.notify_all();
    }

    void *VideoSession::feed(void *self) {
        VideoSession &s = *static_cast<VideoSession *>(self);
        exitflow::step(exitflow::Step::FeederStart);
        threads::background(threads::FEEDER);
        bool first = true;
        for (;;) {
            std::shared_ptr<Picture> p;
            {
                std::unique_lock<std::mutex> l(s.mutex);
                s.changed.wait(l, [&s] { return s.quitting || !s.waiting.empty(); });
                if (s.quitting) {
                    return nullptr;
                }
                p = std::move(s.waiting.front());
                s.waiting.pop_front();
            }
            if (std::exchange(first, false)) exitflow::step(exitflow::Step::FirstPrepare);
            s.prepare(*p);
            s.finishPicture(p);
        }
    }

    void VideoSession::prepare(Picture &p) {
        const double start = now();
        static std::atomic<uint64_t> keys{0};
        if (p.restore) {
            restoreOne(p, keys.fetch_add(1, std::memory_order_relaxed) + 1);
        }
        if (p.wantsSmall) {
            p.small = spareSmall().take(w, h);
            if (p.small) {
                p.small->build(p.image.p[0]);
            }
        }
        // its pixels are final: they can be told apart from every other picture's
        p.image.key = keys.fetch_add(1, std::memory_order_relaxed) + 1;
        p.work = now() - start;
        const double ms = p.work * 1000;
        Control::get().updateForSession(sessionId, [ms](Stats &st) { st.filter.add(ms); });
    }

    // NG18: the feeder's (pictures in order): measure some, choose the strength, restore on the graphics processor
    void VideoSession::restoreOne(Picture &p, uint64_t sourceKey) {
        restoration::Defects d;
        if (restoreCount++ % MEASURE_EVERY == 0) {
            d = restoration::measure(p.from.p[0].data, p.from.p[0].stride, w, h);
        }
        const restoration::Strength strength = adaptive.next(d, w, h);
        p.strength = strength;
        Restorer *const restorer = Control::get().restorer();
        RestoreJob job;
        job.from = p.from;
        job.from.key = sourceKey;
        job.out = p.image;
        job.strength = strength;
        double waited = 0;
        job.waited = &waited;
        // NG18-FIX1: clean footage (measured: nothing to correct) is restoration's result as it is
        const bool clean = !strength.any();
        const double start = now();
        const bool done = !clean && restorer != nullptr && restorer->restore(job, &stop);
        const double ms = (now() - start) * 1000;
        if (clean) {
            p.image = p.from;
            p.clean = true;
        } else if (done) {
            p.filterReady = true;
        } else {
            p.image = p.from;   // shown as it is (`filtered` stays unused until the picture is released)
            if (!stop.load(std::memory_order_relaxed) && restoreFailures++ == 0) {
                LOG_W("motion", "filter session %llu: a picture could not be restored (%s)",
                      (unsigned long long) sessionId,
                      restorer != nullptr && restorer->usable() ? "busy" : "the graphics processor no longer restores");
            }
        }
        const restoration::Defects average = adaptive.last();
        const bool changedStrength = strength != lastStrength;
        lastStrength = strength;
        if (changedStrength) {
            LOG_I("motion", "filter session %llu restoration: %s", (unsigned long long) sessionId,
                  restoration::describe(average, strength).c_str());
        }
        Control::get().updateForSession(sessionId, [=](Stats &st) {
            if (clean) {
                st.clean++;
            } else if (done) {
                st.restored++;
                st.restore.add(ms);
            } else {
                st.unrestored++;
            }
            st.strength = strength;
            st.defects = average;
        });
    }

    void VideoSession::finishPicture(const std::shared_ptr<Picture> &p) {
        std::shared_ptr<Pair> pair;
        {
            std::lock_guard<std::mutex> l(mutex);
            p->ready = true;
            pair = std::move(p->pair);
            p->pair.reset();
            jobs += pair ? 1 : 0;
        }
        changed.notify_all();
        if (!pair) {
            return;
        }
        const uint64_t order = pair->number;
        pair->posted = now();
        auto task = [this, pair]() mutable {
            try {
                render(*pair);
            } catch (const std::bad_alloc &) {
                pair->failed = true;
                LOG_W("motion", "motion scratch allocation failed while preparing a frame pair");
            }
            {
                std::lock_guard<std::mutex> l(mutex);
                pair->done = true;
            }
            // mpv's thread releases it, not this one: its frames are FFmpeg's. The session may end right after jobs
            // becomes 0, so nothing of it is touched after that.
            pair.reset();
            std::lock_guard<std::mutex> l(mutex);
            jobs--;
            changed.notify_all();   // with the mutex: the session cannot be destroyed before this returned
        };
        try {
            pool.post(order, task);
        } catch (const std::bad_alloc &) {
            task();
        }
    }

    void VideoSession::render(Pair &pair) {
        if (stop.load(std::memory_order_relaxed) || pair.cancelled.load(std::memory_order_relaxed)) {
            return;
        }
        if (pair.number == 1) exitflow::step(exitflow::Step::FirstPair);
        const double start = now();
        pair.began = start;
        std::unique_ptr<PairMotion> motion;
        if (pair.first->small && pair.second->small) {
            motion = spareMotion().take(w, h);
        }
        if (!motion) {
            pair.failed = true;
            return;
        }
        TaskPool *helpers = &pool;   // one pointer: the function needs no memory of its own
        motion->setSplit([helpers](int n, const std::function<void(int)> &f) { helpers->parallel(n, f); });
        Effort effort = effortOf(pair.quality);
        effort.broadcast = pair.live || pair.sports;
        PictureMaker *const maker = Control::get().maker();
        const bool scene = motion->analyse(pair.first->image, *pair.first->small, pair.second->image,
                                           *pair.second->small, effort, &pair.cancelled,
                                           maker != nullptr ? maker->motion() : nullptr);
        const bool searchedElsewhere = motion->searchedElsewhere();
        const bool kept = scene && motion->keptAsScene();
        const bool still = scene && samePixels(pair.first->image.p[0], pair.second->image.p[0]);
        uint64_t calculated = 0;
        for (size_t i = 0; i < pair.outputs.size(); ++i) {
            Pair::Output &o = pair.outputs[i];
            o.made = scene && !pair.cancelled.load(std::memory_order_relaxed)
                     && motion->render(pair.first->image, pair.second->image, o.phase, o.image, &pair.cancelled, maker);
            o.elsewhere = o.made && motion->madeElsewhere();
            calculated += o.made;
            if (o.made && calculated == 1) pair.firstPhaseSeconds = now() - start;
            if (o.made && i + 1 < pair.outputs.size()) {
                // The consumer can present this phase while the same worker
                // reconstructs the next. Pair-wide timing still ends at done.
                std::lock_guard<std::mutex> l(mutex);
                o.ready = true;
                changed.notify_all();
            }
        }
        const bool searched = !pair.cancelled.load(std::memory_order_relaxed);
        if (calculated || searched) {
            Control::get().updateForSession(sessionId, [calculated, searched, searchedElsewhere, still, kept](Stats &st) {
                st.calculated += calculated;
                st.keptScenes += kept;
                st.searched += searched;
                st.searchedElsewhere += searchedElsewhere;
                st.stillPairs += still;
            });
        }
        pair.cut = !scene && !pair.cancelled.load(std::memory_order_relaxed);
        std::copy(motion->stepSeconds(), motion->stepSeconds() + STEPS, pair.steps);
        pair.waited = motion->waitedSeconds();
        spareMotion().give(std::move(motion), w, h);
        pair.seconds = now() - start;
    }

    void VideoSession::countOutput(double time, bool generated, bool fullQuality, bool elsewhere, bool substitute,
                                   bool sceneCut) {
        if (!(time >= secondStart && time < secondStart + 5)) {   // the first one, or a seek
            secondStart = time;
            second = 0;
        }
        second++;
        double fps = -1;
        if (time - secondStart >= 1) {
            fps = (double) (second - 1) / (time - secondStart);
            secondStart = time;
            second = 1;
        }
        Control::get().updateForSession(sessionId, [=](Stats &st) {
            st.output++;
            st.generated += generated;
            st.generatedHigh += fullQuality;
            st.generatedElsewhere += elsewhere;
            st.repeated += substitute;
            st.cutSubstitutes += sceneCut && substitute;
            if (fps >= 0) {
                st.outputFps = fps;
            }
        });
    }

    // the last picture of a push(): how long mpv waited for all of them, and what they cost
    bool VideoSession::takeReport(const Item &item) {
        const double waitedFor = waited;
        waited = 0;
        const bool deadline = std::exchange(liveMiss, false) || item.backlog;
        if (deadline) {
            Control::get().updateForSession(sessionId, [](Stats &st) { st.liveMisses++; });
        }
        const Pair *report = item.reportPair && !item.reportPair->late ? item.reportPair.get() : nullptr;
        if (report) {
            const Pair &pair = *report;
            if (pair.seconds > 0) {
                Control::get().pairDone(pair.seconds * 1000, pair.steps, sessionId, pair.firstPhaseSeconds * 1000);
            }
            if (pair.cut) {
                Control::get().updateForSession(sessionId, [](Stats &st) { st.cuts++; });
            }
        }
        if (item.interval <= 0 || !item.worked
            || (!deadline && !item.worked->restore && !item.worked->wantsSmall)) {
            return false;   // nothing was done here, or the pace is not known yet
        }
        Sample sample;
        sample.interval = item.interval;
        sample.waited = waitedFor;
        sample.missedDeadline = deadline;
        // pairs are shared by the pool; without them a picture's preparation has to be done in its time
        sample.threads = item.reportPair ? std::max(1, pool.threads()) : 1;
        if (item.worked->live) sample.threads = std::min(sample.threads, LIVE_LOOKAHEAD - 1);
        const int inQueue = groups, complete = ahead();
        Control::get().updateForSession(sessionId, [=](Stats &st) {
            st.queued = st.queued <= 0 ? inQueue : st.queued * 0.9 + inQueue * 0.1;
            st.finished = st.finished * 0.9 + complete * 0.1;
        });
        // the processors' work: a worker waiting for the GPU leaves the CPU free (deadlines still see the whole time)
        sample.work = report ? std::max(0.0, report->seconds - report->waited) : 0;
        {
            // only source pictures may have been shown: the feeder may still be busy with the newest one
            std::lock_guard<std::mutex> l(mutex);
            if (item.worked->ready) {
                sample.work += item.worked->work;
            }
        }
        Control::get().report(sample, sessionId);
        return true;
    }

    int VideoSession::pull(bool ended, void **out) {
        *out = nullptr;
        if (!std::exchange(pulled, true)) exitflow::step(exitflow::Step::FirstPull);
        if (priming) {
            if (!ended && wantsInput()) return V7VIDEO_MORE;
            if (firstPair) {
                // Finish the first expensive pair before starting the playback clock.
                std::unique_lock<std::mutex> l(mutex);
                changed.wait(l, [this] { return firstPair->done; });
                l.unlock();
                const int readyGroups = ahead();
                Control::get().updateForSession(sessionId, [readyGroups](Stats &st) { st.startupBuffered = readyGroups; });
            }
            firstPair.reset();
            priming = false;
        }
        if (ended && held) {   // nothing comes after it
            Item i;
            i.source = held;
            i.time = held->time;
            i.last = true;
            try {
                items.push_back(i);
                groups++;
            } catch (const std::bad_alloc &) {
                // only this last picture is left out: the ones before it are still shown
            }
            held.reset();
        }
        while (!items.empty()) {
            bool here;
            bool sourceFallback = false;
            {
                std::lock_guard<std::mutex> l(mutex);
                here = ready(items.front());
            }
            const bool liveItem = items.front().pair ? items.front().pair->live : items.front().source->live;
            if (here && !liveItem) {
                films.onTime(items.front().time, now());   // NG28-FIX1: mpv asked for it no later than it was ready
            }
            if (!here) {
                if (!ended && wantsInput()) {
                    return V7VIDEO_MORE;
                }
                const double start = now();
                std::unique_lock<std::mutex> l(mutex);
                const Item &next = items.front();
                const auto available = [this] { return ready(items.front()); };
                if (next.pair ? next.pair->live : next.source->live) {
                    // FreeBSD's CLOCK_MONOTONIC differs from the PS4 libc++ steady clock.
                    const auto limit = !next.pair && next.source->restore ? RESTORE_LIVE_WAIT : LIVE_WAIT;
                    if (!changed.wait_until(l, std::chrono::system_clock::now() + limit, available)) {
                        liveMiss = true;
                        if (next.pair) {
                            next.pair->late = true;
                            next.pair->cancelled = true;
                        } else {
                            if (next.reportPair && !next.reportPair->done) {
                                next.reportPair->late = true;
                                next.reportPair->cancelled = true;
                            }
                            sourceFallback = true;
                        }
                    }
                } else {
                    // NG28-FIX1 (pull_clock.h): a film's picture is waited for until it is due, then the nearer source
                    // picture is shown in its place: a later picture would only make mpv drop pictures
                    const double due = films.deadline(next.time);
                    bool inTime = true;
                    if (std::isfinite(due)) {
                        const double left = due - start;
                        inTime = left > 0 && changed.wait_until(l, std::chrono::system_clock::now() + std::chrono::microseconds(
                                                                      (int64_t) (left * 1e6)), available);
                    } else {
                        changed.wait(l, available);
                    }
                    if (!inTime) {
                        filmLate++;
                        if (next.pair) {
                            next.pair->late = true;
                            next.pair->cancelled = true;
                        } else {
                            if (next.reportPair && !next.reportPair->done) {
                                next.reportPair->late = true;
                                next.reportPair->cancelled = true;
                            }
                            sourceFallback = true;
                        }
                    }
                }
                const double stalled = now() - start;
                const double fps = cadence.fps();
                if (next.pair && waitLogs < 24 && Sample::noticeable(stalled, fps > 0 ? 1 / fps : 0)) {   // bounded per session
                    waitLogs++;
                    const Pair &p = *next.pair;
                    if (p.done) {   // under the mutex: the worker's writes are complete
                        LOG_I("motion", "waited %.0f ms for picture %zu of %zu of pair %llu: %s, %d jobs, it waited %.0f "
                              "ms for a worker, took %.0f ms (motion %.0f, drawing %.0f, GPU wait %.0f)", stalled * 1000,
                              next.output + 1, p.outputs.size(), (unsigned long long) p.number,
                              p.cut ? "scene cut" : p.failed ? "failed" : "same scene", jobs, (p.began - p.posted) * 1000,
                              p.seconds * 1000, (p.seconds - p.steps[STEP_PICTURE]) * 1000,
                              p.steps[STEP_PICTURE] * 1000, p.waited * 1000);
                    } else {
                        LOG_I("motion", "waited %.0f ms for picture %zu of %zu of pair %llu (its later pictures are still "
                              "being drawn), %d jobs", stalled * 1000, next.output + 1, p.outputs.size(),
                              (unsigned long long) p.number, jobs);
                    }
                }
                l.unlock();
                waited += stalled;
                if (Sample::noticeable(stalled, fps > 0 ? 1 / fps : 0)) {
                    Control::get().noteWait(now());   // NG28-FIX1: drops soon after are counted as after a wait
                }
            }
            Item item = std::move(items.front());
            items.pop_front();
            void *frame = nullptr;
            bool generated = false;
            const Picture *shownPicture = nullptr;   // NG18: the source picture shown (capture: its restoration)
            bool shownRestored = false;
            if (item.source) {
                frame = frames.share(sourceFallback ? item.source->source : item.source->shown());
                shownPicture = item.source.get();
                shownRestored = (!sourceFallback && item.source->filterReady) || item.source->clean;
                if (sourceFallback && item.source->restore && !item.source->clean) {
                    Control::get().updateForSession(sessionId, [](Stats &st) { st.unrestored++; });
                }
            } else {
                Pair::Output &o = item.pair->outputs[item.output];
                const bool made = !item.pair->late && o.made;
                if (made) {
                    generated = true;
                    frame = o.frame;   // it is the caller's now
                    o.frame = nullptr;
                    // NG18-FIX2 capture: drawn from the restored sources; the nearer one's restoration is recorded
                    std::lock_guard<std::mutex> l(mutex);
                    const auto &near = o.phase <= 0.5 ? item.pair->first : item.pair->second;
                    shownPicture = near.get();
                    shownRestored = near->filterReady || near->clean;
                } else {
                    item.substitute = true;
                    const auto &near = o.phase <= 0.5 ? item.pair->first : item.pair->second;
                    if (item.pair->late) {
                        void *drawable;
                        {
                            std::lock_guard<std::mutex> l(mutex);
                            drawable = near->ready ? near->shown() : near->source;
                        }
                        frame = frames.share(drawable);
                        shownPicture = near.get();
                        shownRestored = (drawable == near->filtered && near->filterReady) || near->clean;
                    } else {
                        frame = frames.share(near->shown());
                        shownPicture = near.get();
                        shownRestored = near->filterReady || near->clean;
                        memoryFailed = memoryFailed || item.pair->failed;
                    }
                }
            }
            if (item.last) {
                groups--;
                takeReport(item);
            }
            const double time = item.time;
            const bool substitute = item.substitute;
            const bool fullQuality = generated && item.pair->quality == Quality::High;
            const bool elsewhere = generated && item.pair->outputs[item.output].elsewhere;
            const bool sceneCut = substitute && item.pair && !item.pair->late && item.pair->cut;
            // NG17-FIX3: engineering capture (capture.h; armed only by the Validation's capture step)
            const uint64_t capturePair = item.pair ? item.pair->number : 0;
            const double capturePhase = item.pair && !item.source ? item.pair->outputs[item.output].phase : 0;
            const int captureQuality = item.pair ? (int) item.pair->quality : 0;
            const restoration::Strength captureStrength = shownRestored && shownPicture ? shownPicture->strength
                                                                                        : restoration::Strength();
            const bool captureClean = shownRestored && shownPicture != nullptr && shownPicture->clean;
            // NG18-FIX5: the two sources a captured made picture was drawn from (once each), before the pair is let go
            if (generated && frame != nullptr && capture::wanted(time)) {
                const Picture *sources[2] = {item.pair->first.get(), item.pair->second.get()};
                for (int which = 0; which < 2; which++) {
                    void *drawn;
                    bool restored;
                    {
                        std::lock_guard<std::mutex> l(mutex);
                        drawn = sources[which]->shown();
                        restored = sources[which]->filterReady || sources[which]->clean;
                    }
                    const restoration::Strength strength = restored ? sources[which]->strength : restoration::Strength();
                    capture::offerSource(frames, drawn, sources[which]->time, capturePair, which, &strength,
                                         restored && sources[which]->clean);
                }
            }
            item = Item();
            collect();
            if (frame != nullptr) {   // without memory for a reference this picture is left out
                frames.set_time(frame, time);
                capture::offer(frames, frame, time, generated ? capture::Made : substitute ? capture::Substitute
                                                                                          : capture::Source,
                               capturePair, capturePhase, captureQuality, elsewhere, &captureStrength, captureClean);
                countOutput(time, generated, fullQuality, elsewhere, substitute, sceneCut);
                films.pulled(time);
                if (filmLate > reportedLate) {
                    const uint64_t more = filmLate - reportedLate;
                    reportedLate = filmLate;
                    Control::get().updateForSession(sessionId, [more](Stats &st) { st.lateReplaced += more; });
                }
                *out = frame;
                if (!std::exchange(delivered, true)) exitflow::step(exitflow::Step::FirstFrameOut);
                return V7VIDEO_FRAME;
            }
        }
        collect();
        return ended ? V7VIDEO_END : V7VIDEO_MORE;
    }
}

using namespace enhance;

// FFmpeg's C code calls these: no exception may leave them.
extern "C" void *v7video_open(const V7VideoFrames *frames, int width, int height, int usable) {
    exitflow::step(exitflow::Step::FilterOpen);
    try {
        return new VideoSession(*frames, width, height, usable != 0, TaskPool::shared());
    } catch (const std::exception &e) {
        LOG_W("motion", "motion session not started (%s); video filter will pass through", e.what());
        return nullptr;
    }
}

extern "C" void v7video_close(void *session) {
    exitflow::step(exitflow::Step::FilterClose);
    delete static_cast<VideoSession *>(session);
}

extern "C" int v7video_wants_input(void *session) {
    return static_cast<VideoSession *>(session)->wantsInput();
}

extern "C" void v7video_push(void *session, void *frame) {
    try {
        static_cast<VideoSession *>(session)->push(frame);
    } catch (const std::exception &e) {
        LOG_W("motion", "video picture not accepted: %s", e.what());
    }
}

extern "C" int v7video_pull(void *session, int ended, void **frame) {
    try {
        return static_cast<VideoSession *>(session)->pull(ended != 0, frame);
    } catch (const std::exception &e) {
        LOG_W("motion", "video picture not returned: %s", e.what());
        *frame = nullptr;
        return ended ? V7VIDEO_END : V7VIDEO_MORE;
    }
}
