// Every single allocation of push() and pull() fails once: the session must go on to the end (no picture waits for
// work that never runs), in order, and release every frame exactly once, on the thread that owns them.
// NG27: NG6's processor filters (denoise / deband / sharpen) became NG18's picture restoration on the graphics
// processor; the second dimension is now restoration, done by a twin of the painter on the processor
// (restoration::restorePicture, as tests/host/test_session.cpp), so its extra frame and job are covered too.
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <new>
#include <set>
#include <thread>
#include <vector>

#include "../../src/player/enhance/restoration.h"
#include "../../src/player/enhance/session.h"

static thread_local bool armed = false;
static thread_local long count = 0, failAt = -1;

static void *allocate(size_t n) {
    if (armed && count++ == failAt) return nullptr;
    return malloc(n ? n : 1);
}

void *operator new(size_t n) {
    if (void *p = allocate(n)) return p;
    throw std::bad_alloc();
}
void *operator new[](size_t n) { return operator new(n); }
void *operator new(size_t n, const std::nothrow_t &) noexcept { return allocate(n); }
void *operator new[](size_t n, const std::nothrow_t &) noexcept { return allocate(n); }
void operator delete(void *p) noexcept { free(p); }
void operator delete[](void *p) noexcept { free(p); }
void operator delete(void *p, size_t) noexcept { free(p); }
void operator delete[](void *p, size_t) noexcept { free(p); }
void operator delete(void *p, const std::nothrow_t &) noexcept { free(p); }
void operator delete[](void *p, const std::nothrow_t &) noexcept { free(p); }

using namespace enhance;

namespace {
    constexpr int W = 192, H = 128, PICTURES = 9;

    struct Off {   // the test's own allocations never fail
        bool was = armed;
        Off() { armed = false; }
        ~Off() { armed = was; }
    };

    struct Frame {
        std::shared_ptr<Buffer> pixels;
        double time;
    };

    std::set<void *> frames;
    std::thread::id owner;
    const char *problem = nullptr;

    void expect(bool ok, const char *what) {
        if (!ok && !problem) problem = what;
    }

    Frame *make(std::shared_ptr<Buffer> pixels, double time) {
        auto *f = new Frame{std::move(pixels), time};
        frames.insert(f);
        return f;
    }

    std::shared_ptr<Buffer> scene(int n) {
        auto b = std::make_shared<Buffer>();
        expect(b->resize(W, H), "no memory for the test's picture");
        for (int c = 0; c < 3; c++) {
            const Plane &p = b->image().p[c];
            for (int y = 0; y < p.height; y++)
                for (int x = 0; x < p.width; x++) p.row(y)[x] = (uint8_t) (120 + 60 * std::sin((x + 4 * n) * 0.1) * std::cos(y * 0.08));
        }
        return b;
    }

    V7VideoFrames api() {
        V7VideoFrames a{};
        a.create = [](void *, void *like) -> void * {
            Off off;
            expect(std::this_thread::get_id() == owner, "create on another thread");
            auto b = std::make_shared<Buffer>();
            return b->resize(W, H) ? make(b, static_cast<Frame *>(like)->time) : nullptr;
        };
        a.share = [](void *f) -> void * {
            Off off;
            expect(std::this_thread::get_id() == owner, "share on another thread");
            return make(static_cast<Frame *>(f)->pixels, static_cast<Frame *>(f)->time);
        };
        a.release = [](void *f) {
            Off off;
            expect(std::this_thread::get_id() == owner, "release on another thread");
            if (frames.erase(f) != 1) {
                expect(false, "released twice");
                return;
            }
            delete static_cast<Frame *>(f);
        };
        a.view = [](void *, void *f, V7VideoPicture *v) {
            const Image &img = static_cast<Frame *>(f)->pixels->image();
            for (int i = 0; i < 3; i++) {
                v->data[i] = img.p[i].data;
                v->stride[i] = img.p[i].stride;
            }
            v->width = W;
            v->height = H;
            return 1;
        };
        a.time = [](void *f) { return static_cast<Frame *>(f)->time; };
        a.set_time = [](void *f, double t) { if (std::isfinite(t)) static_cast<Frame *>(f)->time = t; };
        a.interlaced = [](void *) { return 0; };
        return a;
    }

    // the painter's restoration, on the processor (NG18-FIX1: the whole picture)
    struct TwinRestorer : Restorer {
        bool restore(const RestoreJob &j, const Stop *stop) override {
            if ((stop != nullptr && stop->load()) || j.from.key == 0 || !j.strength.any()) return false;
            restoration::Plane in[3], out[3];
            for (int c = 0; c < 3; c++) {
                in[c] = {j.from.p[c].data, j.from.p[c].stride};
                out[c] = {j.out.p[c].data, j.out.p[c].stride};
            }
            restoration::restorePicture(in, out, j.from.width(), j.from.height(), j.strength);
            return true;
        }

        bool usable() const override { return true; }
    };

    TwinRestorer twin;

    // the number of pictures shown; `allocations`: how many push() and pull() made
    int play(long fail, long &allocations) {
        const V7VideoFrames a = api();
        void *session = v7video_open(&a, W, H, 1);
        expect(session != nullptr, "no session");
        count = 0;
        failAt = fail;
        int next = 0, shown = 0;
        double last = -1;
        for (int turns = 0; problem == nullptr; turns++) {
            expect(turns < 5000, "no end");
            void *out = nullptr;
            armed = true;
            const int what = v7video_pull(session, next >= PICTURES, &out);
            armed = false;
            if (what == V7VIDEO_FRAME) {
                const double t = static_cast<Frame *>(out)->time;
                expect(t > last, "times are not in order");
                last = t;
                shown++;
                a.release(out);
            } else if (what == V7VIDEO_END) {
                expect(next == PICTURES, "ended too early");
                break;
            }
            if (next < PICTURES && v7video_wants_input(session)) {
                void *in = make(scene(next), next / 25.0);
                next++;
                armed = true;
                v7video_push(session, in);
                armed = false;
            }
        }
        allocations = count;
        failAt = -1;
        v7video_close(session);
        expect(frames.empty(), "frames left");
        return shown;
    }
}

int main() {
    owner = std::this_thread::get_id();
    long runs = 0;
    for (int live = 0; live < 2; live++) {
        for (Smooth smooth: {Smooth::Off, Smooth::Fixed60, Smooth::Fixed50}) {
            for (int restore = 0; restore < 2; restore++) {
                if (smooth == Smooth::Off && !restore) continue;
                Settings s;
                s.live = live;
                s.smooth = smooth;
                s.restore = restore;
                Control::get().setRestorer(restore ? &twin : nullptr);
                Control::get().newVideo();
                Control::get().setScreenHz(59.94);
                Control::get().setSettings(s);
                long total = 0, ignored = 0;
                alarm(60);
                const int normal = play(-1, total);
                int fewest = normal;
                for (long n = 0; n < total + 4 && problem == nullptr; n++, runs++) {
                    alarm(60);   // a hang is a failure
                    Control::get().newVideo();
                    Control::get().setSettings(s);
                    const int shown = play(n, ignored);
                    if (shown < PICTURES - 3) fprintf(stderr, "allocation %ld of %ld: only %d pictures\n", n, total, shown);
                    fewest = std::min(fewest, shown);
                    if (problem) fprintf(stderr, "allocation %ld of %ld: ", n, total);
                }
                printf("live %d, smoothing %d, restoration %d: %ld allocations, %d pictures, at least %d with one failure\n",
                       live, (int) smooth, restore, total, normal, fewest);
                if (!problem && (normal < PICTURES || fewest < PICTURES - 3)) problem = "too many pictures were lost";
                if (problem) {
                    fprintf(stderr, "FAIL: %s\n", problem);
                    return 1;
                }
            }
        }
    }
    Control::get().setRestorer(nullptr);
    printf("PASS: %ld sessions with one failed allocation each\n", runs);
    return 0;
}
