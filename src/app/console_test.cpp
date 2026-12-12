#include "console_test.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include "../platform/fs.h"

namespace consoletest {

    namespace {
        const char *const HEADER = "v7-console-test ";   // i18n-exempt: a file's contents
        const char *const SESSION = "#session";            // i18n-exempt: a file's contents
        constexpr size_t MAX_BYTES = 64 * 1024, MAX_DETAIL = 400;
        const std::string NOTHING;

        bool stateFromName(const std::string &name, State &out) {
            for (State s: {State::Waiting, State::Running, State::Passed, State::Failed, State::Crashed,
                           State::Skipped, State::Interrupted, State::TimedOut, State::Warning, State::Unsupported}) {
                if (name == stateName(s)) {
                    out = s;
                    return true;
                }
            }
            return false;
        }

        std::string oneLine(std::string s) {
            for (char &c: s) {
                if (c == '\n' || c == '\r' || c == '\t') {
                    c = ' ';
                }
            }
            return s.substr(0, MAX_DETAIL);
        }
    }

    const char *stateName(State s) {
        switch (s) {   // i18n-exempt: a file's contents and the log
            case State::Waiting: return "waiting";
            case State::Running: return "running";
            case State::Passed: return "passed";
            case State::Failed: return "failed";
            case State::Crashed: return "crashed";
            case State::Skipped: return "skipped";
            case State::Interrupted: return "interrupted";
            case State::TimedOut: return "timed-out";
            case State::Warning: return "warning";
            case State::Unsupported: return "unsupported";
        }
        return "waiting";
    }

    const char *sessionStatusName(SessionStatus s) {
        switch (s) {   // i18n-exempt: a file's contents and the log
            case SessionStatus::None: return "none";
            case SessionStatus::Running: return "running";
            case SessionStatus::Interrupted: return "interrupted";
            case SessionStatus::Stopped: return "stopped";
            case SessionStatus::Completed: return "completed";
        }
        return "none";
    }

    Journal::Journal(std::string p, std::string b, std::vector<std::string> steps)
            : path(std::move(p)), build(oneLine(std::move(b))) {
        for (std::string &id: steps) {
            Entry e;
            e.id = std::move(id);
            entries.push_back(std::move(e));
        }
    }

    Journal::Entry *Journal::find(const std::string &id) {
        for (Entry &e: entries) {
            if (e.id == id) {
                return &e;
            }
        }
        return nullptr;
    }

    State Journal::state(const std::string &step) const {
        const Entry *e = const_cast<Journal *>(this)->find(step);
        return e != nullptr ? e->state : State::Waiting;
    }

    const std::string &Journal::detail(const std::string &step) const {
        const Entry *e = const_cast<Journal *>(this)->find(step);
        return e != nullptr ? e->detail : NOTHING;
    }

    std::string Journal::next(const std::vector<std::string> &only) const {
        for (const Entry &e: entries) {
            if (e.state == State::Waiting && (only.empty() || std::find(only.begin(), only.end(), e.id) != only.end())) {
                return e.id;
            }
        }
        return "";
    }

    int Journal::count(State s) const {
        int n = 0;
        for (const Entry &e: entries) {
            n += e.state == s;
        }
        return n;
    }

    bool Journal::save() {
        std::string out = HEADER + build + "\n";
        if (!current.id.empty()) {
            out += std::string(SESSION) + "\t" + oneLine(current.id) + "\t" + oneLine(current.scope) + "\t"
                   + sessionStatusName(current.status) + "\t" + oneLine(current.report) + "\t"
                   + oneLine(current.reportState) + "\n";
        }
        for (const Entry &e: entries) {
            out += e.id + "\t" + stateName(e.state) + "\t" + e.detail + "\n";
        }
        return fs::writeFileAtomic(path, out);   // flushed to disk before it returns
    }

    bool Journal::load(bool recordInterruption) {
        std::string text;
        // writeFileAtomic moves the previous file to .bak before publishing the new one.
        // A process interruption in that window can leave only the previous journal.
        if (!fs::readFile(path, text, MAX_BYTES)
            && (fs::exists(path) || !fs::readFile(path + ".bak", text, MAX_BYTES))) {
            return false;
        }
        size_t at = text.find('\n');
        if (at == std::string::npos || text.substr(0, at) != HEADER + build) {
            return false;   // another build's results (or a damaged file): they say nothing about this one
        }
        bool crashed = false;
        for (at++; at < text.size();) {
            size_t end = text.find('\n', at);
            if (end == std::string::npos) {
                break;   // an incomplete last line
            }
            const std::string line = text.substr(at, end - at);
            at = end + 1;
            if (line.compare(0, strlen(SESSION), SESSION) == 0) {
                std::vector<std::string> f;
                for (size_t from = 0;;) {
                    const size_t tab = line.find('\t', from);
                    f.push_back(line.substr(from, tab == std::string::npos ? std::string::npos : tab - from));
                    if (tab == std::string::npos) break;
                    from = tab + 1;
                }
                if (f.size() >= 4) {
                    current.id = f[1];
                    current.scope = f[2];
                    current.status = SessionStatus::None;
                    for (SessionStatus st: {SessionStatus::Running, SessionStatus::Interrupted, SessionStatus::Stopped,
                                            SessionStatus::Completed}) {
                        if (f[3] == sessionStatusName(st)) current.status = st;
                    }
                    current.report = f.size() > 4 ? f[4] : "";
                    current.reportState = f.size() > 5 ? f[5] : "";
                }
                continue;
            }
            const size_t one = line.find('\t'), two = one == std::string::npos ? one : line.find('\t', one + 1);
            State state;
            Entry *e = one == std::string::npos ? nullptr : find(line.substr(0, one));
            if (e == nullptr || two == std::string::npos || !stateFromName(line.substr(one + 1, two - one - 1), state)) {
                continue;
            }
            e->state = state;
            if (state == State::Running) {
                e->state = recordInterruption ? State::Interrupted : State::Crashed;
            }
            e->detail = line.substr(two + 1);
            crashed = crashed || state == State::Running;
        }
        if (current.status == SessionStatus::Running) {
            current.status = SessionStatus::Interrupted;   // V7 ended while the session ran
            crashed = true;
        }
        if (crashed) {
            return save();
        }
        return true;
    }

    bool Journal::startSession(const std::string &id, const std::string &scope) {
        auto prior = entries;
        const Session priorSession = current;
        for (Entry &e: entries) {
            if (e.state == State::Crashed) {
                if (e.detail.find("[carried") == std::string::npos) {
                    e.detail = oneLine("[carried from session " + (current.id.empty() ? std::string("?") : current.id)
                                       + ": V7 closed while it ran; not run again] " + e.detail);
                }
                continue;
            }
            e.state = State::Waiting;
            e.detail.clear();
        }
        current = Session();
        current.id = id;
        current.scope = scope;
        current.status = SessionStatus::Running;
        if (save()) {
            return true;
        }
        entries = std::move(prior);
        current = priorSession;
        return false;
    }

    bool Journal::setSessionStatus(SessionStatus s) {
        if (current.id.empty()) return false;
        const SessionStatus prior = current.status;
        current.status = s;
        if (save()) return true;
        current.status = prior;
        return false;
    }

    bool Journal::setSessionReport(const std::string &name, const std::string &state) {
        if (current.id.empty()) return false;
        const Session prior = current;
        current.report = name;
        current.reportState = state;
        if (save()) return true;
        current = prior;
        return false;
    }

    int Journal::done() const {
        int n = 0;
        for (const Entry &e: entries) {
            if (e.state != State::Waiting) n++;
        }
        return n;
    }

    bool Journal::begin(const std::string &step) {
        Entry *e = find(step);
        if (e == nullptr || e->state != State::Waiting) {
            return false;   // never twice: what closed V7 once would do it again
        }
        e->state = State::Running;
        e->detail.clear();
        if (save()) {
            return true;
        }
        e->state = State::Waiting;
        return false;
    }

    bool Journal::finish(const std::string &step, State state, const std::string &detail) {
        Entry *e = find(step);
        if (e == nullptr || state == State::Waiting || state == State::Running) {
            return false;
        }
        Entry prior = *e;
        e->state = state;
        e->detail = oneLine(detail);
        if (save()) {
            return true;
        }
        *e = std::move(prior);
        return false;
    }

    bool Journal::restart() {
        auto prior = entries;
        for (Entry &e: entries) {
            e.state = State::Waiting;
            e.detail.clear();
        }
        if (save()) {
            return true;
        }
        entries = std::move(prior);
        return false;
    }

    bool Journal::retry() {
        auto prior = entries;
        for (Entry &e: entries) {
            if (e.state == State::Failed || e.state == State::Skipped || e.state == State::Interrupted
                || e.state == State::TimedOut) {
                e.state = State::Waiting;
                e.detail.clear();
            }
        }
        if (save()) {
            return true;
        }
        entries = std::move(prior);
        return false;
    }

    int Tally::bad() const {
        return of(State::Failed) + of(State::Crashed) + of(State::TimedOut) + of(State::Interrupted);
    }

    int Tally::notRun() const {
        return of(State::Waiting) + of(State::Running) + of(State::Skipped);
    }

    Tally tally(const Journal &journal, const std::vector<std::string> &steps) {
        Tally t;
        for (const std::string &id: steps) {
            const int s = (int) journal.state(id);
            if (s >= 0 && s <= (int) State::Unsupported) {
                t.states[s]++;
                t.steps++;
            }
        }
        return t;
    }

    Verdict verdict(const Tally &t) {
        if (t.bad() > 0) return Verdict::Failed;
        if (t.steps == 0 || t.notRun() > 0) return Verdict::Incomplete;
        return t.of(State::Warning) > 0 ? Verdict::PassedWithWarnings : Verdict::Passed;
    }

    const char *verdictName(Verdict v) {
        // i18n-exempt-begin: names in the report
        switch (v) {
            case Verdict::Passed: return "passed";
            case Verdict::PassedWithWarnings: return "passed-with-warnings";
            case Verdict::Failed: return "failed";
            default: return "incomplete";
        }
        // i18n-exempt-end
    }
}
