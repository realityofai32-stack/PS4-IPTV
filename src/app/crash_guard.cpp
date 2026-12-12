#include "crash_guard.h"

#include <cstdio>
#include <cstring>

namespace crashguard {

    namespace {
        constexpr uint32_t RECORD = 0x56375832;   // platform/termination.cpp
        uint32_t u32(const std::string &b, size_t at) {
            return (uint32_t) (unsigned char) b[at] | (uint32_t) (unsigned char) b[at + 1] << 8
                   | (uint32_t) (unsigned char) b[at + 2] << 16 | (uint32_t) (unsigned char) b[at + 3] << 24;
        }
    }

    Trace readTrace(const std::string &bytes) {
        Trace t;
        t.end = End::Silent;
        for (size_t at = 0; at + 20 <= bytes.size(); at += 20) {
            if (u32(bytes, at) != RECORD) {
                continue;   // text parts of an assertion
            }
            const uint32_t kind = u32(bytes, at + 4);
            const uint32_t value = u32(bytes, at + 8);
            switch (kind) {
                case 4:    // a close signal
                case 6:    // atexit
                    if (t.end != End::Crashed) t.end = End::Exited;
                    break;
                case 2:    // before a stage of the app's own exit (exitflow::Stage): Requested, SaveProgress,
                           // SystemExit, DestroyScreens, DestroyApplication (mpv's stages also come with a stop)
                    if (t.end != End::Crashed && (value == 1u || value == 2u || value == 11u || value == 17u
                                                  || value == 18u)) {
                        t.end = End::Exited;
                    }
                    break;
                case 5:    // a fatal signal
                case 10:   // C++ terminate
                case 11:   // abort()
                case 15:   // a failed assertion
                    t.end = End::Crashed;
                    break;
                case 8:
                    t.labelled = true;
                    t.context = value;
                    break;
                default:
                    break;
            }
        }
        return t;
    }

    std::string previousTrace(const std::string &build, unsigned current, const std::string *names, size_t count) {
        const std::string head = "V7-Player-" + build + "-lifecycle-run";
        unsigned best = 0;
        std::string found;
        for (size_t i = 0; i < count; i++) {
            const std::string &n = names[i];
            if (n.size() != head.size() + 10 || n.compare(0, head.size(), head) != 0
                || n.compare(head.size() + 6, 4, ".bin") != 0) {
                continue;
            }
            unsigned number = 0;
            bool digits = true;
            for (size_t k = head.size(); k < head.size() + 6; k++) {
                digits = digits && n[k] >= '0' && n[k] <= '9';
                number = number * 10 + (unsigned) (n[k] - '0');
            }
            if (digits && number < current && number > best) {
                best = number;
                found = n;
            }
        }
        return found;
    }

    Work workOf(const std::string &marker, const char *beforeStep, const char *sessionPrefix) {
        if (marker.empty()) {
            return Work::SetUp;   // an empty marker: written, then nothing (a step of its own)
        }
        if (beforeStep != nullptr && marker.rfind(beforeStep, 0) == 0) {
            return Work::Before;
        }
        if (sessionPrefix != nullptr && marker.rfind(sessionPrefix, 0) == 0) {
            return Work::Session;
        }
        return Work::SetUp;
    }

    bool beginStart(Feature &f) {
        if (f.off) {
            return false;
        }
        if (f.pausedStarts > 0) {
            f.pausedStarts--;
            return false;
        }
        return true;
    }

    Judgement judge(Feature &f, const Trace &t, Work work, const Bits &bits) {
        Judgement j;
        if (work == Work::None || work == Work::Before) {
            j.reason = work == Work::None ? "no marker" : "it ended before any native call";
            return j;
        }
        if (t.end == End::OtherBuild) {
            j.reason = "the marker was left by another build";
            return j;
        }
        if (t.end == End::Exited) {
            j.reason = "that run was closing";
            return j;
        }
        if (t.end == End::Silent && t.labelled && (t.context & SYSTEM_UI) != 0) {
            j.reason = "that run was closed from the system menu (the system's interface was over V7 at its end)";
            return j;
        }
        const bool active = t.labelled && (t.context & bits.active) != 0;
        if (bits.stopped != 0 && t.labelled && (t.context & bits.stopped) != 0) {
            j.reason = "the work had already been stopped in that run (a fault it handled)";
            return j;
        }
        if (t.end == End::Crashed) {
            j.points = 2;
            j.reason = "that run crashed while it was in use";
        } else if (work == Work::SetUp) {
            j.points = 2;
            j.reason = "that run ended during its set-up";
        } else if (active && bits.steady != 0 && (t.context & bits.steady) != 0) {
            f.quiet++;
            if (f.quiet >= QUIET_ENDS) {
                j.points = 2;
                j.reason = "that run ended without a trace during steady use, the third time in a row";
                f.quiet = 0;
            } else {
                j.verdict = Verdict::Counted;
                j.reason = "that run ended without a trace during steady use (most likely closed from the system menu)";
                return j;
            }
        } else {
            j.points = 1;
            j.reason = "that run ended without a trace early in a session";
        }
        f.points += j.points;
        if (f.points < PAUSE_POINTS) {
            j.verdict = Verdict::Counted;
            return j;
        }
        f.points = 0;
        f.quiet = 0;
        f.pauses++;
        if (f.pauses >= MAX_PAUSES) {
            f.off = true;
            f.pausedStarts = 0;
            j.verdict = Verdict::OffForBuild;
        } else {
            f.pausedStarts = PAUSED_STARTS - 1;
            j.verdict = Verdict::Paused;
        }
        return j;
    }

    bool succeeded(Feature &f) {
        if (f.points == 0 && f.quiet == 0) {
            return false;
        }
        f.points = 0;
        f.quiet = 0;
        return true;
    }

    const char *verdictName(Verdict v) {
        switch (v) {
            case Verdict::Counted:
                return "counted";
            case Verdict::Paused:
                return "paused for this start and the next";
            case Verdict::OffForBuild:
                return "off for this build";
            default:
                return "ignored";
        }
    }
}
