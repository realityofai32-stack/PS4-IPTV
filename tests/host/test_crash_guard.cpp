// NG16-FIX1: the crash guards judge evidence (app/crash_guard.h)
#include "check.h"

#include <cstring>

#include "app/crash_guard.h"
#include "platform/termination.h"
#include "storage/settings_store.h"

using namespace crashguard;

namespace {
    std::string rec(uint32_t kind, uint32_t value) {
        uint32_t r[5] = {0x56375832u, kind, value, 0, 0};
        return std::string(reinterpret_cast<const char *>(r), sizeof(r));
    }
    const Bits HW{exitflow::HardwareSession, exitflow::HardwareSteady, exitflow::HardwareStopped};
    Trace silent(uint32_t context) {
        return readTrace(rec(1, 0) + rec(8, context));
    }
}

TEST(crashguard_reads_how_a_run_ended) {
    CHECK(readTrace(rec(1, 0)).end == End::Silent);
    CHECK(!readTrace(rec(1, 0)).labelled);
    Trace t = readTrace(rec(1, 0) + rec(8, 3) + rec(8, 15) + rec(16, 5));
    CHECK(t.end == End::Silent && t.labelled && t.context == 15);
    // the app's own exit (SaveProgress, DestroyScreens ... SystemExit), a close signal, atexit
    CHECK(readTrace(rec(1, 0) + rec(8, 15) + rec(2, 2) + rec(3, 2)).end == End::Exited);
    CHECK(readTrace(rec(1, 0) + rec(2, 11)).end == End::Exited);
    CHECK(readTrace(rec(1, 0) + rec(4, 15)).end == End::Exited);
    CHECK(readTrace(rec(1, 0) + rec(6, 0)).end == End::Exited);
    // mpv's own stages are not an exit
    CHECK(readTrace(rec(1, 0) + rec(2, 4) + rec(3, 4)).end == End::Silent);
    // faults win, also during the exit
    CHECK(readTrace(rec(1, 0) + rec(5, 11)).end == End::Crashed);
    CHECK(readTrace(rec(1, 0) + rec(2, 2) + rec(11, 7)).end == End::Crashed);
    CHECK(readTrace(rec(1, 0) + rec(10, 1)).end == End::Crashed);
    CHECK(readTrace(rec(1, 0) + rec(15, 120)).end == End::Crashed);
    // a torn last record is ignored, text records are skipped
    CHECK(readTrace(rec(1, 0) + rec(8, 9) + std::string(7, 'x')).context == 9);
}

TEST(crashguard_finds_the_previous_run_of_this_build) {
    const std::string names[] = {"V7-Player-B2-lifecycle-run000003.bin", "V7-Player-B2-lifecycle-run000004.bin",
                                 "V7-Player-B1-lifecycle-run000009.bin", "V7-Player-B2-lifecycle-run000001.bin",
                                 "V7-Player-B2-lifecycle-run00000x.bin", "log.txt"};
    CHECK_EQ(previousTrace("B2", 4, names, 6), std::string("V7-Player-B2-lifecycle-run000003.bin"));
    CHECK_EQ(previousTrace("B2", 2, names, 6), std::string("V7-Player-B2-lifecycle-run000001.bin"));
    CHECK(previousTrace("B2", 1, names, 6).empty());   // the first run of this build
    CHECK(previousTrace("B3", 7, names, 6).empty());
}

TEST(crashguard_marker_text_tells_the_work) {
    const char *before = "V7 HW3 diagnostic log start, before any native call";
    CHECK(workOf("V7 HW3 diagnostic log start, before any native call", before, "HW3 active") == Work::Before);
    CHECK(workOf("V7 HW3 native module initialization; see append-only hwdec log", before, "HW3 active") == Work::SetUp);
    CHECK(workOf("AllocateComputeQueue", before, "HW3 active") == Work::SetUp);
    CHECK(workOf("HW3 active Decode/Flush/Reset; native synchronous calls cannot be cancelled", before, "HW3 active")
          == Work::Session);
}

TEST(crashguard_another_build_or_a_close_never_counts) {
    // NG16's start after NG15's run: the marker belongs to NG15 (no earlier trace of this build)
    Feature f;
    CHECK(beginStart(f));
    Judgement j = judge(f, Trace(), Work::SetUp, HW);
    CHECK(j.verdict == Verdict::Ignored && f.points == 0);
    // the previous run was closing (its own exit), or the decoder had already stopped itself (handled in that run)
    j = judge(f, readTrace(rec(1, 0) + rec(8, 15) + rec(2, 2)), Work::Session, HW);
    CHECK(j.verdict == Verdict::Ignored);
    j = judge(f, silent(exitflow::HardwareStopped | exitflow::HardwareSetting), Work::Session, HW);
    CHECK(j.verdict == Verdict::Ignored);
    j = judge(f, silent(exitflow::HardwareStopped), Work::Session, HW);
    CHECK(j.verdict == Verdict::Ignored && f == Feature());
    // a marker of the decoder's log start: nothing native ran
    j = judge(f, silent(0), Work::Before, HW);
    CHECK(j.verdict == Verdict::Ignored);
}

TEST(crashguard_closing_while_watching_keeps_hardware_decoding) {
    // the user closes V7 from the system menu during steady hardware playback: no record, a steady session label
    Feature f;
    const Trace closed = silent(exitflow::HardwareSession | exitflow::HardwareSteady);
    for (int i = 0; i < QUIET_ENDS - 1; i++) {
        CHECK(beginStart(f));
        Judgement j = judge(f, closed, Work::Session, HW);
        CHECK(j.verdict == Verdict::Counted && f.points == 0);
    }
    // a normal end of a session in between clears it: it never adds up
    CHECK(succeeded(f));
    CHECK(f == Feature());
    for (int i = 0; i < 10; i++) {
        CHECK(beginStart(f));
        CHECK(judge(f, closed, Work::Session, HW).verdict == Verdict::Counted);
        succeeded(f);
    }
    CHECK(f == Feature());
    CHECK(!succeeded(f));   // nothing to clear: no save
}

TEST(crashguard_real_failures_pause_then_retry_then_stop_for_the_build) {
    Feature f;
    const Trace crashed = readTrace(rec(1, 0) + rec(8, exitflow::HardwareSession) + rec(5, 11));
    // 1st proven crash: paused for this start and the next
    CHECK(beginStart(f));
    Judgement j = judge(f, crashed, Work::Session, HW);
    CHECK(j.verdict == Verdict::Paused && j.points == 2 && f.pauses == 1);
    CHECK(!beginStart(f));   // the next start: still paused (the feature did not run: no marker)
    CHECK(beginStart(f));    // tried again
    // 2nd: set-up ended silently (a crash while creating the decoder)
    j = judge(f, silent(exitflow::HardwareSetting), Work::SetUp, HW);
    CHECK(j.verdict == Verdict::Paused && f.pauses == 2);
    CHECK(!beginStart(f));
    CHECK(beginStart(f));
    // 3rd: off for the rest of this build, told as such
    j = judge(f, crashed, Work::Session, HW);
    CHECK(j.verdict == Verdict::OffForBuild && f.off);
    for (int i = 0; i < 5; i++) {
        CHECK(!beginStart(f));
    }
}

TEST(crashguard_early_session_ends_and_quiet_ends_are_bounded) {
    // two silent ends early in a session (no steady label) in a row: paused
    Feature f;
    const Trace early = silent(exitflow::HardwareSession);
    CHECK(judge(f, early, Work::Session, HW).verdict == Verdict::Counted && f.points == 1);
    CHECK(judge(f, early, Work::Session, HW).verdict == Verdict::Paused);
    // a session that ended silently within the label's quarter second: also counted (no positive evidence)
    Feature g;
    CHECK(judge(g, silent(exitflow::HardwareSetting), Work::Session, HW).verdict == Verdict::Counted);
    // three quiet ends in a row without one good session: a failure that crashes later in playback is bounded too
    Feature q;
    const Trace steady = silent(exitflow::HardwareSession | exitflow::HardwareSteady);
    CHECK(judge(q, steady, Work::Session, HW).verdict == Verdict::Counted);
    CHECK(judge(q, steady, Work::Session, HW).verdict == Verdict::Counted);
    CHECK(judge(q, steady, Work::Session, HW).verdict == Verdict::Paused);
}

TEST(crashguard_state_is_kept_per_build) {
    SettingsStore store("");
    store.setBuild("B1");
    store.get().guardBuild = "B1";
    store.get().hwGuard.points = 1;
    store.get().hwGuard.pauses = 2;
    store.get().hwGuard.pausedStarts = 1;
    store.get().gpuGuard.off = true;
    store.get().fxGuard.quiet = 2;
    const std::string text = store.serialize();
    SettingsStore same("");
    same.setBuild("B1");
    std::string error;
    CHECK(same.deserialize(text, &error));
    CHECK(same.get().hwGuard == store.get().hwGuard && same.get().gpuGuard.off && same.get().fxGuard.quiet == 2);
    // another build starts clean: nothing an earlier build decided holds a feature off
    SettingsStore next("");
    next.setBuild("B2");
    CHECK(next.deserialize(text, &error));
    CHECK(next.get().hwGuard == Feature() && next.get().gpuGuard == Feature() && next.get().fxGuard == Feature());
    CHECK(next.get().hwDecode && next.get().gpuDrawing && next.get().hwDecodeExtended);
    // damaged numbers are clamped
    store.get().hwGuard.pausedStarts = 99;
    store.get().hwGuard.pauses = -4;
    CHECK(same.deserialize(store.serialize(), &error) && same.get().hwGuard.pausedStarts == PAUSED_STARTS
          && same.get().hwGuard.pauses == 0);
}

TEST(crashguard_system_menu_close_counts_nothing_ng17fix3) {
    // Reproduced (NG17-FIX2 and earlier): two closes from the PS menu early in hardware sessions (no signal reaches
    // V7, so the trace only ends) paused hardware decoding with the "stopped unexpectedly" notice.
    Feature old;
    const Trace early = silent(exitflow::HardwareSetting | exitflow::NativeModules | exitflow::HardwareSession);
    CHECK(beginStart(old));
    CHECK(judge(old, early, Work::Session, HW).verdict == Verdict::Counted);
    CHECK(beginStart(old));
    CHECK(judge(old, early, Work::Session, HW).verdict == Verdict::Paused);
    // Corrected: the same ends with the system's interface over V7 (exitflow::SystemUi) count nothing, any number of
    // times, for every feature and every kind of work (set-up included)
    static_assert(SYSTEM_UI == exitflow::SystemUi, "one label");
    Feature f;
    const Trace menu = silent(exitflow::HardwareSetting | exitflow::NativeModules | exitflow::HardwareSession
                              | exitflow::SystemUi);
    for (int i = 0; i < 10; i++) {
        CHECK(beginStart(f));
        CHECK(judge(f, menu, Work::Session, HW).verdict == Verdict::Ignored);
        CHECK(judge(f, menu, Work::SetUp, HW).verdict == Verdict::Ignored);
    }
    CHECK(f == Feature());
    // a recorded fault still counts with the label (a crash while the menu was open is still a crash)
    const Trace fault = readTrace(rec(1, 0) + rec(8, exitflow::HardwareSession | exitflow::SystemUi) + rec(5, 11));
    CHECK(fault.end == End::Crashed);
    CHECK(judge(f, fault, Work::Session, HW).points == 2);
    // and without the label a silent end is judged exactly as before
    Feature g;
    CHECK(judge(g, early, Work::Session, HW).points == 1);
}
