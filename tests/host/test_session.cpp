// The queue and the threads of the video processing (src/player/enhance: task_pool, session) with frames that check
// who uses them. Correctness only: nothing here says how fast a PS4 is. The real FFmpeg filter is tested in
// tests/v7-ng3/check_filter.sh, also with ThreadSanitizer.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#include "check.h"
#include "../../src/player/enhance/capture.h"
#include "../../src/player/enhance/session.h"

TEST(enhance_superseded_filter_does_not_change_current_statistics) {
    auto &control = enhance::Control::get();
    control.newVideo();
    const auto old = control.beginSession(enhance::Idle::None, 2);
    const auto current = control.beginSession(enhance::Idle::None, 4);
    control.updateForSession(old, [](enhance::Stats &s) { s.calculated = 99; });
    control.endSession(old);
    CHECK(control.stats().running);
    CHECK_EQ(control.stats().threads, 4);
    CHECK_EQ(control.stats().calculated, 0ULL);
    control.endSession(current);
    CHECK(!control.stats().running);
}

using namespace enhance;

namespace {

    // FFmpeg's frames: references to shared pixels. Only the thread that made the world may use these functions.
    struct World {
        std::thread::id owner = std::this_thread::get_id();
        int live = 0, created = 0, failCreateFrom = -1, failShareFrom = -1, shared = 0;
        bool wrongThread = false, badRelease = false;
        bool blocky = false;   // NG18-FIX1: sources as a starved encoder's (flat 8x8 blocks): measured as degraded
        std::set<void *> frames;
        int w, h;
        V7VideoFrames api{};

        World(int width, int height);

        ~World() {
            CHECK(frames.empty() && live == 0 && !wrongThread && !badRelease);
        }

        void check() { wrongThread = wrongThread || std::this_thread::get_id() != owner; }
    };

    struct Frame {
        World *world;
        std::shared_ptr<Buffer> pixels;
        double time = 0;
        bool interlaced = false, usable = true;
    };

    Frame *make(World &w, std::shared_ptr<Buffer> pixels, double time) {
        auto *f = new Frame{&w, std::move(pixels), time, false, true};
        w.frames.insert(f);
        w.live++;
        return f;
    }

    World::World(int width, int height) : w(width), h(height) {
        api.context = this;
        api.create = [](void *context, void *like) -> void * {
            World &world = *static_cast<World *>(context);
            world.check();
            if (world.failCreateFrom >= 0 && world.created >= world.failCreateFrom) {
                return nullptr;
            }
            world.created++;
            auto pixels = std::make_shared<Buffer>();
            CHECK(pixels->resize(world.w, world.h));
            Frame *f = make(world, pixels, static_cast<Frame *>(like)->time);
            return f;
        };
        api.share = [](void *frame) -> void * {
            auto *f = static_cast<Frame *>(frame);
            f->world->check();
            if (f->world->failShareFrom >= 0 && f->world->shared >= f->world->failShareFrom) {
                return nullptr;
            }
            f->world->shared++;
            return make(*f->world, f->pixels, f->time);
        };
        api.release = [](void *frame) {
            auto *f = static_cast<Frame *>(frame);
            f->world->check();
            f->world->badRelease = f->world->badRelease || f->world->frames.erase(f) != 1;
            f->world->live--;
            delete f;
        };
        api.view = [](void *, void *frame, V7VideoPicture *picture) {
            auto *f = static_cast<Frame *>(frame);
            f->world->check();
            const Image &img = f->pixels->image();
            for (int i = 0; i < 3; i++) {
                picture->data[i] = img.p[i].data;
                picture->stride[i] = img.p[i].stride;
            }
            picture->width = img.width();
            picture->height = img.height();
            return (int) f->usable;
        };
        api.time = [](void *frame) { return static_cast<Frame *>(frame)->time; };
        api.set_time = [](void *frame, double t) { static_cast<Frame *>(frame)->time = t; };
        api.interlaced = [](void *frame) { return (int) static_cast<Frame *>(frame)->interlaced; };
    }

    // picture n of a textured pan with some noise
    std::shared_ptr<Buffer> scene(int w, int h, int n) {
        auto b = std::make_shared<Buffer>();
        CHECK(b->resize(w, h));
        uint32_t noise = 77 + (uint32_t) n;
        for (int c = 0; c < 3; c++) {
            const Plane &p = b->image().p[c];
            for (int y = 0; y < p.height; y++) {
                for (int x = 0; x < p.width; x++) {
                    noise = noise * 1664525u + 1013904223u;
                    double v = c ? 120 : 110 + 50 * std::sin((x + 5 * n) * 0.09) + 40 * std::sin(y * 0.07 + (x + 5 * n) * 0.031);
                    p.row(y)[x] = (uint8_t) (v + (noise >> 30));
                }
            }
        }
        return b;
    }

    struct Shown {
        double time;
        const Buffer *pixels;   // identity
        uint64_t hash;
    };

    uint64_t hashOf(const Image &img) {
        uint64_t h = 1469598103934665603ull;
        for (const Plane &p: img.p) {
            for (int y = 0; y < p.height; y++) {
                for (int x = 0; x < p.width; x++) {
                    h = (h ^ p.row(y)[x]) * 1099511628211ull;
                }
            }
        }
        return h;
    }

    // plays `count` pictures the way mpv feeds the filter; change(n) may switch settings before picture n
    template<typename F>
    std::vector<Shown> play(World &world, TaskPool &pool, double fps, int count, F change) {
        VideoSession session(world.api, world.w, world.h, true, pool);
        std::vector<Shown> out;
        int next = 0;
        for (;;) {
            void *frame = nullptr;
            int what = session.pull(next >= count, &frame);
            if (what == V7VIDEO_FRAME) {
                auto *f = static_cast<Frame *>(frame);
                out.push_back({f->time, f->pixels.get(), hashOf(f->pixels->image())});
                world.api.release(frame);
            } else if (what == V7VIDEO_END) {
                CHECK(next == count);
                return out;
            } else {
                CHECK(session.wantsInput() && next < count);   // "more" always means there is room
            }
            if (next < count && session.wantsInput()) {
                change(next);
                auto pixels = scene(world.w, world.h, next);
                if (world.blocky) {   // each 8x8 block of brightness its mean
                    const Plane &y = pixels->image().p[0];
                    for (int by = 0; by + 8 <= y.height; by += 8) {
                        for (int bx = 0; bx + 8 <= y.width; bx += 8) {
                            int sum = 0;
                            for (int i = 0; i < 64; i++) sum += y.row(by + i / 8)[bx + i % 8];
                            for (int i = 0; i < 64; i++) y.row(by + i / 8)[bx + i % 8] = (uint8_t) ((sum + 32) / 64);
                        }
                    }
                }
                session.push(make(world, std::move(pixels), next / fps));
                next++;
            }
        }
    }

    // NG18: the painter's stand-in, the processor's twin of its restoration program (the same bytes)
    struct TwinRestorer : Restorer {
        std::atomic<int> calls{0};
        std::atomic<bool> works{true};

        bool restore(const RestoreJob &j, const Stop *stop) override {
            if (!works || (stop != nullptr && stop->load()) || j.from.key == 0 || !j.strength.any()) return false;
            restoration::Plane in[3], out[3];
            for (int c = 0; c < 3; c++) {
                in[c] = {j.from.p[c].data, j.from.p[c].stride};
                out[c] = {j.out.p[c].data, j.out.p[c].stride};
            }
            restoration::restorePicture(in, out, j.from.width(), j.from.height(), j.strength);   // NG18-FIX1: whole
            calls++;
            return true;
        }

        bool usable() const override { return works; }
    };

    TwinRestorer twin;

    Settings wish(Smooth smooth, bool restore = false) {
        Settings s;
        s.smooth = smooth;
        s.restore = restore;
        return s;
    }

    void begin(const Settings &s) {
        Control::get().setBypass(false);
        Control::get().setScreenHz(60);
        twin.works = true;
        Control::get().setRestorer(&twin);
        Control::get().setSettings(s);
        Control::get().newVideo();   // NG15: one quality, however slow the sanitizers make a pair
    }

    bool inOrder(const std::vector<Shown> &v) {
        for (size_t i = 1; i < v.size(); i++) {
            if (!(v[i].time > v[i - 1].time)) {
                return false;
            }
        }
        return true;
    }
}

TEST(enhance_pool_runs_every_part_once) {
    for (int threads: {0, 1, 2, 5}) {
        TaskPool pool(threads);
        CHECK(pool.threads() == threads);
        for (int round = 0; round < 300; round++) {
            int n = round % 17;
            std::vector<std::atomic<int>> seen((size_t) n);
            for (auto &s: seen) {
                s = 0;
            }
            pool.parallel(n, [&](int i) { seen[(size_t) i]++; });
            bool once = true;
            for (auto &s: seen) {
                once &= s == 1;
            }
            CHECK(once);
        }
        // from inside jobs, more of them than threads: nobody waits for a thread that is busy
        std::atomic<int> parts{0}, finished{0};
        for (int j = 0; j < 8; j++) {
            pool.post((uint64_t) j, [&] {
                pool.parallel(20, [&](int) { parts++; });
                finished++;
            });
        }
        while (finished < 8) {
            std::this_thread::yield();
        }
        CHECK(parts == 160);
    }
    int covered = 0, first = 0, last = 0, expected = 0;
    for (int i = 0; i < 7; i++) {
        sliceRows(1081, 7, i, 8, first, last);
        CHECK(first == expected && first % 8 == 0);
        expected = last;
        covered += last - first;
    }
    CHECK(covered == 1081 && last == 1081);
}

TEST(enhance_pool_takes_the_oldest_picture_first) {
    TaskPool pool(1);
    std::atomic<bool> go{false};
    std::mutex mutex;
    std::vector<int> order;
    std::atomic<int> left{6};
    pool.post(0, [&] {
        while (!go) {
            std::this_thread::yield();
        }
    });
    for (int n: {5, 3, 9, 1, 3, 7}) {
        pool.post((uint64_t) n, [&, n] {
            std::lock_guard<std::mutex> l(mutex);
            order.push_back(n);
            left--;
        });
    }
    go = true;
    while (left > 0) {
        std::this_thread::yield();
    }
    CHECK((order == std::vector<int>{1, 3, 3, 5, 7, 9}));
}

TEST(enhance_session_shows_everything_in_order_with_its_own_frames) {
    for (int threads: {0, 1, 5}) {
        for (int mode = 0; mode < 6; mode++) {
            TaskPool pool(threads);
            World world(320, 180);
            const bool smooth = mode == 1 || mode == 2 || mode == 4;
            // 60 FPS from 29.97 and (NG26-FIX2) 50 FPS from 25 keep every source picture at its own time
            const double fps = mode == 2 ? 25 : 30000 / 1001.0;
            begin(mode == 0 ? Settings() : mode == 3 ? wish(Smooth::Off, true)
                                                     : wish(mode == 2 ? Smooth::Fixed50 : Smooth::Fixed60, mode == 4));
            std::vector<const Buffer *> sources;
            auto out = play(world, pool, fps, 40, [mode](int n) {
                if (mode == 5 && n == 15) {
                    Control::get().setSettings(Settings());   // switched off and on again
                } else if (mode == 5 && n == 22) {
                    Control::get().setSettings(wish(Smooth::Fixed60, true));
                }
            });
            CHECK(inOrder(out));
            Stats st = Control::get().stats();
            CHECK(!st.running && st.input == 40 && st.output == out.size() && st.repeated == 0);
            // every source picture is shown at its own time (NG15-NG26 played 24 -> Match Screen here: only those on the
            // screen's times; NG26-FIX2: 25 -> 50 FPS, every one)
            int found = 0;
            for (int n = 0; n < 40; n++) {
                found += std::any_of(out.begin(), out.end(), [&](const Shown &s) { return std::fabs(s.time - n / fps) < 1e-9; });
            }
            CHECK(found >= 40);
            CHECK(smooth ? st.generated > 25 : mode == 5 ? st.generated > 10 : st.generated == 0);
            // NG18-FIX1: these synthetic pictures measure clean: restoration's result is the source itself
            CHECK(mode == 3 ? st.filter.count() == 40 && st.restored + st.clean == 40 && st.unrestored == 0 : true);
            CHECK(mode == 4 ? st.restored + st.clean == 40 && st.unrestored == 0 : true);   // with smoothing too
        }
    }
}

// NG18-FIX2: with both features off the session still hands every picture on as decoded, so a capture step has them
// (NG18-FIX1's capture-dark-off saved none: the filter was not in the chain); made pictures carry their nearer
// source's restoration
TEST(enhance_session_capture_with_both_off_and_with_smoothing) {
    for (int mode = 0; mode < 2; mode++) {
        TaskPool pool(2);
        World world(320, 180);
        begin(mode == 0 ? Settings() : wish(Smooth::Fixed60, true));
        const double fps = 30000 / 1001.0;
        // NG18-FIX5: room for the made pictures' own sources (pair-source) too
        CHECK(capture::arm(0.5, 1.0, 320, 180, (size_t) 80 * 320 * 180 * 3 / 2));
        play(world, pool, fps, 40, [](int) {});
        const std::vector<capture::Frame> got = capture::take();
        int sources = 0, made = 0, pairSources = 0;
        for (const capture::Frame &f: got) {
            sources += f.kind == capture::Source;
            made += f.kind == capture::Made;
            pairSources += f.kind == capture::PairSource;
            // a made picture's own sources may lie one source picture outside the window (NG18-FIX5)
            const double margin = f.kind == capture::PairSource ? 1 / fps + 1e-9 : 0;
            CHECK(f.restorationKnown && f.time >= 0.5 - margin && f.time < 1.0 + margin);
            // "off" without restoration; with it each picture restored or measured clean, never shown unrestored
            CHECK(mode == 0 ? !f.restoration.any() && !f.clean : f.clean || f.restoration.any());
        }
        CHECK(sources >= 14);   // 0.5 to 1.0 s at 29.97: 15 source pictures
        CHECK(mode == 0 ? made == 0 : made >= 10);
        CHECK(mode == 0 ? pairSources == 0 : pairSources >= 10);   // NG18-FIX5: every made picture's two sources
    }
}

TEST(enhance_session_shows_the_same_pictures_with_any_number_of_threads) {
    for (bool restore: {false, true}) {
        std::vector<std::vector<Shown>> results;
        for (int threads: {0, 1, 2, 5, 5}) {
            TaskPool pool(threads);
            World world(320, 180);
            begin(wish(Smooth::Fixed60, restore));
            results.push_back(play(world, pool, 25, 26, [](int) {}));
            CHECK(Control::get().stats().quality == PLAYBACK_QUALITY);   // the one quality
        }
        for (const auto &r: results) {
            CHECK(r.size() == results[0].size() && r.size() > 35);
            bool same = r.size() == results[0].size();
            for (size_t i = 0; same && i < r.size(); i++) {
                same = r[i].time == results[0][i].time && r[i].hash == results[0][i].hash;
            }
            CHECK(same);
        }
    }
}

TEST(enhance_session_goes_on_without_memory) {
    for (int threads: {0, 3}) {
        for (int fail: {0, 1, 7, 20}) {
            for (bool restore: {false, true}) {
                TaskPool pool(threads);
                World world(320, 180);
                world.failCreateFrom = fail;   // no new pictures from then on
                begin(wish(Smooth::Fixed60, restore));
                auto out = play(world, pool, 25, 40, [](int) {});
                CHECK(inOrder(out) && out.size() >= 40);   // shown all the same, unprocessed
                CHECK(Control::get().stats().repeated > 0);
                CHECK(world.created == fail);
            }
        }
        TaskPool pool(threads);
        World world(320, 180);
        world.failShareFrom = 10;      // not even another reference to a picture: those are left out
        begin(wish(Smooth::Fixed60));
        auto out = play(world, pool, 30000 / 1001.0, 40, [](int) {});   // two pictures a pair when all are there
        CHECK(inOrder(out) && out.size() < 70);
    }
}

TEST(enhance_session_passes_unusable_pictures_through) {
    TaskPool pool(2);
    {   // interlaced, another format in the middle, missing times, the comparison's original
        World world(320, 180);
        begin(wish(Smooth::Fixed60, true));
        VideoSession session(world.api, 320, 180, true, pool);
        int shown = 0, asked = 0;
        for (int n = 0; n < 60 || asked < 200;) {
            if (n < 60 && session.wantsInput()) {
                Frame *f = make(world, scene(320, 180, n), n >= 40 && n < 44 ? std::nan("") : n / 25.0);
                f->interlaced = n >= 10 && n < 20;
                f->usable = !(n >= 25 && n < 30);
                if (n == 48) {
                    Control::get().setBypass(true);
                }
                session.push(f);
                n++;
            }
            void *frame = nullptr;
            asked++;
            int what = session.pull(n == 60, &frame);
            if (what == V7VIDEO_FRAME) {
                shown++;
                world.api.release(frame);
            } else if (what == V7VIDEO_END) {
                break;
            }
        }
        Control::get().setBypass(false);
        CHECK(shown >= 60 && Control::get().stats().input == 60);
    }
    for (auto size: {std::pair<int, int>{32, 32}, {4096, 2160}}) {   // sizes it does not process: the same frames
        World world(size.first, size.second);
        begin(wish(Smooth::Fixed60, true));
        VideoSession session(world.api, size.first, size.second, true, pool);
        for (int n = 0; n < 12; n++) {
            Frame *f = make(world, std::make_shared<Buffer>(), n / 25.0);
            f->usable = false;
            const Buffer *pixels = f->pixels.get();   // f belongs to the session once it is pushed
            CHECK(session.wantsInput());
            session.push(f);
            void *frame = nullptr;
            CHECK(session.pull(false, &frame) == V7VIDEO_FRAME && frame != nullptr);
            CHECK(static_cast<Frame *>(frame)->pixels.get() == pixels);
            world.api.release(frame);
        }
        CHECK(Control::get().stats().idle == Idle::Format && Control::get().stats().generated == 0);
    }
}

// NG15: no automatic reduction. However late the work is, the quality and the mode stay what was asked for, and
// every wait mpv had to make is counted (the console judges them: nothing is hidden by stepping down)
TEST(enhance_quality_and_mode_never_change_under_load) {
    Control &c = Control::get();
    for (Smooth mode: {Smooth::Fixed60, Smooth::Fixed50}) {
        c.setSettings(wish(mode));
        c.newVideo();
        Sample heavy;
        heavy.interval = 0.04;
        heavy.work = 1;     // far too much
        heavy.waited = 0.1;
        heavy.missedDeadline = true;
        for (int i = 0; i < 200; i++) {
            c.report(heavy);
        }
        bool bypass;
        double hz;
        const Rung r = c.active(bypass, hz);
        CHECK(c.stats().quality == PLAYBACK_QUALITY && c.stats().active.smooth == mode);
        CHECK(r.quality == PLAYBACK_QUALITY && r.settings.smooth == mode);
        CHECK(c.stats().waits == 200 && c.stats().load > 1);
    }
    c.setSettings(Settings());
    c.newVideo();
}

TEST(enhance_session_closes_at_any_moment) {
    for (int round = 0; round < 40; round++) {
        TaskPool pool(round % 4);
        World world(round % 3 == 0 ? 640 : 320, round % 3 == 0 ? 360 : 180);
        begin(wish(round % 2 ? Smooth::Fixed50 : Smooth::Fixed60, round % 3 == 1));
        auto session = std::make_unique<VideoSession>(world.api, world.w, world.h, true, pool);
        int next = 0, pulls = 0;
        while (next < 9 + round % 11 || pulls < round % 9) {
            if (session->wantsInput()) {
                session->push(make(world, scene(world.w, world.h, next), next / 25.0));
                next++;
            }
            void *frame = nullptr;
            pulls++;
            if (session->pull(false, &frame) == V7VIDEO_FRAME) {
                world.api.release(frame);
            }
        }
        session.reset();   // pairs may be on their way: World checks that every frame came back, on this thread
        CHECK(!Control::get().stats().running);
    }
}

// NG18: without a graphics processor that restores, no picture is restored (and each one is counted), never some
TEST(restoration_in_the_session_every_picture_or_none) {
    for (int threads: {0, 3}) {
        TaskPool pool(threads);
        World world(320, 180);
        begin(wish(Smooth::Off, true));
        twin.works = false;
        auto out = play(world, pool, 25, 30, [](int) {});
        Stats st = Control::get().stats();
        CHECK(inOrder(out) && out.size() == 30 && st.restored == 0 && st.unrestored == 30);
        Control::get().setRestorer(nullptr);
        begin(wish(Smooth::Off, true));
        Control::get().setRestorer(nullptr);
        out = play(world, pool, 25, 30, [](int) {});
        st = Control::get().stats();
        CHECK(inOrder(out) && out.size() == 30 && st.restored == 0 && st.unrestored == 30);
        // NG18-FIX1: clean sources are shown as they are, and the graphics processor is not asked for them (these
        // synthetic pictures measure at the clean line: some of them clean, the others restored)
        begin(wish(Smooth::Off, true));
        int calls = twin.calls;
        out = play(world, pool, 25, 30, [](int) {});
        st = Control::get().stats();
        CHECK(inOrder(out) && st.clean > 0 && st.restored + st.clean == 30 && st.unrestored == 0
              && twin.calls - calls == (int) st.restored);
        // degraded ones: every picture restored, the colour blotch stage too
        World blocky(320, 180);
        blocky.blocky = true;
        begin(wish(Smooth::Off, true));
        calls = twin.calls;
        out = play(blocky, pool, 25, 30, [](int) {});
        st = Control::get().stats();
        CHECK(inOrder(out) && st.restored == 30 && st.unrestored == 0 && st.clean == 0 && st.strength.coarseOn()
              && twin.calls == calls + 30);
    }
    Control::get().setRestorer(nullptr);
}
