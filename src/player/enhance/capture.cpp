#include "capture.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>

#include "../../core/hash.h"
#include "../../platform/clock.h"

namespace enhance {
    namespace capture {

        namespace {
            std::atomic<bool> armed{false};
            std::mutex mutex;
            double from = 0, to = 0;
            int width = 0, height = 0;
            std::vector<Frame> slots;   // reserved at arm()
            size_t used = 0;

            size_t frameBytes(int w, int h) { return (size_t) w * h + 2 * (size_t) (w / 2) * (h / 2); }

            // the copy (mutex held, armed, room left). NG18-FIX5: shared by offer() and offerSource()
            void copy(const V7VideoFrames &frames, void *frame, double time, int kind, uint64_t pair, double phase,
                      int quality, bool elsewhere, const restoration::Strength *restoration, bool clean) {
                V7VideoPicture p{};
                if (!frames.view(frames.context, frame, &p) || p.width != width || p.height != height) return;
                Frame &s = slots[used];
                uint8_t *at = s.yuv.data();
                for (int plane = 0; plane < 3; plane++) {
                    const int pw = plane == 0 ? width : width / 2, ph = plane == 0 ? height : height / 2;
                    for (int y = 0; y < ph; y++) {
                        memcpy(at, p.data[plane] + (size_t) y * p.stride[plane], (size_t) pw);
                        at += pw;
                    }
                }
                s.time = time;
                s.kind = kind;
                s.pair = pair;
                s.phase = phase;
                s.quality = quality;
                s.elsewhere = elsewhere;
                s.restorationKnown = restoration != nullptr;
                s.restoration = restoration ? *restoration : restoration::Strength();
                s.clean = restoration != nullptr && clean;
                s.capturedAt = clockx::monotonic();
                s.width = width;
                s.height = height;
                if (++used >= slots.size()) armed.store(false);
            }
        }

        bool arm(double f, double t, int w, int h, size_t budgetBytes) {
            disarm();
            const size_t one = frameBytes(w, h), count = one == 0 ? 0 : budgetBytes / one;
            if (count == 0) return false;
            std::lock_guard<std::mutex> g(mutex);
            try {
                slots.assign(count, Frame());
                for (Frame &s: slots) s.yuv.resize(one);
            } catch (const std::bad_alloc &) {
                slots.clear();
                slots.shrink_to_fit();
                return false;
            }
            from = f;
            to = t;
            width = w;
            height = h;
            used = 0;
            armed.store(true);
            return true;
        }

        void disarm() {
            armed.store(false);
        }

        std::vector<Frame> take() {
            armed.store(false);
            std::lock_guard<std::mutex> g(mutex);
            slots.resize(used);
            std::vector<Frame> out;
            out.swap(slots);
            used = 0;
            return out;
        }

        bool wanted(double time) {
            if (!armed.load(std::memory_order_relaxed)) return false;
            std::lock_guard<std::mutex> g(mutex);
            return armed.load() && time >= from && time < to && used < slots.size();
        }

        void offerSource(const V7VideoFrames &frames, void *frame, double time, uint64_t pair, int which,
                         const restoration::Strength *restoration, bool clean) {
            if (!armed.load(std::memory_order_relaxed) || frame == nullptr || frames.view == nullptr) return;
            std::lock_guard<std::mutex> g(mutex);
            if (!armed.load() || used >= slots.size()) return;
            for (size_t i = 0; i < used; i++) {
                if (slots[i].kind == PairSource && slots[i].time == time) return;
            }
            copy(frames, frame, time, PairSource, pair, which, 0, false, restoration, clean);
        }

        void offer(const V7VideoFrames &frames, void *frame, double time, int kind, uint64_t pair, double phase,
                   int quality, bool elsewhere, const restoration::Strength *restoration, bool clean) {
            if (!armed.load(std::memory_order_relaxed) || frame == nullptr || frames.view == nullptr) return;
            std::lock_guard<std::mutex> g(mutex);
            if (!armed.load() || !(time >= from && time < to) || used >= slots.size()) return;
            copy(frames, frame, time, kind, pair, phase, quality, elsewhere, restoration, clean);
        }


        std::string y4m(const std::vector<Frame> &frames, double fps) {
            if (frames.empty()) return std::string();
            const int w = frames.front().width, h = frames.front().height;
            const int num = (int) std::lround(fps * 1000);
            std::string out = "YUV4MPEG2 W" + std::to_string(w) + " H" + std::to_string(h) + " F" + std::to_string(num)
                              + ":1000 Ip A1:1 C420jpeg XV7=capture\n";   // i18n-exempt: a file format
            for (const Frame &f: frames) {
                if (f.width != w || f.height != h) continue;
                out += "FRAME\n";   // i18n-exempt: a file format
                out.append((const char *) f.yuv.data(), f.yuv.size());
            }
            return out;
        }

        std::string index(const std::vector<Frame> &frames) {
            // i18n-exempt-begin: a file's contents
            // NG18: the restoration after the hash (earlier columns as NG17-FIX3's): restoration::fields() (NG18-FIX1:
            // all 15); "off" for a source shown as decoded, "clean" for one measured clean (shown as decoded, as
            // restoration asks: no work for the graphics processor). NG18-FIX2: a made picture has its nearer source's
            // ("-": unknown). NG18-FIX5: the phase with 6 decimals (3 rounded one made picture's phase off on the PC)
            std::string out = "# frame  media_time_s  kind  pair  phase  quality  gpu  captured_at_s  sha256(I420)  "
                              "restoration\n";
            // NG18-FIX5: "pair-source": a made picture's source, its phase column 0 (the first) or 1 (the second)
            static const char *kinds[] = {"source", "made", "substitute", "pair-source"};
            for (size_t i = 0; i < frames.size(); i++) {
                const Frame &f = frames[i];
                char line[256];
                snprintf(line, sizeof(line), "%zu  %.6f  %s  %llu  %.6f  %d  %d  %.4f  ", i, f.time,
                         kinds[f.kind < 0 || f.kind > 3 ? 0 : f.kind], (unsigned long long) f.pair, f.phase, f.quality,
                         f.elsewhere ? 1 : 0, f.capturedAt);
                const restoration::Strength &r = f.restoration;
                std::string restored = "-";
                if (f.restorationKnown && f.clean) {
                    restored = "clean";
                } else if (f.restorationKnown && !r.any()) {
                    restored = "off";
                } else if (f.restorationKnown) {
                    restored = restoration::fields(r);
                }
                out += line + hash::sha256Hex(std::string((const char *) f.yuv.data(), f.yuv.size())) + "  " + restored
                       + "\n";
            }
            // i18n-exempt-end
            return out;
        }
    }
}
