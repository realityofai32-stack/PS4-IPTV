#include "colour_bridge.h"

#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>

#include "../../platform/log.h"
#include "colour_cpu.h"
#include "colour_tables.h"
#include "v7colour_bridge.h"

extern "C" int v7colour_modes(void) __attribute__((weak));   // NG28: in vf_v7colour.c of an FFmpeg that has them

namespace colourbridge {

    namespace {
        std::atomic<bool> processorForTests{false};
        std::atomic<bool> modesForTests{false};

        struct Session {
            colourmap::Tables tables;
            int width = 0, height = 0, depth = 8;
            bool fit = false;            // NG28: halved on the way
            int outWidth = 0, outHeight = 0;
            bool gpu = false;            // on the graphics processor (else on the processor: PC)
            std::vector<uint8_t> staging;
            bool told = false;           // the first refusal was logged
        };

        std::mutex mutex;                // the status, the capture, `current`
        std::mutex use;                  // the converter: one session at a time, from begin() to end()
        Session *current = nullptr;      // the session that owns the converter
        Status st;

        // capture
        struct Capture {
            bool armed = false;
            double from = 0, to = 0;
            int width = 0, height = 0;
            size_t used = 0;
            std::vector<Captured> frames;   // all reserved by armCapture(): the filter thread only copies
        } cap;

        size_t pictureBytes(int w, int h) { return (size_t) w * h + 2 * (size_t) ((w + 1) / 2) * ((h + 1) / 2); }

        // the picture as NG20 drew it: the samples rounded to 8 bits
        void reduce(const uint8_t *const in[3], const int stride[3], int w, int h, int depth, uint8_t *out) {
            for (int p = 0; p < 3; p++) {
                const int pw = p ? (w + 1) / 2 : w, ph = p ? (h + 1) / 2 : h;
                for (int y = 0; y < ph; y++) {
                    const uint8_t *row = in[p] + (size_t) y * stride[p];
                    for (int x = 0; x < pw; x++) {
                        int v = row[x];
                        if (depth > 8) {
                            const uint16_t s = (uint16_t) (row[2 * x] | row[2 * x + 1] << 8);
                            v = (s + (1 << (depth - 9))) >> (depth - 8);
                            v = v > 255 ? 255 : v;
                        }
                        *out++ = (uint8_t) v;
                    }
                }
            }
        }

        // the capture's copies (under mutex): both renditions of a picture in the window
        void offer(double time, const uint8_t *const in[3], const int inStride[3], const uint8_t *const out[3],
                   const int outStride[3], int w, int h, int depth) {
            if (!cap.armed || !std::isfinite(time) || time < cap.from || time >= cap.to || w != cap.width
                || h != cap.height || cap.used + 2 > cap.frames.size()) {
                return;
            }
            Captured &a = cap.frames[cap.used++], &b = cap.frames[cap.used++];
            a.time = b.time = time;
            a.converted = false;
            b.converted = true;
            reduce(in, inStride, w, h, depth, a.yuv.data());
            reduce(out, outStride, w, h, 8, b.yuv.data());
        }
    }

    bool usable() {
        colourgpu::Converter *c = colourgpu::console();
        return c != nullptr ? !c->broken() : processorForTests.load();
    }

    void setProcessorForTests(bool on) { processorForTests = on; }

    bool modesAvailable() { return modesForTests.load() || (v7colour_modes != nullptr && v7colour_modes() == 1); }

    void setModesForTests(bool on) { modesForTests = on; }

    Status status() {
        std::lock_guard<std::mutex> l(mutex);
        Status s = st;
        colourgpu::Converter *c = colourgpu::console();
        if (c != nullptr && st.open && !st.onProcessor) {
            s.gpu = c->stats();   // live; after the file's end its last numbers (v7colour_close)
        }
        return s;
    }

    std::string summary(const Status &s) {
        std::string t = s.description.empty() ? "no conversion" : s.description;
        t += diag::format(": %ld converted, %ld only described", s.converted, s.described);
        if (s.onProcessor) {
            t += " (on the processor)";
        } else if (s.gpu.pictures > 0) {
            t += diag::format("; graphics processor %s, a picture %.1f ms (p95 %.1f, worst %.1f: in %.1f, work %.1f, "
                              "out %.1f; its own clock %.1f) of %.1f ms, %ld checked, largest difference %d",
                              colourgpu::stateName(s.gpu.state), s.gpu.wallMeanMs, s.gpu.wallP95Ms, s.gpu.wallWorstMs,
                              s.gpu.copyInMs, s.gpu.waitMs, s.gpu.copyOutMs, s.gpu.gpuMeanMs, s.gpu.intervalMs,
                              s.gpu.checked, s.gpu.largestDifference);
            if (s.gpu.overShare > 0) {   // NG28FIX1K2: halved, kept over its share
                t += diag::format(", %ld pictures over its share (kept: halved), the highest mean %.1f ms",
                                  s.gpu.overShare, s.gpu.overWorstMs);
            }
        }
        if (!s.refused.empty()) {
            t += "; not converted: " + s.refused;
        }
        return t;
    }

    bool armCapture(double from, double to, int width, int height, int pairs) {
        std::lock_guard<std::mutex> l(mutex);
        cap = Capture();
        try {
            cap.frames.resize((size_t) pairs * 2);
            for (Captured &c: cap.frames) {
                c.width = width;
                c.height = height;
                c.yuv.assign(pictureBytes(width, height), 0);
            }
        } catch (...) {
            cap = Capture();
            return false;
        }
        cap.armed = true;
        cap.from = from;
        cap.to = to;
        cap.width = width;
        cap.height = height;
        return true;
    }

    std::vector<Captured> takeCapture() {
        std::lock_guard<std::mutex> l(mutex);
        std::vector<Captured> out = std::move(cap.frames);
        out.resize(cap.used);
        cap = Capture();
        return out;
    }
}

using namespace colourbridge;

extern "C" void *v7colour_open2(const char *matrix, const char *levels, const char *primaries, const char *gamma,
                                double peak, int width, int height, int depth, int mode) {
    colourmap::Source src;
    std::string why;
    auto *s = new Session();
    s->width = width;
    s->height = height;
    s->depth = depth;
    s->fit = (mode & V7COLOUR_FIT) != 0;
    const bool plain = (mode & V7COLOUR_PLAIN) != 0;
    s->outWidth = width;
    s->outHeight = height;
    std::string fitWhy;
    if (s->fit && !colourgpu::Converter::fitSize(width, height, s->outWidth, s->outHeight, fitWhy)) {
        // the filter's output has the halved size whatever happens: one the converter refuses is only described
        s->outWidth = width / 16 * 8;
        s->outHeight = height / 4 * 2;
    }
    const std::string what = diag::format("%s/%s/%s/%s peak %.3f, %dx%d %d-bit%s%s", matrix ? matrix : "?",
                                          levels ? levels : "?", primaries ? primaries : "?", gamma ? gamma : "?", peak,
                                          width, height, depth, s->fit ? diag::format(", halved to %dx%d", s->outWidth,
                                                                                      s->outHeight).c_str() : "",
                                          plain ? ", no colour mapping" : "");
    bool ok = colourmap::describe(matrix ? matrix : "", levels ? levels : "", primaries ? primaries : "",
                                  gamma ? gamma : "", peak, depth, src, why)
              && colourmap::build(src, s->tables, why);
    if (ok && plain && !s->fit) {
        why = "no colour mapping is only for halved pictures";
        ok = false;
    }
    if (ok && plain) {
        s->tables.flags |= CL_PLAIN;
    }
    if (ok && s->fit && !fitWhy.empty()) {
        why = fitWhy;
        ok = false;
    }
    colourgpu::Converter *gpu = colourgpu::console();
    std::lock_guard<std::mutex> u(use);
    if (gpu != nullptr) {
        gpu->end();   // an earlier session that did not close yet converts no more (it is no longer `current`)
    }
    if (ok && gpu != nullptr) {
        s->gpu = true;
        ok = gpu->begin(s->tables, width, height, why, s->fit);
    } else if (ok && !processorForTests) {
        why = "no graphics processor";
        ok = false;
    } else if (ok && !s->fit && !colourgpu::Converter::fits(width, height, depth, why)) {
        ok = false;
    }
    std::lock_guard<std::mutex> l(mutex);
    st.open = true;
    st.sessions++;
    st.converted = st.described = 0;
    st.description = what;
    st.fit = s->fit;
    st.outWidth = s->outWidth;
    st.outHeight = s->outHeight;
    st.refused = ok ? "" : why;
    st.slow = st.broken = false;
    st.onProcessor = ok && !s->gpu;
    st.gpu = colourgpu::Stats();
    current = s;
    if (ok) {
        LOG_I("colour", "converting %s %s on the %s (HDR peak %.0f nit)", what.c_str(),
              plain ? "(halved only)" : "to BT.709 SDR", s->gpu ? "graphics processor" : "processor",
              s->tables.peak * 203.0);
    } else {
        LOG_W("colour", "%s: not converted (%s); its pictures are only described as BT.709 SDR", what.c_str(),
              why.c_str());
        s->told = true;
    }
    if (!ok) {
        s->tables.data.clear();   // marks the session as one that only describes
    }
    return s;
}

extern "C" void *v7colour_open(const char *matrix, const char *levels, const char *primaries, const char *gamma,
                               double peak, int width, int height, int depth) {
    return v7colour_open2(matrix, levels, primaries, gamma, peak, width, height, depth, 0);
}

namespace {
    // NG28, the PC: a halved picture through colour.cl's fitBlock on the processor (contiguous planes, as staged)
    bool fitOnProcessor(Session *s, const uint8_t *const in[3], const int inStride[3], uint8_t *const out[3],
                        const int outStride[3]) {
        const int ow = s->outWidth, oh = s->outHeight, sw = 2 * ow, sh = 2 * oh, bytes = s->depth > 8 ? 2 : 1;
        const size_t pitchY = (size_t) sw * bytes, pitchC = (size_t) sw / 2 * bytes;
        const size_t inBytes = pitchY * sh + 2 * pitchC * (sh / 2);
        s->staging.resize(inBytes + (size_t) ow * oh * 3 / 2);
        uint8_t *base = s->staging.data();
        for (int y = 0; y < sh; y++) memcpy(base + y * pitchY, in[0] + (size_t) y * inStride[0], pitchY);
        uint8_t *u = base + pitchY * sh, *v = u + pitchC * (sh / 2);
        for (int y = 0; y < sh / 2; y++) {
            memcpy(u + y * pitchC, in[1] + (size_t) y * inStride[1], pitchC);
            memcpy(v + y * pitchC, in[2] + (size_t) y * inStride[2], pitchC);
        }
        colourmap::Planes src, dst;
        src.base = base;
        src.pitchY = (uint32_t) pitchY;
        src.pitchC = (uint32_t) pitchC;
        src.offU = (uint32_t) (pitchY * sh);
        src.offV = src.offU + (uint32_t) (pitchC * (sh / 2));
        uint8_t *res = base + inBytes;
        dst.base = res;
        dst.pitchY = (uint32_t) ow;
        dst.pitchC = (uint32_t) ow / 2;
        dst.offU = (uint32_t) (ow * oh);
        dst.offV = dst.offU + (uint32_t) (ow / 2 * (oh / 2));
        colourmap::fitRows(s->tables.data.data(), s->tables.flags, src, dst, (uint32_t) ow, 0, (uint32_t) oh / 2);
        for (int y = 0; y < oh; y++) memcpy(out[0] + (size_t) y * outStride[0], res + (size_t) y * ow, (size_t) ow);
        for (int y = 0; y < oh / 2; y++) {
            memcpy(out[1] + (size_t) y * outStride[1], res + dst.offU + (size_t) y * (ow / 2), (size_t) ow / 2);
            memcpy(out[2] + (size_t) y * outStride[2], res + dst.offV + (size_t) y * (ow / 2), (size_t) ow / 2);
        }
        return true;
    }
}

extern "C" int v7colour_convert(void *session, const uint8_t *const in[3], const int inStride[3], uint8_t *const out[3],
                                const int outStride[3], double time, double interval) {
    auto *s = static_cast<Session *>(session);
    bool ok = false;
    std::string error;
    std::unique_lock<std::mutex> u(use);   // held while it converts: no other session begins meanwhile
    bool mine;
    {
        std::lock_guard<std::mutex> l(mutex);
        mine = s == current;
    }
    if (mine && !s->tables.data.empty()) {
        if (s->gpu) {
            colourgpu::Converter *gpu = colourgpu::console();
            colourgpu::Picture p;
            colourgpu::Output o;
            for (int i = 0; i < 3; i++) {
                p.plane[i] = in[i];
                p.stride[i] = inStride[i];
                o.plane[i] = out[i];
                o.stride[i] = outStride[i];
            }
            ok = gpu->convert(p, o, interval, error);
            if (!ok) {
                const colourgpu::State state = gpu->state();
                std::lock_guard<std::mutex> l(mutex);
                st.slow = state == colourgpu::State::Slow;
                st.broken = state == colourgpu::State::Broken;
            }
        } else if (s->fit) {
            ok = fitOnProcessor(s, in, inStride, out, outStride);
        } else {
            // the PC: contiguous planes for colour.cl, as the graphics processor's staging
            const int w = s->width, h = s->height, bytes = s->depth > 8 ? 2 : 1;
            const size_t pitchY = (size_t) w * bytes, pitchC = (size_t) w / 2 * bytes;
            s->staging.resize(pitchY * h + 2 * pitchC * (h / 2) + (size_t) w * h * 3 / 2);
            uint8_t *base = s->staging.data();
            for (int y = 0; y < h; y++) memcpy(base + y * pitchY, in[0] + (size_t) y * inStride[0], pitchY);
            uint8_t *u = base + pitchY * h, *v = u + pitchC * (h / 2);
            for (int y = 0; y < h / 2; y++) {
                memcpy(u + y * pitchC, in[1] + (size_t) y * inStride[1], pitchC);
                memcpy(v + y * pitchC, in[2] + (size_t) y * inStride[2], pitchC);
            }
            colourmap::Planes src, dst;
            src.base = base;
            src.pitchY = (uint32_t) pitchY;
            src.pitchC = (uint32_t) pitchC;
            src.offU = (uint32_t) (pitchY * h);
            src.offV = src.offU + (uint32_t) (pitchC * (h / 2));
            uint8_t *res = v + pitchC * (h / 2);
            dst.base = res;
            dst.pitchY = (uint32_t) w;
            dst.pitchC = (uint32_t) w / 2;
            dst.offU = (uint32_t) (w * h);
            dst.offV = dst.offU + (uint32_t) (w / 2 * (h / 2));
            colourmap::convertRows(s->tables.data.data(), s->tables.flags, src, dst, (uint32_t) w, 0, (uint32_t) h / 2);
            for (int y = 0; y < h; y++) memcpy(out[0] + (size_t) y * outStride[0], res + (size_t) y * w, (size_t) w);
            for (int y = 0; y < h / 2; y++) {
                memcpy(out[1] + (size_t) y * outStride[1], res + dst.offU + (size_t) y * (w / 2), (size_t) w / 2);
                memcpy(out[2] + (size_t) y * outStride[2], res + dst.offV + (size_t) y * (w / 2), (size_t) w / 2);
            }
            ok = true;
        }
    } else if (!mine) {
        error = "a newer session converts";
    }
    u.unlock();
    std::lock_guard<std::mutex> l(mutex);
    if (mine) {
        (ok ? st.converted : st.described)++;
        if (!ok && st.refused.empty()) {
            st.refused = error;
        }
    }
    if (!ok && !s->told) {
        LOG_W("colour", "pictures only described from now on: %s", error.c_str());
        s->told = true;
    }
    if (ok && mine && !s->fit) {   // (the capture compares pictures of one size)
        const uint8_t *const done[3] = {out[0], out[1], out[2]};
        offer(time, in, inStride, done, outStride, s->width, s->height, s->depth);
    }
    return ok ? 1 : 0;
}

extern "C" void v7colour_close(void *session) {
    auto *s = static_cast<Session *>(session);
    std::unique_lock<std::mutex> u(use);
    bool mine;
    {
        std::lock_guard<std::mutex> l(mutex);
        mine = s == current;
    }
    colourgpu::Stats g;
    if (mine && s->gpu) {
        if (colourgpu::Converter *gpu = colourgpu::console()) {
            g = gpu->stats();
            gpu->end();
        }
    }
    u.unlock();
    if (mine) {
        std::lock_guard<std::mutex> l(mutex);
        current = nullptr;
        st.open = false;
        if (s->gpu) {
            st.gpu = g;   // this file's numbers stay readable after its end
        }
    }
    if (mine) {
        LOG_I("colour", "%s", summary(status()).c_str());
    }
    delete s;
}
