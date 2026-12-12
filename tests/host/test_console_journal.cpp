// The journal of the console test and of the GPU lab (src/app/console_test): a step that closed the program must be
// noticed and must never run again by itself, whatever state its file is in.

#include <cstdlib>
#include <cstdio>
#include <string>
#include <vector>

#include "check.h"
#include "../../src/app/console_test.h"
#include "../../src/player/bench/media_preflight.h"
#include "../../src/platform/fs.h"

using consoletest::Journal;
using consoletest::State;

namespace {

    const std::vector<std::string> STEPS = {"one", "two", "three"};

    struct Folder {
        std::string dir;

        Folder() {
            const char *base = std::getenv("PS4IPTV_TEST_TMP");   // as the other tests: never the folder they start in
            dir = fs::join(base ? base : ".", "console-journal");
            fs::ensureDir(dir);
            clean();
        }

        ~Folder() { clean(); }

        std::string path() const { return fs::join(dir, "journal.txt"); }

        void clean() {
            for (const char *f: {"journal.txt", "journal.txt.bak", "journal.txt.tmp"}) {
                fs::removeFile(fs::join(dir, f));
            }
        }
    };

    std::string read(const std::string &path) {
        std::string text;
        fs::readFile(path, text, 1 << 20);
        return text;
    }
}

TEST(console_journal_starts_empty_and_runs_in_order) {
    Folder f;
    Journal j(f.path(), "build 1", STEPS);
    CHECK(!j.load());   // nothing yet
    CHECK(j.next() == "one" && j.count(State::Waiting) == 3 && j.state("two") == State::Waiting);
    CHECK(!fs::exists(f.path()));   // looking does not write anything
    CHECK(j.begin("one") && j.state("one") == State::Running && j.next() == "two");
    CHECK(read(f.path()).find("one\trunning") != std::string::npos);   // on disk before the step runs
    CHECK(j.finish("one", State::Passed, "fine") && j.detail("one") == "fine");
    CHECK(j.begin("two") && j.finish("two", State::Skipped, "not here") && j.next() == "three");
    CHECK(j.count(State::Passed) == 1 && j.count(State::Skipped) == 1 && j.count(State::Waiting) == 1);

    Journal again(f.path(), "build 1", STEPS);
    CHECK(again.load());
    CHECK(again.state("one") == State::Passed && again.detail("one") == "fine" && again.state("two") == State::Skipped);
    CHECK(again.next() == "three" && again.count(State::Crashed) == 0);
}

TEST(console_journal_marks_what_closed_the_program) {
    Folder f;
    {
        Journal j(f.path(), "build 1", STEPS);
        CHECK(j.begin("one") && j.finish("one", State::Passed, ""));
        CHECK(j.begin("two"));   // ... and the program closes
    }
    Journal j(f.path(), "build 1", STEPS);
    CHECK(j.load() && j.state("two") == State::Crashed && j.count(State::Crashed) == 1);
    CHECK(read(f.path()).find("two\tcrashed") != std::string::npos);   // also when it closes again at once
    CHECK(j.next() == "three");                  // the rest goes on
    CHECK(!j.begin("two"));                      // never again by itself
    CHECK(!j.begin("one") && !j.begin("nothing like this"));
    Journal third(f.path(), "build 1", STEPS);
    CHECK(third.load() && third.state("two") == State::Crashed);
    CHECK(third.restart() && third.next() == "one" && third.count(State::Waiting) == 3 && third.detail("one").empty());
}

TEST(console_journal_ignores_other_builds_and_damaged_files) {
    Folder f;
    {
        Journal j(f.path(), "build 1", STEPS);
        CHECK(j.begin("one") && j.finish("one", State::Passed, "old"));
        CHECK(j.begin("two"));
    }
    const std::string before = read(f.path());
    Journal other(f.path(), "build 2", STEPS);
    CHECK(!other.load() && other.count(State::Waiting) == 3 && other.next() == "one");
    CHECK(read(f.path()) == before);             // the other build's results are not changed before a new step runs
    CHECK(other.begin("one"));
    Journal older(f.path(), "build 1", STEPS);
    CHECK(!older.load());                        // (they are replaced then)

    // Anything that is not a whole, known line is left out. A step that was running stays noticed.
    const std::string head = "v7-console-test build 3\n";
    for (const std::string &text: {std::string(), std::string("v7-console-test"), std::string("\n\n\n"),
                                   std::string(200, 'x'), head + "one\trunning\n" + "two\tpass", head + "one\trunning"}) {
        CHECK(fs::writeFileAtomic(f.path(), text));
        Journal d(f.path(), "build 3", STEPS);
        d.load();
        CHECK(d.count(State::Passed) == 0);
        CHECK(d.next() == "one" || d.state("one") == State::Crashed);
    }
    CHECK(fs::writeFileAtomic(f.path(), head + "one\trunning\t\nfour\tpassed\t\ntwo\tnonsense\tx\n\tpassed\t\n"
                                              "three\tpassed\tgood\n"));
    Journal d(f.path(), "build 3", STEPS);
    CHECK(d.load() && d.state("one") == State::Crashed && d.state("two") == State::Waiting);
    CHECK(d.state("three") == State::Passed && d.detail("three") == "good");
}

TEST(console_journal_never_starts_a_step_it_cannot_save) {
    Folder f;
    Journal j(fs::join(f.dir, "missing/folder/journal.txt"), "build 1", STEPS);
    CHECK(!j.begin("one"));                      // a crash could not be noticed
    CHECK(j.state("one") == State::Waiting && j.next() == "one");
}

TEST(console_journal_recovers_the_previous_running_marker_from_backup) {
    Folder f;
    Journal journal(f.path(), "build 1", STEPS);
    CHECK(journal.begin("one"));
    CHECK(std::rename(f.path().c_str(), (f.path() + ".bak").c_str()) == 0);
    Journal recovered(f.path(), "build 1", STEPS);
    CHECK(recovered.load());
    CHECK(recovered.state("one") == State::Crashed);
    CHECK(recovered.next() == "two");
}

TEST(console_journal_keeps_every_text_on_one_line) {
    Folder f;
    Journal j(f.path(), "a build\nwith two\tlines", STEPS);
    const std::string bad = "first\nsecond\tthird\rfourth " + std::string(1000, 'z');
    CHECK(j.begin("one") && j.finish("one", State::Failed, bad));
    Journal again(f.path(), "a build\nwith two\tlines", STEPS);
    CHECK(again.load() && again.state("one") == State::Failed);
    CHECK(again.detail("one").size() == 400 && again.detail("one").compare(0, 25, "first second third fourth") == 0);
    CHECK(again.state("two") == State::Waiting && again.next() == "two");
    CHECK(!again.finish("two", State::Running, "") && !again.finish("two", State::Waiting, ""));
    CHECK(!again.finish("nothing like this", State::Passed, ""));
}

TEST(console_journal_resumes_with_timeouts_and_focus_without_clearing_passes) {
    Folder f;
    Journal first(f.path(), "NG4", {"pass", "stopped", "timeout", "waiting", "native"});
    CHECK(first.begin("pass") && first.finish("pass", State::Passed, "verified"));
    CHECK(first.begin("timeout") && first.finish("timeout", State::TimedOut, "five seconds"));
    CHECK(first.begin("stopped"));
    CHECK(first.finish("native", State::Crashed, "native queue"));
    Journal resumed(f.path(), "NG4", {"pass", "stopped", "timeout", "waiting", "native"});
    CHECK(resumed.load(true));
    CHECK(resumed.state("stopped") == State::Interrupted);
    CHECK(resumed.state("timeout") == State::TimedOut && resumed.detail("timeout") == "five seconds");
    CHECK(resumed.next({"pass", "timeout", "native"}).empty());
    CHECK(resumed.next({"waiting"}) == "waiting");
    CHECK(resumed.retry());
    CHECK(resumed.next({"timeout"}) == "timeout");
    CHECK(resumed.state("pass") == State::Passed && resumed.detail("pass") == "verified");
    CHECK(resumed.state("native") == State::Crashed);
    CHECK(resumed.next() == "stopped");
}

TEST(console_media_preflight_checks_fragmented_playlist_dependencies) {
    Folder fixture;
    const std::string folder = fs::join(fixture.dir, "partial-media");
    const std::string hls = fs::join(folder, "ng3f-hls");
    CHECK(fs::ensureDir(hls));
    const std::string leaf = fs::join(hls, "master.m3u8");
    CHECK(fs::writeFileReplace(leaf, "short\n"));
    const auto report = bench::media::inspect(folder);
    CHECK(report.wrongSize.size() == 1 && report.wrongSize.front() == "ng3f-hls/master.m3u8");
    CHECK(report.issue("ng3f-hls/master.m3u8").find("ng3f-hls/") != std::string::npos);
    CHECK(report.issue("pitch-1080p30.mkv") == "missing: pitch-1080p30.mkv");
    CHECK(report.issue("unrelated").empty());
}

TEST(console_journal_keeps_warning_and_unsupported) {   // NG7 states: done, kept after a reload, not requeued
    Folder f;
    {
        Journal j(f.path(), "build 1", STEPS);
        CHECK(j.begin("one") && j.finish("one", State::Warning, "look"));
        CHECK(j.begin("two") && j.finish("two", State::Unsupported, "no AVX"));
        CHECK(j.next() == "three" && j.count(State::Warning) == 1 && j.count(State::Unsupported) == 1);
    }
    Journal again(f.path(), "build 1", STEPS);
    CHECK(again.load());
    CHECK(again.state("one") == State::Warning && again.detail("one") == "look" && again.state("two") == State::Unsupported);
    CHECK(again.retry() && again.state("one") == State::Warning && again.state("two") == State::Unsupported);
    CHECK(again.next() == "three" && again.next({"one", "two"}).empty());
}

// NG17-FIX3: a new session never takes earlier results; resume, retry and the report stay in their session
TEST(console_journal_sessions_start_fresh) {
    Folder folder;
    {
        Journal j(folder.path(), "b1", STEPS);
        j.load();   // no file yet
        CHECK(j.session().id.empty());
        CHECK(j.startSession("S0001-010000", "quick"));
        CHECK(j.begin("one") && j.finish("one", State::Passed, "ok"));
        CHECK(j.begin("two"));   // V7 closes while "two" runs
    }
    {
        Journal j(folder.path(), "b1", STEPS);
        CHECK(j.load(true));
        CHECK(j.session().id == "S0001-010000" && j.session().scope == "quick");
        CHECK(j.session().status == consoletest::SessionStatus::Interrupted);
        CHECK(j.state("one") == State::Passed && j.state("two") == State::Interrupted);
        CHECK(j.next() == "three");   // a resume continues inside the session
        CHECK(j.setSessionReport("V7-b1-Validation-Report-run000001-S0001-010000-010500.zip", "on the console"));
        // Reproduced (NG17-FIX2): the old Quick press with every step ended said "Finished" and ran nothing; the
        // results of the earlier run satisfied it. Corrected: a new session forgets them.
        CHECK(j.finish("three", State::Failed, "bad"));
        CHECK(j.next().empty());
        CHECK(j.startSession("S0002-020000", "quick"));
        CHECK(j.next() == "one");
        CHECK(j.done() == 0);
        CHECK(j.session().report.empty() && j.session().status == consoletest::SessionStatus::Running);
    }
    {
        Journal j(folder.path(), "b1", STEPS);
        CHECK(j.load(true));
        CHECK(j.session().id == "S0002-020000");
        CHECK(j.state("one") == State::Waiting && j.state("three") == State::Waiting);
    }
}

TEST(console_journal_new_session_keeps_the_crash_guard) {
    Folder folder;
    {
        Journal j(folder.path(), "b1", STEPS);
        j.load();   // no file yet
        CHECK(j.startSession("S0001-010000", "full"));
        CHECK(j.begin("two"));   // a native probe that closes V7 (load without recordInterruption = Crashed)
    }
    Journal j(folder.path(), "b1", STEPS);
    CHECK(j.load(false));
    CHECK(j.state("two") == State::Crashed);
    CHECK(j.startSession("S0002-020000", "full"));
    CHECK(j.state("two") == State::Crashed);   // never run again by itself, and said so
    CHECK(j.detail("two").find("carried from session S0001-010000") != std::string::npos);
    CHECK(j.next() == "one");
    CHECK(j.setSessionStatus(consoletest::SessionStatus::Completed));
    Journal k(folder.path(), "b1", STEPS);
    CHECK(k.load(true) && k.session().status == consoletest::SessionStatus::Completed);
}

// NG26-FIX2: the current product's verdict counts only the steps it is given (the screen leaves the historical
// comparisons out); every state is the step's own, nothing is re-judged
TEST(console_verdict_counts_only_the_given_steps) {
    using consoletest::Verdict;
    Folder folder;
    const std::vector<std::string> all = {"cur-a", "cur-b", "cur-c", "old-before"};
    const std::vector<std::string> current = {"cur-a", "cur-b", "cur-c"}, historical = {"old-before"};
    Journal j(folder.path(), "b1", all);
    j.load();
    CHECK(j.startSession("S0001-010000", "full"));
    CHECK(consoletest::verdict(consoletest::tally(j, current)) == Verdict::Incomplete);   // nothing ran yet
    CHECK(consoletest::verdict(consoletest::tally(j, {})) == Verdict::Incomplete);        // no steps: no verdict
    CHECK(j.begin("cur-a") && j.finish("cur-a", State::Passed, "ok"));
    CHECK(j.begin("cur-b") && j.finish("cur-b", State::Unsupported, "no AVX"));
    CHECK(j.begin("old-before") && j.finish("old-before", State::Failed, "the old engine dropped 4 pictures"));
    CHECK(consoletest::verdict(consoletest::tally(j, current)) == Verdict::Incomplete);   // cur-c has not run
    CHECK(j.begin("cur-c") && j.finish("cur-c", State::Passed, "ok"));
    consoletest::Tally t = consoletest::tally(j, current);
    CHECK(t.steps == 3 && t.of(State::Passed) == 2 && t.of(State::Unsupported) == 1 && t.bad() == 0);
    CHECK(consoletest::verdict(t) == Verdict::Passed);
    const consoletest::Tally h = consoletest::tally(j, historical);
    CHECK(h.steps == 1 && h.bad() == 1 && consoletest::verdict(h) == Verdict::Failed);   // kept, reported apart
    CHECK(j.state("old-before") == State::Failed && j.detail("old-before") == "the old engine dropped 4 pictures");
    CHECK(j.count(State::Failed) == 1);   // the journal itself still holds it
    CHECK(j.begin("cur-c") == false);     // a finished step does not run again in the session
    Journal k(folder.path(), "b1", all);
    CHECK(k.load());
    CHECK(k.finish("cur-b", State::Warning, "look at this") && consoletest::verdict(consoletest::tally(k, current)) == Verdict::PassedWithWarnings);
    for (State bad: {State::Failed, State::Crashed, State::TimedOut, State::Interrupted}) {
        CHECK(k.finish("cur-a", bad, "x") && consoletest::verdict(consoletest::tally(k, current)) == Verdict::Failed);
    }
    CHECK(k.finish("cur-a", State::Skipped, "no GPU") && consoletest::verdict(consoletest::tally(k, current)) == Verdict::Incomplete);
    CHECK(std::string(consoletest::verdictName(Verdict::PassedWithWarnings)) == "passed-with-warnings");
    CHECK(consoletest::tally(k, {"nope"}).steps == 1 && consoletest::tally(k, {"nope"}).of(State::Waiting) == 1);
}
