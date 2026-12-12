#include "loop_watch.h"

#include <algorithm>

#include "../platform/clock.h"
#include "../platform/log.h"

namespace loopwatch {

    const char *name(Phase p) {
        static const char *names[PHASES] = {"input", "screens", "jobs", "images", "native", "player",
                                            "video render", "video wait", "draw+swap"};
        return p >= 0 && p < PHASES ? names[p] : "?";
    }

    Phase Stall::largest() const {
        return (Phase) (std::max_element(phaseMs.begin(), phaseMs.end()) - phaseMs.begin());
    }

    void Record::reset(double refreshMs) {
        *this = Record();
        limitMs = (refreshMs > 4 && refreshMs < 60 ? refreshMs : 1000 / 59.94) * 1.5;
    }

    void Record::add(double at, const std::array<double, PHASES> &phaseMs, bool video) {
        count++;
        double ms = 0;
        for (double v: phaseMs) {
            ms += std::max(0.0, v);
        }
        if (ms <= limitMs) {
            return;
        }
        slow++;
        Stall s;
        s.at = at;
        s.ms = ms;
        s.phaseMs = phaseMs;
        s.video = video;
        for (int i = 0; i < PHASES; i++) {
            inStalls[(size_t) i] += std::max(0.0, phaseMs[(size_t) i]);
        }
        largestIn[(size_t) s.largest()]++;
        if (kept < WORST) {
            longest[(size_t) kept++] = s;
            return;
        }
        auto shortest = std::min_element(longest.begin(), longest.end(),
                                         [](const Stall &a, const Stall &b) { return a.ms < b.ms; });
        if (shortest->ms < ms) {
            *shortest = s;
        }
    }

    std::array<Stall, Record::WORST> Record::worst(int &n) const {
        std::array<Stall, WORST> out = longest;
        n = kept;
        std::sort(out.begin(), out.begin() + kept, [](const Stall &a, const Stall &b) { return a.at < b.at; });
        return out;
    }

    std::string Record::summary() const {
        std::string text = diag::format("NG13-FIX2 main loop: %llu passes, %llu over %.1f ms (1.5 refreshes)",
                                        (unsigned long long) count, (unsigned long long) slow, limitMs);
        if (slow == 0) {
            return text;
        }
        text += "; their time by part ms:";
        for (int i = 0; i < PHASES; i++) {
            text += diag::format(" %s %.0f%s", name((Phase) i), inStalls[(size_t) i], i + 1 < PHASES ? "," : "");
        }
        text += "; longest part:";
        bool first = true;
        for (int i = 0; i < PHASES; i++) {
            if (largestIn[(size_t) i] > 0) {
                text += diag::format("%s %s %llu", first ? "" : ",", name((Phase) i),
                                     (unsigned long long) largestIn[(size_t) i]);
                first = false;
            }
        }
        int n = 0;
        const std::array<Stall, WORST> w = worst(n);
        text += "; longest passes:";
        for (int i = 0; i < n; i++) {
            const Stall &s = w[(size_t) i];
            const Phase p = s.largest();
            text += diag::format("%s at %.2f s %.1f ms (%s %.1f%s)", i ? "," : "", s.at, s.ms, name(p),
                                 s.phaseMs[(size_t) p], s.video ? ", new picture" : "");
        }
        return text;
    }

    namespace {
        Record record;
        bool on = false;
        double started = 0, passStart = 0, lastMark = 0, renderMs = 0, waitMs = 0;
        bool inPass = false, newPicture = false;
        std::array<double, PHASES> parts{};
    }

    void startRecording(double refreshHz) {
        record.reset(refreshHz > 0 ? 1000 / refreshHz : 0);
        diag::writerStats(true);   // NG13-FIX3: the log writer's numbers from this picture on
        started = clockx::monotonic();
        on = true;
    }

    void stopRecording() { on = false; }

    bool recording() { return on; }

    const Record &current() { return record; }

    std::string logWriterSummary() {
        const diag::WriterStats w = diag::writerStats();
        return diag::format("NG13-FIX3 log writer (own thread%s): %llu lines in %llu writes, write+flush mean %.2f ms "
                            "worst %.1f ms, debug output worst %.1f ms, at most %llu lines waiting",
                            w.running ? "" : ", not running", (unsigned long long) w.lines,
                            (unsigned long long) w.writes, w.writes ? w.writeMs / (double) w.writes : 0.0,
                            w.worstWriteMs, w.worstDebugMs, (unsigned long long) w.mostQueued);
    }

    void beginPass() {
        passStart = lastMark = clockx::monotonic();
        parts.fill(0);
        renderMs = waitMs = 0;
        newPicture = false;
        inPass = true;
    }

    void mark(Phase p) {
        if (!inPass || p < 0 || p >= PHASES) {
            return;
        }
        const double t = clockx::monotonic();
        parts[(size_t) p] += (t - lastMark) * 1000;
        lastMark = t;
    }

    void video(double render, double wait) {
        renderMs += render;
        waitMs += wait;
        newPicture = true;
    }

    void endPass() {
        if (!inPass) {
            return;
        }
        inPass = false;
        const double t = clockx::monotonic();
        // the draw pass holds the video texture's own times
        const double draw = (t - lastMark) * 1000;
        parts[VIDEO_RENDER] += renderMs;
        parts[VIDEO_WAIT] += waitMs;
        parts[DRAW_SWAP] += std::max(0.0, draw - renderMs - waitMs);
        if (on) {
            record.add(passStart - started, parts, newPicture);
        }
    }
}
