// The journal of V7's console test (screens/console_test_screen.cpp): which steps ran, how they ended, and which one
// was running when V7 closed unexpectedly. That one is never run again by itself.
//
// The file is written and flushed BEFORE a step starts and again when it ends. Results of another build are not
// taken over.

#ifndef PS4IPTV_APP_CONSOLE_TEST_H
#define PS4IPTV_APP_CONSOLE_TEST_H

#include <string>
#include <vector>

namespace consoletest {

    enum class State {
        Waiting,
        Running,    // only while a step runs
        Passed,
        Failed,
        Crashed,    // V7 closed while it ran
        Skipped,    // a prerequisite is missing
        Interrupted,
        TimedOut,
        Warning,      // passed, with something a person should look at (the detail says what)
        Unsupported   // this console or build cannot do it (no AVX, no hardware decoder): not a failure
    };

    const char *stateName(State s);   // "passed" (the file and the log)

    // NG17-FIX3: one validation session = one scope run from a fresh start. Its results never satisfy another
    // session: Quick, Full and Endurance always start a new one (Journal::startSession). Resuming, retrying the
    // failed steps and exporting stay inside the session they belong to.
    enum class SessionStatus { None, Running, Interrupted, Stopped, Completed };
    const char *sessionStatusName(SessionStatus s);   // "completed" (the file and the log)

    struct Session {
        std::string id;          // "S0003-024907" (this build's run number, the local time it started)
        std::string scope;       // "quick", "full", "endurance"
        SessionStatus status = SessionStatus::None;
        std::string report;      // the newest report file made of this session ("" = none yet)
        std::string reportState; // "on the console", "on the USB drive, synced", "USB copy failed"
    };

    class Journal {
    public:
        // build: this build's name; steps: their ids (letters, digits and '-') in order
        Journal(std::string path, std::string build, std::vector<std::string> steps);

        // Reads an earlier run and records an unfinished step. The player uses Interrupted for a shutdown with
        // no confirmed cause; isolated native probes use Crashed to preserve their start guard.
        bool load(bool recordInterruption = false);

        State state(const std::string &step) const;

        const std::string &detail(const std::string &step) const;

        // the first step that has not ended, "" when all have
        std::string next(const std::vector<std::string> &only = {}) const;

        // false: not on disk. Then the step must not run: an unexpected end could not be noticed.
        bool begin(const std::string &step);

        bool finish(const std::string &step, State state, const std::string &detail);

        bool restart();   // forgets every result

        // A new session: every result is forgotten except a step that closed V7 (Crashed, the native crash guard):
        // it stays Crashed and is never run again by itself; its detail says which session it came from.
        bool startSession(const std::string &id, const std::string &scope);

        const Session &session() const { return current; }

        bool setSessionStatus(SessionStatus s);

        bool setSessionReport(const std::string &name, const std::string &state);

        // results this session has (not Waiting)
        int done() const;

        // Requeue retryable results. Completed passes, and native crash guards, are kept.
        bool retry();

        int count(State s) const;

    private:
        struct Entry {
            std::string id, detail;
            State state = State::Waiting;
        };

        std::string path, build;
        std::vector<Entry> entries;
        Session current;

        Entry *find(const std::string &id);

        bool save();
    };

    // NG26-FIX2: what a session says about the product. Some steps replay an older engine on purpose (historical
    // comparisons: screens/console_test_screen.cpp); their results are kept and reported apart, never in this tally
    // or verdict. Nothing is re-judged here: each step's state is the one its own criteria gave.
    struct Tally {
        int steps = 0;
        int states[(int) State::Unsupported + 1] = {};

        int of(State s) const { return states[(int) s]; }
        int bad() const;        // failed, crashed, timed out, interrupted
        int notRun() const;     // waiting, running, skipped
    };

    Tally tally(const Journal &journal, const std::vector<std::string> &steps);

    enum class Verdict {
        Passed,               // every step passed (or this console cannot do it: unsupported)
        PassedWithWarnings,   // none failed; warnings a person must read (each detail says what)
        Failed,               // at least one failed, crashed, timed out or was interrupted
        Incomplete            // none failed, but some did not run (not yet, or skipped): no verdict on them
    };

    Verdict verdict(const Tally &t);

    const char *verdictName(Verdict v);   // "passed", "passed-with-warnings", "failed", "incomplete"
}

#endif // PS4IPTV_APP_CONSOLE_TEST_H
