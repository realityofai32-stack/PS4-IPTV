// NG16-FIX1: the crash guards of hardware decoding, its extended mode, drawing on the graphics processor and video
// processing, judged on evidence instead of on a marker alone.
//
// A marker file exists while such work runs (hwdec/validated/platform.c, App). Until NG16 a marker found at start
// switched the feature off for the whole build. But on the PS4 a close from the system menu (or an installation, or
// a power cut) ends the process silently: the console's lifecycle traces show no close signal at all, only faults
// leave a record. So "the previous run ended while hardware decoding was in use" usually means "the user closed V7
// while watching", and since NG15 there is no switch to bring the feature back.
//
// The previous run of the same build tells more (its lifecycle trace, platform/termination.h): a recorded fault, the
// state the app last labelled (a hardware session, a steady one, one the decoder had already stopped), or nothing.
// A marker left by another build (the first run of a build has no earlier trace) means nothing for this one.
//
// Points per feature: a proven crash or an end during set-up 2, an end early in a session 1, an end in steady work
// counts as a quiet end (3 in a row without a good session between = 2 points). 2 points pause the feature for this
// start and the next; then it is tried again. The third pause in one build turns it off for that build (the next
// build tries again). A session that ends normally clears the points. Pure logic: no files, no clock.

#ifndef PS4IPTV_APP_CRASH_GUARD_H
#define PS4IPTV_APP_CRASH_GUARD_H

#include <cstdint>
#include <string>

namespace crashguard {

    // NG17-FIX3: the context label for "the system's interface was over V7" (= exitflow::SystemUi). A run that ended
    // without a record while it was set is a close from the system menu: it counts nothing against any feature. A
    // recorded fault still counts (End::Crashed), whatever the label.
    constexpr uint32_t SYSTEM_UI = 2048;

    constexpr int PAUSE_POINTS = 2;
    constexpr int PAUSED_STARTS = 2;   // the start that found it and the next one
    constexpr int MAX_PAUSES = 3;      // the third pause of a build: off for that build
    constexpr int QUIET_ENDS = 3;      // steady-work ends in a row that count as a failure

    // how the previous run of this build ended, from its lifecycle trace
    enum class End {
        OtherBuild,   // no earlier run of this build: a marker belongs to another build
        Exited,       // it went through its own exit (or was asked to close)
        Crashed,      // a fault, an abort, a failed assertion or an uncaught exception was recorded
        Silent        // nothing recorded at the end: closed by the system, power, or a fault without a record
    };

    struct Trace {
        End end = End::OtherBuild;
        bool labelled = false;     // the app labelled its state at least once (context records)
        uint32_t context = 0;      // the last label (exitflow::Context bits)
    };

    // a lifecycle trace's bytes (records of 20 bytes, platform/termination.cpp)
    Trace readTrace(const std::string &bytes);

    // the file name of the run before `current` in `names` (this build's traces), "" if there is none:
    // V7-Player-<build>-lifecycle-runNNNNNN.bin
    std::string previousTrace(const std::string &build, unsigned current, const std::string *names, size_t count);

    // what the marker says the work was doing
    enum class Work {
        None,       // no marker
        Before,     // before any native call (the decoder's diagnostic log starting): nothing to judge
        SetUp,      // loading modules, creating a decoder, a native step of its own
        Session     // a running session
    };

    // the feature's state for this build (settings.json "guards")
    struct Feature {
        int points = 0;
        int quiet = 0;          // steady-work ends in a row
        int pausedStarts = 0;   // later starts still to go without the feature
        int pauses = 0;         // in this build
        bool off = false;       // for the rest of this build

        bool operator==(const Feature &o) const {
            return points == o.points && quiet == o.quiet && pausedStarts == o.pausedStarts && pauses == o.pauses
                   && off == o.off;
        }
        bool operator!=(const Feature &o) const { return !(*this == o); }
    };

    // the labels that matter for one feature
    struct Bits {
        uint32_t active;   // the work ran
        uint32_t steady;   // and had run long enough to be past its start
        uint32_t stopped;  // the work had already been stopped in that run (a fault it handled): 0 = no such label
    };

    enum class Verdict {
        Ignored,     // nothing against the feature
        Counted,     // points or a quiet end, still on
        Paused,      // off for this start and the next
        OffForBuild  // off until the next build
    };

    struct Judgement {
        Verdict verdict = Verdict::Ignored;
        int points = 0;        // what this end added
        std::string reason;    // for the log (English, i18n-exempt)
    };

    // at every start, before judging: counts a pause down. true = the feature may run in this start (unless the
    // judgement then pauses it: Paused / OffForBuild)
    bool beginStart(Feature &f);

    // a marker was found: judge the end of the previous run for this feature
    Judgement judge(Feature &f, const Trace &t, Work work, const Bits &bits);

    // the work ended normally (a session closed with pictures): points and quiet ends cleared. true = changed
    bool succeeded(Feature &f);

    // the decoder marker's text -> what it was doing
    Work workOf(const std::string &marker, const char *beforeStep, const char *sessionPrefix);

    const char *verdictName(Verdict v);
}

#endif // PS4IPTV_APP_CRASH_GUARD_H
